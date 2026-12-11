#include "../platform/linux/app/CompanionTools.h"
#include "../platform/linux/app/EmojiDisplayText.h"
#include "../platform/linux/app/CompanionUi.h"
#include "../platform/linux/app/CompactStatusHeader.h"
#include "../platform/linux/app/ChannelHistoryStore.h"
#include "../platform/linux/app/DirectMessageHistoryStore.h"
#include "../platform/linux/app/RepeaterLoginStore.h"
#include "../platform/linux/app/ThemeStore.h"

#include <lvgl.h>
#include <linux/input-event-codes.h>

#include <cassert>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <fstream>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <utility>
#include <vector>

using namespace meshcore_linux;

extern "C" {
extern const lv_font_t lv_font_polish_10;
extern const lv_font_t lv_font_polish_12;
extern const lv_font_t lv_font_polish_14;
extern const lv_font_t lv_font_polish_16;
extern const lv_font_t lv_font_cyrillic_10;
extern const lv_font_t lv_font_cyrillic_12;
extern const lv_font_t lv_font_cyrillic_14;
extern const lv_font_t lv_font_cyrillic_16;
extern const lv_font_t lv_font_emoji_10;
extern const lv_font_t lv_font_emoji_12;
extern const lv_font_t lv_font_emoji_14;
extern const lv_font_t lv_font_emoji_16;
bool lv_font_emoji_has_codepoint(uint32_t codepoint);
}

class FakeTransport final : public FrameTransport {
 public:
  std::deque<std::vector<uint8_t>> incoming;
  std::vector<std::vector<uint8_t>> outgoing;
  bool send_enabled = true;
  std::function<void(const std::vector<uint8_t>&)> on_send;
  bool send(const uint8_t* data, size_t size) override {
    if (!send_enabled) return false;
    outgoing.emplace_back(data, data + size);
    if (on_send) on_send(outgoing.back());
    return true;
  }
  bool receive(std::vector<uint8_t>& frame, int) override {
    if (incoming.empty()) return false;
    frame = std::move(incoming.front()); incoming.pop_front(); return true;
  }
};

static std::vector<uint8_t> err(uint8_t code) { return {1, code}; }
static std::vector<uint8_t> channelInfo(uint8_t index, const char* name) {
  std::vector<uint8_t> result(50, 0); result[0] = 18; result[1] = index;
  std::copy(name, name + std::min<size_t>(std::strlen(name), 31), result.begin() + 2);
  return result;
}
static std::vector<uint8_t> channelInfo(uint8_t index, const std::string& name,
                                        const std::vector<uint8_t>& secret) {
  auto result = channelInfo(index, name.c_str());
  assert(secret.size() == 16);
  std::copy(secret.begin(), secret.end(), result.begin() + 34);
  return result;
}
static std::vector<uint8_t> directQueueFrame(const std::vector<uint8_t>& key, uint32_t timestamp,
                                             const std::string& text) {
  assert(key.size() == 32);
  std::vector<uint8_t> frame{16, 0, 0, 0};
  frame.insert(frame.end(), key.begin(), key.begin() + 6);
  frame.push_back(2); frame.push_back(0);
  for (int i = 0; i < 4; ++i) frame.push_back(static_cast<uint8_t>(timestamp >> (i * 8)));
  frame.insert(frame.end(), text.begin(), text.end());
  return frame;
}
static std::vector<uint8_t> channelQueueFrame(uint8_t channel_index, uint32_t timestamp,
                                             const std::string& text) {
  std::vector<uint8_t> frame{17, 0, 0, 0, channel_index, 0, 0};
  for (int i = 0; i < 4; ++i) frame.push_back(static_cast<uint8_t>(timestamp >> (8 * i)));
  frame.insert(frame.end(), text.begin(), text.end());
  return frame;
}

static void attachRadioSetupResponder(FakeTransport& io, RadioSetupSettings& live,
                                      uint8_t failing_set_command = 0xff,
                                      bool fail_anonymous_request = false) {
  uint32_t next_regions_tag = 0x10203040;
  io.on_send = [&io, &live, next_regions_tag, failing_set_command,
                fail_anonymous_request](const std::vector<uint8_t>& command) mutable {
    auto read32 = [&](size_t offset) {
      return static_cast<uint32_t>(command[offset]) |
          (static_cast<uint32_t>(command[offset + 1]) << 8) |
          (static_cast<uint32_t>(command[offset + 2]) << 16) |
          (static_cast<uint32_t>(command[offset + 3]) << 24);
    };
    if (command[0] == 1) {
      std::vector<uint8_t> self(58 + live.node_name.size(), 0); self[0] = 5;
      for (int i = 0; i < 4; ++i) self[48 + i] = static_cast<uint8_t>(live.frequency_khz >> (i * 8));
      for (int i = 0; i < 4; ++i) self[52 + i] = static_cast<uint8_t>(live.bandwidth_hz >> (i * 8));
      self[56] = live.spreading_factor; self[57] = live.coding_rate;
      std::copy(live.node_name.begin(), live.node_name.end(), self.begin() + 58);
      io.incoming.push_back(std::move(self));
    } else if (command == std::vector<uint8_t>({22, 14})) {
      std::vector<uint8_t> device(82, 0); device[0] = 13; device[81] = live.path_hash_mode;
      io.incoming.push_back(std::move(device));
    } else if (command == std::vector<uint8_t>({64})) {
      if (live.flood_scope_name.empty()) io.incoming.push_back({28});
      else {
        std::vector<uint8_t> scope(48, 0); scope[0] = 28;
        std::copy(live.flood_scope_name.begin(), live.flood_scope_name.end(), scope.begin() + 1);
        std::copy(live.flood_scope_key.begin(), live.flood_scope_key.end(), scope.begin() + 32);
        io.incoming.push_back(std::move(scope));
      }
    } else if (command[0] == 8) {
      if (command[0] == failing_set_command) { io.incoming.push_back({1, 2}); return; }
      live.node_name.assign(command.begin() + 1, command.end()); io.incoming.push_back({0});
    } else if (command[0] == 11) {
      if (command[0] == failing_set_command) { io.incoming.push_back({1, 2}); return; }
      live.frequency_khz = read32(1); live.bandwidth_hz = read32(5);
      live.spreading_factor = command[9]; live.coding_rate = command[10]; io.incoming.push_back({0});
    } else if (command[0] == 61) {
      if (command[0] == failing_set_command) { io.incoming.push_back({1, 2}); return; }
      live.path_hash_mode = command[2]; io.incoming.push_back({0});
    } else if (command[0] == 63) {
      if (command[0] == failing_set_command) { io.incoming.push_back({1, 2}); return; }
      if (command.size() == 1) { live.flood_scope_name.clear(); live.flood_scope_key.clear(); }
      else {
        const char* name = reinterpret_cast<const char*>(command.data() + 1);
        live.flood_scope_name.assign(name, strnlen(name, 31));
        live.flood_scope_key.assign(command.begin() + 32, command.begin() + 48);
      }
      io.incoming.push_back({0});
    } else if (command[0] == 55) {
      io.incoming.push_back({0});
    } else if (command[0] == 57) {
      assert(command.size() == 35 && command[33] == 0x01 && command[34] == 0x00);
      if (fail_anonymous_request) io.incoming.push_back({1, 7});
      else {
        const uint32_t tag = next_regions_tag++;
        io.incoming.push_back({6, 0, static_cast<uint8_t>(tag),
            static_cast<uint8_t>(tag >> 8), static_cast<uint8_t>(tag >> 16),
            static_cast<uint8_t>(tag >> 24), 0x88, 0x13, 0, 0});
      }
    } else if (command[0] == 2 && command.size() > 13 && command[1] == 3) {
      io.incoming.push_back({6});
    } else if (command[0] == 10) {
      io.incoming.push_back({10});
    } else if (command[0] == 66) {
      const std::string status = "req:0 enabled:0 available:0 state:off sats:0 error:none";
      std::vector<uint8_t> frame{29}; frame.insert(frame.end(), status.begin(), status.end());
      io.incoming.push_back(std::move(frame));
    } else {
      std::fprintf(stderr, "unexpected setup command: %u size=%zu\n", command[0], command.size());
      assert(false && "unexpected command in Radio Setup simulator");
    }
  };
}

static RadioSetupSettings sampleRadioSettings() {
  RadioSetupSettings settings;
  settings.node_name = "OldNode";
  settings.frequency_khz = 915000;
  settings.bandwidth_hz = 125000;
  settings.spreading_factor = 7;
  settings.coding_rate = 5;
  settings.path_hash_mode = 1;
  settings.flood_scope_name = "#Old";
  settings.flood_scope_key.assign(16, 0x33);
  return settings;
}

static void openRadioMenu(CompanionUi& ui) {
  ui.updateStatusHeader(true);
  ui.key(UiKey::Service);
  ui.key(UiKey::Enter);
  assert(ui.screen() == UiScreen::RadioSetupMenu);
}

static void openRadioWizard(CompanionUi& ui) {
  openRadioMenu(ui);
  ui.key(UiKey::Enter);
}

static void openRadioManual(CompanionUi& ui) {
  openRadioMenu(ui);
  ui.key(UiKey::Down);
  ui.key(UiKey::Enter);
}

static void openRadioScopeDiscovery(CompanionUi& ui) {
  openRadioWizard(ui);
  ui.key(UiKey::Enter); // Node name.
  ui.key(UiKey::Enter); // Radio profile.
  ui.key(UiKey::Enter); // Path hash.
  ui.key(UiKey::Enter); // Start discovery.
}

static Contact sampleRepeaterContact(const std::vector<uint8_t>& key) {
  Contact contact;
  contact.type = 2;
  contact.name = "Test Repeater";
  contact.public_key = hex(key.data(), key.size());
  return contact;
}

static std::vector<uint8_t> repeaterDiscoveryFrame(const std::vector<uint8_t>& command,
                                                   const std::vector<uint8_t>& key,
                                                   bool force_prefix_only = false) {
  assert(command.size() >= 7 && command[0] == 55 && key.size() == 32);
  // PUSH_CODE_CONTROL_DATA transport header is four bytes; the NODE_DISCOVER
  // response payload (0x92, responder SNR, tag, identifier) starts after it.
  std::vector<uint8_t> frame{0x8e, 0xf8, static_cast<uint8_t>(-71), 0,
                             0x92, static_cast<uint8_t>(-12)};
  frame.insert(frame.end(), command.begin() + 3, command.begin() + 7);
  if (!force_prefix_only && command[1] == 0x80)
    frame.insert(frame.end(), key.begin(), key.end());
  else
    frame.insert(frame.end(), key.begin(), key.begin() + 8);
  return frame;
}

static std::vector<uint8_t> repeaterCliQueueFrame(const std::vector<uint8_t>& key,
                                                  const std::string& payload) {
  assert(key.size() == 32);
  std::vector<uint8_t> frame{16, 0, 0, 0};
  frame.insert(frame.end(), key.begin(), key.begin() + 6);
  frame.push_back(0); frame.push_back(1);
  frame.insert(frame.end(), {0, 0, 0, 0});
  frame.insert(frame.end(), payload.begin(), payload.end());
  return frame;
}

static std::vector<uint8_t> anonymousRegionsFrame(uint32_t tag, uint32_t responder_time,
                                                  const std::string& names) {
  std::vector<uint8_t> frame{0x8c, 0};
  for (int i = 0; i < 4; ++i) frame.push_back(static_cast<uint8_t>(tag >> (8 * i)));
  for (int i = 0; i < 4; ++i) frame.push_back(static_cast<uint8_t>(responder_time >> (8 * i)));
  frame.insert(frame.end(), names.begin(), names.end());
  return frame;
}

int main(int argc, char** argv) {
  const std::string out = argc > 1 ? argv[1] : "/tmp/meshcore-lvgl-screenshots";
  std::filesystem::create_directories(out);
  assert(createSimulatorDisplay());

  // Share-position labels distinguish the built-in Public channel from
  // hashtag channels and preserve ordinary/private channel names verbatim.
  assert(sharePositionDestinationLabel({true, 0, {}, "#Public"}) == "Public");
  assert(sharePositionDestinationLabel({true, 0, {}, "Public"}) == "Public");
  assert(sharePositionDestinationLabel({true, 1, {}, "#bot"}) == "#bot");
  assert(sharePositionDestinationLabel({true, 2, {}, "Private mesh"}) == "Private mesh");
  assert(sharePositionDestinationLabel({false, 0, {}, "#Contact"}) == "#Contact");

  // The composition caret is a root-level overlay. Redrawing the editor and
  // leaving it must not accumulate old caret objects as green marks on later
  // screens.
  {
    const std::string caret_state = out + "/composition-caret-cleanup";
    std::filesystem::remove_all(caret_state);
    std::filesystem::create_directories(caret_state);
    FakeTransport caret_io;
    CompanionTools caret_client(caret_io);
    CompanionUi caret_ui(caret_client, {{0, "Public"}}, caret_state,
                         std::vector<uint8_t>(32, 0x77));
    assert(caret_ui.rootChildCountForTest() == 3); // Header, content, footer.
    caret_ui.key(UiKey::Enter);
    assert(caret_ui.screen() == UiScreen::Conversation);
    caret_ui.key(UiKey::Tab);
    assert(caret_ui.composerFocused() && caret_ui.rootChildCountForTest() == 4);
    caret_ui.text('x');
    caret_ui.key(UiKey::Enter); // Newline redraw replaces the cursor overlay.
    assert(caret_ui.rootChildCountForTest() == 4);
    caret_ui.text('y');
    caret_ui.key(UiKey::Enter);
    assert(caret_ui.rootChildCountForTest() == 4);
    caret_ui.key(UiKey::Back); // Leaving the editor removes its cursor overlay.
    assert(!caret_ui.composerFocused() && caret_ui.rootChildCountForTest() == 3);
  }

  // About reads the exact release string from the manifest installed by the
  // Debian package, so it remains available while Companion is stopped.
  {
    const std::string about_state = out + "/about-state";
    std::filesystem::remove_all(about_state);
    std::filesystem::create_directories(about_state);
    const std::string manifest = about_state + "/RELEASE-MANIFEST.txt";
    {
      std::ofstream file(manifest);
      file << "Release: v1.19.0-gui0.2.1\n"
              "Profile: full\nArchitecture: aarch64\n";
    }
    const std::string release_version = appVersionFromReleaseManifest(manifest);
    assert(release_version == "v1.19.0-gui0.2.1");
    assert(appVersionFromReleaseManifest(about_state + "/missing-manifest") == appBuildVersion());
    assert(uiText(kEnglishLanguage, "about.product") == "MeshCore for M5 CardputerZero");
    assert(uiText(kPolishLanguage, "about.product") == "MeshCore for M5 CardputerZero");
    assert(uiText(kEnglishLanguage, "about.core_license") == "MIT License");
    assert(uiText(kPolishLanguage, "about.core_license") == "Licencja MIT");
    FakeTransport about_io;
    CompanionTools about_client(about_io);
    CompanionUi about_ui(about_client, {{0, "Public"}}, about_state,
                         std::vector<uint8_t>(32, 0x78));
    about_ui.setAppVersionForTest(release_version);
    about_ui.setServiceState("Stopped", false, false, false);
    about_ui.key(UiKey::Service);
    for (int i = 0; i < 7; ++i) about_ui.key(UiKey::Down);
    assert(about_ui.serviceSelectionForTest() == 7);
    assert(saveSimulatorScreenshot(out + "/setup-about-en-320x170.ppm"));
    about_ui.key(UiKey::Enter);
    assert(about_ui.screen() == UiScreen::About);
    assert(about_ui.appVersion() == "v1.19.0-gui0.2.1");
    assert(about_io.outgoing.empty()); // About works with Companion stopped and is read-only.
    assert(saveSimulatorScreenshot(out + "/about-en-320x170.ppm"));
    about_ui.key(UiKey::Back);
    assert(about_ui.screen() == UiScreen::Service);
    assert(about_ui.serviceSelectionForTest() == 7);

    // Polish localization changes both the Setup row and standard Esc footer.
    about_ui.key(UiKey::Up);
    about_ui.key(UiKey::Up);
    about_ui.key(UiKey::Enter); // Language row.
    assert(about_ui.screen() == UiScreen::LanguageSettings);
    about_ui.key(UiKey::Down);
    about_ui.key(UiKey::Enter);
    assert(about_ui.language() == kPolishLanguage);
    about_ui.key(UiKey::Back);
    about_ui.key(UiKey::Down);
    about_ui.key(UiKey::Down);
    assert(about_ui.serviceSelectionForTest() == 7);
    about_ui.key(UiKey::Enter);
    assert(about_ui.screen() == UiScreen::About);
    assert(saveSimulatorScreenshot(out + "/about-pl-320x170.ppm"));
    about_ui.key(UiKey::Back);
    assert(about_ui.screen() == UiScreen::Service);
    assert(about_ui.serviceSelectionForTest() == 7);
  }

  // Setup keeps radio configuration first and groups its entry points under a
  // dedicated menu. Manual parameter choices are discrete lists, and Network
  // edits only hash/scope until the user applies them.
  {
    const std::string state = out + "/radio-setup-navigation";
    std::filesystem::remove_all(state);
    std::filesystem::create_directories(state);
    FakeTransport io;
    RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live);
    CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0x78));
    ui.updateStatusHeader(true);
    ui.key(UiKey::Service);
    assert(ui.screen() == UiScreen::Service && ui.serviceSelectionForTest() == 0);
    assert(saveSimulatorScreenshot(out + "/setup-radio-first-en-320x170.ppm"));
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupMenu);
    assert(saveSimulatorScreenshot(out + "/setup-radio-menu-en-320x170.ppm"));
    ui.key(UiKey::Down);
    ui.key(UiKey::Enter); // Manual setup.
    assert(ui.screen() == UiScreen::RadioProfileEditor);
    assert(saveSimulatorScreenshot(out + "/setup-radio-manual-en-320x170.ppm"));

    ui.key(UiKey::Down); // Bandwidth.
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioProfileOptions);
    assert(saveSimulatorScreenshot(out + "/setup-radio-bandwidth-en-320x170.ppm"));
    ui.key(UiKey::Up); // 125 kHz -> 62.5 kHz.
    ui.key(UiKey::Enter);
    assert(ui.radioProfileDraftForTest().bandwidth_hz == 62500);
    ui.key(UiKey::Down); ui.key(UiKey::Enter); // SF list.
    ui.key(UiKey::Down); ui.key(UiKey::Enter); // SF 7 -> SF 8.
    assert(ui.radioProfileDraftForTest().spreading_factor == 8);
    ui.key(UiKey::Down); ui.key(UiKey::Enter); // CR list.
    ui.key(UiKey::Down); ui.key(UiKey::Enter); // 4/5 -> 4/6.
    assert(ui.radioProfileDraftForTest().coding_rate == 6);
    assert(ui.radioProfileDraftForTest().frequency_khz == live.frequency_khz);
    ui.key(UiKey::Back); // Cancel editor without applying.
    assert(ui.screen() == UiScreen::RadioSetupMenu);
    assert(live.bandwidth_hz == 125000 && live.spreading_factor == 7 && live.coding_rate == 5);
    assert(std::none_of(io.outgoing.begin(), io.outgoing.end(), [](const auto& command) {
      return !command.empty() && command[0] == 11;
    }));

    ui.key(UiKey::Down); // Network (path, scope).
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupPathHash);
    assert(ui.pageTitleForTest() == "Network · Path hash");
    assert(saveSimulatorScreenshot(out + "/setup-radio-network-en-320x170.ppm"));
    ui.key(UiKey::Back);
    assert(ui.screen() == UiScreen::RadioSetupMenu);
    ui.key(UiKey::Back);
    assert(ui.screen() == UiScreen::Service && ui.serviceSelectionForTest() == 0);

    const std::string polish_state = out + "/radio-setup-navigation-pl";
    std::filesystem::remove_all(polish_state);
    std::filesystem::create_directories(polish_state);
    std::string error;
    assert(LanguageStore(polish_state + "/language").save(kPolishLanguage, error));
    FakeTransport polish_io;
    RadioSetupSettings polish_live = sampleRadioSettings();
    attachRadioSetupResponder(polish_io, polish_live);
    CompanionTools polish_client(polish_io);
    CompanionUi polish(polish_client, {{0, "Public"}}, polish_state,
                       std::vector<uint8_t>(32, 0x79));
    polish.updateStatusHeader(true);
    polish.key(UiKey::Service);
    polish.key(UiKey::Enter);
    assert(polish.screen() == UiScreen::RadioSetupMenu);
    assert(polish.pageTitleForTest() == "Ustawienia radia");
    assert(saveSimulatorScreenshot(out + "/setup-radio-menu-pl-320x170.ppm"));
    polish.key(UiKey::Down);
    polish.key(UiKey::Enter);
    assert(polish.screen() == UiScreen::RadioProfileEditor);
    assert(polish.pageTitleForTest() == "Edytuj profil radia");
    assert(saveSimulatorScreenshot(out + "/setup-radio-manual-pl-320x170.ppm"));
  }

  // The pending first-install marker opens the wizard. A rename-only apply
  // saves only the name; radio, hash, and scope remain unchanged.
  {
    const std::string state = out + "/radio-setup-fresh";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    { std::ofstream marker(state + "/radio-setup-pending"); marker << "fresh\n"; }
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live);
    CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public", std::vector<uint8_t>(16, 0x11)}}, state, std::vector<uint8_t>(32, 0xaa));
    ui.updateStatusHeader(true);
    assert(ui.screen() == UiScreen::RadioSetupName && ui.radioSetupActiveForTest());
    assert(ui.pageTitleForTest() == "1/4 · Node name");
    assert(ui.radioSetupNameEntryForTest() == "OldNode");
    assert(saveSimulatorScreenshot(out + "/radio-setup-name-en-320x170.ppm"));
    for (size_t i = 0; i < std::string("OldNode").size(); ++i) ui.key(UiKey::Backspace);
    const uint64_t name_entry_generation = ui.renderGeneration();
    for (char c : std::string("NewNode")) ui.text(static_cast<uint8_t>(c));
    assert(ui.renderGeneration() == name_entry_generation);
    assert(ui.radioTextEntryVerticalScrollForTest() == 0);
    assert(ui.radioTextEntryLabelFitsForTest());
    assert(saveSimulatorScreenshot(out + "/radio-setup-name-typed-320x170.ppm"));
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupProfiles);
    assert(ui.pageTitleForTest() == "2/4 · Radio profile");
    assert(saveSimulatorScreenshot(out + "/radio-setup-profiles-en-320x170.ppm"));
    ui.key(UiKey::Enter); // Keep current radio; choose path hash size.
    assert(ui.screen() == UiScreen::RadioSetupPathHash);
    assert(ui.pageTitleForTest() == "3/4 · Path hash length");
    assert(saveSimulatorScreenshot(out + "/radio-setup-path-hash-en-320x170.ppm"));
    ui.key(UiKey::Enter); // Keep current hash; choose flood scope.
    assert(ui.screen() == UiScreen::RadioSetupScope);
    assert(ui.pageTitleForTest() == "4/4 · Flood scope");
    assert(saveSimulatorScreenshot(out + "/radio-setup-scope-en-320x170.ppm"));
    ui.key(UiKey::Down); ui.key(UiKey::Down); ui.key(UiKey::Down); ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupReview);
    assert(ui.pageTitleForTest() == "Review and apply");
    assert(ui.radioSetupPendingForTest().node_name == "NewNode");
    assert(saveSimulatorScreenshot(out + "/radio-setup-review-en-320x170.ppm"));
    for (int i = 0; i < 4; ++i) ui.key(UiKey::Down);
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupResult);
    assert(ui.radioSetupResultForTest() == "radio.applied");
    assert(live.node_name == "NewNode" && live.frequency_khz == 915000 &&
           live.path_hash_mode == 1 && live.flood_scope_name == "#Old");
    assert(std::count_if(io.outgoing.begin(), io.outgoing.end(),
        [](const auto& c) { return c[0] == 8; }) == 1);
    assert(std::none_of(io.outgoing.begin(), io.outgoing.end(),
        [](const auto& c) { return c[0] == 11 || c[0] == 61 || c[0] == 63; }));
    assert(!std::filesystem::exists(state + "/radio-setup-pending"));
    assert(std::filesystem::exists(state + "/radio-setup-complete"));
    FakeTransport reopened_io; CompanionTools reopened_client(reopened_io);
    CompanionUi reopened(reopened_client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xaa));
    reopened.updateStatusHeader(true);
    assert(reopened.screen() == UiScreen::Channels && reopened_io.outgoing.empty());
  }

  // Manual scope entry starts from the active name and keeps edits pending
  // until Apply; cancelling leaves the live Companion scope untouched.
  {
    const std::string state = out + "/radio-setup-manual";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xaa));
    openRadioWizard(ui);
    ui.key(UiKey::Enter); // Node name.
    ui.key(UiKey::Enter); // Radio profile.
    ui.key(UiKey::Enter); // Path hash.
    assert(ui.screen() == UiScreen::RadioSetupScope);
    ui.key(UiKey::Down); ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupManualScope && ui.radioScopeEntryForTest() == "Old");
    assert(saveSimulatorScreenshot(out + "/radio-setup-manual-en-320x170.ppm"));
    for (int i = 0; i < 3; ++i) ui.key(UiKey::Backspace);
    const uint64_t scope_entry_generation = ui.renderGeneration();
    for (char c : std::string("LocalMesh")) ui.text(static_cast<uint8_t>(c));
    assert(ui.renderGeneration() == scope_entry_generation);
    assert(ui.radioTextEntryVerticalScrollForTest() == 0);
    assert(ui.radioTextEntryLabelFitsForTest());
    assert(saveSimulatorScreenshot(out + "/radio-setup-manual-typed-320x170.ppm"));
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupReview);
    assert(ui.radioSetupPendingForTest().flood_scope_name == "#LocalMesh");
    assert(ui.radioSetupPendingForTest().flood_scope_key.size() == 16);
    for (int i = 0; i < 4; ++i) ui.key(UiKey::Down);
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupResult);
    assert(ui.radioSetupResultForTest() == "radio.applied");
    assert(live.flood_scope_name == "#LocalMesh" && live.flood_scope_key.size() == 16);
    assert(std::count_if(io.outgoing.begin(), io.outgoing.end(),
        [](const auto& command) { return !command.empty() && command[0] == 63; }) == 1);
    assert(std::none_of(io.outgoing.begin(), io.outgoing.end(),
        [](const auto& command) { return !command.empty() &&
            (command[0] == 8 || command[0] == 11 || command[0] == 61); }));
  }

  // Setup -> Radio setup on an already configured profile exposes a separate
  // Cancel action on Review; choosing it discards all pending edits.
  {
    const std::string state = out + "/radio-setup-configured-cancel";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xacu));
    openRadioWizard(ui);
    ui.key(UiKey::Enter); ui.key(UiKey::Enter); ui.key(UiKey::Enter);
    ui.key(UiKey::Down); ui.key(UiKey::Down); ui.key(UiKey::Enter); // No scope -> Review.
    assert(ui.screen() == UiScreen::RadioSetupReview);
    for (int i = 0; i < 5; ++i) ui.key(UiKey::Down); // Cancel row.
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::Service);
    assert(live.node_name == "OldNode" && live.frequency_khz == 915000 &&
           live.path_hash_mode == 1 && live.flood_scope_name == "#Old");
    assert(std::none_of(io.outgoing.begin(), io.outgoing.end(), [](const auto& command) {
      return !command.empty() && (command[0] == 8 || command[0] == 11 ||
                                  command[0] == 61 || command[0] == 63);
    }));
  }

  // A genuinely unconfigured disposable profile can complete the first-run
  // flow, review the proposed values, then leave without mutating Companion.
  {
    const std::string state = out + "/radio-setup-unconfigured-first-run";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    { std::ofstream marker(state + "/radio-setup-pending"); marker << "fresh\n"; }
    FakeTransport io; RadioSetupSettings live{};
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xabu));
    ui.updateStatusHeader(true);
    assert(ui.screen() == UiScreen::RadioSetupName);
    for (char c : std::string("FirstNode")) ui.text(static_cast<uint8_t>(c));
    ui.key(UiKey::Enter);
    ui.key(UiKey::Down); // Pick a real offline LoRa profile.
    ui.key(UiKey::Enter);
    ui.key(UiKey::Enter); // Keep the preset's 2-byte path hash.
    ui.key(UiKey::Down); ui.key(UiKey::Down); ui.key(UiKey::Enter); // No scope -> Review.
    assert(ui.screen() == UiScreen::RadioSetupReview);
    const auto pending = ui.radioSetupPendingForTest();
    assert(pending.node_name == "FirstNode" && pending.frequency_khz == 915800 &&
           pending.bandwidth_hz == 250000 && pending.spreading_factor == 10 &&
           pending.coding_rate == 5 && pending.path_hash_mode == 1 &&
           pending.flood_scope_name.empty());
    assert(live.node_name.empty() && live.frequency_khz == 0 && live.path_hash_mode == 0 &&
           live.flood_scope_name.empty());
    assert(std::none_of(io.outgoing.begin(), io.outgoing.end(), [](const auto& command) {
      return !command.empty() && (command[0] == 8 || command[0] == 11 ||
                                  command[0] == 61 || command[0] == 63);
    }));
    assert(saveSimulatorScreenshot(out + "/radio-setup-unconfigured-review-en-320x170.ppm"));
    ui.key(UiKey::Back); // Review returns to step four for editing.
    assert(ui.screen() == UiScreen::RadioSetupScope &&
           ui.pageTitleForTest() == "4/4 · Flood scope");
    ui.key(UiKey::Back); ui.key(UiKey::Back); ui.key(UiKey::Back);
    assert(ui.screen() == UiScreen::RadioSetupName &&
           ui.pageTitleForTest() == "1/4 · Node name");
    ui.key(UiKey::Back); // Cancel before Apply.
    assert(ui.screen() == UiScreen::Service);
    assert(live.node_name.empty() && live.frequency_khz == 0 && live.path_hash_mode == 0 &&
           live.flood_scope_name.empty());
    assert(std::none_of(io.outgoing.begin(), io.outgoing.end(), [](const auto& command) {
      return !command.empty() && (command[0] == 8 || command[0] == 11 ||
                                  command[0] == 61 || command[0] == 63);
    }));
  }

  // The preset picker is an offline snapshot of the complete current API list.
  // Long lists keep the selected row visible, and API path_hash_size maps to
  // the Companion's zero-based path-hash mode.
  {
    const std::string state = out + "/radio-setup-preset-list";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xaa));
    openRadioWizard(ui); ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupProfiles);
    assert(ui.radioProfileCountForTest() == 29); // Current + 27 API presets + Customize.
    for (int i = 0; i < 7; ++i) {
      ui.key(UiKey::Down);
      const size_t selected = ui.radioProfileSelectionForTest();
      const size_t offset = ui.radioProfileOffsetForTest();
      assert(selected >= offset && selected < offset + 4);
    }
    assert(ui.radioProfileSelectionForTest() == 7);
    assert(saveSimulatorScreenshot(out + "/radio-setup-profiles-tail-320x170.ppm"));
    ui.key(UiKey::Enter); // Canada: 910.525 MHz / 62.5 / SF7 / CR5 / 3-byte hash.
    assert(ui.screen() == UiScreen::RadioSetupPathHash);
    const auto& pending = ui.radioSetupPendingForTest();
    assert(pending.frequency_khz == 910525 && pending.bandwidth_hz == 62500 &&
           pending.spreading_factor == 7 && pending.coding_rate == 5 &&
           pending.path_hash_mode == 2);
    assert(ui.radioHashSelectionForTest() == 2);
    ui.key(UiKey::Back); // Return to the preset list.
    for (int i = 0; i < 17; ++i) ui.key(UiKey::Down); // USA entry has no hash-size suggestion.
    assert(ui.radioProfileSelectionForTest() == 24);
    assert(ui.radioProfileSelectionForTest() >= ui.radioProfileOffsetForTest() &&
           ui.radioProfileSelectionForTest() < ui.radioProfileOffsetForTest() + 4);
    ui.key(UiKey::Enter);
    assert(ui.radioSetupPendingForTest().frequency_khz == 910525 &&
           ui.radioSetupPendingForTest().path_hash_mode == 2); // Keep the prior 3-byte choice.
    ui.key(UiKey::Back); ui.key(UiKey::Back); ui.key(UiKey::Back);
    assert(ui.screen() == UiScreen::Service);
    assert(live.frequency_khz == 915000 && live.path_hash_mode == 1);
    assert(std::none_of(io.outgoing.begin(), io.outgoing.end(),
        [](const auto& command) { return !command.empty() &&
            (command[0] == 8 || command[0] == 11 || command[0] == 61 || command[0] == 63); }));
  }

  // Wizard Customize edits a copy of the selected preset. The edited radio
  // values return to Review and only the explicit Apply mutates Companion.
  {
    const std::string state = out + "/radio-profile-wizard-customize";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xadu));
    openRadioWizard(ui);
    ui.key(UiKey::Enter); // Name -> radio profile.
    assert(ui.screen() == UiScreen::RadioSetupProfiles);
    assert(ui.radioProfileCountForTest() == 29);
    while (ui.radioProfileSelectionForTest() != 28) ui.key(UiKey::Down);
    ui.key(UiKey::Enter); // Customize a copy of the current selection.
    assert(ui.screen() == UiScreen::RadioProfileEditor);
    assert(ui.radioProfileDraftForTest().frequency_khz == 915000 &&
           ui.radioProfileDraftForTest().bandwidth_hz == 125000 &&
           ui.radioProfileDraftForTest().spreading_factor == 7 &&
           ui.radioProfileDraftForTest().coding_rate == 5);
    assert(saveSimulatorScreenshot(out + "/radio-profile-wizard-editor-320x170.ppm"));
    ui.key(UiKey::Down); ui.key(UiKey::Down); // SF field.
    ui.key(UiKey::Enter); // Open supported SF choices.
    assert(ui.screen() == UiScreen::RadioProfileOptions);
    ui.key(UiKey::Down); ui.key(UiKey::Down); // 7 -> 9.
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioProfileEditor);
    ui.key(UiKey::Tab); // Save edit into wizard draft and continue to step 3.
    assert(ui.screen() == UiScreen::RadioSetupPathHash);
    assert(ui.radioSetupPendingForTest().frequency_khz == 915000 &&
           ui.radioSetupPendingForTest().bandwidth_hz == 125000 &&
           ui.radioSetupPendingForTest().spreading_factor == 9 &&
           ui.radioSetupPendingForTest().coding_rate == 5);
    ui.key(UiKey::Enter); // Keep path hash.
    ui.key(UiKey::Down); ui.key(UiKey::Down); ui.key(UiKey::Down); ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupReview);
    assert(ui.radioSetupPendingForTest().spreading_factor == 9 &&
           ui.radioSetupPendingForTest().flood_scope_name == "#Old");
    assert(saveSimulatorScreenshot(out + "/radio-profile-wizard-review-320x170.ppm"));
    for (int i = 0; i < 4; ++i) ui.key(UiKey::Down);
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupResult &&
           ui.radioSetupResultForTest() == "radio.applied");
    assert(live.frequency_khz == 915000 && live.bandwidth_hz == 125000 &&
           live.spreading_factor == 9 && live.coding_rate == 5 &&
           live.path_hash_mode == 1 && live.flood_scope_name == "#Old");
  }

  // The standalone editor loads the current settings, validates individual
  // fields, and discards a pending edit when Cancel is chosen.
  {
    const std::string state = out + "/radio-profile-standalone-cancel";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xaeu));
    openRadioManual(ui);
    assert(ui.screen() == UiScreen::RadioProfileEditor);
    assert(ui.radioProfileDraftForTest().frequency_khz == live.frequency_khz &&
           ui.radioProfileDraftForTest().bandwidth_hz == live.bandwidth_hz &&
           ui.radioProfileDraftForTest().spreading_factor == live.spreading_factor &&
           ui.radioProfileDraftForTest().coding_rate == live.coding_rate);
    assert(saveSimulatorScreenshot(out + "/radio-profile-standalone-editor-320x170.ppm"));
    assert(!ui.textEntryFocused());
    ui.key(UiKey::Enter);
    assert(ui.textEntryFocused());
    for (int i = 0; i < 7; ++i) ui.key(UiKey::Backspace);
    for (char c : std::string("916.250")) {
      int code = c == '.' ? KEY_DOT : c == '0' ? KEY_0 : KEY_1 + (c - '1');
      assert(EvdevKeyboard::keyEvent(code, 1, false, ui.textEntryFocused(), ui));
    }
    ui.key(UiKey::Enter);
    assert(ui.radioProfileDraftForTest().frequency_khz == 916250);
    ui.key(UiKey::Enter);
    for (int i = 0; i < 7; ++i) ui.key(UiKey::Backspace);
    for (char c : std::string("149.000")) ui.text(static_cast<uint8_t>(c));
    ui.key(UiKey::Enter);
    assert(ui.radioProfileEditingFieldForTest());
    assert(ui.radioProfileErrorForTest() == "radio.invalid_frequency");
    assert(ui.radioProfileDraftForTest().frequency_khz == 916250);
    assert(saveSimulatorScreenshot(out + "/radio-profile-invalid-frequency-320x170.ppm"));
    ui.key(UiKey::Back); // Discard the invalid field edit, keep the local frequency draft.
    ui.key(UiKey::Tab); // Continue to explicit confirmation.
    assert(ui.screen() == UiScreen::RadioProfileConfirm);
    assert(saveSimulatorScreenshot(out + "/radio-profile-confirm-320x170.ppm"));
    assert(live.frequency_khz == 915000 && live.bandwidth_hz == 125000);
    ui.key(UiKey::Down); ui.key(UiKey::Enter); // Cancel.
    assert(ui.screen() == UiScreen::RadioSetupMenu);
    assert(live.frequency_khz == 915000 && live.bandwidth_hz == 125000 &&
           live.spreading_factor == 7 && live.coding_rate == 5);
    assert(std::none_of(io.outgoing.begin(), io.outgoing.end(), [](const auto& command) {
      return !command.empty() && command[0] == 11;
    }));
  }

  // Standalone Apply sends one full parameter set, verifies the read-back,
  // and a newly opened GUI reads the persisted effective values from Companion.
  {
    const std::string state = out + "/radio-profile-standalone-apply";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    RadioSetupSettings live = sampleRadioSettings();
    FakeTransport io; attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xafu));
    openRadioManual(ui);
    ui.key(UiKey::Down); ui.key(UiKey::Down); // SF.
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioProfileOptions);
    ui.key(UiKey::Down); // SF 8.
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioProfileEditor &&
           ui.radioProfileDraftForTest().spreading_factor == 8);
    ui.key(UiKey::Tab);
    assert(ui.screen() == UiScreen::RadioProfileConfirm);
    assert(live.spreading_factor == 7); // Nothing saved before explicit Apply.
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioProfileResult &&
           ui.radioProfileErrorForTest().empty());
    assert(saveSimulatorScreenshot(out + "/radio-profile-applied-320x170.ppm"));
    assert(live.frequency_khz == 915000 && live.bandwidth_hz == 125000 &&
           live.spreading_factor == 8 && live.coding_rate == 5);
    const auto set_count = std::count_if(io.outgoing.begin(), io.outgoing.end(),
        [](const auto& command) { return !command.empty() && command[0] == 11; });
    assert(set_count == 1);

    FakeTransport restarted_io; attachRadioSetupResponder(restarted_io, live);
    CompanionTools restarted_client(restarted_io);
    CompanionUi restarted(restarted_client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xafu));
    openRadioManual(restarted);
    assert(restarted.radioProfileDraftForTest().frequency_khz == 915000 &&
           restarted.radioProfileDraftForTest().bandwidth_hz == 125000 &&
           restarted.radioProfileDraftForTest().spreading_factor == 8 &&
           restarted.radioProfileDraftForTest().coding_rate == 5);
  }

  // The same standalone editor is localized and readable in Polish.
  {
    const std::string state = out + "/radio-profile-polish";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    std::string error;
    assert(LanguageStore(state + "/language").save(kPolishLanguage, error));
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xb0u));
    openRadioManual(ui);
    assert(ui.screen() == UiScreen::RadioProfileEditor);
    assert(ui.pageTitleForTest() == "Edytuj profil radia");
    assert(uiText(kPolishLanguage, "radio.frequency") == "Częstotliwość");
    assert(uiText(kPolishLanguage, "radio.bandwidth") == "Pasmo");
    assert(saveSimulatorScreenshot(out + "/radio-profile-editor-pl-320x170.ppm"));
  }

  // Repeater discovery resolves a discovered identifier to a unique saved full
  // key, sends CMD_SEND_ANON_REQ for REGIONS, and displays its decoded scopes.
  {
    const std::string state = out + "/radio-setup-discovery";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xaa));
    std::vector<uint8_t> repeater_key(32, 0x4c);
    ui.setContacts({sampleRepeaterContact(repeater_key)});
    openRadioWizard(ui);
    ui.key(UiKey::Enter); // Node name.
    ui.key(UiKey::Enter); // Radio profile.
    ui.key(UiKey::Enter); // Path hash.
    assert(ui.screen() == UiScreen::RadioSetupScope);
    const size_t before_scan = io.outgoing.size();
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupDiscoveryResults);
    const auto discovery = io.outgoing.back();
    assert(discovery[0] == 55 && discovery[1] == 0x80 &&
        std::count_if(io.outgoing.begin() + before_scan, io.outgoing.end(),
        [](const auto& command) { return command[0] == 55; }) == 1);
    io.incoming.push_back(repeaterDiscoveryFrame(discovery, repeater_key));
    for (int i = 0; i < 3 && ui.radioScopeDiscoveredForTest() == 0; ++i) ui.pollCompanion(0);
    assert(ui.radioScopeDiscoveredForTest() == 1 && ui.radioScopeResolvedForTest() == 1);
    const auto query = std::find_if(io.outgoing.rbegin(), io.outgoing.rend(),
        [](const auto& command) { return !command.empty() && command[0] == 57; });
    assert(query != io.outgoing.rend());
    assert(query->size() == 35 && std::equal(repeater_key.begin(), repeater_key.end(), query->begin() + 1));
    assert((*query)[33] == 0x01 && (*query)[34] == 0x00);
    assert(ui.radioScopeRequestsSentForTest() == 1 && ui.radioScopeValidRepliesForTest() == 0);
    assert(ui.screen() == UiScreen::RadioSetupDiscoveryResults);
    assert(ui.radioScopeDiscoveryActiveForTest()); // Still collecting candidates.
    assert(saveSimulatorScreenshot(out + "/radio-setup-discovery-waiting-320x170.ppm"));
    ui.key(UiKey::Enter); // While Waiting, Enter must not abandon the in-flight query.
    assert(ui.screen() == UiScreen::RadioSetupDiscoveryResults);
    assert(std::count_if(io.outgoing.begin(), io.outgoing.end(),
        [](const auto& command) { return !command.empty() && command[0] == 57; }) == 1);
    const uint32_t query_tag = ui.radioScopePendingTagForTest();
    io.incoming.push_back(anonymousRegionsFrame(query_tag, 1000, "Region One,Region Two"));
    ui.pollCompanion(0);
    assert(ui.radioScopeValidRepliesForTest() == 1);
    assert(ui.screen() == UiScreen::RadioSetupDiscoveryResults);
    assert(ui.radioScopeChoicesForTest().size() == 2);
    assert(ui.radioScopeDiscoveryActiveForTest()); // Results appear before discovery ends.
    assert(ui.radioScopeChoicesForTest()[0].name == "#Region One");
    assert(ui.radioScopeChoicesForTest()[0].repeaters == std::vector<std::string>{"Test Repeater"});
    assert(saveSimulatorScreenshot(out + "/radio-setup-discovery-results-320x170.ppm"));
    ui.key(UiKey::Down); ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupReview);
    assert(ui.radioSetupPendingForTest().flood_scope_name == "#Region Two");
    ui.key(UiKey::Back);
    assert(ui.screen() == UiScreen::RadioSetupScope);
  }

  // Full-key NODE_DISCOVER_REQ works with no saved contacts and does not add
  // its result to the contacts model just to query its scopes.
  {
    const std::string state = out + "/radio-setup-discovery-no-contacts";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xaa));
    const std::vector<uint8_t> repeater_key(32, 0x6a);
    assert(ui.contactCountForTest() == 0);
    openRadioScopeDiscovery(ui);
    const auto discovery = io.outgoing.back();
    assert(discovery.size() == 7 && discovery[0] == 55 && discovery[1] == 0x80 && discovery[2] == 0x04);
    io.incoming.push_back(repeaterDiscoveryFrame(discovery, repeater_key));
    for (int i = 0; i < 3 && ui.radioScopeDiscoveredForTest() == 0; ++i) ui.pollCompanion(0);
    assert(ui.radioScopeDiscoveredForTest() == 1 && ui.radioScopeResolvedForTest() == 1);
    const auto query = std::find_if(io.outgoing.rbegin(), io.outgoing.rend(),
        [](const auto& command) { return !command.empty() && command[0] == 57; });
    assert(query != io.outgoing.rend() && query->size() == 35);
    assert(std::equal(repeater_key.begin(), repeater_key.end(), query->begin() + 1));
    io.incoming.push_back(anonymousRegionsFrame(ui.radioScopePendingTagForTest(), 1000,
                                                "Region One,Region Two"));
    ui.pollCompanion(0);
    assert(ui.radioScopeValidRepliesForTest() == 1 && ui.radioScopeChoicesForTest().size() == 2);
    assert(ui.radioScopeChoicesForTest()[0].repeaters == std::vector<std::string>{"6a6a6a6a6a6a6a6a"});
    assert(ui.contactCountForTest() == 0);
    ui.key(UiKey::Down); // Physical F/X / arrow navigation selects the next scope.
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupReview);
    assert(ui.radioSetupPendingForTest().flood_scope_name == "#Region Two");
    assert(ui.contactCountForTest() == 0);
  }

  // Scope discovery dispatches on the first usable full key, keeps collecting
  // candidates during the ten-second window, falls through an invalid first
  // reply, and presents the first usable list without waiting for scan expiry.
  {
    const std::string state = out + "/radio-setup-discovery-fast-fallback";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xaa));
    const std::vector<uint8_t> first_key(32, 0x61), second_key(32, 0x72);
    openRadioScopeDiscovery(ui);
    const auto discovery = io.outgoing.back();

    io.incoming.push_back(repeaterDiscoveryFrame(discovery, first_key));
    for (int i = 0; i < 3 && ui.radioScopeRequestsSentForTest() == 0; ++i) ui.pollCompanion(0);
    assert(ui.radioScopeRequestsSentForTest() == 1); // No 10-second wait.
    assert(ui.radioScopeDiscoveryActiveForTest());
    const uint32_t first_tag = ui.radioScopePendingTagForTest();

    io.incoming.push_back(repeaterDiscoveryFrame(discovery, second_key));
    for (int i = 0; i < 3 && ui.radioScopeResolvedForTest() < 2; ++i) ui.pollCompanion(0);
    assert(ui.radioScopeResolvedForTest() == 2);
    assert(ui.radioScopeRequestsSentForTest() == 1); // Only one request at a time.

    const std::string malformed_payload("Bad\0Scope", 9);
    io.incoming.push_back(anonymousRegionsFrame(first_tag, 1000, malformed_payload));
    ui.pollCompanion(0);
    assert(ui.radioScopeInvalidRepliesForTest() == 1);
    assert(ui.radioScopeRequestsSentForTest() == 2); // Automatically try candidate two.
    const uint32_t second_tag = ui.radioScopePendingTagForTest();
    assert(second_tag != first_tag);

    io.incoming.push_back(anonymousRegionsFrame(second_tag, 1001,
        "One,Two,Three,Four,Five"));
    ui.pollCompanion(0);
    assert(ui.radioScopeValidRepliesForTest() == 1);
    assert(ui.radioScopeChoicesForTest().size() == 5);
    assert(ui.radioScopeDiscoveryActiveForTest()); // First usable list is immediate.
    assert(ui.screen() == UiScreen::RadioSetupDiscoveryResults);
    assert(saveSimulatorScreenshot(out + "/radio-setup-five-scopes-320x170.ppm"));

    for (int i = 0; i < 4; ++i) ui.key(UiKey::Down);
    assert(ui.radioScopeSelectionForTest() == 4);
    assert(ui.radioScopePageOffsetForTest() == 1); // Fifth row is brought into view.
    for (int i = 0; i < 4; ++i) ui.key(UiKey::Up);
    assert(ui.radioScopeSelectionForTest() == 0);
    assert(ui.radioScopePageOffsetForTest() == 0); // Can scroll back to the top.
    for (int i = 0; i < 4; ++i) ui.key(UiKey::Down);
    assert(ui.radioScopeSelectionForTest() == 4 && ui.radioScopePageOffsetForTest() == 1);
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupReview);
    assert(ui.radioSetupPendingForTest().flood_scope_name == "#Five");
    assert(!ui.radioScopeDiscoveryActiveForTest());
  }

  // No discovered repeaters have a distinct result; Enter then opens manual
  // scope entry. If a new profile was explicitly applied, Esc restores it.
  {
    const std::string state = out + "/radio-setup-discovery-timeout";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xaa));
    ui.setContacts({sampleRepeaterContact(std::vector<uint8_t>(32, 0x54))});
    openRadioWizard(ui);
    ui.key(UiKey::Enter); // Node name.
    ui.key(UiKey::Enter); // Radio profile.
    ui.key(UiKey::Enter); // Path hash.
    ui.key(UiKey::Enter); // Start discovery, with no replies supplied.
    ui.expireRepeaterDiscoveryForTest();
    assert(ui.screen() == UiScreen::RadioSetupDiscoveryResults);
    assert(ui.radioScopeOutcomeForTest() == "radio.no_repeaters");
    assert(ui.radioScopeDiscoveredForTest() == 0 && ui.radioScopeResolvedForTest() == 0);
    assert(ui.radioScopeRequestsSentForTest() == 0 && ui.radioScopeValidRepliesForTest() == 0);
    assert(saveSimulatorScreenshot(out + "/radio-setup-discovery-timeout-320x170.ppm"));
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupManualScope);
  }
  {
    const std::string state = out + "/radio-setup-no-key";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xaa));
    ui.setContacts({sampleRepeaterContact(std::vector<uint8_t>(32, 0x54))});
    openRadioWizard(ui); ui.key(UiKey::Enter); ui.key(UiKey::Enter); ui.key(UiKey::Enter);
    ui.key(UiKey::Enter);
    const auto discovery = io.outgoing.back();
    io.incoming.push_back(repeaterDiscoveryFrame(discovery, std::vector<uint8_t>(32, 0x55), true));
    for (int i = 0; i < 3 && ui.radioScopeDiscoveredForTest() == 0; ++i) ui.pollCompanion(0);
    ui.expireRepeaterDiscoveryForTest();
    assert(ui.radioScopeOutcomeForTest() == "radio.repeater_key_unavailable");
    assert(ui.radioScopeDiscoveredForTest() == 1 && ui.radioScopeResolvedForTest() == 0);
    assert(ui.radioScopeRequestsSentForTest() == 0);
  }
  {
    const std::string state = out + "/radio-setup-query-timeout";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xaa));
    const std::vector<uint8_t> repeater_key(32, 0x57);
    ui.setContacts({sampleRepeaterContact(repeater_key)});
    openRadioWizard(ui); ui.key(UiKey::Enter); ui.key(UiKey::Enter); ui.key(UiKey::Enter);
    ui.key(UiKey::Enter);
    const auto discovery = io.outgoing.back();
    io.incoming.push_back(repeaterDiscoveryFrame(discovery, repeater_key));
    for (int i = 0; i < 3 && ui.radioScopeDiscoveredForTest() == 0; ++i) ui.pollCompanion(0);
    ui.expireRepeaterDiscoveryForTest();
    assert(ui.radioScopeRequestsSentForTest() == 1 && ui.radioScopePendingTagForTest() == 0x10203040);
    ui.expireRadioScopeQueryForTest();
    assert(ui.radioScopeNoRepliesForTest() == 1);
    assert(ui.radioScopeOutcomeForTest() == "radio.no_reply");
    assert(ui.screen() == UiScreen::RadioSetupDiscoveryResults);
  }
  {
    const std::string state = out + "/radio-setup-empty-scopes";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xaa));
    const std::vector<uint8_t> key(32, 0x58);
    ui.setContacts({sampleRepeaterContact(key)});
    openRadioScopeDiscovery(ui);
    const auto discovery = io.outgoing.back();
    io.incoming.push_back(repeaterDiscoveryFrame(discovery, key));
    for (int i = 0; i < 3 && ui.radioScopeDiscoveredForTest() == 0; ++i) ui.pollCompanion(0);
    ui.expireRepeaterDiscoveryForTest();
    io.incoming.push_back(anonymousRegionsFrame(ui.radioScopePendingTagForTest(), 1000, ""));
    ui.pollCompanion(0);
    assert(ui.radioScopeValidRepliesForTest() == 1 && ui.radioScopeNoScopeRepliesForTest() == 1);
    assert(ui.radioScopeOutcomeForTest() == "radio.repeater_no_scopes");
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupManualScope);
  }
  {
    const std::string state = out + "/radio-setup-command-error";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live, 0xff, true); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xaa));
    const std::vector<uint8_t> key(32, 0x59);
    ui.setContacts({sampleRepeaterContact(key)});
    openRadioScopeDiscovery(ui);
    const auto discovery = io.outgoing.back();
    io.incoming.push_back(repeaterDiscoveryFrame(discovery, key));
    for (int i = 0; i < 3 && ui.radioScopeDiscoveredForTest() == 0; ++i) ui.pollCompanion(0);
    ui.expireRepeaterDiscoveryForTest();
    assert(ui.radioScopeQueryErrorsForTest() == 1);
    assert(ui.radioScopeRequestsSentForTest() == 0);
    assert(ui.radioScopeOutcomeForTest() == "radio.query_error");
  }
  {
    const std::string state = out + "/radio-setup-early-cancel";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xaa));
    openRadioWizard(ui);
    ui.key(UiKey::Enter); // Node name -> profiles.
    while (ui.radioProfileSelectionForTest() != 28) ui.key(UiKey::Down);
    ui.key(UiKey::Enter); // Customize current profile.
    ui.key(UiKey::Down); ui.key(UiKey::Down); ui.key(UiKey::Enter); // Edit SF.
    ui.key(UiKey::Down); ui.key(UiKey::Down); ui.key(UiKey::Enter); // SF 9.
    ui.key(UiKey::Tab);
    assert(ui.radioSetupPendingForTest().frequency_khz == 915000 &&
           ui.radioSetupPendingForTest().spreading_factor == 9);
    ui.key(UiKey::Enter); // Keep path hash.
    ui.key(UiKey::Enter); // Discover scopes with the edited radio parameters.
    assert(ui.screen() == UiScreen::RadioSetupDiscoveryConfirm);
    assert(saveSimulatorScreenshot(out + "/radio-setup-discovery-confirm-320x170.ppm"));
    ui.key(UiKey::Enter); // User consent: temporarily apply edited SF, then scan.
    assert(ui.screen() == UiScreen::RadioSetupDiscoveryResults && live.spreading_factor == 9);
    ui.key(UiKey::Back);
    assert(ui.screen() == UiScreen::RadioSetupScope && live.spreading_factor == 9);
    ui.key(UiKey::Back); ui.key(UiKey::Back); ui.key(UiKey::Back);
    assert(ui.screen() == UiScreen::RadioSetupName);
    ui.key(UiKey::Back); // Cancel from step one restores temporary radio changes.
    assert(ui.screen() == UiScreen::Service && live.frequency_khz == 915000 &&
           live.bandwidth_hz == 125000 && live.spreading_factor == 7 && live.coding_rate == 5);
  }

  // A rejected profile setter is read back and identified precisely; the
  // result screen reports the effective old value instead of claiming success.
  {
    const std::string state = out + "/radio-setup-partial-apply";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live, 11); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xaa));
    openRadioWizard(ui);
    ui.key(UiKey::Enter); // Name -> profiles.
    ui.key(UiKey::Down); ui.key(UiKey::Down); ui.key(UiKey::Enter); // Australia (Narrow) -> path hash.
    ui.key(UiKey::Enter); // Hash -> scope.
    ui.key(UiKey::Down); ui.key(UiKey::Enter); // Manual scope (keep current value).
    ui.key(UiKey::Enter); // Accept scope and review.
    for (int i = 0; i < 4; ++i) ui.key(UiKey::Down);
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RadioSetupResult);
    assert(ui.radioSetupResultForTest() == "radio.apply_failed");
    assert(ui.radioSetupDetailsForTest().find("Radio profile") != std::string::npos);
    assert(ui.radioSetupDetailsForTest().find("915.000") != std::string::npos);
    assert(live.frequency_khz == 915000);
    assert(saveSimulatorScreenshot(out + "/radio-setup-partial-result-320x170.ppm"));
  }

  // Capture the radio wizard in Polish as well as English so the compact
  // labels and values can be reviewed at the native display size.
  {
    const std::string state = out + "/radio-setup-polish";
    std::filesystem::remove_all(state); std::filesystem::create_directories(state);
    std::string error;
    assert(LanguageStore(state + "/language").save(kPolishLanguage, error));
    FakeTransport io; RadioSetupSettings live = sampleRadioSettings();
    attachRadioSetupResponder(io, live); CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, std::vector<uint8_t>(32, 0xaa));
    openRadioWizard(ui); // Setup -> node name.
    assert(ui.screen() == UiScreen::RadioSetupName);
    assert(ui.pageTitleForTest() == "1/4 · Nazwa węzła");
    assert(saveSimulatorScreenshot(out + "/radio-setup-name-pl-320x170.ppm"));
    ui.key(UiKey::Enter); // Profiles.
    assert(ui.pageTitleForTest() == "2/4 · Profil radiowy");
    assert(saveSimulatorScreenshot(out + "/radio-setup-profiles-pl-320x170.ppm"));
    ui.key(UiKey::Enter); // Path hash.
    assert(ui.screen() == UiScreen::RadioSetupPathHash);
    assert(ui.pageTitleForTest() == "3/4 · Długość skrótu");
    assert(saveSimulatorScreenshot(out + "/radio-setup-path-hash-pl-320x170.ppm"));
    ui.key(UiKey::Enter); // Scope.
    assert(ui.pageTitleForTest() == "4/4 · Zakres Flood");
    assert(saveSimulatorScreenshot(out + "/radio-setup-scope-pl-320x170.ppm"));
    ui.key(UiKey::Down); ui.key(UiKey::Down); ui.key(UiKey::Enter); // No scope -> review.
    assert(ui.screen() == UiScreen::RadioSetupReview);
    assert(ui.pageTitleForTest() == "Przegląd i zastosuj");
    assert(saveSimulatorScreenshot(out + "/radio-setup-review-pl-320x170.ppm"));
  }

  // Theme selection is applied and persisted as soon as F/X changes the
  // focused option. Back returns to the same Setup row and relaunch restores it.
  {
    const std::string theme_state = out + "/theme-switch-state";
    std::filesystem::remove_all(theme_state);
    FakeTransport theme_io;
    CompanionTools theme_client(theme_io);
    std::string error;
    assert(ThemeStore(theme_state + "/theme").save(UiTheme::Default, error));
    assert(KeyboardLayoutStore(theme_state + "/keyboard-layout").save(
        KeyboardLayout::PolishProgrammer, error));
    CompanionUi theme_ui(theme_client, {{0, "Public"}}, theme_state, std::vector<uint8_t>(32, 0x77));
    theme_ui.key(UiKey::Service);
    for (int i = 0; i < 2; ++i) theme_ui.key(UiKey::Down);
    theme_ui.key(UiKey::Enter);
    assert(theme_ui.screen() == UiScreen::ThemeSettings);
    theme_ui.key(UiKey::Down);
    assert(theme_ui.theme() == UiTheme::Dusk);
    assert(ThemeStore(theme_state + "/theme").load() == UiTheme::Dusk);
    assert(theme_ui.keyboardLayout() == KeyboardLayout::PolishProgrammer);
    assert(saveSimulatorScreenshot(out + "/theme-settings-dusk-320x170.ppm"));
    theme_ui.key(UiKey::Back);
    assert(theme_ui.screen() == UiScreen::Service && theme_ui.serviceSelectionForTest() == 2);
    theme_ui.key(UiKey::Enter);
    theme_ui.key(UiKey::Down);
    assert(theme_ui.theme() == UiTheme::Paper);
    assert(ThemeStore(theme_state + "/theme").load() == UiTheme::Paper);
    theme_ui.key(UiKey::Back);
    assert(theme_ui.serviceSelectionForTest() == 2);
    CompanionUi theme_reloaded(theme_client, {{0, "Public"}}, theme_state,
                               std::vector<uint8_t>(32, 0x77));
    assert(theme_reloaded.theme() == UiTheme::Paper);
    assert(theme_reloaded.keyboardLayout() == KeyboardLayout::PolishProgrammer);
  }

  // The compact status header reads only the standard BQ27220 sysfs values,
  // keeps unavailable percentage distinct, and marks only Charging with a bolt.
  {
    const std::string battery_dir = out + "/status-header-battery";
    std::filesystem::remove_all(battery_dir);
    std::filesystem::create_directories(battery_dir);
    auto write_value = [&](const char* name, const char* value) {
      std::ofstream file(battery_dir + "/" + name);
      file << value << '\n';
    };
    write_value("capacity", "100");
    write_value("status", "Charging");
    const auto charging = CompactStatusHeader::readSnapshot(battery_dir, true);
    assert(charging.battery_percent == 100 && charging.charging && charging.companion_ready);
    write_value("status", "Full");
    const auto full = CompactStatusHeader::readSnapshot(battery_dir, false);
    assert(full.battery_percent == 100 && !full.charging && !full.companion_ready);
    write_value("status", "Not charging");
    const auto idle = CompactStatusHeader::readSnapshot(battery_dir, false);
    assert(idle.battery_percent == 100 && !idle.charging);
    write_value("capacity", "invalid");
    assert(CompactStatusHeader::readSnapshot(battery_dir, true).battery_percent == -1);
    assert(CompactStatusHeader::formatLocalTime(std::time(nullptr)).size() == 5);

    const std::string state = out + "/status-header-english";
    std::filesystem::remove_all(state);
    std::filesystem::create_directories(state);
    std::vector<Channel> long_channels{{0, "Public · Status Header Layout",
                                        std::vector<uint8_t>(16, 0x45)}};
    const std::vector<uint8_t> local_key(32, 0x61);
    ChannelHistory screenshot_history;
    screenshot_history.messages.push_back(
        {1770000000, false, "", "Wąska: The status header leaves room for a realistic message row."});
    std::string screenshot_store_error;
    ChannelHistoryStore screenshot_store(state);
    const auto screenshot_fingerprint = channelSecretFingerprint(
        long_channels[0].secret.data(), long_channels[0].secret.size());
    assert(screenshot_store.save(local_key, long_channels[0].index, long_channels[0].name,
                                 screenshot_fingerprint, screenshot_history,
                                 screenshot_store_error));
    FakeTransport io;
    CompanionTools client(io);
    CompanionUi ui(client, long_channels, state, local_key);
    ui.setStatusHeaderForTest({"12:34", 76, false, true});
    assert(saveSimulatorScreenshot(out + "/stage5-status-channels-en-320x170.ppm"));

    // The ready dot follows the completed Companion handshake, not merely an
    // open TCP socket: red while initializing, green after setup, red after
    // disconnect, and green only after a later reconnect initializes fully.
    ui.setStatusHeaderForTest({"12:34", 76, false, false});
    assert(!ui.statusHeaderReadyForTest());
    ui.setStatusHeaderForTest({"12:34", 76, false, true});
    assert(ui.statusHeaderReadyForTest());
    ui.setStatusHeaderForTest({"12:34", 76, false, false});
    assert(!ui.statusHeaderReadyForTest());
    ui.setStatusHeaderForTest({"12:34", 76, false, false}); // reconnect still initializing
    assert(!ui.statusHeaderReadyForTest());
    ui.setStatusHeaderForTest({"12:34", 76, false, true}); // handshake + contacts loaded
    assert(ui.statusHeaderReadyForTest());

    ui.setStatusHeaderForTest({"12:34", 100, true, false});
    assert(saveSimulatorScreenshot(out + "/header-default-charging-disconnected-320x170.ppm"));
    ui.setStatusHeaderForTest({"12:34", 100, true, true});
    assert(saveSimulatorScreenshot(out + "/header-default-charging-connected-320x170.ppm"));
    for (int frame = 0; frame < 4; ++frame) {
      assert(saveSimulatorScreenshot(out + "/header-default-charge-wave-" +
          std::to_string(frame) + "-320x170.ppm"));
      if (frame != 3) lv_tick_inc(200);
    }
    ui.setStatusHeaderForTest({"12:34", 76, false, true});
    assert(saveSimulatorScreenshot(out + "/stage5-battery-normal-320x170.ppm"));
    ui.setStatusHeaderForTest({"12:34", 35, false, true});
    assert(saveSimulatorScreenshot(out + "/stage5-battery-mid-320x170.ppm"));
    ui.setStatusHeaderForTest({"12:34", 2, false, true});
    assert(saveSimulatorScreenshot(out + "/stage5-battery-low-320x170.ppm"));
    lv_tick_inc(500);
    assert(saveSimulatorScreenshot(out + "/stage5-battery-low-dim-320x170.ppm"));
    ui.setStatusHeaderForTest({"12:34", 100, true, true});
    for (int frame = 0; frame < 4; ++frame) {
      const std::string path = out + "/stage5-battery-charging-" +
          std::to_string(frame) + "-320x170.ppm";
      assert(saveSimulatorScreenshot(path));
      if (frame != 3) lv_tick_inc(200);
    }

    // Left and right cycle the four top-level sections and wrap at both ends.
    ui.key(UiKey::Left);
    assert(ui.screen() == UiScreen::Service);
    ui.key(UiKey::Left);
    assert(ui.screen() == UiScreen::Tools);
    ui.key(UiKey::Left);
    assert(ui.screen() == UiScreen::Contacts);
    ui.key(UiKey::Left);
    assert(ui.screen() == UiScreen::Channels);
    ui.key(UiKey::Right);
    assert(ui.screen() == UiScreen::Contacts);
    ui.key(UiKey::Left);
    assert(ui.screen() == UiScreen::Channels);
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::Conversation);
    assert(saveSimulatorScreenshot(out + "/stage5-status-conversation-320x170.ppm"));
    ui.key(UiKey::Tab);
    assert(ui.composerFocused());
    assert(saveSimulatorScreenshot(out + "/stage5-status-editor-320x170.ppm"));

    const std::string polish_state = out + "/status-header-polish";
    std::filesystem::remove_all(polish_state);
    std::string status_error;
    assert(LanguageStore(polish_state + "/language").save(kPolishLanguage, status_error));
    CompanionUi polish_ui(client, long_channels, polish_state, std::vector<uint8_t>(32, 0x62));
    polish_ui.key(UiKey::Left);  // Ustawienia is the longest top-level title.
    assert(polish_ui.screen() == UiScreen::Service);
    polish_ui.setServiceState("Stopped", false, false, false);
    polish_ui.setStatus("TCP companion");
    polish_ui.setStatusHeaderForTest({"12:34", 100, true, false});
    assert(!polish_ui.statusHeaderReadyForTest());
    assert(saveSimulatorScreenshot(out + "/stage5-status-setup-pl-320x170.ppm"));
    const uint64_t before_ready_transition = polish_ui.renderGeneration();
    polish_ui.updateStatusHeader(true); // Companion init/identity/channels/contacts complete
    assert(polish_ui.statusHeaderReadyForTest());
    assert(polish_ui.renderGeneration() == before_ready_transition + 1);
    const uint64_t before_disconnect = polish_ui.renderGeneration();
    polish_ui.updateStatusHeader(false);
    assert(!polish_ui.statusHeaderReadyForTest());
    assert(polish_ui.renderGeneration() == before_disconnect + 1);
    const uint64_t before_reconnect = polish_ui.renderGeneration();
    polish_ui.updateStatusHeader(false); // socket reconnect alone remains red
    assert(polish_ui.renderGeneration() == before_reconnect);
    polish_ui.updateStatusHeader(true); // new handshake and contact load complete
    assert(polish_ui.statusHeaderReadyForTest());
    assert(polish_ui.renderGeneration() == before_reconnect + 1);
    polish_ui.setStatusHeaderForTest({"12:34", 100, true, true});
    polish_ui.key(UiKey::Right);
    assert(polish_ui.screen() == UiScreen::Channels);
    polish_ui.key(UiKey::Enter);
    polish_ui.key(UiKey::Tab);
    assert(saveSimulatorScreenshot(out + "/stage5-status-editor-pl-320x170.ppm"));
  }

  // Localization dictionaries share the stable key set; missing Polish
  // entries fall back to English, and named placeholders are formatted as a
  // whole translated sentence.
  {
    const auto mention_parts = parseChannelMentions(
        "@[Wąska 🚶] hello @[Łódź Sąsiad] x @[bad @[Nested] tail");
    assert(mention_parts.size() == 4);
    assert(mention_parts[0].mention && mention_parts[0].text == "Wąska 🚶");
    assert(mention_parts[1].text == " hello ");
    assert(mention_parts[2].mention && mention_parts[2].text == "Łódź Sąsiad");
    assert(mention_parts[3].text == " x @[bad @[Nested] tail");
  }
  {
    assert(uiDictionariesHaveSameKeys());
    assert(uiText(kEnglishLanguage, "tools.gnss") == "GNSS Status");
    assert(uiText(kPolishLanguage, "tools.gnss") == "Status GNSS");
    assert(!uiLanguages().empty());
    assert(uiLanguages()[uiLanguageIndex(kEnglishLanguage)].id == kEnglishLanguage);
    assert(uiLanguages()[uiLanguageIndex(kPolishLanguage)].id == kPolishLanguage);
    assert(!uiTranslationKeys().empty());
    for (const auto key : uiTranslationKeys()) {
      assert(!uiText(kEnglishLanguage, key).empty());
      assert(!uiText(kPolishLanguage, key).empty());
    }
    assert(uiFormat(kEnglishLanguage, "channel.badge.unread", {{"count", "1"}}) == "New: 1");
    assert(uiFormat(kEnglishLanguage, "channel.badge.unread", {{"count", "20"}}) == "New: 20");
    assert(uiFormat(kEnglishLanguage, "share.confirm_heading", {{"destination", "waska"}}) ==
           "Send position to: waska");
    assert(uiText(kEnglishLanguage, "channel.badge.read") == "Read");
    assert(uiText(kEnglishLanguage, "channel.badge.empty") == "Empty");
    assert(uiFormat(kPolishLanguage, "channel.badge.unread", {{"count", "1"}}) == "Nowe: 1");
    assert(uiFormat(kPolishLanguage, "channel.badge.unread", {{"count", "20"}}) == "Nowe: 20");
    assert(uiFormat(kPolishLanguage, "share.confirm_heading", {{"destination", "waska"}}) ==
           "Wyślij pozycję do: waska");
    assert(uiText(kPolishLanguage, "channel.badge.read") == "Przeczytane");
    assert(uiText(kPolishLanguage, "channel.badge.empty") == "Pusto");
    const UiTextDictionary partial_polish{{"count.label", ""}};
    const UiTextDictionary fallback_english{{"count.label", "Messages: {count}"}};
    assert(uiLookupWithFallback(partial_polish, fallback_english, "count.label") ==
           "Messages: {count}");
    assert(uiFormat(kPolishLanguage, "message.received_times",
                    {{"sent", "10:00"}, {"received", "10:01"}}) ==
           "Wysłano 10:00 | Odbiór 10:01");
    assert(uiTranslateKnownEnglish(kPolishLanguage,
                                   "Waiting for reply - sent by saved path") ==
           "Oczekiwanie na odpowiedź — wysłano zapisaną trasą");
    assert(uiText(kPolishLanguage, "message.unknown_time") == "nieznany czas");
    assert(uiFormat(kPolishLanguage, "discovery.found_count", {{"count", "3"}}) ==
           "Znalezione przemienniki: 3");
    assert(uiDisplaySender(kPolishLanguage, "Channel", false, false) == "Kanał");
    assert(uiDisplaySender(kPolishLanguage, "You", true, true) == "Ty");
    assert(uiDisplaySender(kPolishLanguage, "Channel", false, true) == "Channel");
    assert(uiDisplaySender(kPolishLanguage, "Wąska 🚶", false, true) == "Wąska 🚶");

    const std::string state = out + "/localization-settings-state";
    std::filesystem::remove_all(state);
    LanguageStore language_store(state + "/language");
    KeyboardLayoutStore keyboard_store(state + "/keyboard-layout");
    std::string error;
    assert(language_store.load() == kEnglishLanguage);
    assert(language_store.save(kPolishLanguage, error));
    assert(keyboard_store.save(KeyboardLayout::PolishProgrammer, error));
    assert(LanguageStore(state + "/language").load() == kPolishLanguage);
    assert(KeyboardLayoutStore(state + "/keyboard-layout").load() == KeyboardLayout::PolishProgrammer);
    ThemeStore theme_store(state + "/theme");
    assert(theme_store.load() == UiTheme::Default);
    assert(theme_store.save(UiTheme::Dusk, error));
    assert(ThemeStore(state + "/theme").load() == UiTheme::Dusk);
    { std::ofstream invalid(state + "/theme", std::ios::trunc); invalid << "future-theme\n"; }
    assert(theme_store.load() == UiTheme::Default);
    { std::ofstream legacy(state + "/legacy-theme", std::ios::trunc); legacy << ""; }
    assert(ThemeStore(state + "/legacy-theme").load() == UiTheme::Default);
    assert(uiPalette(UiTheme::Default).header_bg == 0x121d29);
    assert(uiPalette(UiTheme::Default).header_text == 0xeff5f5);
    assert(uiPalette(UiTheme::Default).clock_bg == 0x1d6253);
    assert(uiPalette(UiTheme::Default).clock_text == 0xeff5f5);
    assert(uiPalette(UiTheme::Default).battery_healthy == 0x50dfb1);
    assert(uiPalette(UiTheme::Default).battery_warning == 0xffbd68);
    assert(uiPalette(UiTheme::Default).battery_low == 0xff8d82);
    assert(uiPalette(UiTheme::Default).battery_charge_wave == 0xfff2a8);
    assert(uiPalette(UiTheme::Default).companion_connected == 0x39d98a);
    assert(uiPalette(UiTheme::Default).companion_disconnected == 0xf06464);
    assert(uiPalette(UiTheme::Dusk).muted != uiPalette(UiTheme::Default).muted);
    assert(uiPalette(UiTheme::Paper).bg > uiPalette(UiTheme::Paper).text);
    assert(uiPalette(UiTheme::Paper).mention_text == uiPalette(UiTheme::Paper).bg);

    FakeTransport io;
    CompanionTools client(io);
    std::vector<Channel> language_channels{{0, "Public"}, {1, "#bot"}};
    const std::string companion_state = state + "/app";
    std::filesystem::create_directories(companion_state);
    assert(LanguageStore(companion_state + "/language").save(kEnglishLanguage, error));
    assert(ThemeStore(companion_state + "/theme").save(UiTheme::Default, error));
    assert(KeyboardLayoutStore(companion_state + "/keyboard-layout").save(KeyboardLayout::PolishProgrammer, error));
    CompanionUi localized(client, language_channels, companion_state, std::vector<uint8_t>(32, 0x51));
    assert(localized.language() == kEnglishLanguage);
    assert(localized.keyboardLayout() == KeyboardLayout::PolishProgrammer);
    assert(localized.theme() == UiTheme::Default);
    // Setup is the fourth top-level tab. Change Language independently from
    // Keyboard and apply it immediately.
    localized.key(UiKey::Right);
    localized.key(UiKey::Right);
    localized.key(UiKey::Right);
    for (int i = 0; i < 5; ++i) localized.key(UiKey::Down);
    localized.key(UiKey::Enter);
    assert(localized.screen() == UiScreen::LanguageSettings);
    localized.key(UiKey::Down);
    localized.key(UiKey::Enter);
    assert(localized.language() == kPolishLanguage);
    assert(localized.keyboardLayout() == KeyboardLayout::PolishProgrammer);
    assert(saveSimulatorScreenshot(out + "/polish-language-menu-320x170.ppm"));
    {
      CompanionUi reloaded(client, language_channels, companion_state,
                           std::vector<uint8_t>(32, 0x51));
      assert(reloaded.language() == kPolishLanguage);
      assert(reloaded.keyboardLayout() == KeyboardLayout::PolishProgrammer);
      assert(reloaded.theme() == UiTheme::Default);
    }
    localized.key(UiKey::Back);
    assert(localized.screen() == UiScreen::Service);
    for (int i = 0; i < 4; ++i) localized.key(UiKey::Up);
    assert(saveSimulatorScreenshot(out + "/polish-setup-menu-320x170.ppm"));
    for (int i = 0; i < 6; ++i) localized.key(UiKey::Down);
    assert(localized.serviceSelectionVisibleForTest());
    assert(saveSimulatorScreenshot(out + "/stage5-setup-pl-bottom-320x170.ppm"));
    for (int i = 0; i < 6; ++i) localized.key(UiKey::Up);
    assert(localized.serviceSelectionVisibleForTest());
    localized.key(UiKey::Right); // Channels
    localized.key(UiKey::Down);  // preserve non-default channel selection
    localized.key(UiKey::Enter);
    localized.key(UiKey::Tab);
    for (uint32_t cp : {static_cast<uint32_t>('Z'), 0x0105u, 0x017cu, 0x00f3u}) localized.text(cp);
    assert(localized.draft() == "Zążó");
    assert(saveSimulatorScreenshot(out + "/polish-editor-320x170.ppm"));
    const size_t selected_channel = localized.selectedChannel();
    localized.key(UiKey::Service);
    for (int i = 0; i < 5; ++i) localized.key(UiKey::Down);
    localized.key(UiKey::Enter);
    assert(localized.screen() == UiScreen::LanguageSettings);
    localized.key(UiKey::Up);
    localized.key(UiKey::Enter);
    assert(localized.language() == kEnglishLanguage);
    assert(localized.keyboardLayout() == KeyboardLayout::PolishProgrammer);
    localized.key(UiKey::Back);
    localized.key(UiKey::Back);
    assert(localized.screen() == UiScreen::Conversation);
    assert(localized.draft() == "Zążó" && localized.selectedChannel() == selected_channel);

    // Render a repeater status waiting state with no hardware transport; the
    // normal Companion request is captured by FakeTransport only.
    FakeTransport repeater_io;
    CompanionTools repeater_client(repeater_io);
    const std::string repeater_state = state + "/repeater-app";
    std::filesystem::create_directories(repeater_state);
    assert(LanguageStore(repeater_state + "/language").save(kPolishLanguage, error));
    CompanionUi repeater_ui(repeater_client, language_channels, repeater_state,
                            std::vector<uint8_t>(32, 0x52));
    Contact repeater;
    repeater.name = "Przemiennik";
    repeater.type = 2;
    repeater.public_key = std::string(64, '5');
    repeater_ui.setContacts({repeater});
    repeater_ui.key(UiKey::Right); // Contacts
    repeater_ui.key(UiKey::Enter);
    repeater_ui.key(UiKey::Down);
    repeater_ui.key(UiKey::Down);
    repeater_ui.key(UiKey::Enter);
    assert(repeater_ui.screen() == UiScreen::RepeaterStatus);
    assert(saveSimulatorScreenshot(out + "/polish-repeater-status-320x170.ppm"));
  }

  // Channel list status badges distinguish empty history, read history, and
  // positive unread counts in both shipped languages. Each badge sizes to its
  // localized label and stays right-aligned when channel names are long.
  {
    const std::vector<uint8_t> local_key(32, 0x61);
    const std::vector<uint8_t> channel_secret(16, 0x29);
    auto render_badge_case = [&](UiLanguage language, const std::string& suffix,
                                 const std::string& channel_name, size_t unread_messages,
                                 bool mark_read) {
      const std::string state = out + "/channel-badge-" + std::string(language) + "-" + suffix;
      std::filesystem::remove_all(state);
      std::filesystem::create_directories(state);
      std::string error;
      assert(LanguageStore(state + "/language").save(language, error));
      FakeTransport badge_io;
      CompanionTools badge_client(badge_io);
      const std::vector<Channel> badge_channels{{0, channel_name, channel_secret}};
      CompanionUi badge_ui(badge_client, badge_channels, state, local_key);
      for (size_t i = 0; i < unread_messages; ++i)
        badge_io.incoming.push_back(channelQueueFrame(0, 1795800000u + static_cast<uint32_t>(i),
                                                      "queued message"));
      if (unread_messages) {
        badge_io.incoming.push_back({10}); // RESP_CODE_NO_MORE_MESSAGES
        badge_ui.syncQueuedMessages();
        assert(badge_ui.messages().size() == unread_messages);
        assert(badge_ui.unreadCount(0) == unread_messages);
        assert(badge_ui.status().find("History save failed") == std::string::npos);
      }
      if (mark_read) {
        assert(unread_messages > 0);
        badge_ui.key(UiKey::Enter);
        assert(badge_ui.unreadCount(0) == 0);
        badge_ui.key(UiKey::Back);
      }
      const std::string path = out + "/channel-badge-" + std::string(language) + "-" + suffix + "-320x170.ppm";
      assert(saveSimulatorScreenshot(path));
    };
    for (const UiLanguage language : {kEnglishLanguage, kPolishLanguage}) {
      render_badge_case(language, "empty", "Empty channel", 0, false);
      render_badge_case(language, "read", "Read channel", 1, true);
      render_badge_case(language, "unread-1", "Public", 1, false);
      render_badge_case(language, "unread-20-long-name",
                        "Long Channel Name 1234567890123", 20, false);
    }
  }

  // Official channel enumeration, including an unconfigured channel slot.
  {
    FakeTransport io; CompanionTools client(io); std::string error;
    io.incoming = {channelInfo(0, "Public"), channelInfo(1, "Ops"), err(2), err(2)};
    std::vector<Channel> channels;
    assert(client.getChannels(4, channels, error));
    assert(channels.size() == 2 && channels[0].name == "Public" && channels[1].index == 1);
    assert(io.outgoing.size() == 4 && io.outgoing[0] == std::vector<uint8_t>({31, 0}));
  }

  // Channel management follows the v1.18 Companion channel table: unused
  // records disappear, configured channels remain without history, creation
  // uses the first free slot, and only an explicit confirmation removes one.
  {
    auto make_info = [](uint8_t index, const std::string& name,
                        const std::vector<uint8_t>& secret) {
      return channelInfo(index, name, secret);
    };
    std::map<uint8_t, Channel> table;
    const std::vector<uint8_t> public_secret(16, 0x11);
    const std::vector<uint8_t> old_secret(16, 0x33);
    table.emplace(0, Channel{0, "Public", public_secret});
    table.emplace(3, Channel{3, "#existing", old_secret});
    FakeTransport channel_io;
    channel_io.on_send = [&](const std::vector<uint8_t>& command) {
      if (command[0] == 32 && command.size() == 50) {
        const uint8_t index = command[1];
        const char* raw_name = reinterpret_cast<const char*>(command.data() + 2);
        const std::string name(raw_name, strnlen(raw_name, 32));
        std::vector<uint8_t> secret(command.begin() + 34, command.end());
        if (name.empty() && std::all_of(secret.begin(), secret.end(), [](uint8_t b) { return b == 0; }))
          table.erase(index);
        else
          table[index] = Channel{index, name, secret};
        channel_io.incoming.push_back({0});
      } else if (command[0] == 31 && command.size() == 2) {
        const auto found = table.find(command[1]);
        if (found == table.end()) channel_io.incoming.push_back(err(2));
        else channel_io.incoming.push_back(make_info(found->first, found->second.name, found->second.secret));
      }
    };
    CompanionTools channel_client(channel_io);
    const auto channel_state = out + "/channel-management-create";
    std::filesystem::remove_all(channel_state);
    CompanionUi channel_ui(channel_client,
        {{0, "Public", public_secret}, {3, "#existing", old_secret}}, channel_state,
        std::vector<uint8_t>(32, 0x6a));
    channel_ui.setChannelSlotCount(4);
    assert(channel_ui.channelsForTest().size() == 2); // a configured channel without messages stays visible

    channel_ui.key(UiKey::Actions);
    assert(channel_ui.screen() == UiScreen::ChannelManagement);
    assert(channel_ui.channelManagementState() == ChannelManagementState::AddTypeChoice);
    assert(channel_io.outgoing.empty());
    channel_ui.key(UiKey::Enter); // Hashtag
    assert(channel_ui.channelManagementState() == ChannelManagementState::NameEntry);
    for (char c : std::string("test")) channel_ui.text(static_cast<uint32_t>(c));
    assert(channel_ui.channelNameEntry() == "test");
    assert(channel_ui.singleLineInputLabelFitsForTest());
    channel_ui.key(UiKey::Enter);
    assert(channel_ui.screen() == UiScreen::Channels);
    assert(channel_ui.channelsForTest().size() == 3);
    const auto hashtag = std::find_if(channel_ui.channelsForTest().begin(), channel_ui.channelsForTest().end(),
        [](const Channel& channel) { return channel.name == "#test"; });
    assert(hashtag != channel_ui.channelsForTest().end() && hashtag->index == 1);
    assert(hex(hashtag->secret.data(), hashtag->secret.size()) == "9cd8fcf22a47333b591d96a2b848b73f");
    const auto set_hashtag = std::find_if(channel_io.outgoing.begin(), channel_io.outgoing.end(),
        [](const auto& frame) { return frame.size() == 50 && frame[0] == 32; });
    assert(set_hashtag != channel_io.outgoing.end() && (*set_hashtag)[1] == 1);

    channel_ui.key(UiKey::Actions);
    channel_ui.key(UiKey::Down); // Private
    channel_ui.key(UiKey::Enter);
    for (char c : std::string("Generated")) channel_ui.text(static_cast<uint32_t>(c));
    channel_ui.key(UiKey::Enter);
    assert(channel_ui.channelManagementState() == ChannelManagementState::PrivateKeyChoice);
    channel_ui.key(UiKey::Enter); // Generate key
    assert(channel_ui.channelManagementState() == ChannelManagementState::GeneratedKey);
    assert(channel_ui.screen() == UiScreen::ChannelManagement);
    const auto generated = std::find_if(channel_io.outgoing.rbegin(), channel_io.outgoing.rend(),
        [](const auto& frame) { return frame.size() == 50 && frame[0] == 32; });
    assert(generated != channel_io.outgoing.rend() && (*generated)[1] == 2);
    assert(std::any_of(generated->begin() + 34, generated->end(), [](uint8_t b) { return b != 0; }));
    channel_ui.key(UiKey::Back);
    channel_ui.setChannelSlotCount(5);
    channel_ui.key(UiKey::Actions);
    channel_ui.key(UiKey::Down);
    channel_ui.key(UiKey::Enter);
    for (char c : std::string("Joined")) channel_ui.text(static_cast<uint32_t>(c));
    channel_ui.key(UiKey::Enter);
    channel_ui.key(UiKey::Down); // Join with key
    channel_ui.key(UiKey::Enter);
    assert(channel_ui.channelManagementState() == ChannelManagementState::SharedKeyEntry);
    const std::string shared_hex = "00112233445566778899aabbccddeeff";
    for (char c : shared_hex) channel_ui.text(static_cast<uint32_t>(c));
    assert(channel_ui.singleLineInputLabelFitsForTest());
    channel_ui.key(UiKey::Enter);
    assert(channel_ui.screen() == UiScreen::Channels);
    const auto joined = std::find_if(channel_ui.channelsForTest().begin(), channel_ui.channelsForTest().end(),
        [](const Channel& channel) { return channel.name == "Joined"; });
    assert(joined != channel_ui.channelsForTest().end() && joined->index == 4);
    assert(hex(joined->secret.data(), joined->secret.size()) == shared_hex);

    // The full table explains why Add cannot proceed and emits no command.
    const size_t outgoing_before_full = channel_io.outgoing.size();
    channel_ui.key(UiKey::Actions);
    assert(channel_ui.channelManagementState() == ChannelManagementState::Notice);
    assert(channel_io.outgoing.size() == outgoing_before_full);
    channel_ui.key(UiKey::Enter);

    // Cancel is selected by default and has no Companion side effect. A second
    // attempt explicitly selects Remove and clears only slot 3.
    const auto old_position = std::find_if(channel_ui.channelsForTest().begin(), channel_ui.channelsForTest().end(),
        [](const Channel& channel) { return channel.index == 3; });
    assert(old_position != channel_ui.channelsForTest().end());
    channel_ui.key(UiKey::Up); // from the recently added slot 4 to slot 3
    assert(channel_ui.channelsForTest()[channel_ui.selectedChannel()].index == 3);
    const size_t outgoing_before_cancel = channel_io.outgoing.size();
    channel_ui.key(UiKey::Refresh);
    assert(channel_ui.channelManagementState() == ChannelManagementState::RemoveConfirm);
    assert(channel_ui.channelManagementSelection() == 0);
    channel_ui.key(UiKey::Enter);
    assert(channel_ui.screen() == UiScreen::Channels && channel_io.outgoing.size() == outgoing_before_cancel);
    channel_ui.key(UiKey::Refresh);
    channel_ui.key(UiKey::Down);
    channel_ui.key(UiKey::Enter);
    assert(std::none_of(channel_ui.channelsForTest().begin(), channel_ui.channelsForTest().end(),
        [](const Channel& channel) { return channel.index == 3; }));
    const auto removed_cmd = std::find_if(channel_io.outgoing.rbegin(), channel_io.outgoing.rend(),
        [](const auto& frame) { return frame.size() == 50 && frame[0] == 32; });
    assert(removed_cmd != channel_io.outgoing.rend() && (*removed_cmd)[1] == 3);
    assert(std::all_of(removed_cmd->begin() + 2, removed_cmd->end(), [](uint8_t b) { return b == 0; }));
    while (channel_ui.selectedChannel() > 0) channel_ui.key(UiKey::Up);
    const size_t outgoing_before_public_protect = channel_io.outgoing.size();
    channel_ui.key(UiKey::Refresh);
    assert(channel_ui.screen() == UiScreen::Channels);
    assert(channel_io.outgoing.size() == outgoing_before_public_protect);
  }

  // Capture the list, Add Channel choices and default-Cancel removal prompt
  // in both languages for 320x170 review.
  {
    const std::vector<Channel> fixture{{0, "Public", std::vector<uint8_t>(16, 0x11)},
                                        {1, "#bot", std::vector<uint8_t>(16, 0x22)}};
    for (UiLanguage lang : {kEnglishLanguage, kPolishLanguage}) {
      const std::string suffix = lang == kEnglishLanguage ? "en" : "pl";
      const std::string state = out + "/channel-management-screens-" + suffix;
      std::filesystem::remove_all(state);
      std::string error;
      if (lang == kPolishLanguage) assert(LanguageStore(state + "/language").save(lang, error));
      FakeTransport io;
      CompanionTools client(io);
      CompanionUi ui(client, fixture, state, std::vector<uint8_t>(32, 0x6b));
      assert(saveSimulatorScreenshot(out + "/channels-management-" + suffix + "-320x170.ppm"));
      ui.key(UiKey::Actions);
      assert(saveSimulatorScreenshot(out + "/channel-add-" + suffix + "-320x170.ppm"));
      ui.key(UiKey::Back);
      ui.key(UiKey::Down);
      ui.key(UiKey::Refresh);
      assert(ui.channelManagementSelection() == 0);
      assert(saveSimulatorScreenshot(out + "/channel-remove-confirm-" + suffix + "-320x170.ppm"));
    }
  }

  // Removing a channel clears its in-memory slot state. Reusing the same slot
  // with a different name/key must not restore its former messages, unread
  // count or session draft.
  {
    const std::string state = out + "/channel-slot-reuse";
    std::filesystem::remove_all(state);
    const std::vector<uint8_t> identity(32, 0x7c);
    const std::vector<uint8_t> public_secret(16, 0x11), other_secret(16, 0x22), old_secret(16, 0x33);
    const std::vector<Channel> channels{{0, "Public", public_secret}, {1, "Other", other_secret},
                                        {2, "Old", old_secret}};
    ChannelHistoryStore store(state);
    ChannelHistory old_history;
    old_history.unread = 7;
    old_history.messages.push_back({1000, false, "", "old channel history"});
    const auto old_fingerprint = channelSecretFingerprint(old_secret.data(), old_secret.size());
    std::string error;
    assert(store.save(identity, 2, "Old", old_fingerprint, old_history, error));

    std::map<uint8_t, Channel> table;
    for (const auto& channel : channels) table[channel.index] = channel;
    FakeTransport io;
    io.on_send = [&](const std::vector<uint8_t>& command) {
      if (command[0] == 32 && command.size() == 50) {
        const uint8_t index = command[1];
        const char* raw_name = reinterpret_cast<const char*>(command.data() + 2);
        const std::string name(raw_name, strnlen(raw_name, 32));
        std::vector<uint8_t> secret(command.begin() + 34, command.end());
        if (name.empty() && std::all_of(secret.begin(), secret.end(), [](uint8_t b) { return b == 0; }))
          table.erase(index);
        else table[index] = Channel{index, name, secret};
        io.incoming.push_back({0});
      } else if (command[0] == 31 && command.size() == 2) {
        const auto found = table.find(command[1]);
        if (found == table.end()) io.incoming.push_back(err(2));
        else io.incoming.push_back(channelInfo(found->first, found->second.name, found->second.secret));
      }
    };
    CompanionTools client(io);
    CompanionUi ui(client, channels, state, identity);
    ui.setChannelSlotCount(3);
    ui.key(UiKey::Down);
    ui.key(UiKey::Down);
    assert(ui.unreadCount(2) == 7);
    ui.key(UiKey::Enter);
    assert(ui.messages().size() == 1 && ui.messages()[0].text == "old channel history");
    ui.key(UiKey::Tab);
    ui.text('d');
    ui.key(UiKey::Back);
    ui.key(UiKey::Back);
    ui.key(UiKey::Refresh);
    ui.key(UiKey::Down);
    ui.key(UiKey::Enter);
    assert(ui.channelsForTest().size() == 2);
    assert(ui.unreadCount(2) == 0);

    ui.key(UiKey::Actions);
    ui.key(UiKey::Enter);
    for (char c : std::string("#new")) ui.text(static_cast<uint32_t>(c));
    ui.key(UiKey::Enter);
    const auto replacement = std::find_if(ui.channelsForTest().begin(), ui.channelsForTest().end(),
        [](const Channel& channel) { return channel.index == 2; });
    assert(replacement != ui.channelsForTest().end() && replacement->name == "#new");
    ui.key(UiKey::Enter);
    assert(ui.messages().empty() && ui.unreadCount(2) == 0);
    ui.key(UiKey::Tab);
    assert(ui.draft().empty());
  }

  // Wrapped long-list selections always scroll into the visible window, and
  // Enter acts on that wrapped row rather than the stale viewport row.
  {
    FakeTransport nav_io;
    CompanionTools nav_client(nav_io);
    std::vector<Channel> many_channels;
    for (uint8_t i = 0; i < 7; ++i)
      many_channels.push_back({i, "Channel " + std::to_string(i)});
    CompanionUi nav_ui(nav_client, many_channels, out + "/wrap-navigation-state",
                       std::vector<uint8_t>(32, 0x41));
    for (int i = 0; i < 6; ++i) nav_ui.key(UiKey::Down);
    assert(nav_ui.selectedChannel() == 6 && nav_ui.channelOffset() == 3);
    nav_ui.key(UiKey::Down); // last -> first
    assert(nav_ui.selectedChannel() == 0 && nav_ui.channelOffset() == 0);
    assert(nav_ui.selectedChannel() >= nav_ui.channelOffset() &&
           nav_ui.selectedChannel() < nav_ui.channelOffset() + 4);
    nav_ui.key(UiKey::Up); // first -> last
    assert(nav_ui.selectedChannel() == 6 && nav_ui.channelOffset() == 3);
    assert(nav_ui.selectedChannel() >= nav_ui.channelOffset() &&
           nav_ui.selectedChannel() < nav_ui.channelOffset() + 4);
    nav_ui.key(UiKey::Enter);
    assert(nav_ui.screen() == UiScreen::Conversation);
    nav_ui.key(UiKey::Tab);
    nav_ui.text('x');
    nav_io.incoming.push_back({0});
    nav_ui.key(UiKey::Send);
    assert(nav_io.outgoing.back().size() >= 3 && nav_io.outgoing.back()[0] == 3 &&
           nav_io.outgoing.back()[2] == 6);
    nav_ui.key(UiKey::Back);

    nav_ui.key(UiKey::Right); // Contacts
    std::vector<Contact> many_contacts;
    for (int i = 0; i < 7; ++i) {
      Contact contact;
      contact.name = "Contact " + std::to_string(i);
      contact.type = 1;
      contact.public_key = std::string(64, 'a');
      contact.public_key[0] = "1234567"[i];
      many_contacts.push_back(std::move(contact));
    }
    nav_ui.setContacts(std::move(many_contacts));
    nav_ui.key(UiKey::Up); // first -> last
    assert(nav_ui.selectedContact() == 6 && nav_ui.contactOffset() == 3);
    assert(nav_ui.selectedContact() >= nav_ui.contactOffset() &&
           nav_ui.selectedContact() < nav_ui.contactOffset() + 4);
    nav_ui.key(UiKey::Enter);
    assert(nav_ui.screen() == UiScreen::Conversation);
    nav_ui.key(UiKey::Back);
    nav_ui.key(UiKey::Down); // last -> first
    assert(nav_ui.selectedContact() == 0 && nav_ui.contactOffset() == 0);
    assert(nav_ui.selectedContact() >= nav_ui.contactOffset() &&
           nav_ui.selectedContact() < nav_ui.contactOffset() + 4);
    nav_ui.key(UiKey::Enter);
    assert(nav_ui.screen() == UiScreen::Conversation);
    nav_ui.key(UiKey::Back);
    Contact repeater;
    repeater.name = "Long-list repeater";
    repeater.type = 2;
    repeater.public_key = std::string(64, 'b');
    nav_ui.setContacts({repeater});
    nav_ui.key(UiKey::Actions);
    assert(nav_ui.screen() == UiScreen::ContactActions);
    for (int i = 0; i < 5; ++i) nav_ui.key(UiKey::Down);
    assert(nav_ui.contactActionSelection() == 5 && nav_ui.contactActionOffset() == 2);
    nav_ui.key(UiKey::Down); // last -> first
    assert(nav_ui.contactActionSelection() == 0 && nav_ui.contactActionOffset() == 0);
    nav_ui.key(UiKey::Up); // first -> last
    assert(nav_ui.contactActionSelection() == 5 && nav_ui.contactActionOffset() == 2);
    assert(nav_ui.contactActionSelection() >= nav_ui.contactActionOffset() &&
           nav_ui.contactActionSelection() < nav_ui.contactActionOffset() + 4);
  }

  // Contact navigation keeps the complete 1000-entry Companion list and
  // returns to the same selected row after opening a Chat conversation.
  {
    FakeTransport contact_io;
    CompanionTools contact_client(contact_io);
    CompanionUi contact_ui(contact_client, {{0, "Public"}}, out + "/thousand-contacts",
                           std::vector<uint8_t>(32, 0x5b));
    std::vector<Contact> all_contacts;
    for (unsigned i = 0; i < 1000; ++i) {
      Contact item;
      item.type = 1;
      char key[65];
      std::snprintf(key, sizeof(key), "%064x", i + 1);
      item.public_key = key;
      const std::string number = std::to_string(i);
      item.name = "Peer " + std::string(4 - number.size(), '0') + number;
      all_contacts.push_back(std::move(item));
    }
    contact_ui.setContacts(std::move(all_contacts));
    assert(contact_ui.contacts().size() == 1000);
    contact_ui.key(UiKey::Right); // enter Contacts
    contact_ui.key(UiKey::Up); // wrap to the actual last row
    assert(contact_ui.selectedContact() == 999 && contact_ui.contactOffset() == 996);
    assert(contact_ui.contacts()[contact_ui.selectedContact()].name == "Peer 0999");
    contact_ui.key(UiKey::Enter);
    assert(contact_ui.screen() == UiScreen::Conversation);
    contact_ui.key(UiKey::Back);
    assert(contact_ui.selectedContact() == 999 && contact_ui.contactOffset() == 996);
    contact_ui.key(UiKey::Down);
    assert(contact_ui.selectedContact() == 0 && contact_ui.contactOffset() == 0);
    assert(contact_ui.contacts()[contact_ui.selectedContact()].name == "Peer 0000");
  }

  // Contacts order by the newer Companion-local contact update or incoming
  // DM receive time. Live updates preserve the selected full-key identity,
  // and ordering is reconstructed from the Companion record and DM snapshot.
  {
    const std::string state = out + "/contact-activity-order";
    std::filesystem::remove_all(state);
    {
      FakeTransport tie_io;
      CompanionTools tie_client(tie_io);
      CompanionUi tie_ui(tie_client, {{0, "Public"}}, state + "/tie", std::vector<uint8_t>(32, 0x40));
      Contact twin_high; twin_high.name = "Twin"; twin_high.type = 1;
      twin_high.public_key = std::string(64, '2');
      Contact twin_low = twin_high;
      twin_low.public_key = std::string(64, '1');
      tie_ui.setContacts({twin_high, twin_low});
      assert(tie_ui.contacts()[0].public_key == twin_low.public_key);
      assert(tie_ui.contacts()[1].public_key == twin_high.public_key);
    }
    FakeTransport activity_io;
    CompanionTools activity_client(activity_io);
    const std::vector<uint8_t> activity_local_key(32, 0x41);
    CompanionUi activity_ui(activity_client, {{0, "Public"}}, state, activity_local_key);
    const std::vector<uint8_t> alpha_key(32, 0x31), beta_key(32, 0x52), relay_key(32, 0x73);
    Contact alpha; alpha.name = "Alpha"; alpha.type = 1; alpha.public_key = hex(alpha_key.data(), alpha_key.size());
    Contact beta; beta.name = "Beta"; beta.type = 1; beta.public_key = hex(beta_key.data(), beta_key.size());
    beta.last_advert_timestamp = 0xffffffff; // sender clock is not a local activity time
    Contact relay; relay.name = "Relay"; relay.type = 2; relay.public_key = hex(relay_key.data(), relay_key.size());
    activity_ui.setContacts({relay, beta, alpha});
    assert(activity_ui.contacts()[0].name == "Alpha");
    assert(activity_ui.contacts()[1].name == "Beta");
    assert(activity_ui.contacts()[2].name == "Relay");

    activity_ui.key(UiKey::Right); // Contacts
    activity_ui.key(UiKey::Down);  // select Beta; preserve it through reordering
    const std::string selected_key = activity_ui.contacts()[activity_ui.selectedContact()].public_key;
    assert(selected_key == beta.public_key);
    activity_io.incoming = {{0x83}, directQueueFrame(alpha_key, 1795800300, "new DM"), {10}};
    activity_ui.syncQueuedMessages();
    assert(activity_ui.contacts()[0].public_key == alpha.public_key);
    assert(activity_ui.contacts()[activity_ui.selectedContact()].public_key == selected_key);
    assert(activity_ui.contacts()[activity_ui.selectedContact()].name == "Beta");

    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    std::vector<uint8_t> advert{0x80};
    advert.insert(advert.end(), relay_key.begin(), relay_key.end());
    activity_io.incoming.push_back({10}); // satisfy the queued MSG_WAITING drain
    activity_io.incoming.push_back(std::move(advert));
    activity_ui.pollCompanion(1);
    activity_ui.pollCompanion(1);
    assert(activity_ui.contacts()[0].public_key == relay.public_key);
    assert(activity_ui.contacts()[activity_ui.selectedContact()].public_key == selected_key);
    assert(activity_ui.contacts()[activity_ui.selectedContact()].name == "Beta");

    // Companion contact responses carry local lastmod; the DM snapshot carries
    // local receive time. These restore the order after a fresh UI instance.
    const auto contact_snapshot = activity_ui.contacts();
    FakeTransport restarted_io;
    CompanionTools restarted_client(restarted_io);
    CompanionUi restarted(restarted_client, {{0, "Public"}}, state, activity_local_key);
    restarted.setContacts(contact_snapshot);
    assert(restarted.contacts()[0].public_key == relay.public_key);
    assert(restarted.contacts()[1].public_key == alpha.public_key);
    assert(restarted.contacts()[2].public_key == beta.public_key);

    restarted_io.on_send = [&](const std::vector<uint8_t>& command) {
      if (command.size() > 6 && command[0] == 2)
        restarted_io.incoming.push_back({6, 0, 1, 0, 0, 0, 0x10, 0x27, 0, 0});
    };
    std::vector<std::string> order_before_open;
    for (const auto& contact : restarted.contacts()) order_before_open.push_back(contact.public_key);
    restarted.key(UiKey::Right);
    restarted.key(UiKey::Down); // Alpha
    const std::string selected_before_open = restarted.contacts()[restarted.selectedContact()].public_key;
    restarted.key(UiKey::Enter);
    assert(restarted.screen() == UiScreen::Conversation);
    assert(restarted.contacts()[restarted.selectedContact()].public_key == selected_before_open);
    restarted.key(UiKey::Tab);
    restarted.text('x');
    restarted.key(UiKey::Send);
    std::vector<std::string> order_after_send;
    for (const auto& contact : restarted.contacts()) order_after_send.push_back(contact.public_key);
    assert(order_after_send == order_before_open);
    restarted.key(UiKey::Back);
    assert(restarted.screen() == UiScreen::Contacts);
    assert(restarted.contacts()[restarted.selectedContact()].public_key == selected_before_open);

    restarted.key(UiKey::Up); // Relay
    const std::string selected_before_actions = restarted.contacts()[restarted.selectedContact()].public_key;
    restarted.key(UiKey::Actions);
    assert(restarted.screen() == UiScreen::ContactActions);
    restarted.key(UiKey::Back);
    assert(restarted.screen() == UiScreen::Contacts);
    assert(restarted.contacts()[restarted.selectedContact()].public_key == selected_before_actions);
  }

  // Tools exposes the two official self-Advert modes before discovery. Merely
  // opening or moving through the menu sends nothing; held Enter sends once.
  {
    FakeTransport advert_io;
    CompanionTools advert_client(advert_io);
    const std::string advert_state = out + "/tools-advert-state";
    std::filesystem::remove_all(advert_state);
    CompanionUi advert_ui(advert_client, {{0, "Public"}}, advert_state,
                          std::vector<uint8_t>(32, 0x42));
    advert_ui.key(UiKey::Right);
    advert_ui.key(UiKey::Right);
    assert(advert_ui.screen() == UiScreen::Tools && advert_io.outgoing.empty());
    assert(advert_ui.toolsSelectionForTest() == 0);
    assert(saveSimulatorScreenshot(out + "/tools-advert-menu-320x170.ppm"));
    advert_io.on_send = [&](const std::vector<uint8_t>& command) {
      if (!command.empty() && command[0] == 7) advert_io.incoming.push_back({0});
    };
    EvdevKeyboard advert_keyboard;
    assert(advert_keyboard.dispatchKeyEvent(KEY_X, 1, false, false, advert_ui));
    assert(advert_ui.toolsSelectionForTest() == 1 && advert_io.outgoing.empty());
    assert(advert_keyboard.dispatchKeyEvent(KEY_F, 1, false, false, advert_ui));
    assert(advert_ui.toolsSelectionForTest() == 0 && advert_io.outgoing.empty());
    assert(advert_keyboard.dispatchKeyEvent(KEY_ENTER, 1, false, false, advert_ui));
    assert(advert_io.outgoing.empty() && advert_ui.screen() == UiScreen::AdvertLocationChoice);
    assert(advert_keyboard.dispatchKeyEvent(KEY_ENTER, 0, false, false, advert_ui));
    assert(advert_ui.advertLocationSelectionForTest() == 2);
    assert(advert_keyboard.dispatchKeyEvent(KEY_F, 1, false, false, advert_ui));
    assert(advert_ui.advertLocationSelectionForTest() == 1);
    assert(advert_keyboard.dispatchKeyEvent(KEY_F, 1, false, false, advert_ui));
    assert(advert_ui.advertLocationSelectionForTest() == 0);
    assert(advert_keyboard.dispatchKeyEvent(KEY_ENTER, 1, false, false, advert_ui));
    assert((advert_io.outgoing == std::vector<std::vector<uint8_t>>{{7, 1, 0x4c, 0}}));
    assert(advert_ui.toolsResultForTest() == "tools.flood_accepted");
    assert(advert_keyboard.dispatchKeyEvent(KEY_ENTER, 2, false, false, advert_ui));
    assert(advert_io.outgoing.size() == 1);
    assert(advert_keyboard.dispatchKeyEvent(KEY_ENTER, 0, false, false, advert_ui));
    assert(advert_keyboard.dispatchKeyEvent(KEY_X, 1, false, false, advert_ui));
    assert(advert_ui.toolsSelectionForTest() == 1 && advert_io.outgoing.size() == 1);
    assert(advert_keyboard.dispatchKeyEvent(KEY_ENTER, 1, false, false, advert_ui));
    assert(advert_ui.screen() == UiScreen::AdvertLocationChoice && advert_io.outgoing.size() == 1);
    assert(advert_keyboard.dispatchKeyEvent(KEY_ENTER, 0, false, false, advert_ui));
    assert(advert_keyboard.dispatchKeyEvent(KEY_F, 1, false, false, advert_ui));
    assert(advert_keyboard.dispatchKeyEvent(KEY_F, 1, false, false, advert_ui));
    assert(advert_keyboard.dispatchKeyEvent(KEY_ENTER, 1, false, false, advert_ui));
    assert(advert_io.outgoing.size() == 2 && advert_io.outgoing.back() ==
           std::vector<uint8_t>({7, 0, 0x4c, 0}));
    assert(advert_ui.toolsResultForTest() == "tools.zero_accepted");
    assert(advert_keyboard.dispatchKeyEvent(KEY_ENTER, 0, false, false, advert_ui));
    assert(advert_keyboard.dispatchKeyEvent(KEY_X, 1, false, false, advert_ui));
    assert(advert_ui.toolsSelectionForTest() == 2 && advert_io.outgoing.size() == 2);
    assert(advert_keyboard.dispatchKeyEvent(KEY_F, 1, false, false, advert_ui));
    assert(advert_ui.toolsSelectionForTest() == 1);
    advert_io.on_send = [&](const std::vector<uint8_t>& command) {
      if (!command.empty() && command[0] == 7) advert_io.incoming.push_back({1, 6});
    };
    assert(advert_keyboard.dispatchKeyEvent(KEY_ENTER, 1, false, false, advert_ui));
    assert(advert_ui.screen() == UiScreen::AdvertLocationChoice && advert_io.outgoing.size() == 2);
    assert(advert_keyboard.dispatchKeyEvent(KEY_ENTER, 0, false, false, advert_ui));
    assert(advert_keyboard.dispatchKeyEvent(KEY_F, 1, false, false, advert_ui));
    assert(advert_keyboard.dispatchKeyEvent(KEY_F, 1, false, false, advert_ui));
    assert(advert_keyboard.dispatchKeyEvent(KEY_ENTER, 1, false, false, advert_ui));
    assert(advert_io.outgoing.size() == 3 &&
           advert_ui.toolsResultForTest() == "tools.advert_error");
    assert(advert_keyboard.dispatchKeyEvent(KEY_ENTER, 0, false, false, advert_ui));
  }

  // Repeater discovery is explicitly user-started, correlates tagged control
  // responses, deduplicates identities, and expires into a distinct empty state.
  {
    FakeTransport discovery_io;
    CompanionTools discovery_client(discovery_io);
    const std::string state = out + "/repeater-discovery-state";
    std::filesystem::remove_all(state);
    CompanionUi discovery_ui(discovery_client, {{0, "Public"}}, state,
                             std::vector<uint8_t>(32, 0x41));
    assert(EvdevKeyboard::keyEvent(KEY_C, 1, false, false, discovery_ui));
    assert(EvdevKeyboard::keyEvent(KEY_C, 1, false, false, discovery_ui));
    assert(discovery_ui.screen() == UiScreen::Tools && discovery_io.outgoing.empty());
    assert(saveSimulatorScreenshot(out + "/tools-tab-320x170.ppm"));

    std::vector<uint8_t> known_key(32, 0x21);
    for (size_t i = 0; i < 8; ++i) known_key[i] = static_cast<uint8_t>(i + 1);
    Contact known;
    known.name = "Known Relay";
    known.type = 2;
    known.public_key = hex(known_key.data(), known_key.size());
    std::vector<uint8_t> ambiguous_a(32, 0x31), ambiguous_b(32, 0x32);
    for (size_t i = 0; i < 8; ++i)
      ambiguous_a[i] = ambiguous_b[i] = static_cast<uint8_t>(0x40 + i);
    Contact a; a.name = "Ambiguous A"; a.type = 2; a.public_key = hex(ambiguous_a.data(), 32);
    Contact b; b.name = "Ambiguous B"; b.type = 2; b.public_key = hex(ambiguous_b.data(), 32);
    discovery_ui.setContacts({known, a, b});
    discovery_ui.key(UiKey::Down);
    discovery_ui.key(UiKey::Down);
    assert(discovery_ui.toolsSelectionForTest() == 2 && discovery_io.outgoing.empty());
    discovery_io.on_send = [&](const std::vector<uint8_t>& command) {
      if (!command.empty() && command[0] == 55) discovery_io.incoming.push_back({0});
    };
    discovery_ui.key(UiKey::Enter);
    assert(discovery_ui.screen() == UiScreen::RepeaterDiscovery);
    assert(discovery_ui.repeaterDiscoveryState() == RepeaterDiscoveryState::Scanning);
    assert(discovery_ui.repeaterDiscoveryMessage() == "Scanning for 30 seconds");
    assert(discovery_io.outgoing.size() == 1 && discovery_io.outgoing[0][0] == 55);
    assert(saveSimulatorScreenshot(out + "/repeater-discovery-scanning-320x170.ppm"));
    uint32_t tag = static_cast<uint32_t>(discovery_io.outgoing[0][3]) |
        (static_cast<uint32_t>(discovery_io.outgoing[0][4]) << 8) |
        (static_cast<uint32_t>(discovery_io.outgoing[0][5]) << 16) |
        (static_cast<uint32_t>(discovery_io.outgoing[0][6]) << 24);
    auto reply = [&](uint32_t response_tag, const std::vector<uint8_t>& prefix,
                     int8_t snr, int8_t rssi) {
      std::vector<uint8_t> frame{0x8e, static_cast<uint8_t>(snr), static_cast<uint8_t>(rssi), 1,
                                 0x92, 0};
      for (int i = 0; i < 4; ++i)
        frame.push_back(static_cast<uint8_t>(response_tag >> (8 * i)));
      frame.insert(frame.end(), prefix.begin(), prefix.begin() + 8);
      return frame;
    };
    discovery_ui.key(UiKey::Refresh); // ignored until the current scan completes
    assert(discovery_io.outgoing.size() == 1);
    discovery_io.incoming.push_back(reply(tag, known_key, -6, -54));
    discovery_ui.pollCompanion(0);
    assert(discovery_ui.repeaterDiscoveryCount() == 1);
    assert(discovery_ui.repeaterDiscoveryLabel(0) == "Known Relay");
    discovery_io.incoming.push_back(reply(tag, known_key, -4, -50)); // duplicate updates RSSI
    discovery_ui.pollCompanion(0);
    assert(discovery_ui.repeaterDiscoveryCount() == 1);
    discovery_io.incoming.push_back(reply(tag, ambiguous_a, -8, -67));
    discovery_ui.pollCompanion(0);
    assert(discovery_ui.repeaterDiscoveryCount() == 2);
    assert(discovery_ui.repeaterDiscoveryLabel(1) == "4041424344454647");
    for (uint8_t i = 0; i < 3; ++i) {
      std::vector<uint8_t> prefix(8, static_cast<uint8_t>(0x70 + i));
      discovery_io.incoming.push_back(reply(tag, prefix, -2, -60 - i));
      discovery_ui.pollCompanion(0);
    }
    assert(discovery_ui.repeaterDiscoveryCount() == 5);
    assert(saveSimulatorScreenshot(out + "/repeater-discovery-results-320x170.ppm"));
    for (int i = 0; i < 4; ++i)
      assert(EvdevKeyboard::keyEvent(KEY_X, 1, false, false, discovery_ui));
    assert(discovery_ui.repeaterDiscoverySelection() == 4 &&
           discovery_ui.repeaterDiscoveryOffset() == 3);
    for (uint8_t i = 0; i < 2; ++i) {
      std::vector<uint8_t> prefix(8, static_cast<uint8_t>(0x78 + i));
      discovery_io.incoming.push_back(reply(tag, prefix, -2, -60 - i));
      discovery_ui.pollCompanion(0);
    }
    assert(discovery_ui.repeaterDiscoveryCount() == 7);
    assert(discovery_ui.repeaterDiscoverySelection() == 4 &&
           discovery_ui.repeaterDiscoverySelection() >= discovery_ui.repeaterDiscoveryOffset() &&
           discovery_ui.repeaterDiscoverySelection() < discovery_ui.repeaterDiscoveryOffset() + 2);
    assert(saveSimulatorScreenshot(out + "/repeater-discovery-bottom-320x170.ppm"));
    discovery_ui.expireRepeaterDiscoveryForTest();
    assert(discovery_ui.repeaterDiscoveryState() == RepeaterDiscoveryState::Results);
    discovery_ui.key(UiKey::Refresh);
    assert(discovery_io.outgoing.size() == 2 &&
           discovery_ui.repeaterDiscoveryState() == RepeaterDiscoveryState::Scanning);
    discovery_ui.expireRepeaterDiscoveryForTest();
    assert(discovery_ui.repeaterDiscoveryState() == RepeaterDiscoveryState::NoReplies);
    assert(discovery_ui.repeaterDiscoveryMessage() == "No replies");
    assert(saveSimulatorScreenshot(out + "/repeater-discovery-empty-320x170.ppm"));
    discovery_ui.key(UiKey::Back);
    assert(discovery_ui.screen() == UiScreen::Tools);

    FakeTransport failed_io;
    CompanionTools failed_client(failed_io);
    CompanionUi failed_ui(failed_client, {{0, "Public"}}, state + "-failed",
                          std::vector<uint8_t>(32, 0x42));
    failed_ui.key(UiKey::Right);
    failed_ui.key(UiKey::Right);
    failed_ui.key(UiKey::Down);
    failed_ui.key(UiKey::Down);
    failed_io.send_enabled = false;
    failed_ui.key(UiKey::Enter);
    assert(failed_ui.repeaterDiscoveryState() == RepeaterDiscoveryState::CommandError);
    assert(failed_ui.repeaterDiscoveryMessage() == "Companion transport write failed");
    assert(saveSimulatorScreenshot(out + "/repeater-discovery-error-320x170.ppm"));
  }

  // Opening Tools and navigating to GNSS is read-only. Enter sends only the
  // local gps diag CLI command; it never sends an Advert or telemetry packet.
  {
    FakeTransport gnss_io;
    CompanionTools gnss_client(gnss_io);
    const std::string state = out + "/gnss-screen-state";
    std::filesystem::remove_all(state);
    CompanionUi gnss_ui(gnss_client, {{0, "Public"}}, state,
                       std::vector<uint8_t>(32, 0x58));
    gnss_ui.key(UiKey::Right);
    gnss_ui.key(UiKey::Right);
    assert(gnss_ui.screen() == UiScreen::Tools && gnss_io.outgoing.empty());
    gnss_ui.key(UiKey::Down);
    gnss_ui.key(UiKey::Down);
    gnss_ui.key(UiKey::Down);
    assert(gnss_io.outgoing.empty());
    gnss_ui.key(UiKey::Enter);
    assert(gnss_ui.screen() == UiScreen::GpsMenu && gnss_io.outgoing.empty());
    assert(saveSimulatorScreenshot(out + "/tools-gps-menu-320x170.ppm"));
    gnss_ui.key(UiKey::Up); // GNSS Status.
    gnss_ui.key(UiKey::Enter);
    assert(gnss_ui.screen() == UiScreen::GnssStatus);
    assert(gnss_io.outgoing.size() == 1 &&
           gnss_io.outgoing[0] == std::vector<uint8_t>({66, 'g', 'p', 's', ' ', 'd', 'i', 'a', 'g'}));
    assert(gnss_ui.gnssStatusForTest()->state == GnssFixState::Searching);
    assert(saveSimulatorScreenshot(out + "/gnss-status-searching-320x170.ppm"));
    const std::string reply = "req:0 available:1 state:valid sats:7 lat:51.466667 lon:-0.116667 age_ms:400 error:none";
    gnss_io.incoming.emplace_back(std::vector<uint8_t>{29});
    gnss_io.incoming.back().insert(gnss_io.incoming.back().end(), reply.begin(), reply.end());
    gnss_ui.pollCompanion(0);
    assert(gnss_ui.gnssStatusForTest()->state == GnssFixState::FixValid);
    assert(gnss_ui.gnssStatusForTest()->satellites_used == 7);
    assert(gnss_ui.gnssStatusForTest()->latitude.has_value());
    assert(saveSimulatorScreenshot(out + "/gnss-status-320x170.ppm"));
    gnss_ui.key(UiKey::Refresh);
    assert(gnss_io.outgoing.size() == 2 &&
           gnss_io.outgoing.back() == std::vector<uint8_t>({66, 'g', 'p', 's', ' ', 'd', 'i', 'a', 'g'}));
    const std::string unavailable =
        "req:0 available:0 state:unavailable sats:0 error:busy";
    gnss_io.incoming.emplace_back(std::vector<uint8_t>{29});
    gnss_io.incoming.back().insert(gnss_io.incoming.back().end(), unavailable.begin(), unavailable.end());
    gnss_ui.pollCompanion(0);
    assert(gnss_ui.gnssStatusForTest()->state == GnssFixState::ReceiverUnavailable);
    assert(gnss_ui.gnssStatusForTest()->error == "busy");
    assert(saveSimulatorScreenshot(out + "/gnss-status-unavailable-320x170.ppm"));
    gnss_ui.key(UiKey::Back);
    assert(gnss_ui.screen() == UiScreen::GpsMenu);
    gnss_ui.key(UiKey::Back);
    assert(gnss_ui.screen() == UiScreen::Tools);
  }

  // Sharing a position requires destination selection plus an explicit Send
  // confirmation. Synthetic coordinates exercise the normal channel/DM APIs;
  // a temporary GPS start is the Companion's non-persistent `gps once` path.
  {
    auto cli = [](const std::string& text) {
      std::vector<uint8_t> frame{29};
      frame.insert(frame.end(), text.begin(), text.end());
      return frame;
    };
    auto clickToolsShare = [&](CompanionUi& ui) {
      ui.key(UiKey::Right);
      ui.key(UiKey::Right);
      assert(ui.screen() == UiScreen::Tools);
      for (int i = 0; i < 3; ++i) ui.key(UiKey::Down);
      assert(ui.toolsSelectionForTest() == 3);
      ui.key(UiKey::Enter);
      assert(ui.screen() == UiScreen::GpsMenu);
      ui.key(UiKey::Enter); // Share my position.
      assert(ui.screen() == UiScreen::SharePositionDestinations);
      assert(saveSimulatorScreenshot(out + "/share-position-destinations-320x170.ppm"));
    };
    auto openChannelConfirmation = [&](CompanionUi& ui) {
      clickToolsShare(ui);
      assert(ui.shareDestinationCountForTest() >= 1);
      ui.key(UiKey::Enter); // Public
      assert(ui.screen() == UiScreen::SharePositionConfirm);
      assert(ui.shareConfirmSelectionForTest() == 1); // Cancel is the safe default.
      assert(saveSimulatorScreenshot(out + "/share-position-confirm-320x170.ppm"));
      ui.key(UiKey::Up); // Explicitly focus Send.
      assert(saveSimulatorScreenshot(out + "/share-position-confirm-send-320x170.ppm"));
      ui.key(UiKey::Enter);
      assert(ui.screen() == UiScreen::SharePositionWaiting && ui.shareActiveForTest());
    };
    auto configured = [](const std::vector<uint8_t>& frame, const std::string& command) {
      return frame.size() == command.size() + 1 && frame[0] == 66 &&
          std::equal(command.begin(), command.end(), frame.begin() + 1);
    };
    Contact peer;
    std::vector<uint8_t> peer_key(32, 0x37);
    peer.name = "Fictional Relay";
    peer.type = 1;
    peer.public_key = hex(peer_key.data(), peer_key.size());

    // GPS Off: one shot starts without changing the saved preference; a fresh
    // fix sends exactly one channel message and restores Off.
    {
      const std::string state = out + "/share-position-channel-state";
      std::filesystem::remove_all(state);
      FakeTransport io;
      CompanionTools tools(io);
      // The pinned Companion may return the built-in channel name as #Public;
      // the share destination UI should still present it as Public.
      CompanionUi ui(tools, {{0, "#Public", std::vector<uint8_t>(16, 0x61)}},
                     state, std::vector<uint8_t>(32, 0x62));
      ui.setContacts({peer});
      ui.setLocalNodeName("Cardputer Zero");
      ui.setStatusHeaderForTest({"12:34", 77, false, true});
      int diag = 0;
      io.on_send = [&](const std::vector<uint8_t>& command) {
        if (configured(command, "gps diag")) {
          ++diag;
          io.incoming.push_back(cli(diag == 1
              ? "req:0 enabled:0 available:1 state:off sats:0 error:none"
              : "req:0 enabled:0 available:1 state:valid sats:8 lat:51.12345 lon:-0.12345 age_ms:350 error:none"));
        } else if (configured(command, "gps once")) {
          io.incoming.push_back(cli("OK - turning on and acquiring"));
        } else if (configured(command, "gps off")) {
          io.incoming.push_back(cli("OK"));
        } else if (!command.empty() && command[0] == 3) {
          io.incoming.push_back({0});
        }
      };
      assert(io.outgoing.empty());
      clickToolsShare(ui);
      assert(io.outgoing.empty()); // Opening Tools and choosing a destination are silent.
      ui.key(UiKey::Enter);
      ui.key(UiKey::Up);
      ui.key(UiKey::Enter);
      assert(io.outgoing.size() == 1 && configured(io.outgoing[0], "gps diag"));
      ui.key(UiKey::Enter); // Repeated Enter while waiting cannot authorize another send.
      ui.pollCompanion(0); // Off snapshot -> gps once
      assert(io.outgoing.size() == 2 && configured(io.outgoing[1], "gps once"));
      assert(ui.shareTemporaryGpsForTest());
      ui.pollCompanion(0); // one-shot accepted
      assert(saveSimulatorScreenshot(out + "/share-position-waiting-320x170.ppm"));
      ui.pollCompanion(0); // next diagnostic reports synthetic valid fix; one channel send
      assert(ui.screen() == UiScreen::SharePositionResult);
      assert(ui.shareResultForTest() == "share.sent");
      assert(diag == 2);
      assert(io.outgoing.size() == 5);
      assert(configured(io.outgoing[2], "gps diag"));
      assert(io.outgoing[3].size() > 7 && io.outgoing[3][0] == 3);
      const std::string sent_text(io.outgoing[3].begin() + 7, io.outgoing[3].end());
      assert(sent_text == "[LOC]51.12345,-0.12345");
      assert(configured(io.outgoing[4], "gps off"));
      assert(!ui.shareTemporaryGpsForTest());
      assert(saveSimulatorScreenshot(out + "/share-position-result-320x170.ppm"));
    }

    // GPS already On: fresh fix sends a DM immediately and leaves the receiver
    // running. The plain-text [LOC] coordinate remains useful to both clients.
    {
      const std::string state = out + "/share-position-dm-state";
      std::filesystem::remove_all(state);
      FakeTransport io;
      CompanionTools tools(io);
      CompanionUi ui(tools, {{0, "Public", std::vector<uint8_t>(16, 0x61)}},
                     state, std::vector<uint8_t>(32, 0x62));
      ui.setContacts({peer});
      ui.setLocalNodeName("Cardputer Zero");
      ui.setStatusHeaderForTest({"12:34", 77, false, true});
      io.on_send = [&](const std::vector<uint8_t>& command) {
        if (configured(command, "gps diag")) {
          io.incoming.push_back(cli("req:1 enabled:1 available:1 state:valid sats:6 lat:50.06143 lon:19.93658 age_ms:250 error:none"));
        } else if (!command.empty() && command[0] == 2) {
          io.incoming.push_back({6, 0, 0x34, 0x12, 0, 0, 0x10, 0, 0, 0});
        }
      };
      clickToolsShare(ui);
      assert(saveSimulatorScreenshot(out + "/share-position-dm-destinations-320x170.ppm"));
      ui.key(UiKey::Down); // Chat contact, after Public.
      ui.key(UiKey::Enter);
      assert(ui.screen() == UiScreen::SharePositionConfirm);
      assert(saveSimulatorScreenshot(out + "/share-position-dm-confirm-320x170.ppm"));
      ui.key(UiKey::Up);
      ui.key(UiKey::Enter);
      ui.pollCompanion(0);
      assert(ui.screen() == UiScreen::SharePositionResult && ui.shareResultForTest() == "share.sent");
      assert(io.outgoing.size() == 2 && configured(io.outgoing[0], "gps diag"));
      assert(io.outgoing[1][0] == 2);
      const std::string sent_text(io.outgoing[1].begin() + 13, io.outgoing[1].end());
      assert(sent_text == "[LOC]50.06143,19.93658 Cardputer Zero");
      assert(!ui.shareTemporaryGpsForTest());
    }

    // Stale data is not shared. The UI waits for a new valid sample and does
    // not toggle an already-on receiver.
    {
      FakeTransport io;
      CompanionTools tools(io);
      const std::string state = out + "/share-position-stale-state";
      std::filesystem::remove_all(state);
      CompanionUi ui(tools, {{0, "Public", std::vector<uint8_t>(16, 0x61)}}, state,
                     std::vector<uint8_t>(32, 0x62));
      ui.setStatusHeaderForTest({"12:34", 77, false, true});
      int diag = 0;
      io.on_send = [&](const std::vector<uint8_t>& command) {
        if (configured(command, "gps diag")) {
          ++diag;
          io.incoming.push_back(cli(diag == 1
              ? "req:1 enabled:1 available:1 state:stale sats:4 lat:51.00000 lon:-0.10000 age_ms:9000 error:none"
              : "req:1 enabled:1 available:1 state:valid sats:7 lat:51.00001 lon:-0.10001 age_ms:400 error:none"));
        } else if (!command.empty() && command[0] == 3) io.incoming.push_back({0});
      };
      openChannelConfirmation(ui);
      ui.pollCompanion(0);
      assert(io.outgoing.size() == 1 && ui.screen() == UiScreen::SharePositionWaiting);
      ui.pollShareNowForTest();
      assert(io.outgoing.size() == 3 && io.outgoing[1][0] == 66 && io.outgoing[2][0] == 3);
      assert(ui.shareResultForTest() == "share.sent");
    }

    // Cancel and timeout during a temporary acquisition send no message and
    // issue gps off. The device-side one-shot deadline covers a lost GUI.
    {
      for (bool lose_connection : {false, true}) {
        FakeTransport io;
        CompanionTools tools(io);
        const std::string state = out + (lose_connection ? "/share-position-loss-state" : "/share-position-cancel-state");
        std::filesystem::remove_all(state);
        CompanionUi ui(tools, {{0, "Public", std::vector<uint8_t>(16, 0x61)}}, state,
                       std::vector<uint8_t>(32, 0x62));
        ui.setStatusHeaderForTest({"12:34", 77, false, true});
        io.on_send = [&](const std::vector<uint8_t>& command) {
          if (configured(command, "gps diag")) io.incoming.push_back(cli("req:0 enabled:0 available:1 state:off sats:0 error:none"));
          else if (configured(command, "gps once")) io.incoming.push_back(cli("OK - turning on and acquiring"));
          else if (configured(command, "gps off")) io.incoming.push_back(cli("OK"));
        };
        openChannelConfirmation(ui);
        ui.pollCompanion(0); // Start temporary acquisition.
        ui.pollCompanion(0); // Consume command acceptance.
        assert(ui.shareTemporaryGpsForTest());
        if (lose_connection) ui.updateStatusHeader(false);
        else ui.key(UiKey::Back);
        assert(!ui.shareActiveForTest() && !ui.shareTemporaryGpsForTest());
        assert(ui.screen() == (lose_connection ? UiScreen::GpsMenu : UiScreen::SharePositionResult));
        assert(std::none_of(io.outgoing.begin(), io.outgoing.end(), [](const auto& frame) {
          return !frame.empty() && (frame[0] == 2 || frame[0] == 3);
        }));
        assert(std::any_of(io.outgoing.begin(), io.outgoing.end(), [&](const auto& frame) {
          return configured(frame, "gps off");
        }));
      }

      FakeTransport io;
      CompanionTools tools(io);
      const std::string state = out + "/share-position-timeout-state";
      std::filesystem::remove_all(state);
      CompanionUi ui(tools, {{0, "Public", std::vector<uint8_t>(16, 0x61)}}, state,
                     std::vector<uint8_t>(32, 0x62));
      ui.setStatusHeaderForTest({"12:34", 77, false, true});
      io.on_send = [&](const std::vector<uint8_t>& command) {
        if (configured(command, "gps diag")) io.incoming.push_back(cli("req:0 enabled:0 available:1 state:off sats:0 error:none"));
        else if (configured(command, "gps once")) io.incoming.push_back(cli("OK - turning on and acquiring"));
        else if (configured(command, "gps off")) io.incoming.push_back(cli("OK"));
      };
      openChannelConfirmation(ui);
      ui.pollCompanion(0);
      ui.pollCompanion(0);
      ui.expireShareWaitForTest();
      assert(ui.shareResultForTest() == "share.timeout" && !ui.shareTemporaryGpsForTest());
      assert(std::none_of(io.outgoing.begin(), io.outgoing.end(), [](const auto& frame) {
        return !frame.empty() && (frame[0] == 2 || frame[0] == 3);
      }));
      assert(std::any_of(io.outgoing.begin(), io.outgoing.end(), [&](const auto& frame) {
        return configured(frame, "gps off");
      }));

      // Out-of-range fix coordinates fail closed: no channel or DM send is
      // queued when the Companion's diagnostic is malformed.
      FakeTransport invalid_io;
      CompanionTools invalid_tools(invalid_io);
      const std::string invalid_state = out + "/share-position-invalid-state";
      std::filesystem::remove_all(invalid_state);
      CompanionUi invalid_ui(invalid_tools, {{0, "Public", std::vector<uint8_t>(16, 0x61)}},
                             invalid_state, std::vector<uint8_t>(32, 0x62));
      invalid_ui.setStatusHeaderForTest({"12:34", 77, false, true});
      invalid_io.on_send = [&](const std::vector<uint8_t>& command) {
        if (configured(command, "gps diag"))
          invalid_io.incoming.push_back(cli("req:0 enabled:0 available:1 state:valid sats:6 lat:91.00000 lon:0.00000 age_ms:10 error:none"));
        else if (configured(command, "gps off")) invalid_io.incoming.push_back(cli("OK"));
      };
      openChannelConfirmation(invalid_ui);
      invalid_ui.pollCompanion(0);
      assert(invalid_ui.shareResultForTest() == "share.gps_unavailable");
      assert(std::none_of(invalid_io.outgoing.begin(), invalid_io.outgoing.end(), [](const auto& frame) {
        return !frame.empty() && (frame[0] == 2 || frame[0] == 3);
      }));
    }
  }

  FakeTransport io;
  CompanionTools client(io);
  std::vector<Channel> channels{{0, "Public"}, {1, "Operations"}, {2, "Field"}, {3, "Archive"}};
  std::vector<uint8_t> identity_a(32, 0xaa);
  identity_a[0] = 0x31; identity_a[1] = 0x28; identity_a[2] = 0xa9;
  std::vector<uint8_t> identity_b = identity_a;
  identity_b[31] ^= 0x55; // same displayed three-byte prefix, different identity

  // A successful send follows the tail immediately, even when a long restored
  // direct thread had its selection on the previous last row.
  {
    const std::string send_tail_dir = out + "/direct-send-tail";
    std::filesystem::remove_all(send_tail_dir);
    const std::vector<uint8_t> remote(32, 0x67);
    DirectMessageHistoryStore store(send_tail_dir);
    std::vector<StoredDirectMessage> previous;
    for (uint32_t i = 0; i < 5; ++i)
      previous.push_back({1000 + i, 1000 + i, false, 1, "", "Earlier " + std::to_string(i)});
    std::string error;
    assert(store.save(identity_a, remote, previous, 0, error));

    FakeTransport tail_io;
    constexpr uint32_t ack_code = 0x76543210;
    tail_io.on_send = [&](const std::vector<uint8_t>& command) {
      if (!command.empty() && command[0] == 2) {
        std::vector<uint8_t> response{6, 0};
        for (int i = 0; i < 4; ++i) response.push_back(static_cast<uint8_t>(ack_code >> (8 * i)));
        const uint32_t timeout = 10000;
        for (int i = 0; i < 4; ++i) response.push_back(static_cast<uint8_t>(timeout >> (8 * i)));
        tail_io.incoming.push_back(std::move(response));
      }
    };
    CompanionTools tail_client(tail_io);
    CompanionUi tail_ui(tail_client, {{0, "Public", std::vector<uint8_t>(16, 0x29)}},
                        send_tail_dir, identity_a);
    Contact chat;
    chat.name = "Tail peer";
    chat.type = 1;
    chat.public_key = hex(remote.data(), remote.size());
    tail_ui.setContacts({chat});
    tail_ui.key(UiKey::Right);
    tail_ui.key(UiKey::Enter);
    assert(tail_ui.messages().size() == 5 && tail_ui.messageOffset() == 1 &&
           tail_ui.selectedMessage() == 4);
    tail_ui.key(UiKey::Tab);
    for (char c : std::string("Newest DM")) tail_ui.text(static_cast<uint32_t>(c));
    tail_ui.key(UiKey::Send);
    assert(tail_ui.messages().size() == 6 && tail_ui.messages().back().text == "Newest DM");
    assert(tail_ui.messageOffset() == 2 && tail_ui.selectedMessage() == 5);
    assert(tail_ui.selectedMessage() >= tail_ui.messageOffset() &&
           tail_ui.selectedMessage() < tail_ui.messageOffset() + 4);
    assert(!tail_ui.composerFocused() && tail_ui.selectedMessage() == 5);
    assert(saveSimulatorScreenshot(out + "/direct-send-tail-320x170.ppm"));
  }
  const std::string ui_state_dir = out + "/ui-state";
  std::filesystem::remove_all(ui_state_dir);
  CompanionUi ui(client, channels, ui_state_dir, identity_a);
  assert(saveSimulatorScreenshot(out + "/channels.ppm"));

  // Channels, Contacts, Tools and Setup are all reachable even when the
  // Companion is stopped. Opening Tools itself must not issue a radio request.
  assert(ui.screen() == UiScreen::Channels);
  ui.setServiceState("Stopped", false, false, false);
  assert(EvdevKeyboard::keyEvent(KEY_C, 1, false, false, ui));
  assert(ui.screen() == UiScreen::Contacts);
  assert(EvdevKeyboard::keyEvent(KEY_C, 1, false, false, ui));
  assert(ui.screen() == UiScreen::Tools && io.outgoing.empty());
  assert(EvdevKeyboard::keyEvent(KEY_C, 1, false, false, ui));
  assert(ui.screen() == UiScreen::Service);
  assert(saveSimulatorScreenshot(out + "/stage5-setup-en-320x170.ppm"));
  for (int i = 0; i < 5; ++i)
    assert(EvdevKeyboard::keyEvent(KEY_X, 1, false, false, ui));
  assert(ui.serviceSelectionVisibleForTest());
  assert(saveSimulatorScreenshot(out + "/stage5-setup-en-bottom-320x170.ppm"));
  assert(EvdevKeyboard::keyEvent(KEY_F, 1, false, false, ui));
  assert(ui.serviceSelectionVisibleForTest());
  assert(EvdevKeyboard::keyEvent(KEY_Z, 1, false, false, ui));
  assert(ui.screen() == UiScreen::Tools && io.outgoing.empty());
  assert(EvdevKeyboard::keyEvent(KEY_Z, 1, false, false, ui));
  assert(ui.screen() == UiScreen::Contacts);
  assert(EvdevKeyboard::keyEvent(KEY_C, 1, false, false, ui));
  assert(ui.screen() == UiScreen::Tools);
  assert(EvdevKeyboard::keyEvent(KEY_C, 1, false, false, ui));
  assert(ui.screen() == UiScreen::Service);
  assert(EvdevKeyboard::keyEvent(KEY_Z, 1, false, false, ui));
  assert(EvdevKeyboard::keyEvent(KEY_Z, 1, false, false, ui));
  assert(EvdevKeyboard::keyEvent(KEY_Z, 1, false, false, ui));
  assert(ui.screen() == UiScreen::Channels);

  // Cardputer browse mapping: F/X are up/down outside composition; selection
  // stays visible in the four-row channel viewport.
  assert(EvdevKeyboard::keyEvent(KEY_X, 1, false, false, ui));
  assert(ui.selectedChannel() == 1);
  assert(EvdevKeyboard::keyEvent(KEY_X, 1, false, false, ui));
  assert(ui.selectedChannel() == 2);
  assert(EvdevKeyboard::keyEvent(KEY_X, 1, false, false, ui));
  assert(ui.selectedChannel() == 3 && ui.channelOffset() == 0);
  assert(saveSimulatorScreenshot(out + "/channels-scrolled.ppm"));
  assert(EvdevKeyboard::keyEvent(KEY_F, 1, false, false, ui));
  assert(ui.selectedChannel() == 2);
  assert(EvdevKeyboard::keyEvent(KEY_ENTER, 1, false, false, ui));
  assert(ui.screen() == UiScreen::Conversation);
  assert(saveSimulatorScreenshot(out + "/conversation.ppm"));

  // Native-size reading view: the message list occupies the former composer
  // space, while Tab still opens the existing editor.
  {
    const std::string preview_dir = out + "/channel-reading-preview";
    std::filesystem::remove_all(preview_dir);
    FakeTransport preview_io;
    CompanionTools preview_client(preview_io);
    CompanionUi preview_ui(preview_client, {{0, "Public", std::vector<uint8_t>(16, 0x29)}},
                           preview_dir, identity_a);
    preview_ui.key(UiKey::Enter);
    preview_io.incoming = {{0x83},
      channelQueueFrame(0, 1795800100, "RadoBM: Meet at the north entrance around 18:30."),
      channelQueueFrame(0, 1795800200, "Wąska: I will bring the map and check the radio."),
      channelQueueFrame(0, 1795800300, "Bender: The trail is clear after the old bridge."),
      channelQueueFrame(0, 1795800400, "RadoBM: Please send a quick ping when you arrive."), {10}};
    preview_ui.pollCompanion(1);
    assert(preview_ui.messages().size() == 4 && !preview_ui.composerFocused());
    preview_ui.key(UiKey::Tab);
    for (char c : std::string("On my way; see you there."))
      preview_ui.text(static_cast<uint32_t>(c));
    preview_io.incoming.push_back({0}); // Companion accepts the channel send.
    preview_ui.key(UiKey::Send);
    assert(preview_ui.messages().back().outgoing &&
           preview_ui.messages().back().state == "Accepted");
    assert(!preview_ui.composerFocused() && preview_ui.selectedMessage() == 4);
    assert(saveSimulatorScreenshot(out + "/channel-reading-320x170.ppm"));
  }

  // Complete channel mentions render as indivisible chips; only an incoming
  // exact full-name match highlights its row. Raw message text remains intact.
  {
    const std::string mention_dir = out + "/channel-mentions-test";
    std::filesystem::remove_all(mention_dir);
    FakeTransport mention_io;
    CompanionTools mention_client(mention_io);
    CompanionUi mention_ui(mention_client, {{0, "Public", std::vector<uint8_t>(16, 0x29)}},
                          mention_dir, identity_a);
    mention_ui.setLocalNodeName("Cardputer Zero");
    mention_ui.key(UiKey::Enter);
    const std::vector<std::string> bodies = {
      "@[Cardputer] at start is only a near match",
      "Reply in the middle: @[Cardputer Zero] please",
      "Multiple: @[Wąska 🚶] and @[Łódź Sąsiad] arrived",
      "Malformed @[Cardputer Zero",
    };
    mention_io.incoming.push_back({0x83});
    for (size_t i = 0; i < bodies.size(); ++i)
      mention_io.incoming.push_back(channelQueueFrame(0, 1801000000u + i,
          "Sender: " + bodies[i]));
    mention_io.incoming.push_back({10});
    mention_ui.pollCompanion(1);
    assert(mention_ui.messages().size() == bodies.size());
    assert(!mention_ui.messageMentionsLocalName(0));
    assert(mention_ui.messageMentionsLocalName(1));
    assert(!mention_ui.messageMentionsLocalName(2));
    assert(!mention_ui.messageMentionsLocalName(3));
    assert(mention_ui.messages()[1].text == "Sender: " + bodies[1]);
    assert(saveSimulatorScreenshot(out + "/stage4-channel-mentions-preview-320x170.ppm"));
    mention_ui.key(UiKey::Up);
    assert(mention_ui.selectedMessage() == 2);
    mention_ui.key(UiKey::Up);
    assert(mention_ui.selectedMessage() == 1 && mention_ui.messageMentionsLocalName(1));
    assert(saveSimulatorScreenshot(out + "/stage4-channel-mention-selected-320x170.ppm"));
    mention_ui.key(UiKey::Enter);
    assert(mention_ui.messageDetailOpen());
    std::this_thread::sleep_for(std::chrono::milliseconds(3050));
    mention_ui.pollCompanion(0);
    assert(saveSimulatorScreenshot(out + "/stage4-channel-mentions-detail-320x170.ppm"));
  }

  // A channel reply uses the user-facing @[sender] convention. It is only
  // presentation text: raw bytes and the local sender prefix count against
  // the 160-byte Companion payload limit.
  {
    const std::string reply_dir = out + "/channel-reply-test";
    std::filesystem::remove_all(reply_dir);
    FakeTransport reply_io;
    CompanionTools reply_client(reply_io);
    CompanionUi reply_ui(reply_client, {{0, "Public", std::vector<uint8_t>(16, 0x29)}},
                         reply_dir, identity_a);
    reply_ui.setLocalNodeName("CardputerZero");
    reply_ui.key(UiKey::Enter);
    reply_io.incoming = {{0x83}, channelQueueFrame(0, 1801100000u,
        "Wąska 🚶: Original message"), {10}};
    reply_ui.pollCompanion(1);
    reply_ui.key(UiKey::Enter);
    reply_ui.key(UiKey::Enter);
    const std::string prefix = "@[Wąska 🚶] ";
    assert(reply_ui.composerFocused() && reply_ui.draft() == prefix);
    assert(reply_ui.editorCursorPosition() == 11); // UTF-8 codepoints, cursor after space.
    for (const char ch : std::string("Dzi")) reply_ui.text(static_cast<uint8_t>(ch));
    reply_ui.text(0x0119);
    for (const char ch : std::string("ki!")) reply_ui.text(static_cast<uint8_t>(ch));
    assert(reply_ui.draft() == prefix + "Dzięki!");
    assert(reply_ui.messagePayloadByteCount() == reply_ui.draft().size() +
           std::string("CardputerZero: ").size());
    assert(reply_ui.messagePayloadByteCount() <= reply_ui.messagePayloadByteLimit());
    const std::string reply_draft = reply_ui.draft();
    reply_ui.key(UiKey::Back);
    assert(reply_ui.messageDetailOpen() && !reply_ui.composerFocused() &&
           reply_ui.draft() == reply_draft && reply_ui.selectedMessage() == 0);
    reply_ui.key(UiKey::Enter);
    assert(reply_ui.composerFocused() && reply_ui.draft() == reply_draft &&
           reply_ui.editorCursorPosition() == 11);
    assert(saveSimulatorScreenshot(out + "/stage4-channel-reply-320x170.ppm"));
    reply_io.incoming.push_back({0});
    reply_ui.key(UiKey::Send);
    assert(!reply_ui.composerFocused());
    assert(reply_ui.messages().back().outgoing);
    assert(reply_ui.messages().back().text == prefix + "Dzięki!");
    assert(reply_io.outgoing.back()[0] == 3);
    assert(std::string(reply_io.outgoing.back().begin() + 7,
                       reply_io.outgoing.back().end()) == prefix + "Dzięki!");
    reply_ui.key(UiKey::Tab);
    for (const char ch : std::string("@[CardputerZero]"))
      reply_ui.text(static_cast<uint8_t>(ch));
    reply_io.incoming.push_back({0});
    reply_ui.key(UiKey::Send);
    assert(!reply_ui.messageMentionsLocalName(reply_ui.messages().size() - 1));
  }

  // The full-screen editor keeps its title uncluttered and places the byte
  // count at the right edge of the footer in both shipped languages. When
  // blocked, only the back hint remains; the draft stays editable.
  {
    for (const UiLanguage language : {kEnglishLanguage, kPolishLanguage}) {
      const std::string language_name = language == kEnglishLanguage ? "english" : "polish";
      const std::string editor_dir = out + "/editor-footer-" + language_name;
      std::filesystem::remove_all(editor_dir);
      std::filesystem::create_directories(editor_dir);
      std::string error;
      assert(LanguageStore(editor_dir + "/language").save(language, error));
      FakeTransport footer_io;
      CompanionTools footer_client(footer_io);
      CompanionUi footer_ui(footer_client,
          {{0, "Public", std::vector<uint8_t>(16, 0x29)}}, editor_dir, identity_a);
      footer_ui.setLocalNodeName("CardputerZero");
      footer_ui.key(UiKey::Enter);
      footer_ui.key(UiKey::Tab);
      assert(footer_ui.draft().empty());
      assert(footer_ui.messagePayloadByteCount() == 15);
      assert(footer_ui.messageDraftByteLimit() == 145);
      assert(footer_ui.messagePayloadBytesRemaining() == 145);
      const std::string screenshot_prefix = out + "/stage4-editor-footer-" + language_name;
      assert(saveSimulatorScreenshot(screenshot_prefix + "-empty-320x170.ppm"));
      // 23 ASCII bytes plus the 15-byte "CardputerZero: " sender prefix.
      const std::string normal_reply = "@[Waska] Thanks to you!";
      for (const char codepoint : normal_reply) footer_ui.text(codepoint);
      assert(footer_ui.messagePayloadByteCount() == 38);
      assert(footer_ui.messagePayloadBytesRemaining() == 122);
      assert(saveSimulatorScreenshot(screenshot_prefix + "-reply-320x170.ppm"));

      footer_ui.key(UiKey::Backspace);
      footer_ui.key(UiKey::Backspace);
      const size_t permitted_text = footer_ui.messageDraftByteLimit();
      while (footer_ui.draft().size() < permitted_text) footer_ui.text('a');
      footer_ui.text('b');
      assert(footer_ui.messagePayloadByteCount() == 161);
      assert(footer_ui.messagePayloadBytesOver() == 1);
      assert(footer_ui.messagePayloadBytesRemaining() == 0);
      assert(footer_ui.draft().size() == permitted_text + 1);
      assert(saveSimulatorScreenshot(screenshot_prefix + "-over-limit-320x170.ppm"));
      footer_ui.key(UiKey::Backspace);
      assert(footer_ui.messagePayloadByteCount() == 160);
      assert(footer_ui.messagePayloadBytesOver() == 0);
      assert(footer_ui.messagePayloadBytesRemaining() == 0);
    }
  }

  // Ordinary channel drafts and reply drafts are independent. Switching from
  // an unsent reply to another sender starts with only that sender's prefix;
  // each sender's text returns with that sender's reply. A successful send
  // clears only the submitted reply draft.
  {
    const std::string reply_drafts_dir = out + "/channel-reply-draft-keys";
    std::filesystem::remove_all(reply_drafts_dir);
    FakeTransport draft_io;
    CompanionTools draft_client(draft_io);
    CompanionUi draft_ui(draft_client, {{0, "Public", std::vector<uint8_t>(16, 0x29)}},
                         reply_drafts_dir, identity_a);
    draft_ui.setLocalNodeName("CardputerZero");
    draft_ui.key(UiKey::Enter);
    draft_io.incoming = {{0x83},
        channelQueueFrame(0, 1801300000u, "Alice: first message"),
        channelQueueFrame(0, 1801300001u, "Bender: second message"), {10}};
    draft_ui.pollCompanion(1);
    draft_ui.key(UiKey::Tab);
    for (char c : std::string("ordinary draft")) draft_ui.text(c);
    draft_ui.key(UiKey::Back);
    assert(!draft_ui.composerFocused() && draft_ui.draft() == "ordinary draft");

    draft_ui.key(UiKey::Up); // Select Alice, leaving Bender below.
    draft_ui.key(UiKey::Enter);
    draft_ui.key(UiKey::Enter);
    assert(draft_ui.draft() == "@[Alice] ");
    for (char c : std::string("Alice unsent")) draft_ui.text(c);
    draft_ui.key(UiKey::Back);
    draft_ui.key(UiKey::Back);
    assert(!draft_ui.messageDetailOpen() && draft_ui.draft() == "ordinary draft");

    draft_ui.key(UiKey::Down);
    draft_ui.key(UiKey::Enter);
    draft_ui.key(UiKey::Enter);
    assert(draft_ui.draft() == "@[Bender] ");
    for (char c : std::string("Bender reply")) draft_ui.text(c);
    draft_ui.key(UiKey::Back);
    draft_ui.key(UiKey::Back);
    assert(draft_ui.draft() == "ordinary draft");

    draft_ui.key(UiKey::Tab);
    assert(draft_ui.draft() == "ordinary draft");
    draft_ui.key(UiKey::Back);
    draft_ui.key(UiKey::Down); // Bender
    draft_ui.key(UiKey::Enter);
    draft_ui.key(UiKey::Enter);
    assert(draft_ui.draft() == "@[Bender] Bender reply");
    draft_io.incoming.push_back({0});
    draft_ui.key(UiKey::Send);
    assert(!draft_ui.composerFocused());
    assert(draft_ui.messages().back().text == "@[Bender] Bender reply");
    assert(draft_ui.draft() == "ordinary draft");

    draft_ui.key(UiKey::Up); // Return to the original Bender message.
    draft_ui.key(UiKey::Enter);
    draft_ui.key(UiKey::Enter);
    assert(draft_ui.draft() == "@[Bender] ");
    draft_ui.key(UiKey::Back);
    draft_ui.key(UiKey::Back);
    draft_ui.key(UiKey::Up); // Alice's unsent reply remains separate.
    draft_ui.key(UiKey::Enter);
    draft_ui.key(UiKey::Enter);
    assert(draft_ui.draft() == "@[Alice] Alice unsent");
  }

  // Exact and one-byte-over boundaries are checked before any Companion send.
  {
    const std::string limit_dir = out + "/channel-limit-test";
    std::filesystem::remove_all(limit_dir);
    FakeTransport limit_io;
    CompanionTools limit_client(limit_io);
    CompanionUi limit_ui(limit_client, {{0, "Public", std::vector<uint8_t>(16, 0x29)}},
                         limit_dir, identity_a);
    limit_ui.setLocalNodeName("CardputerZero");
    limit_ui.key(UiKey::Enter);
    limit_ui.key(UiKey::Tab);
    const size_t permitted_text = limit_ui.messageDraftByteLimit();
    for (size_t i = 0; i < permitted_text; ++i) limit_ui.text('a');
    assert(limit_ui.messagePayloadByteCount() == 160 && limit_ui.messagePayloadBytesOver() == 0);
    limit_ui.text('b');
    assert(limit_ui.messagePayloadBytesOver() == 1);
    assert(saveSimulatorScreenshot(out + "/stage4-channel-over-limit-320x170.ppm"));
    const size_t sends_before_block = limit_io.outgoing.size();
    limit_ui.key(UiKey::Send);
    assert(limit_io.outgoing.size() == sends_before_block && limit_ui.composerFocused());
    assert(limit_ui.draft().size() == permitted_text + 1);
    limit_ui.key(UiKey::Backspace);
    assert(limit_ui.messagePayloadByteCount() == 160);
    limit_io.incoming.push_back({0});
    limit_ui.key(UiKey::Send);
    assert(limit_io.outgoing.size() == sends_before_block + 1);
    assert(limit_io.outgoing.back()[0] == 3);
  }

  // DM replies have no textual recipient prefix. UTF-8 accounting counts
  // actual bytes (including newline and four-byte emoji), and an over-limit
  // draft cannot reach the Companion until shortened.
  {
    const std::string dm_dir = out + "/dm-reply-limit-test";
    std::filesystem::remove_all(dm_dir);
    FakeTransport dm_reply_io;
    CompanionTools dm_reply_client(dm_reply_io);
    std::vector<uint8_t> dm_key(32, 0x42);
    Contact peer; peer.name = "Wąska 🚶"; peer.type = 1;
    peer.public_key = hex(dm_key.data(), dm_key.size());
    CompanionUi dm_reply_ui(dm_reply_client, {{0, "Public", std::vector<uint8_t>(16, 0x29)}},
                            dm_dir, identity_a);
    dm_reply_ui.setContacts({peer});
    dm_reply_ui.key(UiKey::Right);
    dm_reply_ui.key(UiKey::Enter);
    dm_reply_io.incoming = {{0x83}, directQueueFrame(dm_key, 1801200000u, "Incoming DM"), {10}};
    dm_reply_ui.pollCompanion(1);
    dm_reply_ui.key(UiKey::Enter);
    assert(dm_reply_ui.messageDetailOpen());
    dm_reply_ui.key(UiKey::Enter);
    assert(dm_reply_ui.composerFocused() && dm_reply_ui.draft().empty());
    dm_reply_ui.text('A'); dm_reply_ui.text(0x0105); dm_reply_ui.text(0x0416);
    dm_reply_ui.text(0x1f6b6); dm_reply_ui.key(UiKey::Enter); dm_reply_ui.text('Z');
    const std::string mixed = dm_reply_ui.draft();
    assert(mixed == "AąЖ🚶\nZ");
    assert(dm_reply_ui.messagePayloadByteCount() == mixed.size());
    while (dm_reply_ui.messagePayloadByteCount() < 160) dm_reply_ui.text('x');
    assert(dm_reply_ui.messagePayloadByteCount() == 160);
    dm_reply_ui.text('y');
    assert(dm_reply_ui.messagePayloadByteCount() == 161 &&
           dm_reply_ui.messagePayloadBytesOver() == 1);
    const size_t sent_before = dm_reply_io.outgoing.size();
    dm_reply_ui.key(UiKey::Send);
    assert(dm_reply_io.outgoing.size() == sent_before && dm_reply_ui.composerFocused());
    dm_reply_ui.key(UiKey::Backspace);
    assert(dm_reply_ui.messagePayloadByteCount() == 160);
    const uint32_t ack = 0x12345678;
    const uint32_t timeout = 10000;
    std::vector<uint8_t> accepted{6, 0};
    for (int i = 0; i < 4; ++i) accepted.push_back(static_cast<uint8_t>(ack >> (8 * i)));
    for (int i = 0; i < 4; ++i) accepted.push_back(static_cast<uint8_t>(timeout >> (8 * i)));
    dm_reply_io.incoming.push_back(std::move(accepted));
    dm_reply_ui.key(UiKey::Send);
    assert(dm_reply_io.outgoing.size() == sent_before + 1);
    assert(dm_reply_io.outgoing.back()[0] == 2);
    assert(dm_reply_ui.messages().back().outgoing && dm_reply_ui.messages().back().text.size() == 160);
  }

  // Compose and exercise a failed send. A transport write failure must leave
  // the user's text intact and visibly report the failure.
  ui.key(UiKey::Tab);
  ui.text('h'); ui.text('i');
  assert(ui.draft() == "hi");
  assert(EvdevKeyboard::keyEvent(KEY_F, 1, false, true, ui));
  assert(ui.draft() == "hif");
  assert(EvdevKeyboard::keyEvent(KEY_X, 1, false, true, ui));
  assert(ui.draft() == "hifx");
  assert(EvdevKeyboard::keyEvent(KEY_F, 1, false, true, ui));
  assert(ui.draft() == "hifxf"); // F/X/Z/C type normally when Fn is released.
  ui.key(UiKey::Backspace);
  ui.key(UiKey::Backspace);
  ui.key(UiKey::Backspace);
  assert(ui.draft() == "hi");
  ui.key(UiKey::Back);
  assert(!ui.composerFocused() && ui.draft() == "hi");
  ui.key(UiKey::Back);
  assert(ui.screen() == UiScreen::Channels && ui.draft() == "hi");
  ui.key(UiKey::Enter);
  assert(ui.screen() == UiScreen::Conversation && ui.draft() == "hi");
  ui.key(UiKey::Tab);
  assert(ui.composerFocused());
  assert(saveSimulatorScreenshot(out + "/composer.ppm"));
  io.send_enabled = false;
  assert(EvdevKeyboard::keyEvent(KEY_ENTER, 1, true, true, ui));
  const size_t failed_send_count = io.outgoing.size();
  assert(EvdevKeyboard::keyEvent(KEY_ENTER, 2, true, true, ui));
  assert(io.outgoing.size() == failed_send_count);
  assert(ui.draft() == "hi");
  assert(ui.status().find("Send failed") != std::string::npos);
  assert(ui.composerFocused());
  io.send_enabled = true;

  // An official RESP_CODE_OK means the Companion accepted the command. It
  // does not establish RF delivery, so the UI uses that exact status.
  io.incoming.push_back({0});
  assert(EvdevKeyboard::keyEvent(KEY_ENTER, 1, true, true, ui));
  const size_t accepted_send_count = io.outgoing.size();
  assert(EvdevKeyboard::keyEvent(KEY_ENTER, 2, true, true, ui));
  assert(io.outgoing.size() == accepted_send_count);
  assert(ui.draft().empty());
  assert(!ui.composerFocused());
  assert(ui.status() == "TCP connected");
  assert(ui.messages().size() == 2 && ui.messages()[0].state == "Failed" &&
         ui.messages()[1].state == "Accepted");
  assert(saveSimulatorScreenshot(out + "/channel-accepted-no-indicator-320x170.ppm"));
  assert(io.outgoing.back()[0] == 3 && io.outgoing.back()[1] == 0 && io.outgoing.back()[2] == 2);

  // PUSH_MSG_WAITING triggers CMD_SYNC_NEXT_MESSAGE; the v3 channel frame is
  // decoded and added to the selected conversation without another network.
  io.incoming.push_back({0x83});
  std::vector<uint8_t> received{17, 4, 0, 0, 2, 0xff, 0};
  received.insert(received.end(), {0x78, 0x56, 0x34, 0x12});
  received.insert(received.end(), {'o', 'k'});
  io.incoming.push_back(received);
  io.incoming.push_back({10});
  ui.pollCompanion(10);
  assert(io.outgoing.back() == std::vector<uint8_t>({10}));
  assert(ui.messages().size() == 3 && ui.messages().back().text == "ok");
  assert(ui.messages().back().state.empty());
  assert(saveSimulatorScreenshot(out + "/received.ppm"));
  if (ui.composerFocused()) ui.key(UiKey::Back);
  ui.key(UiKey::Down); // follow the tail before the next live batch arrives

  // Multiple channel frames are drained from the official shared queue, and
  // UP/DOWN move the conversation's visible two-row window.
  io.incoming.push_back({0x83});
  for (int n = 0; n < 5; ++n) {
    std::vector<uint8_t> row{17, 0, 0, 0, 2, 0xff, 0, 1, 0, 0, 0};
    row.push_back(static_cast<uint8_t>('0' + n));
    io.incoming.push_back(std::move(row));
  }
  io.incoming.push_back({10});
  ui.pollCompanion(10);
  assert(ui.messages().size() == 8 && ui.messageOffset() == 4);
  assert(ui.selectedMessage() == 7);
  assert(ui.selectedMessage() >= ui.messageOffset() &&
         ui.selectedMessage() < ui.messageOffset() + 4);
  if (ui.composerFocused()) ui.key(UiKey::Back);
  ui.key(UiKey::Up);
  assert(ui.selectedMessage() == 6 && ui.messageOffset() == 4);
  assert(ui.selectedMessage() >= ui.messageOffset() &&
         ui.selectedMessage() < ui.messageOffset() + 4);
  ui.key(UiKey::Tab); // compose from any reading position
  assert(ui.composerFocused());
  const size_t composing_selection = ui.selectedMessage();
  const size_t composing_offset = ui.messageOffset();
  ui.key(UiKey::Up);
  ui.key(UiKey::Down);
  assert(ui.selectedMessage() == composing_selection && ui.messageOffset() == composing_offset);
  ui.key(UiKey::Tab); // Tab while editing is ignored; Esc returns to reading.
  assert(ui.composerFocused() && ui.selectedMessage() == composing_selection &&
         ui.messageOffset() == composing_offset);
  ui.key(UiKey::Back);
  assert(!ui.composerFocused());
  assert(ui.selectedMessage() == 6 && ui.messageOffset() == 4);
  assert(saveSimulatorScreenshot(out + "/conversation-list-focused.ppm"));
  ui.key(UiKey::Enter); // open selected message in full view
  assert(ui.messageDetailOpen());
  assert(saveSimulatorScreenshot(out + "/conversation-message-detail.ppm"));
  ui.key(UiKey::Enter);
  assert(!ui.messageDetailOpen() && ui.composerFocused()); // Enter from detail opens reply editor.
  ui.key(UiKey::Back);
  assert(ui.messageDetailOpen() && !ui.composerFocused());
  ui.key(UiKey::Back);
  assert(!ui.messageDetailOpen() && !ui.composerFocused() && ui.selectedMessage() == 6);
  ui.key(UiKey::Down);
  assert(ui.selectedMessage() == 7 && ui.messageOffset() == 4);
  {
    EvdevKeyboard physical_events;
    assert(physical_events.dispatchKeyEvent(KEY_ENTER, 1, false, false, ui));
    assert(ui.messageDetailOpen() && !ui.composerFocused());
    assert(physical_events.dispatchKeyEvent(KEY_ENTER, 2, false, false, ui));
    assert(physical_events.dispatchKeyEvent(KEY_ENTER, 0, false, false, ui));
    assert(ui.messageDetailOpen() && !ui.composerFocused());
    assert(physical_events.dispatchKeyEvent(KEY_ENTER, 1, false, false, ui));
    assert(!ui.messageDetailOpen() && ui.composerFocused());
    physical_events.dispatchKeyEvent(KEY_ENTER, 0, false, false, ui);
    ui.key(UiKey::Back);
    assert(ui.messageDetailOpen() && !ui.composerFocused());
    ui.key(UiKey::Back);
    ui.key(UiKey::Up);
    assert(ui.selectedMessage() == 6);
  }
  ui.key(UiKey::Down);
  assert(ui.selectedMessage() == 7);

  // An application error response also preserves the draft.
  ui.setConnectionError("TCP connection failed: Connection refused");
  assert(ui.status() == "Connection failed: Connection refused");
  assert(saveSimulatorScreenshot(out + "/connection-error.ppm"));
  if (!ui.composerFocused()) ui.key(UiKey::Tab);
  const size_t selection_before_failed_send = ui.selectedMessage();
  const size_t offset_before_failed_send = ui.messageOffset();
  ui.text('x');
  io.incoming.push_back(err(2));
  ui.key(UiKey::Send);
  assert(ui.draft() == "x" && ui.composerFocused() &&
         ui.status().find("Send failed") != std::string::npos);
  ui.key(UiKey::Back); // Esc returns to reading, not out of the conversation.
  assert(!ui.composerFocused() && ui.draft() == "x" &&
         ui.selectedMessage() == selection_before_failed_send &&
         ui.messageOffset() == offset_before_failed_send);

  // Service menu keeps Start/Stop now separate from boot enablement and
  // exposes actions as fixed intents for the user-systemd controller.
  ui.key(UiKey::Service);
  assert(ui.screen() == UiScreen::Service);
  ui.setServiceState("Stopped", false, false, false);
  assert(saveSimulatorScreenshot(out + "/service-stopped.ppm"));
  const uint64_t stable_service_render = ui.renderGeneration();
  for (int poll = 0; poll < 8; ++poll)
    ui.setServiceState("Stopped", false, false, false);
  ui.setStatus("TCP disconnected; reconnecting");
  ui.setChannels(channels);  // same channel table/history loaded during reconnect
  ui.setContacts({});
  ui.setStatus("TCP connected");
  assert(ui.renderGeneration() == stable_service_render + 2);
  const uint64_t ready_service_render = ui.renderGeneration();
  ui.setStatus("TCP connected");
  assert(ui.renderGeneration() == ready_service_render);
  ui.key(UiKey::Down); // Companion menu follows Radio setup.
  ui.key(UiKey::Enter);
  assert(ui.screen() == UiScreen::CompanionMenu);
  assert(saveSimulatorScreenshot(out + "/setup-companion-menu-320x170.ppm"));
  const uint64_t before_row_move = ui.renderGeneration();
  ui.key(UiKey::Down);
  assert(ui.renderGeneration() == before_row_move + 1);
  const uint64_t selected_row_render = ui.renderGeneration();
  for (int poll = 0; poll < 8; ++poll)
    ui.setServiceState("Stopped", false, false, false);
  assert(ui.renderGeneration() == selected_row_render);
  ui.key(UiKey::Up); // Return to Start/Stop.
  ui.key(UiKey::Enter);
  assert(ui.takeServiceAction() == ServiceAction::Start);
  ui.key(UiKey::Down);
  ui.key(UiKey::Enter);
  assert(ui.takeServiceAction() == ServiceAction::Enable);
  const uint64_t before_service_change = ui.renderGeneration();
  ui.setServiceState("Running", true, true, false);
  assert(ui.renderGeneration() == before_service_change + 1);
  ui.key(UiKey::Up);
  ui.key(UiKey::Enter);
  assert(ui.takeServiceAction() == ServiceAction::Stop);
  ui.key(UiKey::Down);
  ui.key(UiKey::Enter);
  assert(ui.takeServiceAction() == ServiceAction::Disable);
  const uint64_t before_autostart_change = ui.renderGeneration();
  ui.setServiceState("Running", true, false, false);
  assert(ui.renderGeneration() == before_autostart_change + 1);
  ui.key(UiKey::Back); // Return to Setup.
  assert(ui.screen() == UiScreen::Service && ui.serviceSelectionForTest() == 1);
  ui.key(UiKey::Down); // Theme.
  ui.key(UiKey::Down); // Display sleep.
  ui.key(UiKey::Enter);
  assert(ui.displaySleepTimeout() == 60 && ui.takeDisplaySleepTimeoutChanged());
  assert(saveSimulatorScreenshot(out + "/service-display-sleep-60-320x170.ppm"));
  ui.key(UiKey::Down); // Keyboard setting.
  ui.key(UiKey::Enter);
  assert(ui.screen() == UiScreen::KeyboardSettings);
  ui.key(UiKey::Down);
  ui.key(UiKey::Enter);
  assert(ui.keyboardLayout() == KeyboardLayout::PolishProgrammer);
  assert(ui.keyboardLayoutStatus() == "Saved: Polski");
  assert(saveSimulatorScreenshot(out + "/setup-keyboard-polish-320x170.ppm"));
  ui.key(UiKey::Back);
  ui.key(UiKey::Down); // Language row.
  ui.key(UiKey::Down); // GPS receiver.
  ui.key(UiKey::Down); // About row.
  ui.key(UiKey::Enter);
  assert(ui.screen() == UiScreen::About);
  ui.key(UiKey::Back);
  assert(ui.screen() == UiScreen::Service && ui.serviceSelectionForTest() == 7);
  ui.key(UiKey::Back);
  assert(ui.screen() == UiScreen::Conversation);

  // Service screen navigation exposes the saved layout without changing the
  // existing display-sleep row or the service start/autostart intents.
  ui.key(UiKey::Service);
  for (int i = 0; i < 4; ++i) ui.key(UiKey::Down); // Keyboard row.
  ui.key(UiKey::Enter);
  assert(ui.screen() == UiScreen::KeyboardSettings);
  ui.key(UiKey::Up);
  ui.key(UiKey::Enter);
  assert(ui.keyboardLayout() == KeyboardLayout::US);
  ui.key(UiKey::Back);
  ui.key(UiKey::Down);
  ui.key(UiKey::Down);
  ui.key(UiKey::Down);
  ui.key(UiKey::Enter);
  assert(ui.screen() == UiScreen::About);
  ui.key(UiKey::Back);
  ui.key(UiKey::Back);
  assert(ui.screen() == UiScreen::Conversation);

  // Polish Alt chords produce Unicode codepoints, do not move the message
  // selection, support uppercase, and leave normal typing restored on release.
  {
    FakeTransport keyboard_io;
    CompanionTools keyboard_client(keyboard_io);
    const std::string keyboard_dir = out + "/keyboard-layout-ui-test";
    std::filesystem::remove_all(keyboard_dir);
    CompanionUi keyboard_ui(keyboard_client, {{0, "Public"}}, keyboard_dir, identity_a);
    keyboard_ui.key(UiKey::Service);
    for (int i = 0; i < 4; ++i) keyboard_ui.key(UiKey::Down);
    keyboard_ui.key(UiKey::Enter);
    keyboard_ui.key(UiKey::Down);
    keyboard_ui.key(UiKey::Enter);
    assert(keyboard_ui.keyboardLayout() == KeyboardLayout::PolishProgrammer);
    EvdevKeyboard list_keyboard;
    const size_t selected = keyboard_ui.keyboardLayoutSelection();
    list_keyboard.dispatchKeyEvent(KEY_LEFTALT, 1, false, false, keyboard_ui);
    list_keyboard.dispatchKeyEvent(KEY_X, 1, false, false, keyboard_ui);
    list_keyboard.dispatchKeyEvent(KEY_X, 0, false, false, keyboard_ui);
    list_keyboard.dispatchKeyEvent(KEY_LEFTALT, 0, false, false, keyboard_ui);
    assert(keyboard_ui.keyboardLayoutSelection() == selected && keyboard_ui.draft().empty());
    keyboard_ui.key(UiKey::Back);
    keyboard_ui.key(UiKey::Back);
    keyboard_ui.key(UiKey::Enter);
    keyboard_ui.key(UiKey::Tab);
    assert(keyboard_ui.composerFocused());
    EvdevKeyboard keyboard;
    const size_t selected_before_chord = keyboard_ui.selectedMessage();
    keyboard.dispatchKeyEvent(KEY_LEFTALT, 1, false, true, keyboard_ui);
    keyboard.dispatchKeyEvent(KEY_X, 1, false, true, keyboard_ui);
    keyboard.dispatchKeyEvent(KEY_X, 0, false, true, keyboard_ui);
    keyboard.dispatchKeyEvent(KEY_LEFTALT, 0, false, true, keyboard_ui);
    assert(keyboard_ui.draft() == "ź");
    assert(keyboard_ui.selectedMessage() == selected_before_chord);
    keyboard_ui.text(' ');
    keyboard.dispatchKeyEvent(KEY_LEFTSHIFT, 1, false, true, keyboard_ui);
    keyboard.dispatchKeyEvent(KEY_LEFTALT, 1, true, true, keyboard_ui);
    keyboard.dispatchKeyEvent(KEY_Z, 1, true, true, keyboard_ui);
    keyboard.dispatchKeyEvent(KEY_Z, 0, true, true, keyboard_ui);
    keyboard.dispatchKeyEvent(KEY_LEFTALT, 0, true, true, keyboard_ui);
    keyboard.dispatchKeyEvent(KEY_LEFTSHIFT, 0, false, true, keyboard_ui);
    assert(keyboard_ui.draft() == "ź Ż");
    keyboard.dispatchKeyEvent(KEY_LEFTALT, 1, false, true, keyboard_ui);
    keyboard.dispatchKeyEvent(KEY_CD, 1, false, true, keyboard_ui);
    keyboard.dispatchKeyEvent(KEY_CD, 0, false, true, keyboard_ui);
    keyboard.dispatchKeyEvent(KEY_LEFTALT, 0, false, true, keyboard_ui);
    assert(keyboard_ui.draft() == "ź Ż"); // Sym does not become text
    keyboard.dispatchKeyEvent(KEY_A, 1, false, true, keyboard_ui);
    assert(keyboard_ui.draft() == "ź Ża"); // releasing Alt restores US typing
  }

  // All nine lowercase and uppercase Polish programmer-layout chords.
  {
    FakeTransport keyboard_io;
    CompanionTools keyboard_client(keyboard_io);
    const std::string keyboard_dir = out + "/keyboard-codepoint-ui-test";
    std::filesystem::remove_all(keyboard_dir);
    CompanionUi keyboard_ui(keyboard_client, {{0, "Public"}}, keyboard_dir, identity_a);
    keyboard_ui.key(UiKey::Enter);
    keyboard_ui.key(UiKey::Tab);
    const std::pair<int, std::pair<uint32_t, uint32_t>> expected[] = {
      {KEY_A, {0x0105,0x0104}}, {KEY_C,{0x0107,0x0106}}, {KEY_E,{0x0119,0x0118}},
      {KEY_L,{0x0142,0x0141}}, {KEY_N,{0x0144,0x0143}}, {KEY_O,{0x00f3,0x00d3}},
      {KEY_S,{0x015b,0x015a}}, {KEY_X,{0x017a,0x0179}}, {KEY_Z,{0x017c,0x017b}},
    };
    const uint32_t lower[] = {0x0105,0x0107,0x0119,0x0142,0x0144,0x00f3,0x015b,0x017a,0x017c};
    const uint32_t upper[] = {0x0104,0x0106,0x0118,0x0141,0x0143,0x00d3,0x015a,0x0179,0x017b};
    for (size_t i = 0; i < 9; ++i)
      assert(EvdevKeyboard::keyEvent(expected[i].first, 1, false, true, keyboard_ui,
                                    false, true, KeyboardLayout::PolishProgrammer));
    const std::string lowercase = keyboard_ui.draft();
    assert(lowercase == "ąćęłńóśźż");
    keyboard_ui.key(UiKey::Left);
    keyboard_ui.key(UiKey::Backspace);
    assert(keyboard_ui.draft() == "ąćęłńóśż"); // cursor/backspace removes whole UTF-8 glyph
    keyboard_ui.key(UiKey::Delete);
    assert(keyboard_ui.draft() == "ąćęłńóś"); // Delete removes the next whole glyph
    while (!keyboard_ui.draft().empty()) keyboard_ui.key(UiKey::Backspace);
    for (size_t i = 0; i < 9; ++i)
      assert(EvdevKeyboard::keyEvent(expected[i].first, 1, true, true, keyboard_ui,
                                    false, true, KeyboardLayout::PolishProgrammer));
    assert(keyboard_ui.draft() == "ĄĆĘŁŃÓŚŹŻ");
    (void)lower; (void)upper;
  }

  // Tab opens the channel editor; Esc returns without losing the prior row/offset;
  // explicit failures keep the editor and draft, while successful sends
  // return to the list at the new outgoing row.
  {
    FakeTransport editor_io;
    CompanionTools editor_client(editor_io);
    const std::string editor_dir = out + "/stage3-channel-editor";
    std::filesystem::remove_all(editor_dir);
    CompanionUi editor(editor_client, {{0, "Public", std::vector<uint8_t>(16, 0x29)}},
                       editor_dir, identity_a);
    editor.key(UiKey::Enter);
    editor_io.incoming = {{0x83}, channelQueueFrame(0, 1800000000u, "Earlier message"), {10}};
    editor.pollCompanion(1);
    const size_t row_before = editor.selectedMessage();
    const size_t offset_before = editor.messageOffset();
    editor.key(UiKey::Tab);
    for (char c : std::string("line one")) editor.text(static_cast<uint32_t>(c));
    editor.key(UiKey::Enter);
    for (char c : std::string("line two")) editor.text(static_cast<uint32_t>(c));
    const std::string multiline_draft = editor.draft();
    editor.key(UiKey::Tab); // Tab is not a return shortcut.
    assert(editor.composerFocused() && editor.draft() == multiline_draft);
    editor.key(UiKey::Back);
    assert(!editor.composerFocused() && editor.draft() == multiline_draft &&
           editor.selectedMessage() == row_before && editor.messageOffset() == offset_before);
    editor.key(UiKey::Tab);
    assert(editor.composerFocused() && editor.draft() == multiline_draft);
    assert(saveSimulatorScreenshot(out + "/editor-channel-english-320x170.ppm"));
    editor_io.send_enabled = false;
    editor.key(UiKey::Send);
    assert(editor.composerFocused() && editor.draft() == multiline_draft);
    editor.key(UiKey::Back);
    assert(!editor.composerFocused() && editor.selectedMessage() == row_before &&
           editor.messageOffset() == offset_before);
    editor.key(UiKey::Tab);
    editor_io.send_enabled = true;
    editor_io.incoming.push_back({0});
    editor.key(UiKey::Send);
    assert(!editor.composerFocused() && editor.draft().empty());
    assert(editor.messages().back().text == multiline_draft &&
           editor.messages().back().state == "Accepted" && editor.messages().back().outgoing);
    assert(editor.selectedMessage() == editor.messages().size() - 1 &&
           editor.selectedMessage() >= editor.messageOffset() &&
           editor.selectedMessage() < editor.messageOffset() + 4);
  }

  // The direct-message editor uses the same Esc/draft/failure/send behavior
  // and sends the multiline text through the existing Companion command.
  {
    FakeTransport editor_io;
    editor_io.on_send = [&](const std::vector<uint8_t>& command) {
      if (!command.empty() && command[0] == 2) {
        std::vector<uint8_t> response{6, 0};
        const uint32_t ack_code = 0x10203040;
        for (int i = 0; i < 4; ++i) response.push_back(static_cast<uint8_t>(ack_code >> (i * 8)));
        const uint32_t timeout = 10000;
        for (int i = 0; i < 4; ++i) response.push_back(static_cast<uint8_t>(timeout >> (i * 8)));
        editor_io.incoming.push_back(std::move(response));
      }
    };
    CompanionTools editor_client(editor_io);
    std::vector<uint8_t> remote_key(32, 0x61);
    Contact peer; peer.name = "DM peer"; peer.type = 1;
    peer.public_key = hex(remote_key.data(), remote_key.size());
    const std::string editor_dir = out + "/stage3-dm-editor";
    std::filesystem::remove_all(editor_dir);
    CompanionUi editor(editor_client, {{0, "Public", std::vector<uint8_t>(16, 0x29)}},
                       editor_dir, identity_a);
    editor.setContacts({peer});
    editor.key(UiKey::Right);
    editor.key(UiKey::Enter);
    editor_io.incoming = {{0x83}, directQueueFrame(remote_key, 1800000100u, "Previous DM"), {10}};
    editor.pollCompanion(1);
    editor.key(UiKey::Tab);
    for (char c : std::string("hello")) editor.text(static_cast<uint32_t>(c));
    editor.key(UiKey::Enter);
    for (char c : std::string("again")) editor.text(static_cast<uint32_t>(c));
    const std::string draft = editor.draft();
    assert(saveSimulatorScreenshot(out + "/editor-dm-english-320x170.ppm"));
    editor.key(UiKey::Back);
    assert(!editor.composerFocused() && editor.draft() == draft && editor.selectedMessage() == 0);
    editor.key(UiKey::Tab);
    assert(editor.composerFocused() && editor.draft() == draft);
    editor_io.send_enabled = false;
    editor.key(UiKey::Send);
    assert(editor.composerFocused() && editor.draft() == draft);
    editor.key(UiKey::Back);
    assert(!editor.composerFocused() && editor.selectedMessage() == 0);
    editor.key(UiKey::Tab);
    editor_io.send_enabled = true;
    assert(EvdevKeyboard::keyEvent(KEY_ENTER, 1, true, true, editor));
    assert(!editor.composerFocused() && editor.draft().empty());
    assert(editor.messages().back().text == draft && editor.messages().back().state == "Accepted");
    assert(editor_io.outgoing.back()[0] == 2 &&
           std::string(editor_io.outgoing.back().begin() + 13, editor_io.outgoing.back().end()) == draft);
  }

  // Fn+F/X/Z/C moves the multiline editor cursor; the physical Fn key is
  // tracked from its evdev down/up events and does not insert those letters.
  {
    FakeTransport keyboard_io;
    CompanionTools keyboard_client(keyboard_io);
    CompanionUi keyboard_ui(keyboard_client, {{0, "Public"}}, out + "/keyboard-fn-editor", identity_a);
    keyboard_ui.key(UiKey::Enter);
    keyboard_ui.key(UiKey::Tab);
    for (char c : std::string("top")) keyboard_ui.text(static_cast<uint32_t>(c));
    keyboard_ui.key(UiKey::Enter);
    for (char c : std::string("bottom")) keyboard_ui.text(static_cast<uint32_t>(c));
    const std::string original = keyboard_ui.draft();
    const uint32_t end = keyboard_ui.editorCursorPosition();
    EvdevKeyboard physical;
    physical.dispatchKeyEvent(KEY_FN, 1, false, true, keyboard_ui);
    assert(physical.dispatchKeyEvent(KEY_F, 1, false, true, keyboard_ui));
    assert(keyboard_ui.editorCursorPosition() < end && keyboard_ui.draft() == original);
    physical.dispatchKeyEvent(KEY_F, 0, false, true, keyboard_ui);
    assert(physical.dispatchKeyEvent(KEY_X, 1, false, true, keyboard_ui));
    physical.dispatchKeyEvent(KEY_X, 0, false, true, keyboard_ui);
    assert(keyboard_ui.editorCursorPosition() == end && keyboard_ui.draft() == original);
    assert(physical.dispatchKeyEvent(KEY_Z, 1, false, true, keyboard_ui));
    physical.dispatchKeyEvent(KEY_Z, 0, false, true, keyboard_ui);
    assert(keyboard_ui.editorCursorPosition() == end - 1);
    assert(physical.dispatchKeyEvent(KEY_C, 1, false, true, keyboard_ui));
    physical.dispatchKeyEvent(KEY_C, 0, false, true, keyboard_ui);
    physical.dispatchKeyEvent(KEY_FN, 0, false, true, keyboard_ui);
    assert(keyboard_ui.editorCursorPosition() == end && keyboard_ui.draft() == original);
    assert(saveSimulatorScreenshot(out + "/editor-fn-cursor-320x170.ppm"));
  }

  // A long draft scrolls internally to keep its cursor and last line visible.
  {
    FakeTransport editor_io;
    CompanionTools editor_client(editor_io);
    CompanionUi editor(editor_client, {{0, "Public"}}, out + "/editor-scroll", identity_a);
    editor.key(UiKey::Enter);
    editor.key(UiKey::Tab);
    for (int line = 0; line < 12; ++line) {
      if (line) editor.key(UiKey::Enter);
      for (char c : std::string("Line ") + std::to_string(line + 1))
        editor.text(static_cast<uint32_t>(c));
    }
    assert(editor.draft().find("Line 12") != std::string::npos);
    assert(saveSimulatorScreenshot(out + "/editor-multiline-scroll-320x170.ppm"));
    assert(editor.editorScrollPosition() > 0);
  }

  // The requested complete text strings can be composed through the same
  // Alt-letter table while ASCII keys remain ordinary US input.
  {
    FakeTransport keyboard_io;
    CompanionTools keyboard_client(keyboard_io);
    const std::string keyboard_dir = out + "/keyboard-text-ui-test";
    std::filesystem::remove_all(keyboard_dir);
    CompanionUi keyboard_ui(keyboard_client, {{0, "Public"}}, keyboard_dir, identity_a);
    keyboard_ui.key(UiKey::Service);
    for (int i = 0; i < 4; ++i) keyboard_ui.key(UiKey::Down);
    keyboard_ui.key(UiKey::Enter);
    keyboard_ui.key(UiKey::Down);
    keyboard_ui.key(UiKey::Enter);
    keyboard_ui.key(UiKey::Back);
    keyboard_ui.key(UiKey::Back);
    keyboard_ui.key(UiKey::Enter);
    keyboard_ui.key(UiKey::Tab);
    const std::pair<uint32_t, int> polish[] = {
      {0x0105, KEY_A}, {0x0107, KEY_C}, {0x0119, KEY_E}, {0x0142, KEY_L},
      {0x0144, KEY_N}, {0x00f3, KEY_O}, {0x015b, KEY_S}, {0x017a, KEY_X}, {0x017c, KEY_Z},
      {0x0104, KEY_A}, {0x0106, KEY_C}, {0x0118, KEY_E}, {0x0141, KEY_L},
      {0x0143, KEY_N}, {0x00d3, KEY_O}, {0x015a, KEY_S}, {0x0179, KEY_X}, {0x017b, KEY_Z},
    };
    auto type = [&](const std::string& s) {
      for (size_t i = 0; i < s.size();) {
        const unsigned char lead = static_cast<unsigned char>(s[i]);
        uint32_t cp = 0;
        size_t bytes = 1;
        if (lead < 0x80) cp = lead;
        else if ((lead & 0xE0) == 0xC0) { cp = lead & 0x1F; bytes = 2; }
        else if ((lead & 0xF0) == 0xE0) { cp = lead & 0x0F; bytes = 3; }
        else { cp = lead & 0x07; bytes = 4; }
        for (size_t j = 1; j < bytes; ++j)
          cp = (cp << 6) | (static_cast<unsigned char>(s[i + j]) & 0x3F);
        i += bytes;
        auto found = std::find_if(std::begin(polish), std::end(polish),
                                  [&](const auto& p) { return p.first == cp; });
        if (found == std::end(polish)) keyboard_ui.text(cp);
        else {
          const bool upper_case = found >= std::begin(polish) + 9;
          assert(EvdevKeyboard::keyEvent(found->second, 1, upper_case, true, keyboard_ui,
                                         false, true, KeyboardLayout::PolishProgrammer));
        }
      }
    };
    type("Zażółć gęślą jaźń");
    assert(keyboard_ui.draft() == "Zażółć gęślą jaźń");
    while (!keyboard_ui.draft().empty()) keyboard_ui.key(UiKey::Backspace);
    type("ZAŻÓŁĆ GĘŚLĄ JAŹŃ");
    assert(keyboard_ui.draft() == "ZAŻÓŁĆ GĘŚLĄ JAŹŃ");
  }

  // Editor insertion is UTF-8 safe even with room beyond the protocol limit,
  // so the over-limit state remains editable rather than truncating at send.
  {
    FakeTransport keyboard_io;
    CompanionTools keyboard_client(keyboard_io);
    const std::string byte_limit_state = out + "/keyboard-byte-limit";
    std::filesystem::remove_all(byte_limit_state);
    CompanionUi keyboard_ui(keyboard_client, {{0, "Public"}}, byte_limit_state, identity_a);
    keyboard_ui.key(UiKey::Enter);
    keyboard_ui.key(UiKey::Tab);
    for (int i = 0; i < 256; ++i) keyboard_ui.text(0x0105);
    assert(keyboard_ui.draft().size() == 512);
    keyboard_ui.text(0x0105);
    assert(keyboard_ui.draft().size() == 512);
    assert(keyboard_ui.draft().substr(510) == "ą");
  }

  // Persistent history is app-owned and scoped to one test channel. A fresh
  // UI/client represents a reconnect/restart; two same-text messages with
  // distinct Companion timestamps must remain separate records.
  const std::string history_dir = out + "/history-restart-test";
  std::filesystem::remove_all(history_dir);
  std::vector<Channel> persistent_channels{{0, "Test", std::vector<uint8_t>(16, 0x5a)}};
  auto queueMessage = [](uint8_t channel_index, uint32_t timestamp, const std::string& text) {
    std::vector<uint8_t> frame{17, 0, 0, 0, channel_index, 0xff, 0};
    for (int i = 0; i < 4; ++i) frame.push_back(static_cast<uint8_t>(timestamp >> (8 * i)));
    frame.insert(frame.end(), text.begin(), text.end());
    return frame;
  };
  {
    // Polish glyphs resolve through the current Montserrat font objects at
    // each size used by message previews, names, and full-message text.
    const uint32_t polish_letters[] = {
      0x0105, 0x0107, 0x0119, 0x0142, 0x0144, 0x00f3, 0x015b, 0x017a, 0x017c,
      0x0104, 0x0106, 0x0118, 0x0141, 0x0143, 0x00d3, 0x015a, 0x0179, 0x017b,
    };
    const std::pair<const lv_font_t*, const lv_font_t*> fonts[] = {
      {&lv_font_montserrat_10, &lv_font_polish_10},
      {&lv_font_montserrat_12, &lv_font_polish_12},
      {&lv_font_montserrat_14, &lv_font_polish_14},
      {&lv_font_montserrat_16, &lv_font_polish_16},
    };
    for (const auto& pair : fonts) {
      for (uint32_t letter : polish_letters) {
        lv_font_glyph_dsc_t glyph{};
        assert(lv_font_get_glyph_dsc(pair.first, &glyph, letter, 0));
        assert(glyph.resolved_font == pair.second);
      }
    }
    std::vector<uint32_t> cyrillic_letters;
    for (uint32_t cp = 0x0410; cp <= 0x044f; ++cp) cyrillic_letters.push_back(cp);
    for (uint32_t cp : {0x0401u, 0x0404u, 0x0406u, 0x0407u, 0x040eu,
                        0x0451u, 0x0454u, 0x0456u, 0x0457u, 0x045eu,
                        0x0490u, 0x0491u}) cyrillic_letters.push_back(cp);
    assert(cyrillic_letters.size() == 76);
    const std::pair<const lv_font_t*, const lv_font_t*> cyrillic_fonts[] = {
      {&lv_font_montserrat_10, &lv_font_cyrillic_10},
      {&lv_font_montserrat_12, &lv_font_cyrillic_12},
      {&lv_font_montserrat_14, &lv_font_cyrillic_14},
      {&lv_font_montserrat_16, &lv_font_cyrillic_16},
    };
    for (const auto& pair : cyrillic_fonts) {
      for (uint32_t letter : cyrillic_letters) {
        lv_font_glyph_dsc_t glyph{};
        assert(lv_font_get_glyph_dsc(pair.first, &glyph, letter, 0));
        assert(glyph.resolved_font == pair.second);
      }
      // U+00B7 appears in the representative mixed-language name and is not
      // part of the older Montserrat built-in range.
      lv_font_glyph_dsc_t middle_dot{};
      assert(lv_font_get_glyph_dsc(pair.first, &middle_dot, 0x00b7, 0));
      assert(middle_dot.resolved_font == pair.second);
    }
    for (uint32_t cp : {0x0401u, 0x0451u, 0x0406u, 0x0456u, 0x0407u, 0x0457u,
                        0x0404u, 0x0454u, 0x0490u, 0x0491u, 0x040eu, 0x045eu}) {
      lv_font_glyph_dsc_t glyph{};
      assert(lv_font_get_glyph_dsc(&lv_font_montserrat_12, &glyph, cp, 0));
      assert(glyph.resolved_font == &lv_font_cyrillic_12);
    }
    lv_font_glyph_dsc_t ascii{};
    assert(lv_font_get_glyph_dsc(&lv_font_montserrat_12, &ascii, 'A', 0));
    assert(ascii.resolved_font == &lv_font_montserrat_12);
    const std::pair<const lv_font_t*, const lv_font_t*> emoji_fonts[] = {
      {&lv_font_montserrat_10, &lv_font_emoji_10},
      {&lv_font_montserrat_12, &lv_font_emoji_12},
      {&lv_font_montserrat_14, &lv_font_emoji_14},
      {&lv_font_montserrat_16, &lv_font_emoji_16},
    };
    for (const auto& pair : emoji_fonts) {
      lv_font_glyph_dsc_t glyph{};
      assert(lv_font_get_glyph_dsc(pair.first, &glyph, 0x1F6B6, 0)); // walking person
      assert(glyph.resolved_font == pair.second && glyph.format == LV_FONT_GLYPH_FORMAT_IMAGE);
      assert(lv_font_get_glyph_dsc(pair.first, &glyph, 0x2600, 0)); // sun in ☀️
      assert(glyph.resolved_font == pair.second && glyph.format == LV_FONT_GLYPH_FORMAT_IMAGE);
      assert(lv_font_get_glyph_dsc(pair.first, &glyph, 0xFE0F, 0)); // variation selector has no box
      assert(glyph.resolved_font == pair.second && glyph.format == LV_FONT_GLYPH_FORMAT_NONE && glyph.adv_w == 0);
    }
    assert(emojiDisplayText("🇵🇱") == "\xF3\xB0\x86\x91"); // flag glyph codepoint U+F0191
    assert(emojiDisplayText("Dzień dobry ☀️ 🇵🇱") == "Dzień dobry ☀️ \xF3\xB0\x86\x91");
    assert(lv_font_emoji_has_codepoint(0xF0191));
    lv_font_glyph_dsc_t flag{};
    assert(lv_font_get_glyph_dsc(&lv_font_montserrat_12, &flag, 0xF0191, 0));
    assert(flag.resolved_font == &lv_font_emoji_12 && flag.format == LV_FONT_GLYPH_FORMAT_IMAGE);
  }
  {
    // Persist the exact Polish test strings, construct a fresh UI to load
    // them from its snapshot, and render both the list preview and detail.
    // This exercises saved UTF-8 without a Companion send or a history rewrite.
    const std::string polish_dir = out + "/polish-history-relaunch";
    std::filesystem::remove_all(polish_dir);
    std::filesystem::create_directories(polish_dir);
    const std::string lower = "Dzień dobry ☀️ 🇵🇱: Zażółć gęślą jaźń";
    const std::string upper = "ZAŻÓŁĆ GĘŚLĄ JAŹŃ";
    const std::vector<Channel> polish_channels{{0, "Zażółć", std::vector<uint8_t>(16, 0x73)}};
    {
      FakeTransport save_io;
      CompanionTools save_client(save_io);
      CompanionUi first_launch(save_client, polish_channels, polish_dir, identity_a);
      first_launch.key(UiKey::Enter);
      save_io.incoming = {{0x83}, queueMessage(0, 1795800001, lower),
                          queueMessage(0, 1795800002, upper), {10}};
      first_launch.pollCompanion(1);
      assert(first_launch.messages().size() == 2);
      assert(first_launch.messages()[0].text == lower && first_launch.messages()[1].text == upper);
    }
    auto readPolishSnapshot = [&]() {
      for (const auto& entry : std::filesystem::directory_iterator(polish_dir)) {
        if (entry.path().extension() != ".bin") continue;
        std::ifstream input(entry.path(), std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
      }
      return std::string();
    };
    const std::string saved_snapshot = readPolishSnapshot();
    assert(!saved_snapshot.empty());
    FakeTransport restored_io;
    CompanionTools restored_client(restored_io);
    CompanionUi restored(restored_client, polish_channels, polish_dir, identity_a);
    assert(restored.messages().size() == 2);
    assert(restored.messages()[0].text == lower && restored.messages()[1].text == upper);
    assert(readPolishSnapshot() == saved_snapshot); // restore is read-only
    assert(saveSimulatorScreenshot(out + "/polish-channel-list-320x170.ppm"));
    restored.key(UiKey::Enter);
    assert(saveSimulatorScreenshot(out + "/polish-channel-preview-320x170.ppm"));
    restored.key(UiKey::Enter);
    assert(restored.messageDetailOpen());
    assert(saveSimulatorScreenshot(out + "/polish-message-uppercase-320x170.ppm"));
    restored.key(UiKey::Back);
    restored.key(UiKey::Up);
    restored.key(UiKey::Enter);
    assert(restored.messages()[restored.selectedMessage()].text == lower);
    assert(saveSimulatorScreenshot(out + "/polish-message-lowercase-320x170.ppm"));
  }
  {
    // Direct-message preview and sender name use Montserrat 10/12 as well.
    const std::string polish_dm_dir = out + "/polish-direct-preview";
    std::filesystem::remove_all(polish_dm_dir);
    std::vector<uint8_t> peer_key(32, 0x62);
    Contact peer;
    peer.name = "Wąska 🚶";
    peer.type = 1;
    peer.public_key = hex(peer_key.data(), peer_key.size());
    FakeTransport dm_io;
    CompanionTools dm_client(dm_io);
    CompanionUi dm_ui(dm_client, {{0, "Public", std::vector<uint8_t>(16, 0x64)}},
                      polish_dm_dir, identity_a);
    dm_ui.setContacts({peer});
    dm_ui.key(UiKey::Right);
    assert(saveSimulatorScreenshot(out + "/polish-contact-name-320x170.ppm"));
    dm_ui.key(UiKey::Enter);
    const std::string dm_text = "Dzień dobry ☀️ 🇵🇱: Zażółć gęślą jaźń";
    dm_io.incoming = {{0x83}, directQueueFrame(peer_key, 1795800100, dm_text), {10}};
    dm_ui.pollCompanion(1);
    assert(dm_ui.messages().size() == 1 && dm_ui.messages()[0].sender == peer.name);
    assert(dm_ui.messages()[0].text == dm_text);
    assert(saveSimulatorScreenshot(out + "/polish-direct-preview-320x170.ppm"));
    dm_ui.key(UiKey::Enter);
    assert(dm_ui.messageDetailOpen());
    assert(saveSimulatorScreenshot(out + "/emoji-direct-detail-320x170.ppm"));
    FakeTransport dm_reload_io;
    CompanionTools dm_reload_client(dm_reload_io);
    CompanionUi dm_reloaded(dm_reload_client,
        {{0, "Public", std::vector<uint8_t>(16, 0x64)}}, polish_dm_dir, identity_a);
    dm_reloaded.setContacts({peer});
    dm_reloaded.key(UiKey::Right);
    dm_reloaded.key(UiKey::Enter);
    assert(dm_reloaded.messages().size() == 1 && dm_reloaded.messages()[0].text == dm_text);
    assert(saveSimulatorScreenshot(out + "/emoji-direct-reloaded-320x170.ppm"));
    dm_reloaded.key(UiKey::Enter);
    assert(dm_reloaded.messageDetailOpen());
    assert(saveSimulatorScreenshot(out + "/emoji-direct-reloaded-detail-320x170.ppm"));
  }
  {
    // Saved Cyrillic in channels and DMs is rendered after a fresh UI launch,
    // without changing the original UTF-8 snapshots.
    const std::string channel_dir = out + "/cyrillic-channel-history";
    const std::string dm_dir = out + "/cyrillic-direct-history";
    std::filesystem::remove_all(channel_dir);
    std::filesystem::remove_all(dm_dir);
    const std::string russian = "Прівет";
    const std::string belarusian = "Прывітанне! Як справы ў Мінску?";
    const std::string mixed = "Ёж · Київ · Мінск · Wąska 🚶";
    const std::string channel_title = "Мінск · Київ";
    const std::vector<Channel> cyrillic_channels{{0, channel_title, std::vector<uint8_t>(16, 0x73)}};
    {
      FakeTransport save_io;
      CompanionTools save_client(save_io);
      CompanionUi first(save_client, cyrillic_channels, channel_dir, identity_a);
      first.key(UiKey::Enter);
      save_io.incoming = {{0x83}, queueMessage(0, 1795800201, russian),
                          queueMessage(0, 1795800202, belarusian),
                          queueMessage(0, 1795800203, mixed), {10}};
      first.pollCompanion(1);
      assert(first.messages().size() == 3);
      assert(first.messages()[0].text == russian && first.messages()[1].text == belarusian &&
             first.messages()[2].text == mixed);
    }
    auto readOnlySnapshot = [](const std::string& directory) {
      std::vector<std::string> snapshots;
      for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.path().extension() != ".bin") continue;
        std::ifstream input(entry.path(), std::ios::binary);
        snapshots.emplace_back(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
      }
      return snapshots;
    };
    const auto channel_snapshot = readOnlySnapshot(channel_dir);
    assert(channel_snapshot.size() == 1);
    FakeTransport channel_reload_io;
    CompanionTools channel_reload_client(channel_reload_io);
    CompanionUi channel_reloaded(channel_reload_client, cyrillic_channels, channel_dir, identity_a);
    assert(channel_reloaded.messages().size() == 3);
    assert(channel_reloaded.messages()[0].text == russian &&
           channel_reloaded.messages()[1].text == belarusian &&
           channel_reloaded.messages()[2].text == mixed);
    assert(readOnlySnapshot(channel_dir) == channel_snapshot);
    assert(saveSimulatorScreenshot(out + "/cyrillic-channel-list-320x170.ppm"));
    channel_reloaded.key(UiKey::Enter);
    assert(saveSimulatorScreenshot(out + "/cyrillic-channel-preview-320x170.ppm"));
    channel_reloaded.key(UiKey::Enter);
    assert(saveSimulatorScreenshot(out + "/cyrillic-channel-detail-320x170.ppm"));
    channel_reloaded.key(UiKey::Back);
    channel_reloaded.key(UiKey::Up);
    channel_reloaded.key(UiKey::Up);
    channel_reloaded.key(UiKey::Enter);
    assert(channel_reloaded.messages()[channel_reloaded.selectedMessage()].text == russian);
    assert(saveSimulatorScreenshot(out + "/cyrillic-russian-detail-320x170.ppm"));

    const std::vector<uint8_t> peer_key(32, 0x63);
    Contact peer;
    peer.name = mixed;
    peer.type = 1;
    peer.public_key = hex(peer_key.data(), peer_key.size());
    DirectMessageHistoryStore dm_store(dm_dir);
    std::vector<StoredDirectMessage> saved_dm{
        {1795800301, 1795800302, false, 1, "", russian},
        {1795800303, 1795800304, false, 1, "", belarusian},
    };
    std::string save_error;
    assert(dm_store.save(identity_a, peer_key, saved_dm, 0, save_error));
    const auto dm_snapshot = readOnlySnapshot(dm_dir);
    assert(dm_snapshot.size() == 1);
    FakeTransport dm_reload_io;
    CompanionTools dm_reload_client(dm_reload_io);
    CompanionUi dm_reloaded(dm_reload_client, cyrillic_channels, dm_dir, identity_a);
    dm_reloaded.setContacts({peer});
    assert(dm_reloaded.messages().empty());
    assert(readOnlySnapshot(dm_dir) == dm_snapshot);
    dm_reloaded.key(UiKey::Right);
    assert(saveSimulatorScreenshot(out + "/cyrillic-contact-name-320x170.ppm"));
    dm_reloaded.key(UiKey::Enter);
    assert(dm_reloaded.messages().size() == 2);
    assert(dm_reloaded.messages()[0].text == russian && dm_reloaded.messages()[1].text == belarusian);
    assert(dm_reloaded.messages()[0].sender == mixed);
    assert(readOnlySnapshot(dm_dir) == dm_snapshot);
    assert(saveSimulatorScreenshot(out + "/cyrillic-dm-preview-320x170.ppm"));
    dm_reloaded.key(UiKey::Enter);
    assert(saveSimulatorScreenshot(out + "/cyrillic-dm-detail-320x170.ppm"));
    dm_reloaded.key(UiKey::Back);
    dm_reloaded.key(UiKey::Up);
    dm_reloaded.key(UiKey::Enter);
    assert(dm_reloaded.messages()[dm_reloaded.selectedMessage()].text == russian);
    assert(saveSimulatorScreenshot(out + "/cyrillic-dm-russian-detail-320x170.ppm"));
    assert(readOnlySnapshot(dm_dir) == dm_snapshot);
  }
  {
    // Review prototype: one selectable row per message, deliberate short
    // preview, readable multiline detail, and stable reading position while
    // a new message arrives. Keep the screenshots at the simulator's native
    // 320x170 size for visual review before device deployment.
    const std::string prototype_dir = out + "/conversation-navigation-prototype";
    std::filesystem::remove_all(prototype_dir);
    std::filesystem::create_directories(prototype_dir);
    FakeTransport prototype_io;
    CompanionTools prototype_client(prototype_io);
    std::vector<Channel> prototype_channels{{0, "Public", std::vector<uint8_t>(16, 0x31)},
                                             {1, "#bot", std::vector<uint8_t>(16, 0x32)}};
    CompanionUi prototype(prototype_client, prototype_channels, prototype_dir, identity_a);
    prototype.key(UiKey::Enter);
    for (int index = 0; index < 10; ++index) {
      std::string body = "Message " + std::to_string(index + 1) + " with a short preview in the list.";
      if (index == 9) {
        body.clear();
        const std::string wrapped = "This line wraps so the body can scroll through all its text.";
        for (int line = 1; line <= 8; ++line) {
          char prefix[16];
          std::snprintf(prefix, sizeof(prefix), "Line %02d: ", line);
          body += prefix + wrapped.substr(0, 47);
          if (line != 8) body += '\n';
        }
      }
      auto frame = queueMessage(0, 1700000000u + index, body);
      if (index == 9) frame[5] = 2;
      prototype_io.incoming.push_back(std::move(frame));
    }
    prototype_io.incoming.push_back({10});
    prototype_io.incoming.push_front({0x83});
    prototype.pollCompanion(1);
    assert(prototype.messages().size() == 10 && prototype.selectedMessage() == 9);
    assert(prototype.messageOffset() > 0);

    assert(EvdevKeyboard::keyEvent(KEY_F, 1, false, false, prototype));
    assert(prototype.selectedMessage() == 8);
    const size_t reading_row = prototype.selectedMessage();
    const size_t reading_offset = prototype.messageOffset();
    prototype_io.incoming.push_back({0x83});
    prototype_io.incoming.push_back(queueMessage(0, 1700000100u, "Arrived while browsing older messages."));
    prototype_io.incoming.push_back({10});
    prototype.pollCompanion(1);
    assert(prototype.messages().size() == 11);
    assert(prototype.selectedMessage() == reading_row && prototype.messageOffset() == reading_offset);
    assert(EvdevKeyboard::keyEvent(KEY_X, 1, false, false, prototype));
    assert(prototype.selectedMessage() == 9);
    assert(saveSimulatorScreenshot(prototype_dir + "/list-320x170.ppm"));

    prototype.key(UiKey::Enter);
    assert(prototype.messageDetailOpen() && prototype.detailHintVisible());
    std::this_thread::sleep_for(std::chrono::milliseconds(3050));
    prototype.pollCompanion(0);
    assert(!prototype.detailHintVisible() && prototype.detailScrollPosition() == 0);
    assert(saveSimulatorScreenshot(prototype_dir + "/detail-320x170.ppm"));
    assert(EvdevKeyboard::keyEvent(KEY_PAGEDOWN, 1, false, false, prototype));
    assert(prototype.detailScrollPosition() > 0 && prototype.selectedMessage() == 9);
    for (int page = 0; page < 20; ++page) prototype.key(UiKey::PageDown);
    const int32_t bottom = prototype.detailScrollPosition();
    assert(bottom > 0);
    assert(saveSimulatorScreenshot(prototype_dir + "/detail-bottom-320x170.ppm"));
    prototype.key(UiKey::Home);
    assert(prototype.detailScrollPosition() == 0);
    prototype.key(UiKey::End);
    assert(prototype.detailScrollPosition() == bottom);
    prototype.key(UiKey::Tab); // detail -> composer; reading row remains parked
    assert(!prototype.messageDetailOpen() && prototype.composerFocused() && prototype.selectedMessage() == 9);
    for (int code : {KEY_F, KEY_X, KEY_Z, KEY_C})
      assert(EvdevKeyboard::keyEvent(code, 1, false, true, prototype));
    assert(prototype.draft() == "fxzc");
    const size_t editing_row = prototype.selectedMessage();
    const size_t editing_offset = prototype.messageOffset();
    prototype_io.incoming.push_back({0x83});
    prototype_io.incoming.push_back(queueMessage(0, 1700000200u, "Arrived while composing."));
    prototype_io.incoming.push_back({10});
    prototype.pollCompanion(1);
    assert(prototype.draft() == "fxzc" && prototype.selectedMessage() == editing_row &&
           prototype.messageOffset() == editing_offset);
    prototype_io.incoming.push_back({0});
    prototype.key(UiKey::Send);
    assert(prototype.messages().back().outgoing && prototype.messages().back().state == "Accepted");
    assert(!prototype.composerFocused()); // accepted send returns to the message list
    assert(prototype.selectedMessage() == prototype.messages().size() - 1 &&
           prototype.messageOffset() <= prototype.selectedMessage() &&
           prototype.selectedMessage() < prototype.messageOffset() + 4);
    prototype.key(UiKey::Tab);
    for (int code : {KEY_F, KEY_X, KEY_Z, KEY_C})
      assert(EvdevKeyboard::keyEvent(code, 1, false, true, prototype));
    assert(prototype.draft() == "fxzc");
    const size_t commands_before_newline = prototype_io.outgoing.size();
    prototype.key(UiKey::Enter);
    for (char c : std::string("second line")) prototype.text(static_cast<uint32_t>(c));
    prototype.key(UiKey::Enter);
    for (char c : std::string("third line")) prototype.text(static_cast<uint32_t>(c));
    assert(prototype.draft() == "fxzc\nsecond line\nthird line");
    assert(prototype.composerHeight() == 113);
    assert(prototype_io.outgoing.size() == commands_before_newline);
    const uint32_t cursor_end = prototype.editorCursorPosition();
    assert(EvdevKeyboard::keyEvent(KEY_UP, 1, false, true, prototype));
    assert(prototype.editorCursorPosition() < cursor_end);
    assert(EvdevKeyboard::keyEvent(KEY_DOWN, 1, false, true, prototype));
    assert(prototype.editorCursorPosition() == cursor_end);
    assert(saveSimulatorScreenshot(prototype_dir + "/composer-fullscreen-320x170.ppm"));
    prototype.key(UiKey::Back);
    assert(!prototype.composerFocused() && prototype.selectedMessage() == 12 &&
           prototype.messageOffset() == 9);
    prototype.key(UiKey::Enter);
    assert(prototype.messageDetailOpen());
    prototype.key(UiKey::Back);
    assert(!prototype.messageDetailOpen() && prototype.selectedMessage() == 12 &&
           prototype.messageOffset() == 9);
    prototype.key(UiKey::Up);
    assert(prototype.selectedMessage() == 11);
    prototype.key(UiKey::Enter);
    assert(prototype.messageDetailOpen() && prototype.selectedMessage() == 11);
    prototype.key(UiKey::Back);
    assert(!prototype.messageDetailOpen() && prototype.selectedMessage() == 11);
    for (int row = 11; row > 0; --row) prototype.key(UiKey::Up);
    prototype.key(UiKey::Enter);
    assert(prototype.messageDetailOpen() && prototype.detailHintVisible());
    assert(prototype.messages()[0].text == "Message 1 with a short preview in the list.");
    prototype.key(UiKey::Back);
    assert(!prototype.messageDetailOpen() && prototype.selectedMessage() == 0);
    for (int row = 0; row < 11; ++row) prototype.key(UiKey::Down);
    prototype.key(UiKey::Tab);
    assert(prototype.composerFocused() && prototype.selectedMessage() == 11);
    prototype.key(UiKey::Back);
    prototype.key(UiKey::Back);
    prototype.key(UiKey::Down);
    prototype.key(UiKey::Enter);
    prototype.key(UiKey::Tab);
    prototype.text('b');
    prototype.key(UiKey::Back);
    prototype.key(UiKey::Back); // leave the editor, then the conversation
    prototype.key(UiKey::Up);
    prototype.key(UiKey::Enter);
    prototype.key(UiKey::Tab);
    assert(prototype.draft() == "fxzc\nsecond line\nthird line");
  }
  {
    FakeTransport history_io;
    CompanionTools history_client(history_io);
    CompanionUi history_ui(history_client, persistent_channels, history_dir, identity_a);
    history_io.incoming = {{0x83}, queueMessage(0, 1001, "same text"), {10}};
    history_ui.pollCompanion(1);
    assert(history_ui.messages().size() == 1 && history_ui.unreadCount(0) == 1);
  }

  // Drafts survive leaving and reopening a channel inside one app session,
  // and are isolated by channel identity.
  {
    FakeTransport draft_io;
    CompanionTools draft_client(draft_io);
    std::vector<Channel> draft_channels{{0, "One", std::vector<uint8_t>(16, 1)},
                                        {1, "Two", std::vector<uint8_t>(16, 2)}};
    const std::string draft_state = out + "/session-drafts";
    std::filesystem::remove_all(draft_state);
    CompanionUi draft_ui(draft_client, draft_channels, draft_state, identity_a);
    draft_ui.key(UiKey::Enter); // channel 0
    draft_ui.key(UiKey::Tab);
    for (char c : std::string("first draft")) draft_ui.text(static_cast<uint32_t>(c));
    draft_ui.key(UiKey::Back);
    assert(!draft_ui.composerFocused() && draft_ui.draft() == "first draft");
    draft_ui.key(UiKey::Tab);
    assert(draft_ui.composerFocused() && draft_ui.draft() == "first draft");
    draft_ui.key(UiKey::Back);
    draft_ui.key(UiKey::Back); // leave the conversation
    draft_ui.key(UiKey::Down);
    draft_ui.key(UiKey::Enter); // channel 1
    assert(draft_ui.draft().empty());
    draft_ui.key(UiKey::Tab);
    for (char c : std::string("second")) draft_ui.text(static_cast<uint32_t>(c));
    draft_ui.key(UiKey::Back);
    draft_ui.key(UiKey::Back);
    draft_ui.key(UiKey::Up);
    draft_ui.key(UiKey::Enter);
    assert(draft_ui.draft() == "first draft");
    draft_ui.key(UiKey::Back);
    draft_ui.key(UiKey::Down);
    draft_ui.key(UiKey::Enter);
    assert(draft_ui.draft() == "second");
  }
  {
    FakeTransport draft_io;
    CompanionTools draft_client(draft_io);
    std::vector<Channel> draft_channels{{0, "One", std::vector<uint8_t>(16, 1)},
                                        {1, "Two", std::vector<uint8_t>(16, 2)}};
    std::filesystem::remove_all(out + "/session-drafts");
    CompanionUi fresh_launch(draft_client, draft_channels, out + "/session-drafts", identity_a);
    fresh_launch.key(UiKey::Enter);
    assert(fresh_launch.draft().empty());
    fresh_launch.key(UiKey::Back);
    fresh_launch.key(UiKey::Down);
    fresh_launch.key(UiKey::Enter);
    assert(fresh_launch.draft().empty());
  }
  {
    FakeTransport history_io;
    CompanionTools history_client(history_io);
    CompanionUi history_ui(history_client, persistent_channels, history_dir, identity_a);
    assert(history_ui.messages().size() == 1 && history_ui.unreadCount(0) == 1);
    history_io.incoming = {{0x83}, queueMessage(0, 1002, "same text"), {10}};
    history_ui.pollCompanion(1); // after a new client connection
    assert(history_ui.messages().size() == 2 && history_ui.unreadCount(0) == 2);
    assert(history_ui.messages()[0].text == history_ui.messages()[1].text);
    assert(history_ui.messages()[0].timestamp != history_ui.messages()[1].timestamp);
    history_ui.key(UiKey::Enter); // open the channel
    history_ui.key(UiKey::Tab); // compose while preserving reading position
    for (char c : std::string("accepted")) history_ui.text(static_cast<uint32_t>(c));
    history_io.incoming.push_back({0}); // official RESP_CODE_OK
    history_ui.key(UiKey::Send);
    assert(history_ui.messages().size() == 3 && history_ui.messages().back().state == "Accepted");
    assert(!history_ui.composerFocused());
    history_ui.key(UiKey::Tab);
    for (char c : std::string("draft")) history_ui.text(static_cast<uint32_t>(c));
  }
  {
    // Existing v2 Public snapshot compatibility: the same full identity,
    // slot, name, and secret fingerprint must still load its records. The
    // legacy draft field is intentionally ignored on a fresh GUI launch.
    const std::string public_dir = out + "/existing-public-v2";
    std::filesystem::remove_all(public_dir);
    std::vector<Channel> channels_for_store{{0, "Public", std::vector<uint8_t>(16, 0x31)},
                                            {1, "#bot", std::vector<uint8_t>(16, 0x42)}};
    ChannelHistoryStore store(public_dir);
    ChannelHistory old_snapshot;
    old_snapshot.unread = 3;
    old_snapshot.draft = "must not return after fresh launch";
    old_snapshot.messages = {{101, false, "", "Public retained one"},
                             {102, true, "Accepted", "Public retained two"},
                             {103, false, "", "Public retained three"}};
    const auto public_fingerprint = channelSecretFingerprint(channels_for_store[0].secret.data(),
                                                              channels_for_store[0].secret.size());
    std::string error;
    assert(store.save(identity_a, 0, "Public", public_fingerprint, old_snapshot, error));
    FakeTransport old_io;
    CompanionTools old_client(old_io);
    CompanionUi old_public(old_client, channels_for_store, public_dir, identity_a);
    assert(old_public.messages().size() == 3);
    assert(old_public.messages()[0].text == "Public retained one");
    assert(old_public.messages()[2].text == "Public retained three");
    assert(old_public.unreadCount(0) == 3 && old_public.draft().empty());
    old_public.key(UiKey::Enter); // reading the legacy channel must not erase its stored draft
    ChannelHistory still_preserved;
    bool still_matched = false;
    const auto old_fingerprint = channelSecretFingerprint(channels_for_store[0].secret.data(),
                                                           channels_for_store[0].secret.size());
    assert(store.load(identity_a, 0, "Public", old_fingerprint, still_preserved,
                      still_matched, error));
    assert(still_matched && still_preserved.draft == old_snapshot.draft &&
           still_preserved.messages.size() == old_snapshot.messages.size());
  }
  {
    const std::string multi_dir = out + "/multi-channel-history";
    std::filesystem::remove_all(multi_dir);
    std::vector<Channel> channels_for_store{{0, "Public", std::vector<uint8_t>(16, 0x31)},
                                            {1, "#bot", std::vector<uint8_t>(16, 0x42)}};
    {
      FakeTransport multi_io;
      CompanionTools multi_client(multi_io);
      CompanionUi multi(multi_client, channels_for_store, multi_dir, identity_a);
      multi_io.incoming = {{0x83}, queueMessage(0, 4001, "Public one"),
                           queueMessage(1, 4002, "Bot one"), {10}};
      multi.pollCompanion(1);
      assert(multi.unreadCount(0) == 1 && multi.unreadCount(1) == 1);
      multi.key(UiKey::Enter); // Public, then return without clearing #bot
      assert(multi.messages().size() == 1 && multi.messages()[0].text == "Public one");
      multi.key(UiKey::Back);
      multi.key(UiKey::Down);
      multi.key(UiKey::Enter); // #bot
      assert(multi.messages().size() == 1 && multi.messages()[0].text == "Bot one");
      multi.key(UiKey::Back);
      multi_io.incoming = {{0x83}, queueMessage(0, 4003, "Public two"),
                           queueMessage(1, 4004, "Bot two"), {10}};
      multi.pollCompanion(1);
      assert(multi.unreadCount(0) == 1 && multi.unreadCount(1) == 1);
    }
    {
      FakeTransport multi_io;
      CompanionTools multi_client(multi_io);
      CompanionUi restarted(multi_client, channels_for_store, multi_dir, identity_a);
      assert(restarted.unreadCount(0) == 1 && restarted.unreadCount(1) == 1);
      assert(restarted.messages().size() == 2);
      assert(restarted.messages()[0].text == "Public one" && restarted.messages()[1].text == "Public two");
      assert(restarted.draft().empty());
      restarted.key(UiKey::Enter);
      restarted.key(UiKey::Back);
      restarted.key(UiKey::Down);
      restarted.key(UiKey::Enter);
      assert(restarted.messages().size() == 2);
      assert(restarted.messages()[0].text == "Bot one" && restarted.messages()[1].text == "Bot two");
      assert(restarted.draft().empty());

      auto changed = channels_for_store;
      changed[1].secret[0] ^= 0x80;
      restarted.setChannels(changed);
      assert(restarted.messages().empty() && restarted.unreadCount(1) == 0);
      restarted.setChannels(channels_for_store);
      assert(restarted.messages().size() == 2 && restarted.messages()[0].text == "Bot one");
    }
  }
  {
    // The Companion queue is populated while the GUI is absent. On launch,
    // an explicit startup sync must consume both channel messages without any
    // PUSH_CODE_MSG_WAITING notification arriving after the UI was created.
    const std::string startup_dir = out + "/startup-queue-sync";
    std::filesystem::remove_all(startup_dir);
    std::vector<Channel> startup_channels{{0, "Public", std::vector<uint8_t>(16, 0x61)},
                                          {1, "#bot", std::vector<uint8_t>(16, 0x62)}};
    {
      FakeTransport startup_io;
      startup_io.incoming = {queueMessage(0, 4101, "queued Public while GUI closed"), {0x83},
                             queueMessage(1, 4102, "queued bot while GUI closed"), {10}, {10}};
      CompanionTools startup_client(startup_io);
      CompanionUi startup_ui(startup_client, startup_channels, startup_dir, identity_a);
      assert(startup_ui.messages().empty());
      startup_ui.syncQueuedMessages();
      assert(startup_ui.messages().size() == 1);
      assert(startup_ui.messages()[0].text == "queued Public while GUI closed");
      assert(startup_ui.unreadCount(0) == 1 && startup_ui.unreadCount(1) == 1);
      assert(startup_io.outgoing.size() == 3);
      for (const auto& command : startup_io.outgoing) assert(command == std::vector<uint8_t>({10}));
      startup_ui.pollCompanion(0); // interleaved startup push triggers only a serialized empty read
      assert(startup_ui.messages().size() == 1);
      assert(startup_ui.unreadCount(0) == 1 && startup_ui.unreadCount(1) == 1);
      assert(startup_io.outgoing.size() == 4 && startup_io.outgoing.back() == std::vector<uint8_t>({10}));
    }
    {
      FakeTransport startup_io;
      CompanionTools startup_client(startup_io);
      CompanionUi restored(startup_client, startup_channels, startup_dir, identity_a);
      assert(restored.messages().size() == 1 && restored.messages()[0].text == "queued Public while GUI closed");
      assert(restored.unreadCount(0) == 1 && restored.unreadCount(1) == 1);
      restored.key(UiKey::Enter);
      restored.key(UiKey::Back);
      restored.key(UiKey::Down);
      restored.key(UiKey::Enter);
      assert(restored.messages().size() == 1);
      assert(restored.messages()[0].text == "queued bot while GUI closed");
      assert(restored.unreadCount(1) == 0);
    }
  }
  {
    FakeTransport history_io;
    CompanionTools history_client(history_io);
    CompanionUi history_ui(history_client, persistent_channels, history_dir, identity_a);
    assert(history_ui.messages().size() == 3 && history_ui.unreadCount(0) == 0);
    assert(history_ui.messages()[0].text == "same text" && history_ui.messages()[1].text == "same text");
    assert(history_ui.messages().back().state == "Accepted" && history_ui.draft().empty());
  }
  {
    struct stat file_stat{};
    std::string file;
    for (const auto& entry : std::filesystem::directory_iterator(history_dir))
      if (entry.path().extension() == ".bin") file = entry.path().string();
    assert(!file.empty());
    assert(::stat(file.c_str(), &file_stat) == 0 && (file_stat.st_mode & 0777) == 0600);
    std::ifstream saved(file, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(saved)), std::istreambuf_iterator<char>());
    assert(bytes.find(std::string(16, '\x5a')) == std::string::npos); // channel secret is not persisted
  }
  {
    FakeTransport history_io;
    CompanionTools history_client(history_io);
    auto reconfigured = persistent_channels;
    reconfigured[0].name = "Different channel";
    CompanionUi history_ui(history_client, reconfigured, history_dir, identity_a);
    assert(history_ui.messages().empty() && history_ui.draft().empty());
    history_io.incoming = {{0x83}, queueMessage(0, 2101, "renamed channel"), {10}};
    history_ui.pollCompanion(1);
    assert(history_ui.messages().size() == 1 && history_ui.unreadCount(0) == 1);
  }
  {
    FakeTransport history_io;
    CompanionTools history_client(history_io);
    auto renamed = persistent_channels;
    renamed[0].name = "Different channel";
    CompanionUi history_ui(history_client, renamed, history_dir, identity_a);
    assert(history_ui.messages().size() == 1 && history_ui.messages()[0].text == "renamed channel");
  }
  {
    FakeTransport history_io;
    CompanionTools history_client(history_io);
    auto reconfigured = persistent_channels;
    reconfigured[0].secret[0] ^= 0xff;
    CompanionUi history_ui(history_client, reconfigured, history_dir, identity_a);
    assert(history_ui.messages().empty() && history_ui.draft().empty());
    history_io.incoming = {{0x83}, queueMessage(0, 2201, "new channel secret"), {10}};
    history_ui.pollCompanion(1);
    assert(history_ui.messages().size() == 1 && history_ui.unreadCount(0) == 1);
  }
  {
    FakeTransport history_io;
    CompanionTools history_client(history_io);
    CompanionUi history_ui(history_client, persistent_channels, history_dir, identity_b);
    assert(history_ui.messages().empty() && history_ui.unreadCount(0) == 0 && history_ui.draft().empty());
    history_io.incoming = {{0x83}, queueMessage(0, 2001, "identity B"), {10}};
    history_ui.pollCompanion(1);
    assert(history_ui.unreadCount(0) == 1 && history_ui.messages().size() == 1);
  }
  {
    FakeTransport history_io;
    CompanionTools history_client(history_io);
    CompanionUi history_ui(history_client, persistent_channels, history_dir, identity_a);
    assert(history_ui.messages().size() == 3 && history_ui.unreadCount(0) == 0 && history_ui.draft().empty());
  }
  {
    const std::string unverified_dir = out + "/unverified-history";
    std::filesystem::remove_all(unverified_dir);
    FakeTransport history_io;
    CompanionTools history_client(history_io);
    CompanionUi history_ui(history_client, persistent_channels, unverified_dir);
    history_io.incoming = {{0x83}, queueMessage(0, 3001, "memory until verified"), {10}};
    history_ui.pollCompanion(1);
    assert(history_ui.messages().size() == 1 && history_ui.unreadCount(0) == 1);
    assert(!std::filesystem::exists(unverified_dir));
    assert(history_ui.setCompanionPublicKey(identity_a));
    assert(history_ui.messages().size() == 1 && history_ui.unreadCount(0) == 1);
    assert(std::filesystem::exists(unverified_dir));
  }
  {
    const std::string dm_dir = out + "/direct-history-flow";
    std::filesystem::remove_all(dm_dir);
    std::vector<uint8_t> remote_key(32, 0x71);
    remote_key[0] = 0x38; remote_key[1] = 0xc0;
    Contact chat; chat.name = "Wąska 🚶"; chat.public_key = hex(remote_key.data(), remote_key.size()); chat.type = 1;
    Contact other; other.name = "Repeater"; other.public_key = std::string(64, 'a'); other.type = 0;
    uint32_t sent_time = 0;
    constexpr uint32_t ack_code = 0x12345678;
    {
      FakeTransport dm_io;
      dm_io.on_send = [&](const std::vector<uint8_t>& command) {
        if (!command.empty() && command[0] == 2) {
          std::vector<uint8_t> response{6, 0};
          for (int i = 0; i < 4; ++i) response.push_back(static_cast<uint8_t>(ack_code >> (i * 8)));
          const uint32_t timeout = 10000;
          for (int i = 0; i < 4; ++i) response.push_back(static_cast<uint8_t>(timeout >> (i * 8)));
          dm_io.incoming.push_back(std::move(response));
        }
      };
      CompanionTools dm_client(dm_io);
      std::vector<Channel> dm_channels{{0, "Public", std::vector<uint8_t>(16, 0x29)}};
      CompanionUi dm_ui(dm_client, dm_channels, dm_dir, identity_a);
      dm_ui.setContacts({chat, other});
      dm_ui.key(UiKey::Right); // Z/C section navigation: C opens Contacts.
      assert(dm_ui.screen() == UiScreen::Contacts);
      dm_ui.key(UiKey::Down); // Wąska 🚶 follows Repeater alphabetically.
      assert(saveSimulatorScreenshot(out + "/direct-contacts-320x170.ppm"));
      dm_ui.key(UiKey::Up);
      dm_ui.key(UiKey::Enter); // non-Chat contact cannot enter the DM flow
      assert(dm_ui.screen() == UiScreen::Contacts);
      dm_ui.key(UiKey::Up);
      dm_ui.key(UiKey::Enter);
      assert(dm_ui.screen() == UiScreen::Conversation && dm_ui.messages().empty());
      dm_ui.key(UiKey::Tab);
      for (char c : std::string("Hello")) dm_ui.text(static_cast<uint32_t>(c));
      dm_ui.key(UiKey::Enter);
      for (char c : std::string("there")) dm_ui.text(static_cast<uint32_t>(c));
      assert(dm_ui.draft() == "Hello\nthere");
      sent_time = static_cast<uint32_t>(std::time(nullptr));
      assert(EvdevKeyboard::keyEvent(KEY_ENTER, 1, true, true, dm_ui));
      assert(dm_ui.messages().size() == 1 && dm_ui.messages()[0].text == "Hello\nthere");
      assert(dm_ui.messages()[0].state == "Accepted");
      assert(dm_ui.messages()[0].timestamp >= sent_time &&
             dm_ui.messages()[0].timestamp <= sent_time + 1);
      assert(!dm_ui.messages()[0].state.empty() && dm_ui.messages()[0].state != "Delivered");
      assert(!dm_ui.composerFocused());
      const auto& send_command = dm_io.outgoing.back();
      assert(send_command.size() == 13 + std::string("Hello\nthere").size());
      assert(send_command[0] == 2 && send_command[1] == 0 && send_command[2] == 0);
      assert(std::equal(remote_key.begin(), remote_key.begin() + 6, send_command.begin() + 7));
      assert(std::string(send_command.begin() + 13, send_command.end()) == "Hello\nthere");

      // A different ACK must not confirm this message.
      std::vector<uint8_t> wrong_ack{0x82};
      const uint32_t wrong_code = ack_code + 1;
      for (int i = 0; i < 4; ++i) wrong_ack.push_back(static_cast<uint8_t>(wrong_code >> (i * 8)));
      wrong_ack.insert(wrong_ack.end(), {35, 0, 0, 0});
      dm_io.incoming.push_back(std::move(wrong_ack));
      dm_ui.pollCompanion(1);
      assert(dm_ui.messages()[0].state == "Accepted");

      // Only an ACK with the exact code returned for this DM confirms delivery.
      std::vector<uint8_t> ack{0x82};
      for (int i = 0; i < 4; ++i) ack.push_back(static_cast<uint8_t>(ack_code >> (i * 8)));
      ack.insert(ack.end(), {35, 0, 0, 0});
      dm_io.incoming.push_back(std::move(ack));
      dm_ui.pollCompanion(1);
    assert(dm_ui.messages()[0].state == "Delivered");
    assert(saveSimulatorScreenshot(out + "/dm-delivered-indicator-320x170.ppm"));

      const uint32_t sender_time = sent_time - 90;
      dm_io.incoming = {{0x83}, directQueueFrame(remote_key, sender_time,
          "I will meet you at the north entrance around 18:30; bring the map."), {10}};
      dm_ui.pollCompanion(1);
      assert(dm_ui.messages().size() == 2);
      assert(dm_ui.messages()[1].text ==
          "I will meet you at the north entrance around 18:30; bring the map." &&
          !dm_ui.messages()[1].outgoing);
      assert(dm_ui.messages()[1].timestamp == sender_time);
      assert(dm_ui.messages()[1].received_timestamp >= sender_time);
      assert(dm_ui.messages()[0].state == "Delivered");
      dm_ui.key(UiKey::Home);
      dm_ui.key(UiKey::Enter);
      assert(dm_ui.messageDetailOpen());
      std::this_thread::sleep_for(std::chrono::milliseconds(3050));
      dm_ui.pollCompanion(0);
      assert(saveSimulatorScreenshot(out + "/dm-delivered-detail-indicator-320x170.ppm"));
      dm_ui.key(UiKey::Back);
      dm_ui.key(UiKey::Down); // restore the latest-message reading position
      assert(saveSimulatorScreenshot(out + "/direct-conversation-320x170.ppm"));
      dm_ui.key(UiKey::Enter);
      assert(dm_ui.messageDetailOpen());
      std::this_thread::sleep_for(std::chrono::milliseconds(3050));
      dm_ui.pollCompanion(0);
      assert(!dm_ui.detailHintVisible());
      assert(saveSimulatorScreenshot(out + "/direct-detail-320x170.ppm"));
      dm_ui.key(UiKey::Back);
      dm_ui.key(UiKey::Down);
      dm_ui.key(UiKey::Enter);
      assert(dm_ui.messageDetailOpen());
      std::this_thread::sleep_for(std::chrono::milliseconds(3050));
      dm_ui.pollCompanion(0);
      assert(!dm_ui.detailHintVisible());
      assert(saveSimulatorScreenshot(out + "/direct-detail-received-320x170.ppm"));
      dm_ui.key(UiKey::Back);

      dm_ui.key(UiKey::Back); // return to Contacts
      assert(dm_ui.screen() == UiScreen::Contacts);
      dm_ui.key(UiKey::Enter);
      assert(dm_ui.messages().size() == 2 && dm_ui.messages()[0].state == "Delivered");
    }
    {
      FakeTransport editor_io;
      editor_io.on_send = [&](const std::vector<uint8_t>& command) {
        if (!command.empty() && command[0] == 2) {
          std::vector<uint8_t> response{6, 0};
          const uint32_t ack_code = 0x55667788;
          for (int i = 0; i < 4; ++i) response.push_back(static_cast<uint8_t>(ack_code >> (8 * i)));
          const uint32_t timeout = 10000;
          for (int i = 0; i < 4; ++i) response.push_back(static_cast<uint8_t>(timeout >> (8 * i)));
          editor_io.incoming.push_back(std::move(response));
        }
      };
      CompanionTools editor_client(editor_io);
      std::vector<Channel> editor_channels{{0, "Public", std::vector<uint8_t>(16, 0x29)}};
    const std::string editor_dir = dm_dir + "-stage3";
    std::filesystem::remove_all(editor_dir);
    CompanionUi editor(editor_client, editor_channels, editor_dir, identity_a);
      editor.setContacts({chat});
      editor.key(UiKey::Right);
      editor.key(UiKey::Enter);
      editor_io.incoming = {{0x83}, directQueueFrame(remote_key, sent_time - 20, "Earlier DM"), {10}};
      editor.pollCompanion(1);
      editor.key(UiKey::Tab);
      for (char c : std::string("DM line one")) editor.text(static_cast<uint32_t>(c));
      editor.key(UiKey::Enter);
      for (char c : std::string("DM line two")) editor.text(static_cast<uint32_t>(c));
      const std::string draft = editor.draft();
      const size_t row_before = editor.selectedMessage();
      const size_t offset_before = editor.messageOffset();
      editor.key(UiKey::Back);
      assert(!editor.composerFocused() && editor.draft() == draft &&
             editor.selectedMessage() == row_before && editor.messageOffset() == offset_before);
      editor.key(UiKey::Tab);
      assert(editor.composerFocused() && editor.draft() == draft);
      editor_io.send_enabled = false;
      editor.key(UiKey::Send);
      assert(editor.composerFocused() && editor.draft() == draft);
      editor.key(UiKey::Back);
      assert(!editor.composerFocused() && editor.selectedMessage() == row_before &&
             editor.messageOffset() == offset_before);
      editor.key(UiKey::Tab);
      editor_io.send_enabled = true;
      assert(EvdevKeyboard::keyEvent(KEY_ENTER, 1, true, true, editor));
      assert(!editor.composerFocused() && editor.draft().empty());
      assert(editor.messages().back().text == draft && editor.messages().back().state == "Accepted");
      assert(editor.selectedMessage() == editor.messages().size() - 1 &&
             editor.selectedMessage() >= editor.messageOffset() &&
             editor.selectedMessage() < editor.messageOffset() + 4);
      assert(editor_io.outgoing.back()[0] == 2 &&
             std::string(editor_io.outgoing.back().begin() + 13, editor_io.outgoing.back().end()) == draft);
    }
    {
      FakeTransport dm_io;
      CompanionTools dm_client(dm_io);
      std::vector<Channel> dm_channels{{0, "Public", std::vector<uint8_t>(16, 0x29)}};
      CompanionUi restarted(dm_client, dm_channels, dm_dir, identity_a);
      restarted.setContacts({chat});
      restarted.key(UiKey::Right);
      restarted.key(UiKey::Enter);
      assert(restarted.messages().size() == 2);
      assert(restarted.messages()[0].text == "Hello\nthere");
      assert(restarted.messages()[0].timestamp == sent_time);
      assert(restarted.messages()[0].state == "Delivered");
      assert(restarted.messages()[1].timestamp == sent_time - 90);
      assert(restarted.messages()[1].received_timestamp >= restarted.messages()[1].timestamp);
    }
    {
      FakeTransport other_local_io;
      CompanionTools other_local_client(other_local_io);
      std::vector<Channel> dm_channels{{0, "Public", std::vector<uint8_t>(16, 0x29)}};
      CompanionUi other_local(other_local_client, dm_channels, dm_dir, identity_b);
      other_local.setContacts({chat});
      other_local.key(UiKey::Right);
      other_local.key(UiKey::Enter);
      assert(other_local.messages().empty());
    }
    {
      std::vector<uint8_t> different_remote = remote_key;
      different_remote[31] ^= 0x22;
      Contact other_chat = chat;
      other_chat.public_key = hex(different_remote.data(), different_remote.size());
      FakeTransport other_remote_io;
      CompanionTools other_remote_client(other_remote_io);
      std::vector<Channel> dm_channels{{0, "Public", std::vector<uint8_t>(16, 0x29)}};
      CompanionUi other_remote(other_remote_client, dm_channels, dm_dir, identity_a);
      other_remote.setContacts({other_chat});
      other_remote.key(UiKey::Right);
      other_remote.key(UiKey::Enter);
      assert(other_remote.messages().empty());
    }
    {
      // A six-byte sender prefix shared by two saved Chat identities is not
      // enough to choose either thread.
      std::vector<uint8_t> duplicate_key = remote_key;
      duplicate_key[31] ^= 0x44;
      Contact duplicate = chat;
      duplicate.name = "Same prefix";
      duplicate.public_key = hex(duplicate_key.data(), duplicate_key.size());
      FakeTransport ambiguous_io;
      CompanionTools ambiguous_client(ambiguous_io);
      std::vector<Channel> dm_channels{{0, "Public", std::vector<uint8_t>(16, 0x29)}};
      CompanionUi ambiguous(ambiguous_client, dm_channels, out + "/ambiguous-direct", identity_b);
      ambiguous.setContacts({chat, duplicate});
      ambiguous.key(UiKey::Right);
      ambiguous_io.incoming = {{0x83}, directQueueFrame(remote_key, 5000, "Do not guess"), {10}};
      ambiguous.pollCompanion(1);
      assert(ambiguous.status() == "Direct message sender prefix is ambiguous");
      ambiguous.key(UiKey::Enter);
      assert(ambiguous.messages().empty());
      ambiguous.key(UiKey::Back);
      ambiguous.key(UiKey::Down);
      ambiguous.key(UiKey::Enter);
      assert(ambiguous.messages().empty());
    }
  }

  // Display sleep uses the documented brightness sysfs interface, persists
  // the selected timeout, wakes on input or an incoming message, and consumes
  // every key in the wake gesture through its release.
  {
    const std::string brightness_path = out + "/fake-backlight-brightness";
    const std::string timeout_path = out + "/display-settings/display-sleep-seconds";
    std::filesystem::remove_all(out + "/display-settings");
    { std::ofstream brightness(brightness_path); brightness << "42\n"; }
    DisplaySleepControl sleep(brightness_path, timeout_path);
    std::string setting_error;
    assert(sleep.initialize(setting_error));
    assert(sleep.timeoutSeconds() == DisplaySleepControl::kDefaultTimeoutSeconds);
    assert(sleep.setTimeoutSeconds(10, setting_error));
    DisplaySleepControl restored(brightness_path, timeout_path);
    assert(restored.initialize(setting_error) && restored.timeoutSeconds() == 10);

    FakeTransport sleep_io;
    CompanionTools sleep_client(sleep_io);
    std::filesystem::remove_all(out + "/sleep-ui");
    CompanionUi sleep_ui(sleep_client, {{0, "Public"}}, out + "/sleep-ui", identity_a);
    sleep_ui.key(UiKey::Enter);
    sleep_ui.key(UiKey::Tab);
    sleep_ui.text('d');
    sleep_ui.setIncomingMessageActivityCallback([&sleep](const char*) { sleep.activity(); });
    const auto start = DisplaySleepControl::Clock::now();
    sleep.activity(start);
    assert(!sleep.poll(start + std::chrono::seconds(9)));
    assert(sleep.poll(start + std::chrono::seconds(10)));
    assert(sleep.sleeping());
    { std::ifstream brightness(brightness_path); int value = -1; brightness >> value; assert(value == 0); }

    // Status polling, reconnect handoff, and reloading the current history do
    // not call the wake path; the timer remains asleep until key/message input.
    sleep_ui.setServiceState("Running", true, true, false, true);
    sleep_ui.setStatus("TCP disconnected; reconnecting");
    sleep_ui.setChannels({{0, "Public"}});
    sleep_ui.setContacts({});
    sleep_ui.setStatus("TCP connected");
    assert(sleep.sleeping());

    const size_t selected_before_wake = sleep_ui.selectedMessage();
    const size_t writes_before_wake = sleep_io.outgoing.size();
    EvdevKeyboard sleep_keyboard;
    // Shift is the first key in a Shift+Enter wake chord. The chord, including
    // repeats and releases, must not submit the draft or change focus.
    assert(sleep_keyboard.dispatchKeyEvent(KEY_LEFTSHIFT, 1, true, true, sleep_ui, false, &sleep));
    assert(!sleep.sleeping());
    assert(sleep_keyboard.dispatchKeyEvent(KEY_ENTER, 1, true, true, sleep_ui, false, &sleep));
    assert(sleep_keyboard.dispatchKeyEvent(KEY_ENTER, 2, true, true, sleep_ui, false, &sleep));
    assert(sleep_keyboard.dispatchKeyEvent(KEY_ENTER, 0, true, true, sleep_ui, false, &sleep));
    assert(sleep_keyboard.dispatchKeyEvent(KEY_LEFTSHIFT, 0, false, true, sleep_ui, false, &sleep));
    assert(sleep_ui.composerFocused() && sleep_ui.draft() == "d");
    assert(sleep_io.outgoing.size() == writes_before_wake);
    { std::ifstream brightness(brightness_path); int value = -1; brightness >> value; assert(value == 42); }

    // A queued channel message wakes the display and preserves the current
    // conversation/editor state; it also restarts the idle timer while awake.
    sleep.activity();
    const auto before_message_sleep = DisplaySleepControl::Clock::now();
    assert(sleep.poll(before_message_sleep + std::chrono::seconds(10)));
    sleep_io.incoming = {queueMessage(0, 5100, "wake from message"), {10}};
    sleep_ui.syncQueuedMessages();
    assert(!sleep.sleeping() && sleep_ui.messages().size() == 1);
    assert(sleep_ui.composerFocused() && sleep_ui.draft() == "d");
    const auto after_message = DisplaySleepControl::Clock::now();
    assert(!sleep.poll(after_message + std::chrono::seconds(9)));
    assert(sleep.poll(after_message + std::chrono::seconds(10)));

    // A wake-key press/repeat/release is entirely swallowed; a later, separate
    // key press is delivered normally once the gesture has ended.
    const size_t selection_before = sleep_ui.selectedMessage();
    assert(sleep_keyboard.dispatchKeyEvent(KEY_X, 1, false, true, sleep_ui, false, &sleep));
    assert(sleep_keyboard.dispatchKeyEvent(KEY_X, 2, false, true, sleep_ui, false, &sleep));
    assert(sleep_keyboard.dispatchKeyEvent(KEY_X, 0, false, true, sleep_ui, false, &sleep));
    assert(sleep_ui.selectedMessage() == selection_before);
    assert(sleep_keyboard.dispatchKeyEvent(KEY_ESC, 1, false, true, sleep_ui, false, &sleep));
    assert(sleep_keyboard.dispatchKeyEvent(KEY_ESC, 0, false, false, sleep_ui, false, &sleep));
    assert(!sleep_ui.composerFocused());

    std::vector<uint8_t> sleep_peer_key(32, 0x6b);
    Contact sleep_peer;
    sleep_peer.name = "SleepPeer";
    sleep_peer.type = 1;
    sleep_peer.public_key = hex(sleep_peer_key.data(), sleep_peer_key.size());
    FakeTransport dm_sleep_io;
    CompanionTools dm_sleep_client(dm_sleep_io);
    std::filesystem::remove_all(out + "/sleep-dm-ui");
    CompanionUi dm_sleep_ui(dm_sleep_client, {{0, "Public"}}, out + "/sleep-dm-ui", identity_a);
    dm_sleep_ui.setContacts({sleep_peer});
    dm_sleep_ui.key(UiKey::Right);
    dm_sleep_ui.key(UiKey::Enter);
    dm_sleep_ui.setIncomingMessageActivityCallback([&sleep](const char*) { sleep.activity(); });
    sleep.setTimeoutSeconds(10, setting_error);
    const auto dm_sleep_start = DisplaySleepControl::Clock::now();
    sleep.activity(dm_sleep_start);
    assert(sleep.poll(dm_sleep_start + std::chrono::seconds(10)));
    dm_sleep_io.incoming = {{0x83}, directQueueFrame(sleep_peer_key, 5200, "direct wake"), {10}};
    dm_sleep_ui.syncQueuedMessages();
    assert(!sleep.sleeping() && dm_sleep_ui.messages().size() == 1);
    assert(dm_sleep_ui.messages()[0].text == "direct wake");

    // External backlight changes are an optional diagnostic path, not normal
    // AppLaunch behavior: AppLaunch suspends its DarkTime timer while this app
    // owns the display. Run this probe only when explicitly requested.
    uint32_t expected_final_brightness = 42;
    const char* diagnostics = std::getenv("MESHCORE_DISPLAY_DIAG");
    if (diagnostics && std::string(diagnostics) == "1") {
      assert(sleep.setTimeoutSeconds(10, setting_error));
      const auto external_start = DisplaySleepControl::Clock::now();
      sleep.activity(external_start);
      assert(sleep.poll(external_start + std::chrono::seconds(10)));
      { std::ofstream brightness(brightness_path, std::ios::trunc); brightness << "24\n"; }
      assert(sleep.poll(external_start + std::chrono::seconds(10) + std::chrono::milliseconds(250)));
      assert(!sleep.sleeping());
      { std::ifstream brightness(brightness_path); int value = -1; brightness >> value; assert(value == 24); }
      expected_final_brightness = 24;
    }

    assert(sleep.setTimeoutSeconds(0, setting_error));
    const auto off_time = DisplaySleepControl::Clock::now();
    assert(!sleep.poll(off_time + std::chrono::hours(1)));
    DisplaySleepControl off_restore(brightness_path, timeout_path);
    assert(off_restore.initialize(setting_error) && off_restore.timeoutSeconds() == 0);
    assert(sleep.restoreForExit());
    {
      std::ifstream brightness(brightness_path);
      int value = -1;
      brightness >> value;
      assert(value == expected_final_brightness);
    }
  }

  // Contacts action menu and the read-only Saved Advert route view.
  {
    FakeTransport route_io;
    CompanionTools route_client(route_io);
    std::vector<uint8_t> route_key(32, 0x5a);
    Contact chat;
    chat.name = "Waska Walk";
    chat.type = 1;
    chat.public_key = hex(route_key.data(), route_key.size());
    Contact repeater = chat;
    repeater.name = "Relay";
    repeater.type = 2;
    std::filesystem::remove_all(out + "/route-ui-state");
    CompanionUi route_ui(route_client, {{0, "Public"}}, out + "/route-ui-state", identity_a);
    route_ui.setContacts({chat, repeater, chat, repeater, chat, repeater});
    route_ui.key(UiKey::Right);
    assert(route_ui.screen() == UiScreen::Contacts);
    assert(saveSimulatorScreenshot(out + "/contacts-actions-list-320x170.ppm"));

    // Alphabetical ordering places Relay before Waska; Enter still opens the
    // Chat contact's direct conversation.
    for (int i = 0; i < 3; ++i)
      assert(EvdevKeyboard::keyEvent(KEY_X, 1, false, false, route_ui));
    assert(route_ui.selectedContact() == 3);
    assert(EvdevKeyboard::keyEvent(KEY_ENTER, 1, false, false, route_ui));
    assert(route_ui.screen() == UiScreen::Conversation);
    route_ui.key(UiKey::Back);
    assert(route_ui.screen() == UiScreen::Contacts && route_ui.selectedContact() == 3);

    assert(EvdevKeyboard::keyEvent(KEY_X, 1, false, false, route_ui));
    assert(route_ui.selectedContact() == 4 && route_ui.contactOffset() == 1);
    assert(EvdevKeyboard::keyEvent(KEY_A, 1, false, false, route_ui));
    assert(route_ui.screen() == UiScreen::ContactActions);
    assert(saveSimulatorScreenshot(out + "/contacts-actions-320x170.ppm"));
    assert(EvdevKeyboard::keyEvent(KEY_X, 1, false, false, route_ui));
    assert(route_ui.contactActionSelection() == 1);
    route_ui.key(UiKey::Enter);
    assert(route_ui.screen() == UiScreen::Contacts && route_ui.selectedContact() == 4 &&
           route_ui.contactOffset() == 1);

    auto run_width = [&](uint8_t width, size_t hops, const std::string& screenshot) {
      const uint8_t encoded = static_cast<uint8_t>(((width - 1) << 6) | hops);
      std::vector<uint8_t> response{22, 0x78, 0x56, 0x34, 0x12, encoded};
      for (size_t i = 0; i < hops * width; ++i)
        response.push_back(static_cast<uint8_t>(0x20 + i));
      route_io.incoming.push_back(std::move(response));
      assert(EvdevKeyboard::keyEvent(KEY_A, 1, false, false, route_ui));
      assert(EvdevKeyboard::keyEvent(KEY_ENTER, 1, false, false, route_ui));
      assert(route_ui.screen() == UiScreen::ContactRoute);
      assert(route_ui.savedAdvertPath().hop_id_width == width);
      assert(route_ui.savedAdvertPath().hop_ids.size() == hops);
      assert(route_ui.savedAdvertPath().hop_ids.front().size() == width);
      assert(saveSimulatorScreenshot(out + "/" + screenshot));
      if (width == 3) {
        for (int i = 0; i < 5; ++i)
          assert(EvdevKeyboard::keyEvent(KEY_X, 1, false, false, route_ui));
        assert(route_ui.routeOffset() == 2);
        assert(saveSimulatorScreenshot(out + "/saved-route-3byte-bottom-320x170.ppm"));
        assert(EvdevKeyboard::keyEvent(KEY_F, 1, false, false, route_ui));
        assert(route_ui.routeOffset() == 2);
      }
      route_ui.key(UiKey::Back);
      assert(route_ui.screen() == UiScreen::ContactActions);
      route_ui.key(UiKey::Back);
      assert(route_ui.screen() == UiScreen::Contacts && route_ui.selectedContact() == 4 &&
             route_ui.contactOffset() == 1);
    };
    run_width(1, 2, "saved-route-1byte-320x170.ppm");
    run_width(2, 2, "saved-route-2byte-320x170.ppm");
    run_width(3, 6, "saved-route-3byte-320x170.ppm");
    route_io.incoming.push_back({22, 1, 0, 0, 0, 0});
    assert(EvdevKeyboard::keyEvent(KEY_A, 1, false, false, route_ui));
    assert(EvdevKeyboard::keyEvent(KEY_ENTER, 1, false, false, route_ui));
    assert(route_ui.routeLookup() == AdvertPathLookup::Found && route_ui.savedAdvertPath().hop_ids.empty());
    assert(saveSimulatorScreenshot(out + "/saved-route-direct-320x170.ppm"));
    route_ui.key(UiKey::Back);
    route_ui.key(UiKey::Back);
    assert(EvdevKeyboard::keyEvent(KEY_X, 1, false, false, route_ui));
    route_io.incoming.push_back(err(2));
    assert(EvdevKeyboard::keyEvent(KEY_A, 1, false, false, route_ui));
    route_ui.key(UiKey::Enter);
    assert(route_ui.routeMessage() == "No saved Advert route for this contact");
    assert(saveSimulatorScreenshot(out + "/saved-route-empty-320x170.ppm"));
    route_ui.key(UiKey::Back);
    route_ui.key(UiKey::Back);
    assert(route_ui.screen() == UiScreen::Contacts && route_ui.selectedContact() == 5);

    route_io.incoming.push_back(err(6));
    assert(EvdevKeyboard::keyEvent(KEY_A, 1, false, false, route_ui));
    route_ui.key(UiKey::Enter);
    assert(route_ui.routeMessage().find("error code 6") != std::string::npos);
    assert(saveSimulatorScreenshot(out + "/saved-route-error-320x170.ppm"));
    assert(!route_io.outgoing.empty());
    for (const auto& command : route_io.outgoing)
      assert(command.size() == 34 && command[0] == 42); // no RF command issued
  }

  // Repeater login choices are persisted only after a matching success push,
  // scoped by both full public keys, and flood retry is an explicit path reset.
  {
    FakeTransport io;
    CompanionTools client(io);
    const std::string state = out + "/repeater-login-state";
    std::filesystem::remove_all(state);
    const std::vector<uint8_t> repeater_key(32, 0x55), other_key(32, 0x66);
    Contact repeater; repeater.name = "Relay A"; repeater.type = 2;
    repeater.public_key = hex(repeater_key.data(), repeater_key.size());
    Contact other = repeater; other.name = "Relay B";
    other.public_key = hex(other_key.data(), other_key.size());
    CompanionUi ui(client, {{0, "Public"}}, state, identity_a);
    ui.setContacts({repeater, other});
    RepeaterLoginStore store(state);
    SavedRepeaterLogin saved;
    bool found = false;
    std::string error;
    auto accepted = [&](bool flood, uint32_t timeout) {
      std::vector<uint8_t> response{6, static_cast<uint8_t>(flood), 1, 2, 3, 4};
      for (int i = 0; i < 4; ++i) response.push_back(static_cast<uint8_t>(timeout >> (8 * i)));
      io.incoming.push_back(std::move(response));
    };
    auto success = [&](const std::vector<uint8_t>& key, uint8_t role = 0) {
      std::vector<uint8_t> event{0x85, role};
      event.insert(event.end(), key.begin(), key.begin() + 6);
      io.incoming.push_back(std::move(event));
    };
    auto enterRepeaterLogin = [&] {
      ui.key(UiKey::Actions);
      ui.key(UiKey::Down); // Log in
      ui.key(UiKey::Enter);
    };

    ui.key(UiKey::Right);
    enterRepeaterLogin();
    assert(ui.screen() == UiScreen::RepeaterLogin);
    assert(saveSimulatorScreenshot(out + "/repeater-login-menu-320x170.ppm"));
    success(repeater_key); // stale same-repeater push before command acceptance
    accepted(true, 1);
    ui.key(UiKey::Enter); // Empty preset
    assert(io.outgoing.back().size() == 34 && io.outgoing.back()[0] == 26 && io.outgoing.back().back() == 0);
    assert(store.load(identity_a, repeater_key, saved, found, error) && !found);
    ui.pollCompanion(0); // stale push cannot confirm this request
    assert(store.load(identity_a, repeater_key, saved, found, error) && !found);
    success(other_key); // a different repeater cannot authorize persistence
    ui.pollCompanion(0);
    assert(store.load(identity_a, repeater_key, saved, found, error) && !found);
    success(repeater_key, 1);
    ui.pollCompanion(0);
    assert(store.load(identity_a, repeater_key, saved, found, error) && found &&
           saved.choice == RepeaterPasswordChoice::Empty);

    ui.key(UiKey::Enter); // return to contact actions
    ui.key(UiKey::Enter); // remembered empty login, one action
    accepted(false, 5000);
    assert(io.outgoing.back()[0] == 26 && io.outgoing.back().size() == 34);
    success(repeater_key);
    for (int i = 0; i < 4; ++i) ui.pollCompanion(0);

    ui.key(UiKey::Enter); // actions
    ui.key(UiKey::Down);
    ui.key(UiKey::Down);
    ui.key(UiKey::Down);  // Change login (Status and Neighbours precede settings)
    ui.key(UiKey::Enter);
    ui.key(UiKey::Down);  // hello
    accepted(false, 5000);
    ui.key(UiKey::Enter);
    assert(std::string(io.outgoing.back().begin() + 33, io.outgoing.back().end() - 1) == "hello");
    success(repeater_key);
    for (int i = 0; i < 4; ++i) ui.pollCompanion(0);
    assert(store.load(identity_a, repeater_key, saved, found, error) && found &&
           saved.choice == RepeaterPasswordChoice::Hello);

    ui.key(UiKey::Enter); // actions, still Change login
    ui.key(UiKey::Enter);
    ui.key(UiKey::Down);
    ui.key(UiKey::Down); // Custom
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RepeaterPassword);
    for (char c : std::string("secret")) ui.text(static_cast<uint32_t>(c));
    assert(ui.singleLineInputLabelFitsForTest());
    assert(saveSimulatorScreenshot(out + "/repeater-login-custom-320x170.ppm"));
    ui.key(UiKey::Tab);
    ui.key(UiKey::Enter); // enable Remember password
    ui.key(UiKey::Tab);
    accepted(false, 5000);
    ui.key(UiKey::Enter);
    assert(std::string(io.outgoing.back().begin() + 33, io.outgoing.back().end() - 1) == "secret");
    assert(store.load(identity_a, repeater_key, saved, found, error) && found &&
           saved.choice == RepeaterPasswordChoice::Hello); // no premature save
    success(repeater_key, 1);
    ui.pollCompanion(0);
    assert(store.load(identity_a, repeater_key, saved, found, error) && found &&
           saved.choice == RepeaterPasswordChoice::Custom && saved.custom_password == "secret");

    ui.key(UiKey::Enter); // actions, Change login remains selected
    ui.key(UiKey::Down);  // Forget login
    ui.key(UiKey::Enter);
    assert(store.load(identity_a, repeater_key, saved, found, error) && !found);
    ui.key(UiKey::Back);
    ui.key(UiKey::Down); // Relay B
    enterRepeaterLogin();
    assert(ui.screen() == UiScreen::RepeaterLogin); // first-use options, no leaked credential
    assert(store.load(identity_a, other_key, saved, found, error) && !found);
    ui.key(UiKey::Down);
    ui.key(UiKey::Down);
    ui.key(UiKey::Enter); // custom entry with Remember off
    for (char c : std::string("temporary")) ui.text(static_cast<uint32_t>(c));
    accepted(false, 5000);
    ui.key(UiKey::Enter);
    assert(io.outgoing.back()[0] == 26 &&
           std::equal(io.outgoing.back().begin() + 1, io.outgoing.back().begin() + 33,
                      other_key.begin()));
    success(other_key);
    for (int i = 0; i < 4; ++i) ui.pollCompanion(0);
    assert(store.load(identity_a, other_key, saved, found, error) && !found);
    ui.key(UiKey::Back); // return to contact actions even if result remains open
    assert(ui.screen() == UiScreen::ContactActions);
    ui.key(UiKey::Back); // options to contact actions
    assert(ui.screen() == UiScreen::Contacts);
    // First persist a successful empty-password preset for Relay B.
    ui.key(UiKey::Actions);
    assert(ui.screen() == UiScreen::ContactActions);
    ui.key(UiKey::Down);
    ui.key(UiKey::Enter); // login options
    assert(ui.screen() == UiScreen::RepeaterLogin);
    accepted(false, 5000);
    ui.key(UiKey::Enter); // Empty password
    assert(io.outgoing.back().size() == 34 && io.outgoing.back()[0] == 26 &&
           std::equal(io.outgoing.back().begin() + 1, io.outgoing.back().begin() + 33,
                      other_key.begin()) && io.outgoing.back().back() == 0);
    success(other_key);
    ui.pollCompanion(0);
    assert(store.load(identity_a, other_key, saved, found, error) && found &&
           saved.choice == RepeaterPasswordChoice::Empty);

    // A local command error during Change login preserves the saved preset.
    ui.key(UiKey::Enter); // actions, Log in remains selected
    ui.key(UiKey::Down);
    ui.key(UiKey::Down);
    ui.key(UiKey::Down); // Change login
    ui.key(UiKey::Enter);
    ui.key(UiKey::Down); // hello
    io.incoming.push_back(err(3));
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RepeaterLogin);
    assert(store.load(identity_a, other_key, saved, found, error) && found &&
           saved.choice == RepeaterPasswordChoice::Empty);
    ui.key(UiKey::Back); // actions, Change login remains selected
    ui.key(UiKey::Up);
    ui.key(UiKey::Up);
    ui.key(UiKey::Up);   // Log in

    // Remembered login times out. No automatic retry or credential mutation.
    accepted(false, 100);
    ui.key(UiKey::Enter); // one-key remembered login
    assert(io.outgoing.back().size() == 34 && io.outgoing.back()[0] == 26 &&
           io.outgoing.back().back() == 0);
    size_t request_count = io.outgoing.size();
    ui.key(UiKey::Back); // actions while the request remains outstanding
    ui.key(UiKey::Down); // Change login
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RepeaterLogin && io.outgoing.size() == request_count);
    std::this_thread::sleep_for(std::chrono::milliseconds(1300));
    ui.pollCompanion(0);
    assert(ui.screen() == UiScreen::LoginTimeoutActions && io.outgoing.size() == request_count);
    assert(store.load(identity_a, other_key, saved, found, error) && found &&
           saved.choice == RepeaterPasswordChoice::Empty);
    assert(saveSimulatorScreenshot(out + "/repeater-login-timeout-320x170.ppm"));

    // Retry uses the same saved empty password and still requires user input.
    accepted(false, 100);
    ui.key(UiKey::Enter); // Retry on the current path
    assert(io.outgoing.back().size() == 34 && io.outgoing.back()[0] == 26 &&
           io.outgoing.back().back() == 0);
    assert(std::equal(io.outgoing.back().begin() + 1, io.outgoing.back().begin() + 33,
                      other_key.begin()));
    request_count = io.outgoing.size();
    std::this_thread::sleep_for(std::chrono::milliseconds(1300));
    ui.pollCompanion(0);
    assert(ui.screen() == UiScreen::LoginTimeoutActions && io.outgoing.size() == request_count);

    // Flood retry clears the saved outgoing path explicitly, then uses empty again.
    assert(io.incoming.empty());
    io.incoming.push_back({0}); // CMD_RESET_PATH accepted
    accepted(true, 100);         // next CMD_SEND_LOGIN accepted via Flood
    ui.key(UiKey::Down); // Retry via Flood - resets route
    ui.key(UiKey::Enter);
    assert(io.outgoing[io.outgoing.size() - 2][0] == 13 && io.outgoing.back()[0] == 26);
    assert(io.outgoing.back().size() == 34 && io.outgoing.back().back() == 0);
    assert(std::equal(io.outgoing.back().begin() + 1, io.outgoing.back().begin() + 33,
                      other_key.begin()));
    std::this_thread::sleep_for(std::chrono::milliseconds(1300));
    ui.pollCompanion(0);
    assert(ui.screen() == UiScreen::LoginTimeoutActions);
    assert(store.load(identity_a, other_key, saved, found, error) && found &&
           saved.choice == RepeaterPasswordChoice::Empty);

    // Change login is explicit. A response after previous timeouts is
    // ambiguous, so it must not replace the saved empty preset with hello.
    ui.key(UiKey::Down);
    ui.key(UiKey::Down);
    ui.key(UiKey::Enter); // Change login in timeout actions
    assert(ui.screen() == UiScreen::RepeaterLogin);
    ui.key(UiKey::Down); // hello (lowercase)
    accepted(false, 5000);
    ui.key(UiKey::Enter);
    assert(std::string(io.outgoing.back().begin() + 33, io.outgoing.back().end() - 1) == "hello");
    assert(std::equal(io.outgoing.back().begin() + 1, io.outgoing.back().begin() + 33,
                      other_key.begin()));
    success(other_key);
    for (int i = 0; i < 4; ++i) ui.pollCompanion(0);
    assert(store.load(identity_a, other_key, saved, found, error) && found &&
           saved.choice == RepeaterPasswordChoice::Empty);

    ui.key(UiKey::Enter); // actions
    assert(ui.screen() == UiScreen::ContactActions);
    for (int i = 0; i < 8 && ui.contactActionSelection() != 6; ++i) ui.key(UiKey::Down);
    assert(ui.contactActionSelection() == 6); // Reset path
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::ResetPathConfirm);
    io.incoming.push_back({0});
    ui.key(UiKey::Enter);
    assert(io.outgoing.back()[0] == 13 && ui.screen() == UiScreen::RepeaterLogin);
    ui.key(UiKey::Enter); // back to actions
    ui.key(UiKey::Up); // from Reset path to Forget login
    ui.key(UiKey::Up); // Change login
    ui.key(UiKey::Up); // Neighbours
    ui.key(UiKey::Up); // Repeater Status
    ui.key(UiKey::Up); // remembered Log in
    accepted(true, 5000);
    ui.key(UiKey::Enter);
    assert(io.outgoing.back()[0] == 26 && io.outgoing.back().size() == 34);
  }

  // The UI labels only the explicit runtime 0x86 push as an unexpected response.
  {
    FakeTransport io;
    CompanionTools client(io);
    const std::string state = out + "/repeater-login-rejected-state";
    std::filesystem::remove_all(state);
    CompanionUi ui(client, {{0, "Public"}}, state, identity_a);
    Contact repeater; repeater.name = "Relay"; repeater.type = 2;
    std::vector<uint8_t> key(32, 0x77);
    repeater.public_key = hex(key.data(), key.size());
    ui.setContacts({repeater});
    ui.key(UiKey::Right);
    ui.key(UiKey::Actions);
    ui.key(UiKey::Down);
    ui.key(UiKey::Enter);
    io.incoming.push_back({6, 1, 0, 0, 0, 0, 0xe8, 0x03, 0, 0});
    ui.key(UiKey::Enter);
    std::vector<uint8_t> fail{0x86, 0};
    fail.insert(fail.end(), key.begin(), key.begin() + 6);
    io.incoming.push_back(std::move(fail));
    for (int i = 0; i < 3; ++i) ui.pollCompanion(0);
    assert(ui.screen() == UiScreen::RepeaterLogin);
    assert(ui.loginStatus() == "Unexpected login response from repeater");
  }

  // Physical F/X and arrow/Z/C navigation works in login options even if a
  // previous screen left the conversation composer focus bit set.
  {
    FakeTransport io;
    CompanionTools client(io);
    const std::string state = out + "/repeater-login-key-navigation-state";
    std::filesystem::remove_all(state);
    CompanionUi ui(client, {{0, "Public"}}, state, identity_a);
    Contact repeater; repeater.name = "Relay"; repeater.type = 2;
    std::vector<uint8_t> key(32, 0x88);
    repeater.public_key = hex(key.data(), key.size());
    ui.setContacts({repeater});
    ui.showComposerForTest(); // simulate stale composer flag from another screen
    ui.key(UiKey::Right); // Contacts
    ui.key(UiKey::Actions);
    ui.key(UiKey::Down); // Log in
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RepeaterLogin && !ui.textEntryFocused());
    uint64_t generation = ui.renderGeneration();
    assert(EvdevKeyboard::keyEvent(KEY_X, 1, false, ui.textEntryFocused(), ui, false));
    assert(ui.loginOptionSelection() == 1);
    assert(ui.renderGeneration() > generation);
    generation = ui.renderGeneration();
    assert(EvdevKeyboard::keyEvent(KEY_F, 1, false, ui.textEntryFocused(), ui, false));
    assert(ui.loginOptionSelection() == 0);
    assert(ui.renderGeneration() > generation);
    assert(EvdevKeyboard::keyEvent(KEY_DOWN, 1, false, ui.textEntryFocused(), ui, false));
    assert(ui.loginOptionSelection() == 1);
    assert(EvdevKeyboard::keyEvent(KEY_UP, 1, false, ui.textEntryFocused(), ui, false));
    assert(ui.loginOptionSelection() == 0);
    assert(EvdevKeyboard::keyEvent(KEY_C, 1, false, ui.textEntryFocused(), ui, false));
    assert(ui.loginOptionSelection() == 1);
    assert(EvdevKeyboard::keyEvent(KEY_Z, 1, false, ui.textEntryFocused(), ui, false));
    assert(ui.loginOptionSelection() == 0);
  }

  // Enter opens repeater tools directly; A remains a shortcut. Chat contacts
  // keep their existing Enter-to-conversation behavior (covered above).
  {
    FakeTransport io;
    CompanionTools client(io);
    const std::string state = out + "/repeater-enter-tools-state";
    std::filesystem::remove_all(state);
    CompanionUi ui(client, {{0, "Public"}}, state, identity_a);
    Contact repeater; repeater.name = "Relay"; repeater.type = 2;
    std::vector<uint8_t> key(32, 0x99);
    repeater.public_key = hex(key.data(), key.size());
    ui.setContacts({repeater});
    ui.key(UiKey::Right);
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::ContactActions);
    ui.key(UiKey::Back);
    assert(ui.screen() == UiScreen::Contacts);
    ui.key(UiKey::Actions);
    assert(ui.screen() == UiScreen::ContactActions);
  }

  // Repeater Status clears each request's snapshot, never shows a previous
  // repeater's fields when login is required, and ignores late replies after
  // selection/session changes.
  {
    FakeTransport io;
    uint32_t status_timeout_ms = 5000;
    bool accept_status = true;
    size_t status_requests = 0;
    io.on_send = [&](const std::vector<uint8_t>& command) {
      if (command.empty() || (command[0] != 26 && command[0] != 27)) return;
      if (command[0] == 27) ++status_requests;
      if (command[0] == 27 && !accept_status) {
        io.incoming.push_back({1, 3});
        return;
      }
      std::vector<uint8_t> response{6, 0, 1, 2, 3, 4};
      const uint32_t timeout = command[0] == 27 ? status_timeout_ms : 5000;
      for (int i = 0; i < 4; ++i) response.push_back(static_cast<uint8_t>(timeout >> (8 * i)));
      io.incoming.push_back(std::move(response));
    };
    CompanionTools client(io);
    const std::string state = out + "/repeater-status-state";
    std::filesystem::remove_all(state);
    CompanionUi ui(client, {{0, "Public"}}, state, identity_a);
    ui.setStatusHeaderForTest({"12:34", 77, false, true});
    Contact repeater; repeater.name = "Status Relay A"; repeater.type = 2;
    std::vector<uint8_t> key(32, 0x5c);
    repeater.public_key = hex(key.data(), key.size());
    Contact repeater_b; repeater_b.name = "Status Relay B"; repeater_b.type = 2;
    std::vector<uint8_t> key_b(32, 0x6d);
    repeater_b.public_key = hex(key_b.data(), key_b.size());
    ui.setContacts({repeater, repeater_b});
    ui.key(UiKey::Right); // Contacts
    ui.key(UiKey::Enter); // repeater tools
    const size_t outgoing_before_unauthenticated_queries = io.outgoing.size();
    ui.key(UiKey::Down); ui.key(UiKey::Down); // Status before logging in.
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RepeaterStatus);
    assert(ui.repeaterStatusMessage() == "status.login_first");
    assert(!ui.repeaterStatusHasData() && !ui.repeaterStatusStale());
    assert(status_requests == 0 && io.outgoing.size() == outgoing_before_unauthenticated_queries);
    ui.key(UiKey::Back);
    ui.key(UiKey::Down); // Neighbours before logging in.
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RepeaterNeighbours);
    assert(ui.repeaterNeighboursMessage() == "status.login_first");
    assert(status_requests == 0 && io.outgoing.size() == outgoing_before_unauthenticated_queries);
    ui.key(UiKey::Back);
    ui.key(UiKey::Up); ui.key(UiKey::Up); // Return to Log in.
    ui.key(UiKey::Enter); // password options
    ui.key(UiKey::Enter); // guest login with empty password
    std::vector<uint8_t> login_ok{0x85, 0}; // guest role, then full-key prefix
    login_ok.insert(login_ok.end(), key.begin(), key.begin() + 6);
    io.incoming.push_back(std::move(login_ok));
    ui.pollCompanion(0);
    assert(ui.loginStatus() == "Login successful");
    ui.key(UiKey::Enter); // back to tools menu
    ui.key(UiKey::Down);  // Repeater Status
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RepeaterStatus);
    assert(ui.repeaterStatusMessage() == "Waiting for repeater");
    assert(status_requests == 1 && io.outgoing.back()[0] == 27);
    assert(!ui.repeaterStatusHasData());
    assert(saveSimulatorScreenshot(out + "/repeater-status-waiting-320x170.ppm"));

    std::vector<uint8_t> reply(64, 0);
    reply[0] = 0x87;
    std::copy(key.begin(), key.begin() + 6, reply.begin() + 2);
    auto put16 = [&](size_t offset, uint16_t value) {
      reply[offset] = static_cast<uint8_t>(value);
      reply[offset + 1] = static_cast<uint8_t>(value >> 8);
    };
    auto put32 = [&](size_t offset, uint32_t value) {
      for (int i = 0; i < 4; ++i) reply[offset + i] = static_cast<uint8_t>(value >> (8 * i));
    };
    put16(8, 0); put16(10, 2); put16(12, static_cast<uint16_t>(-120));
    put16(14, static_cast<uint16_t>(-95)); put32(16, 100); put32(20, 200);
    put32(24, 90061); put32(28, 86400); put32(32, 120); put32(36, 80);
    put32(40, 60); put32(44, 40); put16(48, 0); put16(50, static_cast<uint16_t>(-7));
    put16(52, 3); put16(54, 4); put32(56, 3600); put32(60, 5);
    io.incoming.push_back(std::move(reply));
    ui.pollCompanion(0);
    assert(ui.repeaterStatusHasData() && !ui.repeaterStatusStale());
    assert(ui.repeaterStatus().battery_mv && *ui.repeaterStatus().battery_mv == 0);
    assert(ui.repeaterStatus().last_rssi_dbm && *ui.repeaterStatus().last_rssi_dbm == -95);
    assert(ui.repeaterStatus().last_snr_quarters && *ui.repeaterStatus().last_snr_quarters == -7);
    assert(saveSimulatorScreenshot(out + "/repeater-status-320x170.ppm"));

    for (int i = 0; i < 24; ++i)
      assert(EvdevKeyboard::keyEvent(KEY_X, 1, false, false, ui));
    assert(ui.repeaterStatusScrollY() > 200);
    assert(saveSimulatorScreenshot(out + "/repeater-status-bottom-320x170.ppm"));

    // R clears the previous snapshot immediately; timeout and local rejection
    // cannot resurrect it as stale data.
    status_timeout_ms = 80;
    assert(EvdevKeyboard::keyEvent(KEY_R, 1, false, false, ui));
    assert(status_requests == 2 && ui.repeaterStatusMessage() == "Waiting for repeater");
    assert(!ui.repeaterStatusHasData() && !ui.repeaterStatusStale());
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    ui.pollCompanion(0);
    assert(!ui.repeaterStatusHasData() && !ui.repeaterStatusStale());
    assert(ui.repeaterStatusMessage() == "No response from repeater");
    accept_status = false;
    assert(EvdevKeyboard::keyEvent(KEY_R, 1, false, false, ui));
    assert(status_requests == 3 && !ui.repeaterStatusHasData() && !ui.repeaterStatusStale());
    assert(ui.repeaterStatusMessage().find("Could not send status request") == 0);

    // After A's successful snapshot, opening B without logging in must show
    // only the login prompt. A delayed A push must not populate B's screen.
    ui.key(UiKey::Back); // Contact actions
    ui.key(UiKey::Back); // Contacts, A remains selected
    ui.key(UiKey::Down); // B
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::ContactActions);
    ui.key(UiKey::Down); ui.key(UiKey::Down); // Status
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RepeaterStatus);
    assert(ui.repeaterStatusMessage() == "status.login_first");
    assert(!ui.repeaterStatusHasData() && !ui.repeaterStatusStale());
    io.incoming.push_back(reply); // Late successful response from repeater A.
    ui.pollCompanion(0);
    assert(ui.repeaterStatusMessage() == "status.login_first");
    assert(!ui.repeaterStatusHasData());

    // A disconnect/reconnect invalidates the GUI's in-memory login session.
    // Reopening Status for A must therefore be login-only as well.
    ui.setStatusHeaderForTest({"12:34", 77, false, false});
    ui.setStatusHeaderForTest({"12:34", 77, false, true});
    ui.key(UiKey::Back); // Contact actions for B
    ui.key(UiKey::Back); // Contacts
    ui.key(UiKey::Up);   // A
    ui.key(UiKey::Enter);
    ui.key(UiKey::Down); ui.key(UiKey::Down); // Status
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RepeaterStatus);
    assert(ui.repeaterStatusMessage() == "status.login_first");
    assert(!ui.repeaterStatusHasData() && !ui.repeaterStatusStale());
    assert(status_requests == 3);
  }

  // A failed re-login invalidates the repeater's in-memory session. Status
  // fields from the earlier successful response must not reappear afterward.
  {
    FakeTransport io;
    size_t status_requests = 0;
    io.on_send = [&](const std::vector<uint8_t>& command) {
      if (command.empty() || (command[0] != 26 && command[0] != 27)) return;
      if (command[0] == 27) ++status_requests;
      io.incoming.push_back({6, 0, 1, 2, 3, 4, 0xe8, 0x03, 0, 0});
    };
    CompanionTools client(io);
    const std::string state = out + "/repeater-status-failed-login-state";
    std::filesystem::remove_all(state);
    CompanionUi ui(client, {{0, "Public"}}, state, identity_a);
    Contact repeater; repeater.name = "Login Relay"; repeater.type = 2;
    std::vector<uint8_t> key(32, 0x73);
    repeater.public_key = hex(key.data(), key.size());
    ui.setContacts({repeater});
    ui.key(UiKey::Right); // Contacts
    ui.key(UiKey::Enter); // repeater tools
    ui.key(UiKey::Down);  // Log in
    ui.key(UiKey::Enter); // password options
    ui.key(UiKey::Enter); // guest login
    std::vector<uint8_t> login_ok{0x85, 0};
    login_ok.insert(login_ok.end(), key.begin(), key.begin() + 6);
    io.incoming.push_back(std::move(login_ok));
    ui.pollCompanion(0);
    assert(ui.loginStatus() == "Login successful");
    ui.key(UiKey::Enter); // back to tools
    ui.key(UiKey::Down);  // Status
    ui.key(UiKey::Enter);
    assert(status_requests == 1 && ui.repeaterStatusMessage() == "Waiting for repeater");

    std::vector<uint8_t> status_reply(64, 0);
    status_reply[0] = 0x87;
    std::copy(key.begin(), key.begin() + 6, status_reply.begin() + 2);
    status_reply[8] = 1;
    io.incoming.push_back(std::move(status_reply));
    ui.pollCompanion(0);
    assert(ui.repeaterStatusHasData() && !ui.repeaterStatusStale());

    ui.key(UiKey::Back); // tools, with Status selected
    ui.key(UiKey::Up);   // Log in
    ui.key(UiKey::Enter);
    ui.key(UiKey::Enter); // guest login again
    std::vector<uint8_t> login_fail{0x86, 0};
    login_fail.insert(login_fail.end(), key.begin(), key.begin() + 6);
    io.incoming.push_back(std::move(login_fail));
    ui.pollCompanion(0);
    assert(ui.loginStatus() == "Unexpected login response from repeater");
    ui.key(UiKey::Enter); // back to tools
    ui.key(UiKey::Down);  // Status
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RepeaterStatus);
    assert(ui.repeaterStatusMessage() == "status.login_first");
    assert(!ui.repeaterStatusHasData() && !ui.repeaterStatusStale());
    assert(status_requests == 1);
  }

  // Guest login can open the paginated Repeater Neighbours view. A unique
  // six-byte contact match resolves to its name; an ambiguous prefix remains
  // displayed as the raw identifier. Scrolling to the page end fetches the
  // next bounded response and preserves the list's scroll position.
  {
    FakeTransport io;
    uint32_t next_tag = 0x2000;
    uint32_t response_timeout = 5000;
    bool accept_neighbour_request = true;
    size_t neighbour_requests = 0;
    io.on_send = [&](const std::vector<uint8_t>& command) {
      if (command.empty()) return;
      if (command[0] == 26) {
        io.incoming.push_back({6, 0, 1, 0, 0, 0, 0x88, 0x13, 0, 0});
      } else if (command[0] == 50) {
        ++neighbour_requests;
        if (!accept_neighbour_request) {
          io.incoming.push_back({1, 3});
          return;
        }
        std::vector<uint8_t> sent_frame{6, 1};
        for (int i = 0; i < 4; ++i) sent_frame.push_back(static_cast<uint8_t>(next_tag >> (8 * i)));
        for (int i = 0; i < 4; ++i) sent_frame.push_back(static_cast<uint8_t>(response_timeout >> (8 * i)));
        io.incoming.push_back(std::move(sent_frame));
        ++next_tag;
      }
    };
    const std::string state = out + "/repeater-neighbours-state";
    std::filesystem::remove_all(state);
    CompanionTools client(io);
    CompanionUi ui(client, {{0, "Public"}}, state, identity_a);
    auto contact = [](const std::vector<uint8_t>& key, const char* name, uint8_t type = 1) {
      Contact result;
      result.public_key = hex(key.data(), key.size());
      result.name = name;
      result.type = type;
      return result;
    };
    std::vector<uint8_t> repeater_key(32, 0x5c);
    std::vector<uint8_t> known_key(32, 0);
    const uint8_t known_prefix[] = {1, 2, 3, 4, 5, 6};
    std::copy(std::begin(known_prefix), std::end(known_prefix), known_key.begin());
    std::vector<uint8_t> ambiguous_a(32, 0x11), ambiguous_b(32, 0x22);
    const uint8_t ambiguous_prefix[] = {0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
    std::copy(std::begin(ambiguous_prefix), std::end(ambiguous_prefix), ambiguous_a.begin());
    std::copy(std::begin(ambiguous_prefix), std::end(ambiguous_prefix), ambiguous_b.begin());
    ui.setContacts({contact(repeater_key, "Relay", 2), contact(known_key, "Known peer"),
                    contact(ambiguous_a, "Ambiguous A"), contact(ambiguous_b, "Ambiguous B")});

    ui.key(UiKey::Right); // Contacts
    ui.key(UiKey::Down);  // Ambiguous B
    ui.key(UiKey::Down);  // Known peer
    ui.key(UiKey::Down);  // Relay
    ui.key(UiKey::Enter); // repeater tools
    ui.key(UiKey::Down);  // Log in
    ui.key(UiKey::Enter);
    ui.key(UiKey::Enter); // empty-password Guest login
    std::vector<uint8_t> login_ok{0x85, 0};
    login_ok.insert(login_ok.end(), repeater_key.begin(), repeater_key.begin() + 6);
    io.incoming.push_back(std::move(login_ok));
    ui.pollCompanion(0);
    assert(ui.loginStatus() == "Login successful");
    ui.key(UiKey::Enter); // back to repeater tools
    ui.key(UiKey::Down);  // Status
    ui.key(UiKey::Down);  // Neighbours
    ui.key(UiKey::Enter);
    assert(ui.screen() == UiScreen::RepeaterNeighbours);
    assert(neighbour_requests == 1 && io.outgoing.back()[0] == 50);
    assert(io.outgoing.back()[33] == 6 && io.outgoing.back()[39] == 6);
    assert(saveSimulatorScreenshot(out + "/repeater-neighbours-waiting-320x170.ppm"));

    auto make_page = [](uint32_t tag, uint16_t total, uint16_t count,
                        const std::vector<RepeaterNeighbour>& entries) {
      std::vector<uint8_t> frame{0x8c, 0};
      for (int i = 0; i < 4; ++i) frame.push_back(static_cast<uint8_t>(tag >> (8 * i)));
      frame.push_back(static_cast<uint8_t>(total)); frame.push_back(static_cast<uint8_t>(total >> 8));
      frame.push_back(static_cast<uint8_t>(count)); frame.push_back(static_cast<uint8_t>(count >> 8));
      for (const auto& entry : entries) {
        assert(entry.identifier.size() == 6);
        frame.insert(frame.end(), entry.identifier.begin(), entry.identifier.end());
        for (int i = 0; i < 4; ++i)
          frame.push_back(static_cast<uint8_t>(entry.seconds_since_heard >> (8 * i)));
        frame.push_back(static_cast<uint8_t>(entry.snr_quarters));
      }
      return frame;
    };
    std::vector<RepeaterNeighbour> first_page;
    for (int i = 0; i < 11; ++i) {
      RepeaterNeighbour entry;
      if (i == 0) entry.identifier.assign(std::begin(known_prefix), std::end(known_prefix));
      else if (i == 1) entry.identifier.assign(std::begin(ambiguous_prefix), std::end(ambiguous_prefix));
      else entry.identifier = {static_cast<uint8_t>(0x30 + i), 2, 3, 4, 5, 6};
      entry.seconds_since_heard = i == 0 ? 0 : static_cast<uint32_t>(i * 60);
      entry.snr_quarters = i == 0 ? -5 : 7;
      first_page.push_back(entry);
    }
    io.incoming.push_back(make_page(0x2000, 12, 11, first_page));
    ui.pollCompanion(0);
    assert(ui.repeaterNeighbours().size() == 11 && ui.repeaterNeighbourTotal() == 12);
    assert(ui.repeaterNeighbourLabel(0) == "Known peer");
    assert(ui.repeaterNeighbourLabel(1) == "aabbccddeeff");
    assert(ui.repeaterNeighbours()[0].seconds_since_heard == 0 &&
           ui.repeaterNeighbours()[0].snr_quarters == -5);
    assert(saveSimulatorScreenshot(out + "/repeater-neighbours-320x170.ppm"));

    for (int i = 0; i < 20; ++i) ui.key(UiKey::Down);
    assert(neighbour_requests == 2 && ui.repeaterNeighboursMessage() == "Waiting for repeater");
    assert(io.outgoing.back()[36] == 11 && io.outgoing.back()[37] == 0);
    const int32_t neighbour_scroll_before_response = ui.repeaterNeighboursScrollY();
    RepeaterNeighbour last;
    last.identifier = {0x7a, 0x7b, 0x7c, 0x7d, 0x7e, 0x7f};
    last.seconds_since_heard = 86400;
    last.snr_quarters = -8;
    io.incoming.push_back(make_page(0x2001, 12, 1, {last}));
    ui.pollCompanion(0);
    assert(ui.repeaterNeighbours().size() == 12 && ui.repeaterNeighbourLabel(11) == "7a7b7c7d7e7f");
    assert(ui.repeaterNeighboursScrollY() == neighbour_scroll_before_response);
    for (int i = 0; i < 20; ++i) ui.key(UiKey::Down);
    assert(ui.repeaterNeighboursScrollY() > 0);
    assert(saveSimulatorScreenshot(out + "/repeater-neighbours-bottom-320x170.ppm"));

    // One refresh returns nine entries plus the repeater's five AES alignment
    // bytes. Decode and render every returned neighbour.
    ui.key(UiKey::Refresh);
    assert(neighbour_requests == 3);
    std::vector<RepeaterNeighbour> nine_entries(first_page.begin(), first_page.begin() + 9);
    auto nine_entry_response = make_page(0x2002, 9, 9, nine_entries);
    nine_entry_response.insert(nine_entry_response.end(), 5, 0);
    io.incoming.push_back(std::move(nine_entry_response));
    ui.pollCompanion(0);
    assert(ui.repeaterNeighbours().size() == 9 && ui.repeaterNeighbourTotal() == 9);
    assert(ui.repeaterNeighbourLabel(8) == "380203040506");
    assert(saveSimulatorScreenshot(out + "/repeater-neighbours-nine-320x170.ppm"));

    response_timeout = 40;
    ui.key(UiKey::Refresh);
    assert(neighbour_requests == 4);
    std::this_thread::sleep_for(std::chrono::milliseconds(55));
    ui.pollCompanion(0);
    assert(ui.repeaterNeighbours().size() == 9 && ui.repeaterNeighboursStale());
    assert(ui.repeaterNeighboursMessage() == "No response from repeater");
    accept_neighbour_request = false;
    ui.key(UiKey::Refresh);
    assert(neighbour_requests == 5 && ui.repeaterNeighbours().size() == 9 && ui.repeaterNeighboursStale());
    assert(ui.repeaterNeighboursMessage().find("Could not send neighbours request") == 0);

    accept_neighbour_request = true;
    ui.key(UiKey::Refresh);
    assert(neighbour_requests == 6);
    io.incoming.push_back(make_page(0x2004, 0, 0, {}));
    ui.pollCompanion(0);
    assert(ui.repeaterNeighbours().empty() && ui.repeaterNeighbourTotal() == 0);
    assert(saveSimulatorScreenshot(out + "/repeater-neighbours-empty-320x170.ppm"));
  }

  // Native-resolution review captures: same fixture at 320x170 across the
  // three themes and both shipped languages. These are generated by the real
  // LVGL simulator, including mention chips, unread state, editor overflow,
  // and disconnected Companion status.
  {
    const std::array<std::pair<UiTheme, const char*>, 3> themes{{
        {UiTheme::Default, "default"}, {UiTheme::Dusk, "dusk"}, {UiTheme::Paper, "paper"}}};
    const std::array<std::pair<UiLanguage, const char*>, 2> languages{{
        {kEnglishLanguage, "en"}, {kPolishLanguage, "pl"}}};
    for (const auto& [theme, theme_name] : themes) {
      for (const auto& [language, language_name] : languages) {
        const std::string state = out + "/theme-fixture-" + theme_name + "-" + language_name;
        std::filesystem::remove_all(state);
        std::filesystem::create_directories(state);
        std::string error;
        assert(ThemeStore(state + "/theme").save(theme, error));
        assert(LanguageStore(state + "/language").save(language, error));
        FakeTransport theme_io;
        CompanionTools theme_client(theme_io);
        const std::vector<Channel> theme_channels{
          {0, "Public", std::vector<uint8_t>(16, 0x11)},
          {1, "#bot", std::vector<uint8_t>(16, 0x22)},
          {2, "Long channel name for badge fit", std::vector<uint8_t>(16, 0x33)}};
        CompanionUi theme_ui(theme_client, theme_channels, state, std::vector<uint8_t>(32, 0x74));
        theme_ui.setLocalNodeName("Cardputer Zero");
        theme_ui.setStatus("TCP disconnected; reconnecting");
        theme_ui.setStatusHeaderForTest({"12:34", 100, true, false});
        Contact chat;
        chat.name = "Wąska 🚶"; chat.type = 1;
        chat.public_key = hex(std::vector<uint8_t>(32, 0x41).data(), 32);
        Contact repeater;
        repeater.name = "Łódź Relay"; repeater.type = 2;
        const auto repeater_key = std::vector<uint8_t>(32, 0x52);
        repeater.public_key = hex(repeater_key.data(), repeater_key.size());
        theme_ui.setContacts({chat, repeater});

        theme_io.incoming.push_back({0x83});
        theme_io.incoming.push_back(channelQueueFrame(0, 1802000000u,
            "Alice: @[Cardputer Zero] Zażółć gęślą jaźń — mention chip"));
        theme_io.incoming.push_back(channelQueueFrame(0, 1802000001u,
            "Bob: follow-up without a mention"));
        theme_io.incoming.push_back(channelQueueFrame(1, 1802000002u,
            "Bob: unread channel message"));
        theme_io.incoming.push_back({10});
        theme_ui.syncQueuedMessages();
        theme_ui.key(UiKey::Enter); // Read Public; #bot remains unread.
        theme_ui.key(UiKey::Back);
        assert(theme_ui.unreadCount(0) == 0 && theme_ui.unreadCount(1) == 1);
        const std::string prefix = out + "/theme-" + theme_name + "-" + language_name;
        assert(saveSimulatorScreenshot(prefix + "-channels-320x170.ppm"));

        theme_ui.key(UiKey::Right);
        assert(saveSimulatorScreenshot(prefix + "-contacts-320x170.ppm"));
        theme_ui.key(UiKey::Right);
        assert(saveSimulatorScreenshot(prefix + "-tools-320x170.ppm"));

        // Capture every distinct screen layout reachable from Tools and Setup
        // at native resolution in each shipped language and theme.
        theme_io.on_send = [&](const std::vector<uint8_t>& command) {
          if (!command.empty() && command[0] == 55) theme_io.incoming.push_back({0});
          else if (!command.empty() && command[0] == 7) theme_io.incoming.push_back({0});
        };
        theme_ui.key(UiKey::Enter);
        theme_ui.key(UiKey::Up); theme_ui.key(UiKey::Up); // Without coordinates
        theme_ui.key(UiKey::Enter);
        assert(saveSimulatorScreenshot(prefix + "-tools-flood-accepted-320x170.ppm"));
        theme_ui.key(UiKey::Down);
        theme_ui.key(UiKey::Enter);
        theme_ui.key(UiKey::Up); theme_ui.key(UiKey::Up); // Without coordinates
        theme_ui.key(UiKey::Enter);
        assert(saveSimulatorScreenshot(prefix + "-tools-zero-accepted-320x170.ppm"));
        theme_ui.key(UiKey::Down);
        theme_io.send_enabled = false;
        theme_ui.key(UiKey::Up);
        theme_ui.key(UiKey::Enter);
        theme_ui.key(UiKey::Up); theme_ui.key(UiKey::Up);
        theme_ui.key(UiKey::Enter);
        assert(saveSimulatorScreenshot(prefix + "-tools-command-error-320x170.ppm"));
        theme_io.send_enabled = true;
        theme_ui.key(UiKey::Back);
        theme_ui.key(UiKey::Right); // Contacts
        theme_ui.key(UiKey::Right); // Tools
        theme_ui.key(UiKey::Down);
        theme_ui.key(UiKey::Enter);
        assert(theme_ui.screen() == UiScreen::RepeaterDiscovery);
        assert(saveSimulatorScreenshot(prefix + "-discovery-scanning-320x170.ppm"));
        uint32_t discovery_tag = static_cast<uint32_t>(theme_io.outgoing.back()[3]) |
            (static_cast<uint32_t>(theme_io.outgoing.back()[4]) << 8) |
            (static_cast<uint32_t>(theme_io.outgoing.back()[5]) << 16) |
            (static_cast<uint32_t>(theme_io.outgoing.back()[6]) << 24);
        auto discovery_reply = [&](uint32_t response_tag, uint8_t seed) {
          std::vector<uint8_t> frame{0x8e, static_cast<uint8_t>(-4),
                                     static_cast<uint8_t>(-58), 1, 0x92, 0};
          for (int i = 0; i < 4; ++i)
            frame.push_back(static_cast<uint8_t>(response_tag >> (8 * i)));
          for (uint8_t i = 0; i < 8; ++i) frame.push_back(static_cast<uint8_t>(seed + i));
          return frame;
        };
        theme_io.incoming.push_back(discovery_reply(discovery_tag, 0x61));
        theme_ui.pollCompanion(0);
        theme_ui.pollCompanion(0); // Drain any queued message-waiting push from setup.
        assert(theme_ui.repeaterDiscoveryCount() == 1);
        assert(saveSimulatorScreenshot(prefix + "-discovery-results-320x170.ppm"));
        theme_ui.expireRepeaterDiscoveryForTest();
        theme_ui.key(UiKey::Refresh);
        assert(theme_ui.repeaterDiscoveryState() == RepeaterDiscoveryState::Scanning);
        theme_ui.expireRepeaterDiscoveryForTest();
        assert(theme_ui.repeaterDiscoveryState() == RepeaterDiscoveryState::NoReplies);
        assert(saveSimulatorScreenshot(prefix + "-discovery-empty-320x170.ppm"));
        theme_io.send_enabled = false;
        theme_ui.key(UiKey::Refresh);
        assert(theme_ui.repeaterDiscoveryState() == RepeaterDiscoveryState::CommandError);
        assert(saveSimulatorScreenshot(prefix + "-discovery-command-error-320x170.ppm"));
        theme_io.send_enabled = true;
        theme_ui.key(UiKey::Back); // Tools
        theme_ui.key(UiKey::Back); // Channels
        theme_ui.key(UiKey::Right); // Contacts
        theme_ui.key(UiKey::Right); // Tools
        theme_ui.key(UiKey::Right); // Setup
        theme_ui.setServiceState("Stopped", false, false, false);
        assert(theme_ui.serviceSelectionForTest() == 0);
        assert(saveSimulatorScreenshot(prefix + "-setup-start-row-320x170.ppm"));
        theme_ui.key(UiKey::Down); // Companion row.
        theme_ui.key(UiKey::Enter);
        assert(theme_ui.screen() == UiScreen::CompanionMenu);
        assert(saveSimulatorScreenshot(prefix + "-setup-companion-320x170.ppm"));
        theme_ui.key(UiKey::Back);
        assert(theme_ui.serviceSelectionForTest() == 1);
        for (int i = 0; i < 6; ++i) theme_ui.key(UiKey::Down);
        assert(saveSimulatorScreenshot(prefix + "-setup-320x170.ppm"));
        // About row is selected at the bottom of the scrollable Setup list.
        assert(theme_ui.serviceSelectionVisibleForTest());
        assert(saveSimulatorScreenshot(prefix + "-setup-bottom-320x170.ppm"));
        theme_ui.key(UiKey::Up);
        theme_ui.key(UiKey::Up);
        theme_ui.key(UiKey::Up);
        // Keyboard row.
        theme_ui.key(UiKey::Enter);
        assert(theme_ui.screen() == UiScreen::KeyboardSettings);
        assert(saveSimulatorScreenshot(prefix + "-setup-keyboard-320x170.ppm"));
        theme_ui.key(UiKey::Down);
        assert(saveSimulatorScreenshot(prefix + "-setup-keyboard-selected-320x170.ppm"));
        theme_ui.key(UiKey::Enter);
        assert(saveSimulatorScreenshot(prefix + "-setup-keyboard-feedback-320x170.ppm"));
        theme_ui.key(UiKey::Back);
        theme_ui.key(UiKey::Down); // Language
        theme_ui.key(UiKey::Enter);
        assert(theme_ui.screen() == UiScreen::LanguageSettings);
        assert(saveSimulatorScreenshot(prefix + "-setup-language-320x170.ppm"));
        theme_ui.key(UiKey::Back);
        theme_ui.key(UiKey::Up);
        theme_ui.key(UiKey::Up);
        theme_ui.key(UiKey::Up); // Theme.
        theme_ui.key(UiKey::Enter);
        assert(theme_ui.screen() == UiScreen::ThemeSettings);
        assert(saveSimulatorScreenshot(prefix + "-setup-theme-320x170.ppm"));

        // A fresh instance is used for the common fixture screens below.
        theme_ui.key(UiKey::Back);
        theme_ui.key(UiKey::Back);
        theme_ui.key(UiKey::Enter);
        assert(theme_ui.screen() == UiScreen::Conversation);
        assert(saveSimulatorScreenshot(prefix + "-conversation-320x170.ppm"));
        theme_ui.key(UiKey::Up); // Select the earlier mention row.
        assert(saveSimulatorScreenshot(prefix + "-mention-selected-320x170.ppm"));
        theme_ui.key(UiKey::Enter);
        assert(saveSimulatorScreenshot(prefix + "-full-message-320x170.ppm"));
        theme_ui.key(UiKey::Back);
        theme_ui.key(UiKey::Tab);
        for (int i = 0; i < 190; ++i) theme_ui.text('x');
        assert(theme_ui.messagePayloadBytesOver() > 0);
        assert(saveSimulatorScreenshot(prefix + "-editor-over-limit-320x170.ppm"));
      }
    }
  }

  // Exercise the real GUI restore path with channel and DM history whose
  // serialized payloads each exceed 80 KiB and contain more than 100 records.
  {
    const std::string state = out + "/large-history-ui";
    std::filesystem::remove_all(state);
    const std::vector<uint8_t> local(32, 0x31), remote(32, 0x42), secret(16, 0x53);
    const std::vector<Channel> channel_set{{0, "Public", secret}};
    ChannelHistoryStore channels_store(state);
    ChannelHistory channel_history;
    channel_history.unread = 101;
    for (uint32_t i = 0; i < 240; ++i)
      channel_history.messages.push_back({i + 1, (i % 2) != 0, "Accepted", std::string(480, 'c')});
    std::string error;
    const auto fp = channelSecretFingerprint(secret.data(), secret.size());
    assert(channels_store.save(local, 0, "Public", fp, channel_history, error));
    DirectMessageHistoryStore direct_store(state);
    std::vector<StoredDirectMessage> dm_history;
    for (uint32_t i = 0; i < 220; ++i)
      dm_history.push_back({i + 10, i + 20, (i % 2) != 0, 1, "Delivered", std::string(498, 'd')});
    assert(direct_store.save(local, remote, dm_history, 202, error));

    FakeTransport history_io;
    CompanionTools history_client(history_io);
    Contact peer;
    peer.type = 1;
    peer.name = "Large history peer";
    peer.public_key = hex(remote.data(), remote.size());
    CompanionUi restored(history_client, channel_set, state, local);
    assert(restored.messages().size() == 240 && restored.unreadCount(0) == 101);
    restored.key(UiKey::Right); // Contacts
    restored.setContacts({peer});
    restored.key(UiKey::Enter);
    assert(restored.screen() == UiScreen::Conversation && restored.messages().size() == 220 &&
           restored.messages().front().text.size() == 498);
    assert(restored.selectedMessage() == 219 && restored.messageOffset() == 216);
    for (int i = 0; i < 219; ++i) restored.key(UiKey::Up);
    assert(restored.selectedMessage() == 0 && restored.messageOffset() == 0);
  }
  {
    // Disk-backed paging after a process restart: opening a large channel and
    // DM reads only the tail page; moving upward causes older pages to load.
    const std::string paged_state = out + "/paged-history-restart";
    std::filesystem::remove_all(paged_state);
    std::string paging_error;
    Channel paged_channel{0, "Public", std::vector<uint8_t>(16, 0x32)};
    const auto paged_fp = channelSecretFingerprint(paged_channel.secret.data(), paged_channel.secret.size());
    ChannelHistoryStore paged_store(paged_state);
    ChannelHistory paged_history;
    for (uint32_t i = 0; i < 240; ++i)
      paged_history.messages.push_back({i + 1, false, "", std::string(400, char('a' + i % 20))});
    assert(paged_store.save(identity_a, 0, "Public", paged_fp, paged_history, paging_error));
    std::vector<uint8_t> paged_peer_key(32, 0x74);
    DirectMessageHistoryStore paged_dm_store(paged_state);
    std::vector<StoredDirectMessage> paged_dms;
    for (uint32_t i = 0; i < 220; ++i)
      paged_dms.push_back({i + 1, i + 2, false, 1, "", std::string(498, 'd')});
    assert(paged_dm_store.save(identity_a, paged_peer_key, paged_dms, 0, paging_error));

    FakeTransport paged_io;
    CompanionTools paged_client(paged_io);
    CompanionUi paged_ui(paged_client, {paged_channel}, paged_state, identity_a);
    assert(paged_ui.messagePageLoadsForTest() == 0);
    paged_ui.key(UiKey::Enter);
    assert(paged_ui.selectedMessage() == 239 && paged_ui.messagePageLoadsForTest() == 1);
    for (int i = 0; i < 20; ++i) paged_ui.key(UiKey::Up);
    assert(paged_ui.selectedMessage() == 219 && paged_ui.messagePageLoadsForTest() >= 2);
    paged_ui.key(UiKey::Tab);
    paged_ui.text('x');
    paged_ui.key(UiKey::Back);
    paged_ui.key(UiKey::Back);

    Contact paged_peer;
    paged_peer.type = 1;
    paged_peer.name = "Paged peer";
    paged_peer.public_key = hex(paged_peer_key.data(), paged_peer_key.size());
    paged_ui.key(UiKey::Right);
    paged_ui.setContacts({paged_peer});
    paged_ui.key(UiKey::Enter);
    assert(paged_ui.screen() == UiScreen::Conversation && paged_ui.selectedMessage() == 219);
    const size_t dm_pages_before = paged_ui.messagePageLoadsForTest();
    assert(dm_pages_before >= 3);
    for (int i = 0; i < 29; ++i) paged_ui.key(UiKey::Up);
    assert(paged_ui.selectedMessage() == 190 && paged_ui.messagePageLoadsForTest() > dm_pages_before);
    FakeTransport restarted_io;
    CompanionTools restarted_client(restarted_io);
    CompanionUi restarted_paged(restarted_client, {paged_channel}, paged_state, identity_a);
    restarted_paged.key(UiKey::Enter);
    restarted_paged.key(UiKey::Tab);
    assert(restarted_paged.draft() == "x");
  }
  {
    const std::string blocked_state = out + "/blocked-history-state";
    std::filesystem::remove_all(blocked_state);
    { std::ofstream file(blocked_state); file << "not a directory"; }
    FakeTransport error_io;
    CompanionTools error_client(error_io);
    CompanionUi error_ui(error_client, {{0, "Public", std::vector<uint8_t>(16, 0x17)}},
                         blocked_state, std::vector<uint8_t>(32, 0x71));
    error_ui.key(UiKey::Enter);
    assert(error_ui.statusForTest() == "History save failed");
  }

  // One-off Advert location choices are explicit, temporary, and do not
  // change the stored GPS preference. Synthetic fixes exercise both routes.
  {
    auto cli = [](const std::string& text) {
      std::vector<uint8_t> frame{29};
      frame.insert(frame.end(), text.begin(), text.end());
      return frame;
    };
    auto configured = [](const std::vector<uint8_t>& frame, const std::string& command) {
      return frame.size() == command.size() + 1 && frame[0] == 66 &&
          std::equal(command.begin(), command.end(), frame.begin() + 1);
    };
    auto enterTools = [](CompanionUi& ui) {
      ui.key(UiKey::Right);
      ui.key(UiKey::Right);
      assert(ui.screen() == UiScreen::Tools);
    };
    auto openAdvertChoice = [&](CompanionUi& ui, FakeTransport& io, size_t tool_row) {
      enterTools(ui);
      assert(io.outgoing.empty()); // Opening Tools and navigating are silent.
      for (size_t i = 0; i < tool_row; ++i) ui.key(UiKey::Down);
      assert(io.outgoing.empty());
      ui.key(UiKey::Enter);
      assert(ui.screen() == UiScreen::AdvertLocationChoice);
      assert(ui.advertLocationSelectionForTest() == 2); // Cancel by default.
      assert(io.outgoing.empty());
    };
    auto latLonE6 = [](const std::vector<uint8_t>& frame) {
      assert(frame.size() == 12 && frame[0] == 7 && frame[2] == 0x4c && frame[3] == 1);
      auto read = [&](size_t at) {
        uint32_t value = static_cast<uint32_t>(frame[at]) |
            (static_cast<uint32_t>(frame[at + 1]) << 8) |
            (static_cast<uint32_t>(frame[at + 2]) << 16) |
            (static_cast<uint32_t>(frame[at + 3]) << 24);
        return static_cast<int32_t>(value);
      };
      return std::pair<int32_t, int32_t>{read(4), read(8)};
    };
    const std::string base = out + "/advert-location-one-shot";
    std::filesystem::remove_all(base);
    const std::vector<Channel> one_channel{{0, "Public", std::vector<uint8_t>(16, 0x29)}};

    // Reuse a still-fresh fix already displayed by GNSS Status. Choosing
    // With coordinates must not start another receiver or diagnostic request.
    {
      FakeTransport io;
      CompanionTools tools(io);
      CompanionUi ui(tools, one_channel, base + "-cached-fresh", identity_a);
      ui.setStatusHeaderForTest({"12:34", 77, false, true});
      io.on_send = [&](const std::vector<uint8_t>& command) {
        if (configured(command, "gps diag"))
          io.incoming.push_back(cli("req:1 enabled:1 available:1 state:valid sats:7 lat:51.501234 lon:-0.141234 age_ms:200 error:none"));
        else if (!command.empty() && command[0] == 7) io.incoming.push_back({0});
      };
      enterTools(ui);
      for (int i = 0; i < 3; ++i) ui.key(UiKey::Down); // GNSS Status
      ui.key(UiKey::Enter);
      assert(ui.screen() == UiScreen::GpsMenu);
      ui.key(UiKey::Up);
      ui.key(UiKey::Enter);
      assert(ui.screen() == UiScreen::GnssStatus);
      ui.pollCompanion(0);
      assert(ui.gnssStatusForTest() && ui.gnssStatusForTest()->state == GnssFixState::FixValid);
      assert(std::count_if(io.outgoing.begin(), io.outgoing.end(), [&](const auto& frame) {
        return configured(frame, "gps diag");
      }) == 1);
      ui.key(UiKey::Back);
      ui.key(UiKey::Back); // Return to Tools.
      ui.key(UiKey::Up); ui.key(UiKey::Up); // Zero-hop Advert
      ui.key(UiKey::Enter);
      ui.key(UiKey::Up); // With coordinates
      ui.key(UiKey::Enter);
      assert(ui.screen() == UiScreen::Tools);
      assert(io.outgoing.size() == 2 && io.outgoing[1][0] == 7 && io.outgoing[1][1] == 0);
      const auto cached_location = latLonE6(io.outgoing[1]);
      assert(cached_location.first == 51501234 && cached_location.second == -141234);
      assert(std::count_if(io.outgoing.begin(), io.outgoing.end(), [&](const auto& frame) {
        return configured(frame, "gps diag") || configured(frame, "gps once") ||
               configured(frame, "gps on") || configured(frame, "gps off");
      }) == 1);
    }

    // Flood without coordinates and repeated Enter: one explicit action,
    // one accepted request, and the historical flood mode byte is retained.
    {
      FakeTransport io;
      CompanionTools tools(io);
      CompanionUi ui(tools, one_channel, base + "-no-location", identity_a);
      ui.setStatusHeaderForTest({"12:34", 77, false, true});
      io.on_send = [&](const std::vector<uint8_t>& command) {
        if (command.size() >= 2 && command[0] == 7) io.incoming.push_back({0});
      };
      openAdvertChoice(ui, io, 0);
      assert(saveSimulatorScreenshot(out + "/advert-location-choice-320x170.ppm"));
      ui.key(UiKey::Back);
      ui.key(UiKey::Enter); ui.key(UiKey::Up); ui.key(UiKey::Up); ui.key(UiKey::Enter);
      ui.key(UiKey::Enter); // a repeat cannot create a second send
      assert(io.outgoing.size() == 1 &&
             io.outgoing[0] == std::vector<uint8_t>({7, 1, 0x4c, 0}));
    }

    // Stale data is rejected; the subsequent fresh sample is encoded in the
    // zero-hop request as signed E6 coordinates.
    {
      FakeTransport io;
      CompanionTools tools(io);
      CompanionUi ui(tools, one_channel, base + "-stale-on", identity_a);
      ui.setStatusHeaderForTest({"12:34", 77, false, true});
      int diag = 0;
      io.on_send = [&](const std::vector<uint8_t>& command) {
        if (configured(command, "gps diag")) {
          ++diag;
          io.incoming.push_back(cli(diag == 1
              ? "req:0 enabled:1 available:1 state:stale sats:5 lat:51.00000 lon:-0.10000 age_ms:12000 error:none"
              : "req:0 enabled:1 available:1 state:valid sats:6 lat:51.123456 lon:-0.123456 age_ms:350 error:none"));
        } else if (command.size() >= 2 && command[0] == 7) io.incoming.push_back({0});
      };
      openAdvertChoice(ui, io, 1);
      ui.key(UiKey::Up); // With coordinates (Cancel is initially selected)
      ui.key(UiKey::Enter);
      assert(ui.screen() == UiScreen::AdvertLocationWaiting);
      assert(io.outgoing.size() == 1 && configured(io.outgoing[0], "gps diag"));
      assert(saveSimulatorScreenshot(out + "/advert-location-waiting-320x170.ppm"));
      ui.pollCompanion(0); // stale initial response; request a fresh sample
      ui.pollAdvertLocationNowForTest();
      assert(diag == 2); // the second synthetic response is fresh
      // The fresh fix transmits one zero-hop Advert.
      assert(io.outgoing.size() == 3 && io.outgoing[2][0] == 7 && io.outgoing[2][1] == 0);
      const auto zero_hop_location = latLonE6(io.outgoing[2]);
      assert(zero_hop_location.first == 51123456 && zero_hop_location.second == -123456);
      assert(ui.screen() == UiScreen::Tools);
      ui.key(UiKey::Enter);
      assert(io.outgoing.size() == 3);
    }

    // A fresh fix can be used as soon as the user selects With coordinates;
    // GPS stays On and the action produces one Advert.
    {
      FakeTransport io;
      CompanionTools tools(io);
      CompanionUi ui(tools, one_channel, base + "-fresh-on", identity_a);
      ui.setStatusHeaderForTest({"12:34", 77, false, true});
      io.on_send = [&](const std::vector<uint8_t>& command) {
        if (configured(command, "gps diag"))
          io.incoming.push_back(cli("req:0 enabled:1 available:1 state:valid sats:8 lat:52.229770 lon:21.011780 age_ms:120 error:none"));
        else if (command.size() >= 2 && command[0] == 7) io.incoming.push_back({0});
      };
      openAdvertChoice(ui, io, 1);
      ui.key(UiKey::Up); ui.key(UiKey::Enter);
      assert(ui.screen() == UiScreen::AdvertLocationWaiting);
      ui.pollCompanion(0);
      assert(io.outgoing.size() == 2 && configured(io.outgoing[0], "gps diag"));
      assert(io.outgoing[1][0] == 7 && io.outgoing[1][1] == 0);
      const auto fresh_location = latLonE6(io.outgoing[1]);
      assert(fresh_location.first == 52229770 && fresh_location.second == 21011780);
      assert(std::none_of(io.outgoing.begin(), io.outgoing.end(), [&](const auto& frame) {
        return configured(frame, "gps on") || configured(frame, "gps off") ||
               configured(frame, "gps once");
      }));
    }

    // When GPS was Off, the GUI uses the temporary one-shot command and
    // restores Off after sending. It does not update the persisted preference.
    {
      FakeTransport io;
      CompanionTools tools(io);
      CompanionUi ui(tools, one_channel, base + "-temporary-gps", identity_a);
      ui.setStatusHeaderForTest({"12:34", 77, false, true});
      int diag = 0;
      io.on_send = [&](const std::vector<uint8_t>& command) {
        if (configured(command, "gps diag")) {
          ++diag;
          io.incoming.push_back(cli(diag == 1
              ? "req:0 enabled:0 available:1 state:off sats:0 error:none"
              : "req:0 enabled:0 available:1 state:valid sats:4 lat:50.061430 lon:19.936580 age_ms:200 error:none"));
        } else if (configured(command, "gps once")) {
          io.incoming.push_back(cli("OK - turning on and acquiring"));
        } else if (configured(command, "gps off")) {
          io.incoming.push_back(cli("OK"));
        } else if (command.size() >= 2 && command[0] == 7) io.incoming.push_back({0});
      };
      openAdvertChoice(ui, io, 0);
      ui.key(UiKey::Up); ui.key(UiKey::Enter);
      ui.pollCompanion(0); // Off -> temporary gps once
      assert(io.outgoing.size() == 2 && configured(io.outgoing[1], "gps once"));
      assert(ui.advertTemporaryGpsForTest());
      ui.pollCompanion(0); // one-shot command accepted
      ui.pollAdvertLocationNowForTest(); // start status poll
      ui.pollCompanion(0); // fresh fix: Advert once, then restore Off
      assert(io.outgoing.size() == 5);
      assert(io.outgoing[3][0] == 7 && io.outgoing[3][1] == 1);
      const auto flood_location = latLonE6(io.outgoing[3]);
      assert(flood_location.first == 50061430 && flood_location.second == 19936580);
      assert(configured(io.outgoing[4], "gps off"));
      assert(!ui.advertTemporaryGpsForTest());
    }

    // Esc cancels an Off-state acquisition, sends no Advert, and releases the
    // temporary receiver. The two-minute receiver lease covers a lost GUI.
    {
      FakeTransport io;
      CompanionTools tools(io);
      CompanionUi ui(tools, one_channel, base + "-cancel", identity_a);
      ui.setStatusHeaderForTest({"12:34", 77, false, true});
      io.on_send = [&](const std::vector<uint8_t>& command) {
        if (configured(command, "gps diag"))
          io.incoming.push_back(cli("req:0 enabled:0 available:1 state:off sats:0 error:none"));
        else if (configured(command, "gps once")) io.incoming.push_back(cli("OK - turning on and acquiring"));
        else if (configured(command, "gps off")) io.incoming.push_back(cli("OK"));
      };
      openAdvertChoice(ui, io, 1);
      ui.key(UiKey::Up); ui.key(UiKey::Enter);
      ui.pollCompanion(0); ui.pollCompanion(0);
      assert(ui.advertTemporaryGpsForTest());
      ui.key(UiKey::Back);
      assert(!ui.advertLocationActiveForTest() && !ui.advertTemporaryGpsForTest());
      assert(std::none_of(io.outgoing.begin(), io.outgoing.end(), [](const auto& frame) {
        return !frame.empty() && frame[0] == 7;
      }));
      assert(std::any_of(io.outgoing.begin(), io.outgoing.end(), [&](const auto& frame) {
        return configured(frame, "gps off");
      }));
    }

    // A timeout does not send automatically. Cancel is selected by default;
    // the user must select and confirm the no-coordinate fallback.
    {
      FakeTransport io;
      CompanionTools tools(io);
      CompanionUi ui(tools, one_channel, base + "-timeout", identity_a);
      ui.setStatusHeaderForTest({"12:34", 77, false, true});
      io.on_send = [&](const std::vector<uint8_t>& command) {
        if (configured(command, "gps diag"))
          io.incoming.push_back(cli("req:0 enabled:0 available:1 state:off sats:0 error:none"));
        else if (configured(command, "gps once"))
          io.incoming.push_back(cli("OK - turning on and acquiring"));
        else if (configured(command, "gps off")) io.incoming.push_back(cli("OK"));
        else if (command.size() >= 2 && command[0] == 7) io.incoming.push_back({0});
      };
      openAdvertChoice(ui, io, 1);
      ui.key(UiKey::Up); ui.key(UiKey::Enter);
      assert(ui.screen() == UiScreen::AdvertLocationWaiting);
      ui.pollCompanion(0); ui.pollCompanion(0);
      assert(ui.advertTemporaryGpsForTest());
      ui.expireAdvertLocationForTest();
      assert(ui.screen() == UiScreen::AdvertLocationFallback);
      assert(ui.advertFallbackSelectionForTest() == 1);
      assert(saveSimulatorScreenshot(out + "/advert-location-no-fix-320x170.ppm"));
      assert(!ui.advertTemporaryGpsForTest());
      assert(std::any_of(io.outgoing.begin(), io.outgoing.end(), [&](const auto& frame) {
        return configured(frame, "gps off");
      }));
      assert(std::none_of(io.outgoing.begin(), io.outgoing.end(), [](const auto& frame) {
        return !frame.empty() && frame[0] == 7;
      }));
      ui.key(UiKey::Enter);
      assert(std::none_of(io.outgoing.begin(), io.outgoing.end(), [](const auto& frame) {
        return !frame.empty() && frame[0] == 7;
      }));
    }

    // The fallback is a separate explicit confirmation. With Cancel still
    // selected, only moving to Send and pressing Enter emits no-location.
    {
      FakeTransport io;
      CompanionTools tools(io);
      CompanionUi ui(tools, one_channel, base + "-fallback-confirm", identity_a);
      ui.setStatusHeaderForTest({"12:34", 77, false, true});
      io.on_send = [&](const std::vector<uint8_t>& command) {
        if (command.size() >= 2 && command[0] == 7) io.incoming.push_back({0});
      };
      openAdvertChoice(ui, io, 1);
      ui.key(UiKey::Up); ui.key(UiKey::Enter);
      ui.expireAdvertLocationForTest();
      assert(ui.screen() == UiScreen::AdvertLocationFallback &&
             ui.advertFallbackSelectionForTest() == 1);
      assert(std::none_of(io.outgoing.begin(), io.outgoing.end(), [](const auto& frame) {
        return !frame.empty() && frame[0] == 7;
      }));
      ui.key(UiKey::Up);
      ui.key(UiKey::Enter);
      assert(io.outgoing.back() == std::vector<uint8_t>({7, 0, 0x4c, 0}));
      assert(std::count_if(io.outgoing.begin(), io.outgoing.end(), [](const auto& frame) {
        return !frame.empty() && frame[0] == 7;
      }) == 1);
      assert(saveSimulatorScreenshot(out + "/advert-location-fallback-sent-320x170.ppm"));
    }
  }

  // About reports the upstream Companion base and independent GUI version
  // without the removed Cardputer release-number line.
  {
    const auto release = appReleaseInfo("v1.19.0-gui0.2.1");
    assert(release.companion_version == "1.19.0");
    assert(appReleaseInfo("v1.19.0-gui0.2.1-pkg1").companion_version == "1.19.0");
    assert(appReleaseInfo("v1.19.0-cardputer-zero.7").companion_version == "1.19.0");
    assert(appGuiVersion() == "0.2.1");
    assert(uiDictionariesHaveSameKeys());
    auto render_about = [&](UiLanguage language, const std::string& suffix) {
      const std::string state = out + "/about-version-" + suffix;
      std::filesystem::remove_all(state);
      std::filesystem::create_directories(state);
      std::string error;
      assert(LanguageStore(state + "/language").save(language, error));
      FakeTransport io;
      CompanionTools tools(io);
      CompanionUi ui(tools, {{0, "Public"}}, state, identity_a);
      ui.setAppVersionForTest("v1.19.0-gui0.2.1");
      ui.setStatusHeaderForTest({"12:34", 77, false, true});
      ui.key(UiKey::Right); ui.key(UiKey::Right); ui.key(UiKey::Right); // Setup
      for (int i = 0; i < 7; ++i) ui.key(UiKey::Down); // About
      ui.key(UiKey::Enter);
      assert(ui.screen() == UiScreen::About);
      return saveSimulatorScreenshot(out + "/about-" + suffix + "-320x170.ppm");
    };
    assert(render_about(kEnglishLanguage, "en"));
    assert(render_about(kPolishLanguage, "pl"));
  }

  return 0;
}
