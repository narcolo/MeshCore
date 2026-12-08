#include "CompanionUi.h"
#include "EmojiDisplayText.h"
#include "UiTheme.h"

#include <lvgl.h>
#include <SHA256.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <unistd.h>
#include <sys/random.h>
#include <tuple>
#include <string_view>

namespace meshcore_linux {
namespace {
constexpr int kWidth = 320, kHeight = 170;
constexpr uint8_t kAdvertTypeChat = 1, kAdvertTypeRepeater = 2,
                  kAdvertTypeRoom = 3, kAdvertTypeSensor = 4;
constexpr int kMenuRowHeight = 25;
constexpr int kMenuRowStep = 26;
constexpr size_t kMenuVisibleRows = 4;
constexpr size_t kReadingMessageRows = 4;
constexpr size_t kComposerMessageRows = 4;
constexpr size_t kMessageRowHeight = 26;
constexpr size_t kMaxRepeaterDiscoveryResults = 64;
lv_color_t kBg = lv_color_hex(0x0b1119);
lv_color_t kPanel = lv_color_hex(0x121d29);
lv_color_t kRow = lv_color_hex(0x172535);
lv_color_t kFocus = lv_color_hex(0x1d3542);
lv_color_t kAccent = lv_color_hex(0x50dfb1);
lv_color_t kText = lv_color_hex(0xeff5f5);
lv_color_t kMuted = lv_color_hex(0xa2b1bb);
lv_color_t kLine = lv_color_hex(0x2b3b49);
lv_color_t kMentionRow = lv_color_hex(0x163a3c);
lv_color_t kMentionText = lv_color_hex(0x0b1119);
lv_color_t kBadgeMuted = lv_color_hex(0x263442);
lv_color_t kError = lv_color_hex(0xff8d82);
lv_color_t kWarning = lv_color_hex(0xffbd68);
lv_color_t kEditorBg = lv_color_hex(0x121d29);
lv_color_t kEditorText = lv_color_hex(0xeff5f5);
lv_color_t kFooterText = lv_color_hex(0xa2b1bb);

void applyPalette(UiTheme theme) {
  const auto& p = uiPalette(theme);
  kBg = lv_color_hex(p.bg); kPanel = lv_color_hex(p.panel); kRow = lv_color_hex(p.row);
  kFocus = lv_color_hex(p.focus); kAccent = lv_color_hex(p.accent); kText = lv_color_hex(p.text);
  kMuted = lv_color_hex(p.muted); kLine = lv_color_hex(p.line);
  kMentionRow = lv_color_hex(p.mention_row); kMentionText = lv_color_hex(p.mention_text);
  kBadgeMuted = lv_color_hex(p.badge_muted); kError = lv_color_hex(p.error);
  kWarning = lv_color_hex(p.warning); kEditorBg = lv_color_hex(p.editor_bg);
  kEditorText = lv_color_hex(p.editor_text); kFooterText = lv_color_hex(p.footer_text);
}
std::array<uint8_t, kWidth * kHeight * 3> screenshot_rgb{};
uint8_t screenshot_written[kHeight]{};
lv_display_t* simulator_display = nullptr;
uint64_t tickMs() {
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
}

std::string utf8ForCodepoint(uint32_t codepoint) {
  std::string result;
  if (codepoint <= 0x7f) result.push_back(static_cast<char>(codepoint));
  else if (codepoint <= 0x7ff) {
    result.push_back(static_cast<char>(0xc0 | (codepoint >> 6)));
    result.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
  } else if (codepoint <= 0xffff) {
    result.push_back(static_cast<char>(0xe0 | (codepoint >> 12)));
    result.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f)));
    result.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
  } else {
    result.push_back(static_cast<char>(0xf0 | (codepoint >> 18)));
    result.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3f)));
    result.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f)));
    result.push_back(static_cast<char>(0x80 | (codepoint & 0x3f)));
  }
  return result;
}

size_t offsetForVisibleSelection(size_t selected, size_t offset, size_t total,
                                 size_t visible) {
  if (total == 0 || visible == 0 || total <= visible) return 0;
  selected = std::min(selected, total - 1);
  const size_t max_offset = total - visible;
  if (selected < offset) offset = selected;
  else if (selected - offset >= visible) offset = selected - visible + 1;
  return std::min(offset, max_offset);
}

bool randomChannelSecret(std::vector<uint8_t>& secret) {
  secret.assign(16, 0);
  size_t offset = 0;
  while (offset < secret.size()) {
    const ssize_t count = ::getrandom(secret.data() + offset, secret.size() - offset, 0);
    if (count > 0) offset += static_cast<size_t>(count);
    else if (count < 0 && errno == EINTR) continue;
    else { secret.clear(); return false; }
  }
  return true;
}

auto channelMessageKey(const UiMessage& message) {
  return std::make_tuple(message.timestamp, message.outgoing, message.text);
}

bool isHexDigit(uint32_t codepoint) {
  return (codepoint >= '0' && codepoint <= '9') ||
         (codepoint >= 'a' && codepoint <= 'f') ||
         (codepoint >= 'A' && codepoint <= 'F');
}

lv_obj_t* label(lv_obj_t* parent, const char* text, int x, int y, int w, int h,
                const lv_font_t* font, lv_color_t color) {
  lv_obj_t* obj = lv_label_create(parent);
  const std::string display_text = emojiDisplayText(text);
  lv_label_set_text(obj, display_text.c_str());
  lv_obj_set_pos(obj, x, y);
  lv_obj_set_size(obj, w, h);
  lv_obj_set_style_text_font(obj, font, 0);
  lv_obj_set_style_text_color(obj, color, 0);
  lv_obj_set_style_text_opa(obj, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(obj, 0, 0);
  lv_label_set_long_mode(obj, LV_LABEL_LONG_DOT);
  return obj;
}

lv_obj_t* labelOnBaseline(lv_obj_t* parent, const char* text, int x,
                          int baseline_from_outer_top, int parent_border_width,
                          int w, int h, const lv_font_t* font, lv_color_t color) {
  const int baseline_offset = font->line_height - font->base_line;
  const int y = baseline_from_outer_top - parent_border_width - baseline_offset;
  return label(parent, text, x, y, w, h, font, color);
}

int richTextWidth(const std::string& text, const lv_font_t* font) {
  const std::string display = emojiDisplayText(text);
  return static_cast<int>(lv_text_get_width(display.c_str(),
      static_cast<uint32_t>(display.size()), font, 0));
}

size_t utf8Next(const std::string& text, size_t i) {
  if (i >= text.size()) return i;
  const unsigned char lead = static_cast<unsigned char>(text[i]);
  const size_t count = lead < 0x80 ? 1 : (lead & 0xe0) == 0xc0 ? 2 :
                       (lead & 0xf0) == 0xe0 ? 3 : (lead & 0xf8) == 0xf0 ? 4 : 1;
  return std::min(text.size(), i + count);
}

void addRichPlainLabel(lv_obj_t* parent, const std::string& text, int x, int y,
                       int width, int height, const lv_font_t* font, lv_color_t color) {
  if (text.empty() || width <= 0) return;
  lv_obj_t* item = lv_label_create(parent);
  const std::string display = emojiDisplayText(text);
  lv_label_set_text(item, display.c_str());
  lv_label_set_long_mode(item, LV_LABEL_LONG_CLIP);
  lv_obj_set_pos(item, x, y);
  lv_obj_set_size(item, width, height);
  lv_obj_set_style_text_font(item, font, 0);
  lv_obj_set_style_text_color(item, color, 0);
  lv_obj_set_style_text_opa(item, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(item, 0, 0);
  lv_obj_clear_flag(item, LV_OBJ_FLAG_SCROLLABLE);
}

void addMentionChip(lv_obj_t* parent, const std::string& name, int x, int y,
                    int font_size, const lv_font_t* font, int height) {
  const std::string shown = "@" + name;
  const int width = richTextWidth(shown, font) + (font_size <= 10 ? 6 : 8);
  lv_obj_t* chip = lv_obj_create(parent);
  lv_obj_remove_style_all(chip);
  lv_obj_set_pos(chip, x, y);
  lv_obj_set_size(chip, width, height);
  lv_obj_set_style_bg_color(chip, kAccent, 0);
  lv_obj_set_style_bg_opa(chip, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(chip, height / 2, 0);
  lv_obj_clear_flag(chip, LV_OBJ_FLAG_SCROLLABLE);
  const std::string display = emojiDisplayText(shown);
  lv_obj_t* text = lv_label_create(chip);
  lv_label_set_text(text, display.c_str());
  lv_label_set_long_mode(text, LV_LABEL_LONG_CLIP);
  lv_obj_set_pos(text, font_size <= 10 ? 3 : 4, 0);
  lv_obj_set_size(text, std::max(1, width - (font_size <= 10 ? 6 : 8)), height);
  lv_obj_set_style_text_font(text, font, 0);
  lv_obj_set_style_text_color(text, kMentionText, 0);
  lv_obj_set_style_text_opa(text, LV_OPA_COVER, 0);
  lv_obj_set_style_text_align(text, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_pad_all(text, 0, 0);
}

// Lay out complete mentions as indivisible chips. Plain text wraps by words,
// with a UTF-8 codepoint fallback for a single overlong word.
int addRichMessageBody(lv_obj_t* parent, const std::string& text, int max_width,
                       const lv_font_t* font, int font_size) {
  int x = 0, y = 0;
  const int line_height = font->line_height + 2;
  const int chip_height = font->line_height + 2;
  std::string line_text;
  int line_text_x = 0;
  auto flush_text = [&] {
    if (line_text.empty()) return;
    const int width = richTextWidth(line_text, font);
    addRichPlainLabel(parent, line_text, line_text_x, y, std::min(max_width - line_text_x, width + 1),
                      line_height, font, kText);
    line_text.clear();
  };
  auto newline = [&] { x = 0; y += line_height; };
  auto add_plain = [&](const std::string& plain) {
    size_t i = 0;
    while (i < plain.size()) {
      if (plain[i] == '\n') { flush_text(); newline(); ++i; continue; }
      const bool whitespace = plain[i] == ' ' || plain[i] == '\t' || plain[i] == '\r';
      size_t j = i;
      while (j < plain.size() && plain[j] != '\n' &&
             ((plain[j] == ' ' || plain[j] == '\t' || plain[j] == '\r') == whitespace))
        j = utf8Next(plain, j);
      std::string token = plain.substr(i, j - i);
      int width = richTextWidth(token, font);
      if (x && x + width > max_width) { flush_text(); newline(); }
      if (width <= max_width) {
        if (line_text.empty()) line_text_x = x;
        line_text += token;
        x += width;
      } else {
        size_t p = 0;
        while (p < token.size()) {
          size_t q = utf8Next(token, p);
          std::string chunk = token.substr(p, q - p);
          int chunk_width = richTextWidth(chunk, font);
          while (q < token.size() && richTextWidth(token.substr(p, utf8Next(token, q) - p), font) <= max_width) {
            q = utf8Next(token, q);
            chunk = token.substr(p, q - p);
            chunk_width = richTextWidth(chunk, font);
          }
          if (x && x + chunk_width > max_width) { flush_text(); newline(); }
          if (line_text.empty()) line_text_x = x;
          line_text += chunk;
          x += chunk_width;
          p = q;
          if (p < token.size()) { flush_text(); newline(); }
        }
      }
      i = j;
    }
  };
  for (const auto& part : parseChannelMentions(text)) {
    if (!part.mention) { add_plain(part.text); continue; }
    const int width = richTextWidth("@" + part.text, font) + 8;
    if (x && x + width > max_width) { flush_text(); newline(); }
    else flush_text();
    addMentionChip(parent, part.text, x, y, font_size, font, chip_height);
    x += width;
  }
  flush_text();
  return y + line_height;
}

void renderMentionPreview(lv_obj_t* parent, const std::string& body, int x, int y,
                          int width, int row_border_width) {
  std::string flat = body;
  std::replace(flat.begin(), flat.end(), '\n', ' ');
  int cursor = x;
  const int right = x + width;
  const int baseline = 18;
  const auto parts = parseChannelMentions(flat);
  bool truncated = false;
  for (const auto& part : parts) {
    if (part.mention) {
      const int chip_width = richTextWidth("@" + part.text, &lv_font_montserrat_14) + 8;
      if (cursor + chip_width > right) { truncated = true; break; }
      addMentionChip(parent, part.text, cursor, y + 2, 14, &lv_font_montserrat_14, 20);
      cursor += chip_width;
      continue;
    }
    const int available = right - cursor;
    const int full_width = richTextWidth(part.text, &lv_font_montserrat_16);
    const int label_y = y + baseline - row_border_width -
        (lv_font_montserrat_16.line_height - lv_font_montserrat_16.base_line);
    if (full_width <= available) {
      addRichPlainLabel(parent, part.text, cursor, label_y, full_width + 1, 20,
                        &lv_font_montserrat_16, kText);
      cursor += full_width;
      continue;
    }
    // Keep the truncation mark in the current font's supported ASCII set.
    constexpr char kTruncationMark[] = "...";
    const int ellipsis_width = richTextWidth(kTruncationMark, &lv_font_montserrat_16);
    const int text_budget = std::max(0, available - ellipsis_width);
    size_t end = 0;
    while (end < part.text.size()) {
      const size_t next = utf8Next(part.text, end);
      if (richTextWidth(part.text.substr(0, next), &lv_font_montserrat_16) > text_budget) break;
      end = next;
    }
    if (end) {
      const std::string prefix = part.text.substr(0, end);
      const int prefix_width = richTextWidth(prefix, &lv_font_montserrat_16);
      addRichPlainLabel(parent, prefix, cursor, label_y, prefix_width + 1, 20,
                        &lv_font_montserrat_16, kText);
      cursor += prefix_width;
    }
    if (cursor + ellipsis_width <= right)
      addRichPlainLabel(parent, kTruncationMark, cursor, label_y, ellipsis_width + 1, 20,
                        &lv_font_montserrat_16, kText);
    truncated = true;
    break;
  }
  (void)truncated;
}

bool explicitMessageSendFailure(const std::string& error) {
  // A timed-out command response is ambiguous: the Companion may have
  // accepted the send. Only explicit local/Companion rejection gets a fail mark.
  return error.find("Companion transport write failed") != std::string::npos ||
         error.find("Companion error code ") != std::string::npos ||
         error.find("message requires a 32-byte public key") != std::string::npos ||
         error.find("channel message must contain") != std::string::npos;
}

void addDeliveryIndicator(lv_obj_t* parent, int x, int y, bool delivered, bool failed) {
  if (delivered) {
    static const lv_point_precise_t points[] = {{0, 5}, {4, 9}, {12, 1}};
    lv_obj_t* check = lv_line_create(parent);
    lv_line_set_points(check, points, 3);
    lv_obj_set_pos(check, x, y);
    lv_obj_set_size(check, 14, 11);
    lv_obj_set_style_line_color(check, kAccent, 0);
    lv_obj_set_style_line_width(check, 2, 0);
    lv_obj_set_style_line_rounded(check, true, 0);
    lv_obj_clear_flag(check, LV_OBJ_FLAG_SCROLLABLE);
  } else if (failed) {
    labelOnBaseline(parent, "!", x + 2, 13, 1, 10, 15,
                    &lv_font_montserrat_14, kError);
  }
}

std::string truncateUtf8Codepoints(const std::string& text, size_t limit) {
  size_t i = 0;
  size_t count = 0;
  while (i < text.size() && count < limit) {
    const unsigned char lead = static_cast<unsigned char>(text[i]);
    size_t bytes = lead < 0x80 ? 1 : (lead & 0xE0) == 0xC0 ? 2 :
                   (lead & 0xF0) == 0xE0 ? 3 : (lead & 0xF8) == 0xF0 ? 4 : 1;
    if (i + bytes > text.size()) bytes = 1;
    for (size_t n = 1; n < bytes; ++n) {
      if ((static_cast<unsigned char>(text[i + n]) & 0xC0) != 0x80) {
        bytes = 1;
        break;
      }
    }
    i += bytes;
    ++count;
  }
  return text.substr(0, i);
}

void stylePanel(lv_obj_t* obj, lv_color_t background) {
  lv_obj_set_style_bg_color(obj, background, 0);
  lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(obj, kLine, 0);
  lv_obj_set_style_border_width(obj, 1, 0);
  lv_obj_set_style_radius(obj, 4, 0);
  lv_obj_set_style_pad_all(obj, 0, 0);
}

void simulatorFlush(lv_display_t* display, const lv_area_t* area, uint8_t* pixels) {
  (void)display;
  const int width = lv_area_get_width(area);
  for (int y = area->y1; y <= area->y2; ++y) {
    if (y < 0 || y >= kHeight) continue;
    for (int x = area->x1; x <= area->x2; ++x) {
      if (x < 0 || x >= kWidth) continue;
      const size_t source = (static_cast<size_t>(y - area->y1) * width + (x - area->x1)) * 2;
      uint16_t packed;
      std::memcpy(&packed, pixels + source, sizeof(packed));
      const size_t dest = (static_cast<size_t>(y) * kWidth + x) * 3;
      screenshot_rgb[dest] = static_cast<uint8_t>(((packed >> 11) & 0x1f) * 255 / 31);
      screenshot_rgb[dest + 1] = static_cast<uint8_t>(((packed >> 5) & 0x3f) * 255 / 63);
      screenshot_rgb[dest + 2] = static_cast<uint8_t>((packed & 0x1f) * 255 / 31);
    }
    screenshot_written[y] = 1;
  }
  lv_display_flush_ready(display);
}

void appendText(lv_obj_t* parent, const std::string& value, int x, int y, int w, int h,
                const lv_font_t* font, lv_color_t color) {
  label(parent, value.c_str(), x, y, w, h, font, color);
}

std::string messageDateTime(uint32_t timestamp, UiLanguage language) {
  if (!timestamp) return uiText(language, "message.unknown_time");
  const std::time_t raw = static_cast<std::time_t>(timestamp);
  std::tm value{};
  if (!localtime_r(&raw, &value)) return uiText(language, "message.unknown_time");
  char text[24]{};
  std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &value);
  return text;
}

std::string messageHops(uint8_t path_len) {
  if (path_len == 0xff) return "?h";
  return std::to_string(path_len) + "h";
}

std::pair<std::string, std::string> messageDisplayParts(const UiMessage& message,
                                                       bool direct_conversation) {
  if (!direct_conversation && !message.outgoing && message.sender == "Channel") {
    // MeshCore group text is carried as "node name: message". Keep that raw
    // Companion text in history, but present its sender and body separately.
    const size_t separator = message.text.find(": ");
    if (separator != std::string::npos && separator > 0)
      return {message.text.substr(0, separator), message.text.substr(separator + 2)};
  }
  return {message.sender, message.text};
}

std::string channelConfigKey(const Channel& channel) {
  const auto fingerprint = channelSecretFingerprint(channel.secret.data(), channel.secret.size());
  return std::to_string(channel.index) + ":" +
      hex(reinterpret_cast<const uint8_t*>(channel.name.data()), channel.name.size()) + ":" +
      hex(fingerprint.data(), fingerprint.size());
}
} // namespace

CompanionUi::CompanionUi(CompanionTools& companion, std::vector<Channel> channels,
                         std::string state_directory,
                         std::vector<uint8_t> companion_public_key)
    : companion_(companion),
      keyboard_layout_store_(state_directory.empty() ? std::string() : state_directory + "/keyboard-layout"),
      language_store_(state_directory.empty() ? std::string() : state_directory + "/language"),
      theme_store_(state_directory.empty() ? std::string() : state_directory + "/theme"),
      history_store_(state_directory.empty() ? ChannelHistoryStore::defaultDirectory() : state_directory),
      direct_history_store_(state_directory.empty() ? ChannelHistoryStore::defaultDirectory() : state_directory),
      repeater_login_store_(state_directory.empty() ? ChannelHistoryStore::defaultDirectory() : state_directory),
      channels_(std::move(channels)) {
  keyboard_layout_ = keyboard_layout_store_.load();
  keyboard_layout_selection_ = keyboard_layout_ == KeyboardLayout::PolishProgrammer ? 1 : 0;
  language_ = language_store_.load();
  language_selection_ = uiLanguageIndex(language_);
  theme_ = theme_store_.load();
  theme_selection_ = theme_ == UiTheme::Dusk ? 1 : theme_ == UiTheme::Paper ? 2 : 0;
  applyPalette(theme_);
  setCompanionPublicKey(companion_public_key);
  display_ = lv_display_get_default();
  if (!display_) {
    display_ = lv_display_create(kWidth, kHeight);
    lv_display_set_default(display_);
  }
  lv_display_set_resolution(display_, kWidth, kHeight);
  lv_theme_default_init(display_, kAccent, lv_color_hex(uiPalette(theme_).focus), true,
                        &lv_font_montserrat_14);
  root_ = lv_obj_create(lv_screen_active());
  lv_obj_remove_style_all(root_);
  lv_obj_set_size(root_, kWidth, kHeight);
  lv_obj_set_pos(root_, 0, 0);
  lv_obj_set_style_bg_color(root_, kBg, 0);
  lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
  lv_obj_clear_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
  status_header_ = std::make_unique<CompactStatusHeader>(root_);
  status_header_->setTheme(theme_);
  render();
}

CompanionUi::~CompanionUi() {
  status_header_.reset();  // cancel its LVGL animations before deleting their parent objects
  if (root_) lv_obj_delete(root_);
}

const std::vector<UiMessage>& CompanionUi::messages() const {
  messages_test_cache_.clear();
  std::string error;
  if (direct_conversation_) {
    auto found = direct_history_indexes_.find(direct_contact_key_);
    if (found != direct_history_indexes_.end()) {
      std::vector<StoredDirectMessage> stored;
      if (direct_history_store_.loadPage(found->second, 0, found->second.record_offsets.size(), stored, error)) {
        auto contact = std::find_if(contacts_.begin(), contacts_.end(), [&](const Contact& c) { return c.public_key == direct_contact_key_; });
        const std::string sender = contact == contacts_.end() ? tr("contact.unnamed") : contact->name;
        for (auto& m : stored) messages_test_cache_.push_back({std::move(m.text), std::move(m.state), m.outgoing ? "You" : sender, m.outgoing, m.sender_timestamp, m.path_len, m.received_timestamp, 0});
      }
      auto pending = direct_history_.find(direct_contact_key_);
      if (pending != direct_history_.end()) messages_test_cache_.insert(messages_test_cache_.end(), pending->second.begin(), pending->second.end());
      return messages_test_cache_;
    }
    auto pending = direct_history_.find(direct_contact_key_);
    return pending == direct_history_.end() ? messages_test_cache_ : pending->second;
  }
  if (selected_channel_ >= channels_.size()) return messages_test_cache_;
  const uint8_t slot = channels_[selected_channel_].index;
  auto found = channel_history_indexes_.find(slot);
  if (found != channel_history_indexes_.end()) {
    std::vector<StoredUiMessage> stored;
    if (history_store_.loadPage(found->second, 0, found->second.record_offsets.size(), stored, error))
      for (auto& m : stored) messages_test_cache_.push_back({std::move(m.text), std::move(m.state), m.outgoing ? "You" : "Channel", m.outgoing, m.timestamp});
    auto pending = history_.find(slot);
    if (pending != history_.end()) messages_test_cache_.insert(messages_test_cache_.end(), pending->second.begin(), pending->second.end());
    return messages_test_cache_;
  }
  auto pending = history_.find(slot);
  return pending == history_.end() ? messages_test_cache_ : pending->second;
}

size_t CompanionUi::messageCount() const {
  if (direct_conversation_) { auto it=direct_history_indexes_.find(direct_contact_key_);if(it!=direct_history_indexes_.end()){auto p=direct_history_.find(direct_contact_key_);return it->second.record_offsets.size()+(p==direct_history_.end()?0:p->second.size());}auto p=direct_history_.find(direct_contact_key_);return p==direct_history_.end()?0:p->second.size(); }
  if(selected_channel_>=channels_.size())return 0;const uint8_t slot=channels_[selected_channel_].index;auto it=channel_history_indexes_.find(slot);if(it!=channel_history_indexes_.end()){auto p=history_.find(slot);return it->second.record_offsets.size()+(p==history_.end()?0:p->second.size());}auto p=history_.find(slot);return p==history_.end()?0:p->second.size();
}

const UiMessage& CompanionUi::messageAt(size_t message_index) const {
  static const UiMessage empty{};
  std::string conversation_key;
  size_t persisted_count = 0;
  const std::vector<UiMessage>* pending = nullptr;
  if (direct_conversation_) {
    conversation_key = "dm:" + direct_contact_key_;
    auto index = direct_history_indexes_.find(direct_contact_key_);
    if (index != direct_history_indexes_.end()) persisted_count = index->second.record_offsets.size();
    auto p = direct_history_.find(direct_contact_key_);
    if (p != direct_history_.end()) pending = &p->second;
  } else if (selected_channel_ < channels_.size()) {
    const uint8_t slot = channels_[selected_channel_].index;
    auto config = channel_config_keys_.find(slot);
    if (config != channel_config_keys_.end()) conversation_key = "ch:" + std::to_string(slot) + ":" + config->second;
    auto index = channel_history_indexes_.find(slot);
    if (index != channel_history_indexes_.end()) persisted_count = index->second.record_offsets.size();
    auto p = history_.find(slot);
    if (p != history_.end()) pending = &p->second;
  }
  if (conversation_key.empty() || message_index >= messageCount()) return empty;
  constexpr size_t page_size = 16;
  const size_t page_start = (message_index / page_size) * page_size;
  if (message_page_key_ != conversation_key || page_start != message_page_start_) {
    message_page_start_ = page_start;
    message_page_cache_.clear();
    std::string error;
    if (direct_conversation_) {
      auto index = direct_history_indexes_.find(direct_contact_key_);
      if (index != direct_history_indexes_.end() && page_start < persisted_count) {
        std::vector<StoredDirectMessage> page;
        const size_t take = std::min(page_size, persisted_count - page_start);
        if (direct_history_store_.loadPage(index->second, page_start, take, page, error)) {
          auto contact = std::find_if(contacts_.begin(), contacts_.end(), [&](const Contact& c) { return c.public_key == direct_contact_key_; });
          const std::string sender = contact == contacts_.end() ? tr("contact.unnamed") : contact->name;
          for (auto& m : page) message_page_cache_.push_back({std::move(m.text), std::move(m.state), m.outgoing ? "You" : sender, m.outgoing, m.sender_timestamp, m.path_len, m.received_timestamp, 0});
        } else status_ = "History unavailable: " + error;
      }
    } else {
      auto index = channel_history_indexes_.find(channels_[selected_channel_].index);
      if (index != channel_history_indexes_.end() && page_start < persisted_count) {
        std::vector<StoredUiMessage> page;
        const size_t take = std::min(page_size, persisted_count - page_start);
        if (history_store_.loadPage(index->second, page_start, take, page, error))
          for (auto& m : page) message_page_cache_.push_back({std::move(m.text), std::move(m.state), m.outgoing ? "You" : "Channel", m.outgoing, m.timestamp});
        else status_ = "History unavailable: " + error;
      }
    }
    if (pending && page_start + page_size > persisted_count) {
      const size_t begin = page_start > persisted_count ? page_start - persisted_count : 0;
      for (size_t i = begin; i < pending->size() && message_page_cache_.size() < page_size; ++i)
        message_page_cache_.push_back((*pending)[i]);
    }
    message_page_key_ = conversation_key;
    ++message_page_loads_;
  }
  const size_t local = message_index - message_page_start_;
  return local < message_page_cache_.size() ? message_page_cache_[local] : empty;
}

void CompanionUi::invalidateMessagePage(){message_page_key_.clear();message_page_cache_.clear();message_page_start_=0;}

void CompanionUi::setConnectionError(const std::string& error) {
  if (share_active_) cancelSharePosition("share.connection_lost");
  if (advert_location_active_) cancelAdvertLocation();
  const size_t detail = error.rfind(": ");
  std::string status = detail == std::string::npos ? error : error.substr(detail + 2);
  if (status.empty()) status = "Connection failed";
  setStatus(status == "Connection failed" ? status : "Connection failed: " + status);
}
void CompanionUi::setChannels(std::vector<Channel> channels) {
  saveDraftFromWidget();
  const int old_selected_slot = selected_channel_ < channels_.size()
      ? channels_[selected_channel_].index : -1;
  const std::string old_config = selected_channel_ < channels_.size()
      ? channel_config_keys_[channels_[selected_channel_].index] : std::string();
  channels_ = std::move(channels);
  invalidateMessagePage();
  if (channels_.empty()) selected_channel_ = 0;
  else {
    auto old_slot = std::find_if(channels_.begin(), channels_.end(), [&](const Channel& channel) {
      return static_cast<int>(channel.index) == old_selected_slot;
    });
    selected_channel_ = old_slot == channels_.end()
        ? std::min(selected_channel_, channels_.size() - 1)
        : static_cast<size_t>(old_slot - channels_.begin());
  }
  channel_offset_ = offsetForVisibleSelection(selected_channel_, channel_offset_, channels_.size(), kMenuVisibleRows);
  loadPersistentChannels();
  if (screen_ == UiScreen::Conversation && selected_channel_ < channels_.size()) {
    const std::string new_config = channel_config_keys_[channels_[selected_channel_].index];
    if (!old_config.empty() && old_config != new_config) {
      const auto saved_draft = session_drafts_.find(currentDraftKey());
      draft_ = saved_draft == session_drafts_.end() ? std::string() : saved_draft->second;
      selected_message_ = messageCount() == 0 ? 0 : messageCount() - 1;
      message_offset_ = messageCount() > visibleMessageRows()
          ? messageCount() - visibleMessageRows() : 0;
      message_detail_open_ = false;
    }
  }
  if (screen_ != UiScreen::Service && screen_ != UiScreen::LanguageSettings) render();
}
void CompanionUi::setContacts(std::vector<Contact> contacts) {
  saveDraftFromWidget();
  const std::string selected_key = selected_contact_ < contacts_.size()
      ? contacts_[selected_contact_].public_key : std::string();
  contacts_ = std::move(contacts);
  for (const auto& contact : contacts_) {
    if (contact.type != 1) continue;
    std::vector<uint8_t> remote;
    if (!parseHex(contact.public_key, remote) || remote.size() != 32) continue;
    DirectMessageHistoryIndex index;
    std::string error;
    if (!direct_history_store_.openPaged(companion_public_key_, remote, index, error, false)) continue;
    if (!index.file_exists) continue;
    direct_unread_[contact.public_key] = index.unread;
    direct_history_indexes_[contact.public_key] = std::move(index);
  }
  sortContactsByActivity(selected_key, false);
  if (screen_ != UiScreen::Service && screen_ != UiScreen::LanguageSettings) render();
}

uint32_t CompanionUi::contactActivityTimestamp(const Contact& contact) const {
  uint32_t latest = contact.lastmod_timestamp;
  const auto found = direct_history_indexes_.find(contact.public_key);
  if(found!=direct_history_indexes_.end())for(uint32_t received:found->second.incoming_received_timestamps)latest=std::max(latest,received);
  return latest;
}

void CompanionUi::sortContactsByActivity(const std::string& preserve_public_key,
                                         bool capture_current_selection) {
  std::string selected_key = preserve_public_key;
  if (selected_key.empty() && capture_current_selection && selected_contact_ < contacts_.size())
    selected_key = contacts_[selected_contact_].public_key;

  auto folded_name = [](const std::string& name) {
    std::string folded = name;
    std::transform(folded.begin(), folded.end(), folded.begin(), [](unsigned char ch) {
      return static_cast<char>(ch < 0x80 ? std::tolower(ch) : ch);
    });
    return folded;
  };
  std::stable_sort(contacts_.begin(), contacts_.end(), [&](const Contact& left, const Contact& right) {
    const uint32_t left_activity = contactActivityTimestamp(left);
    const uint32_t right_activity = contactActivityTimestamp(right);
    if (left_activity != right_activity) return left_activity > right_activity;
    const std::string left_name = folded_name(left.name);
    const std::string right_name = folded_name(right.name);
    if (left_name != right_name) return left_name < right_name;
    return left.public_key < right.public_key;
  });

  if (contacts_.empty()) {
    selected_contact_ = contact_offset_ = 0;
    return;
  }
  if (!selected_key.empty()) {
    const auto selected = std::find_if(contacts_.begin(), contacts_.end(), [&](const Contact& contact) {
      return contact.public_key == selected_key;
    });
    if (selected != contacts_.end()) selected_contact_ = static_cast<size_t>(selected - contacts_.begin());
    else selected_contact_ = std::min(selected_contact_, contacts_.size() - 1);
  } else {
    selected_contact_ = std::min(selected_contact_, contacts_.size() - 1);
  }
  contact_offset_ = offsetForVisibleSelection(selected_contact_, contact_offset_, contacts_.size(), 4);
}

bool CompanionUi::noteAdvertActivity(const std::vector<uint8_t>& public_key,
                                     uint32_t local_timestamp) {
  if (public_key.size() != 32) return false;
  const std::string key = hex(public_key.data(), public_key.size());
  const auto found = std::find_if(contacts_.begin(), contacts_.end(), [&](const Contact& contact) {
    return contact.public_key == key;
  });
  if (found == contacts_.end()) return false;
  found->lastmod_timestamp = std::max(found->lastmod_timestamp, local_timestamp);
  sortContactsByActivity();
  if (screen_ == UiScreen::Contacts) render();
  return true;
}
bool CompanionUi::setCompanionPublicKey(const std::vector<uint8_t>& public_key) {
  if (public_key.size() != 32 ||
      !std::any_of(public_key.begin(), public_key.end(), [](uint8_t byte) { return byte != 0; })) {
    status_ = "History is session-only until Companion identity is verified";
    if (screen_ != UiScreen::Service && screen_ != UiScreen::LanguageSettings) render();
    return false;
  }
  if (companion_public_key_ == public_key) return true;
  const bool preserve_session = companion_public_key_.empty();
  if (!preserve_session && companion_public_key_ != public_key) {
    history_.clear();
    unread_.clear();
    direct_history_.clear();
    channel_history_indexes_.clear();
    direct_history_indexes_.clear();
    direct_unread_.clear();
    session_drafts_.clear();
    loaded_history_keys_.clear();
    draft_.clear();
  }
  invalidateMessagePage();
  companion_public_key_ = public_key;
  loadPersistentChannels(preserve_session);
  if (screen_ != UiScreen::Service) render();
  return true;
}
void CompanionUi::setLocalNodeName(std::string node_name) {
  if (local_node_name_ == node_name) return;
  local_node_name_ = std::move(node_name);
  if (screen_ == UiScreen::Conversation && composer_focused_) render();
}

size_t CompanionUi::messagePayloadByteCount() const {
  return draft_.size() + (direct_conversation_ ? 0 : local_node_name_.size() + 2);
}

size_t CompanionUi::messagePayloadByteLimit() const {
  return kCompanionTextPayloadLimit;
}

size_t CompanionUi::messageDraftByteLimit() const {
  const size_t sender_prefix_bytes = direct_conversation_ ? 0 : local_node_name_.size() + 2;
  return sender_prefix_bytes >= kCompanionTextPayloadLimit
      ? 0 : kCompanionTextPayloadLimit - sender_prefix_bytes;
}

size_t CompanionUi::messagePayloadBytesRemaining() const {
  const size_t count = messagePayloadByteCount();
  return count >= kCompanionTextPayloadLimit ? 0 : kCompanionTextPayloadLimit - count;
}

size_t CompanionUi::messagePayloadBytesOver() const {
  const size_t count = messagePayloadByteCount();
  return count > kCompanionTextPayloadLimit ? count - kCompanionTextPayloadLimit : 0;
}

bool CompanionUi::messageMentionsLocalName(size_t index) const {
  if (direct_conversation_ || local_node_name_.empty() || index >= messageCount()) return false;
  const UiMessage& message = messageAt(index);
  if (message.outgoing) return false;
  const auto parts = messageDisplayParts(message, false);
  for (const auto& part : parseChannelMentions(parts.second))
    if (part.mention && part.text == local_node_name_) return true;
  return false;
}

void CompanionUi::setStatus(const std::string& status) {
  if (status_ == status) return;
  status_ = status;
  if (screen_ == UiScreen::Channels || screen_ == UiScreen::Contacts ||
      screen_ == UiScreen::Service || screen_ == UiScreen::Conversation) render();
}

void CompanionUi::updateStatusHeader(bool companion_ready) {
  const bool changed = companion_ready_ != companion_ready;
  companion_ready_ = companion_ready;
  if (changed && !companion_ready_ && share_active_)
    cancelSharePosition("share.connection_lost");
  if (changed && !companion_ready_ && advert_location_active_)
    cancelAdvertLocation();
  if (status_header_) status_header_->pollDeviceStatus(companion_ready);
  if (changed && screen_ == UiScreen::Service) {
    if (companion_ready) requestSetupGpsStatus();
    render();
  }
}

void CompanionUi::setStatusHeaderForTest(const CompactStatusSnapshot& snapshot) {
  const bool changed = companion_ready_ != snapshot.companion_ready;
  companion_ready_ = snapshot.companion_ready;
  if (status_header_) status_header_->setSnapshotForTest(snapshot);
  if (changed && screen_ == UiScreen::Service) render();
}
void CompanionUi::expireRepeaterDiscoveryForTest() {
  repeater_discovery_deadline_ = std::chrono::steady_clock::now();
  pollCompanion(0);
}
void CompanionUi::showComposerForTest() { setFocus(true); }

void CompanionUi::setServiceState(const std::string& state, bool running, bool autostart,
                                 bool operation_busy, bool controls_busy) {
  const bool changed = service_state_text_ != state || service_running_ != running ||
                       service_autostart_ != autostart || service_busy_ != operation_busy;
  service_state_text_ = state;
  service_running_ = running;
  service_autostart_ = autostart;
  service_busy_ = operation_busy;
  service_controls_busy_ = controls_busy || operation_busy;
  if (changed && screen_ == UiScreen::Service) render();
}

ServiceAction CompanionUi::takeServiceAction() {
  ServiceAction action = service_action_;
  service_action_ = ServiceAction::None;
  return action;
}

void CompanionUi::setDisplaySleepTimeout(uint32_t seconds) {
  if (display_sleep_timeout_seconds_ == seconds) return;
  display_sleep_timeout_seconds_ = seconds;
  if (screen_ == UiScreen::Service) render();
}

bool CompanionUi::takeDisplaySleepTimeoutChanged() {
  const bool changed = display_sleep_timeout_changed_;
  display_sleep_timeout_changed_ = false;
  return changed;
}

void CompanionUi::setFocus(bool composer) {
  saveDraftFromWidget();
  if (composer) {
    if (message_detail_open_ && detail_scroll_)
      detail_scroll_position_ = lv_obj_get_scroll_y(detail_scroll_);
    if (!composer_focused_) {
      reading_message_offset_before_composer_ = message_offset_;
      message_selection_before_composer_ = selected_message_;
      has_reading_offset_snapshot_ = true;
    }
    message_detail_open_ = false;
    detail_hint_visible_ = false;
    detail_scroll_position_ = 0;
  }
  composer_focused_ = composer;
  if (!composer && editor_return_to_detail_) {
    message_detail_open_ = true;
    detail_hint_visible_ = false;
    editor_return_to_detail_ = false;
  }
  if (!composer && has_reading_offset_snapshot_ &&
      selected_message_ == message_selection_before_composer_) {
    message_offset_ = offsetForVisibleSelection(selected_message_,
        reading_message_offset_before_composer_, messageCount(), visibleMessageRows());
  } else {
    message_offset_ = offsetForVisibleSelection(selected_message_, message_offset_, messageCount(),
                                                visibleMessageRows());
  }
  if (!composer) has_reading_offset_snapshot_ = false;
  if (focus_target_) {
    lv_obj_set_style_bg_color(focus_target_, composer ? kFocus : kRow, 0);
    lv_obj_set_style_border_color(focus_target_, composer ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(focus_target_, composer ? 2 : 1, 0);
  }
  render();
}

size_t CompanionUi::visibleMessageRows() const {
  return composer_focused_ ? kComposerMessageRows : kReadingMessageRows;
}

void CompanionUi::key(UiKey key_value) {
  if (key_value == UiKey::Service && screen_ != UiScreen::Service) {
    saveDraftFromWidget();
    return_screen_ = screen_;
    service_overlay_ = true;
    screen_ = UiScreen::Service;
    service_selection_ = 0;
    requestSetupGpsStatus();
    render();
    return;
  }
  if (screen_ == UiScreen::KeyboardSettings) {
    if (key_value == UiKey::Back) {
      screen_ = UiScreen::Service;
      keyboard_layout_status_.clear();
      render();
    } else if (key_value == UiKey::Up || key_value == UiKey::Left) {
      keyboard_layout_selection_ = keyboard_layout_selection_ == 0 ? 1 : 0;
      keyboard_layout_status_.clear();
      render();
    } else if (key_value == UiKey::Down || key_value == UiKey::Right) {
      keyboard_layout_selection_ = (keyboard_layout_selection_ + 1) % 2;
      keyboard_layout_status_.clear();
      render();
    } else if (key_value == UiKey::Enter) {
      const KeyboardLayout choice = keyboard_layout_selection_ == 0
          ? KeyboardLayout::US : KeyboardLayout::PolishProgrammer;
      std::string error;
      if (keyboard_layout_store_.save(choice, error)) {
        keyboard_layout_ = choice;
        keyboard_layout_status_ = choice == KeyboardLayout::US ? "Saved: US" : "Saved: Polski";
      } else {
        keyboard_layout_status_ = "Setting could not be saved";
      }
      render();
    }
    return;
  }
  if (screen_ == UiScreen::LanguageSettings) {
    if (key_value == UiKey::Back) {
      screen_ = UiScreen::Service;
      language_status_.clear();
      render();
    } else if (key_value == UiKey::Up || key_value == UiKey::Left) {
      language_selection_ = (language_selection_ + uiLanguages().size() - 1) % uiLanguages().size();
      language_status_.clear();
      render();
    } else if (key_value == UiKey::Down || key_value == UiKey::Right) {
      language_selection_ = (language_selection_ + 1) % uiLanguages().size();
      language_status_.clear();
      render();
    } else if (key_value == UiKey::Enter) {
      const UiLanguage choice = uiLanguageAt(language_selection_);
      std::string error;
      if (language_store_.save(choice, error)) {
        language_ = choice;
        language_status_.clear();
      } else {
        language_status_ = "Setting could not be saved";
      }
      render();
    }
    return;
  }
  if (screen_ == UiScreen::ThemeSettings) {
    if (key_value == UiKey::Back) {
      screen_ = UiScreen::Service;
      theme_status_.clear();
      render();
    } else if (key_value == UiKey::Up || key_value == UiKey::Left ||
               key_value == UiKey::Down || key_value == UiKey::Right) {
      const bool backwards = key_value == UiKey::Up || key_value == UiKey::Left;
      theme_selection_ = backwards
          ? (theme_selection_ + kUiThemes.size() - 1) % kUiThemes.size()
          : (theme_selection_ + 1) % kUiThemes.size();
      theme_ = kUiThemes[theme_selection_];
      applyPalette(theme_);
      if (status_header_) status_header_->setTheme(theme_);
      std::string error;
      if (theme_store_.save(theme_, error)) theme_status_.clear();
      else theme_status_ = error;
      render();
    } else if (key_value == UiKey::Enter) {
      theme_ = kUiThemes[theme_selection_];
      applyPalette(theme_);
      if (status_header_) status_header_->setTheme(theme_);
      std::string error;
      if (theme_store_.save(theme_, error)) theme_status_.clear();
      else theme_status_ = error;
      render();
    }
    return;
  }
  if (screen_ == UiScreen::About) {
    if (key_value == UiKey::Back) {
      screen_ = UiScreen::Service;
      render();
    }
    return;
  }
  if (screen_ == UiScreen::ChannelManagement) {
    handleChannelManagementKey(key_value);
    return;
  }
  if ((screen_ == UiScreen::Channels || screen_ == UiScreen::Contacts ||
      screen_ == UiScreen::Tools || screen_ == UiScreen::Service) &&
      (key_value == UiKey::Left || key_value == UiKey::Right)) {
    const UiScreen tabs[] = {UiScreen::Channels, UiScreen::Contacts, UiScreen::Tools, UiScreen::Service};
    auto current = std::find(std::begin(tabs), std::end(tabs), screen_);
    size_t index = static_cast<size_t>(current - std::begin(tabs));
    index = key_value == UiKey::Right ? (index + 1) % std::size(tabs)
                                     : (index + std::size(tabs) - 1) % std::size(tabs);
    screen_ = tabs[index];
    service_overlay_ = false;
    if (screen_ == UiScreen::Service) {
      return_screen_ = UiScreen::Channels;
      requestSetupGpsStatus();
    }
    render();
    return;
  }
  if (screen_ == UiScreen::Tools) {
    if (key_value == UiKey::Back) { screen_ = UiScreen::Channels; render(); return; }
    if (key_value == UiKey::Enter) {
      if (tools_selection_ == 2) {
        tools_result_key_.clear();
        startRepeaterDiscovery();
      } else if (tools_selection_ == 3) {
        gnss_status_.reset();
        gnss_status_error_.clear();
        gnss_next_refresh_ = std::chrono::steady_clock::now();
        screen_ = UiScreen::GnssStatus;
        render();
        requestGnssStatus();
      } else if (tools_selection_ == 4) {
        beginSharePosition();
      } else {
        beginAdvertLocationChoice(tools_selection_ == 0);
      }
      return;
    }
    if (key_value == UiKey::Up || key_value == UiKey::Down) {
      tools_selection_ = key_value == UiKey::Up
          ? (tools_selection_ + 4) % 5 : (tools_selection_ + 1) % 5;
      tools_result_key_.clear();
      tools_result_error_ = false;
      render();
    }
    return;
  }
  if (screen_ == UiScreen::AdvertLocationChoice) {
    if (key_value == UiKey::Back) { screen_ = UiScreen::Tools; render(); return; }
    if (key_value == UiKey::Up || key_value == UiKey::Down) {
      advert_location_selection_ = key_value == UiKey::Up
          ? (advert_location_selection_ + 2) % 3
          : (advert_location_selection_ + 1) % 3;
      render();
    } else if (key_value == UiKey::Enter) {
      chooseAdvertLocationOption();
    }
    return;
  }
  if (screen_ == UiScreen::AdvertLocationWaiting) {
    if (key_value == UiKey::Back) cancelAdvertLocation();
    return;
  }
  if (screen_ == UiScreen::AdvertLocationFallback) {
    if (key_value == UiKey::Back) { screen_ = UiScreen::Tools; render(); return; }
    if (key_value == UiKey::Up || key_value == UiKey::Down) {
      advert_fallback_selection_ = advert_fallback_selection_ == 0 ? 1 : 0;
      render();
    } else if (key_value == UiKey::Enter) {
      if (advert_fallback_selection_ == 0) {
        sendAdvertWithLocation(std::nullopt);
      } else {
        screen_ = UiScreen::Tools;
        render();
      }
    }
    return;
  }
  if (screen_ == UiScreen::SharePositionDestinations) {
    if (key_value == UiKey::Back) { screen_ = UiScreen::Tools; render(); return; }
    if (share_destinations_.empty()) return;
    if (key_value == UiKey::Up || key_value == UiKey::Down) {
      share_destination_selection_ = key_value == UiKey::Up
          ? (share_destination_selection_ + share_destinations_.size() - 1) % share_destinations_.size()
          : (share_destination_selection_ + 1) % share_destinations_.size();
      share_destination_offset_ = offsetForVisibleSelection(share_destination_selection_,
          share_destination_offset_, share_destinations_.size(), 4);
      render();
    } else if (key_value == UiKey::Enter) chooseShareDestination();
    return;
  }
  if (screen_ == UiScreen::SharePositionConfirm) {
    if (key_value == UiKey::Back) { screen_ = UiScreen::SharePositionDestinations; render(); return; }
    if (key_value == UiKey::Up || key_value == UiKey::Down) {
      share_confirm_selection_ = key_value == UiKey::Up ? 0 : 1;
      render();
    } else if (key_value == UiKey::Enter) {
      if (share_confirm_selection_ == 0) confirmSharePosition();
      else { screen_ = UiScreen::Tools; render(); }
    }
    return;
  }
  if (screen_ == UiScreen::SharePositionWaiting) {
    if (key_value == UiKey::Back) cancelSharePosition("share.cancelled", false);
    return;
  }
  if (screen_ == UiScreen::SharePositionResult) {
    if (key_value == UiKey::Back || key_value == UiKey::Enter) {
      screen_ = UiScreen::Tools;
      render();
    }
    return;
  }
  if (screen_ == UiScreen::GnssStatus) {
    if (key_value == UiKey::Back) {
      screen_ = UiScreen::Tools;
      render();
    } else if (key_value == UiKey::Refresh && !gnss_request_pending_) {
      requestGnssStatus();
    }
    return;
  }
  if (screen_ == UiScreen::RepeaterDiscovery) {
    if (key_value == UiKey::Back) { screen_ = UiScreen::Tools; render(); return; }
    if (key_value == UiKey::Refresh && repeater_discovery_state_ != RepeaterDiscoveryState::Scanning) {
      startRepeaterDiscovery();
      return;
    }
    if ((key_value == UiKey::Up || key_value == UiKey::Down ||
         key_value == UiKey::PageUp || key_value == UiKey::PageDown) &&
        !repeater_discovery_results_.empty()) {
      const size_t count = repeater_discovery_results_.size();
      if (key_value == UiKey::Up || key_value == UiKey::PageUp)
        repeater_discovery_selection_ = repeater_discovery_selection_ == 0
            ? count - 1 : repeater_discovery_selection_ - 1;
      else
        repeater_discovery_selection_ = (repeater_discovery_selection_ + 1) % count;
      repeater_discovery_offset_ = offsetForVisibleSelection(
          repeater_discovery_selection_, repeater_discovery_offset_, count, 2);
      render();
    }
    return;
  }
  if (screen_ == UiScreen::Service) {
    if (key_value == UiKey::Back) {
      screen_ = service_overlay_ ? return_screen_ : UiScreen::Channels;
      service_overlay_ = false;
      render();
      return;
    }
    if (key_value == UiKey::Up) {
      service_selection_ = service_selection_ == 0 ? 7 : service_selection_ - 1;
      render();
    } else if (key_value == UiKey::Down) {
      service_selection_ = (service_selection_ + 1) % 8;
      render();
    } else if (key_value == UiKey::Enter && !service_controls_busy_) {
      if (service_selection_ == 0)
        service_action_ = service_running_ ? ServiceAction::Stop : ServiceAction::Start;
      else if (service_selection_ == 1)
        service_action_ = service_autostart_ ? ServiceAction::Disable : ServiceAction::Enable;
      else if (service_selection_ == 2) {
        static constexpr uint32_t choices[] = {0, 10, 30, 60, 300};
        const auto current = std::find(std::begin(choices), std::end(choices),
                                       display_sleep_timeout_seconds_);
        const size_t index = current == std::end(choices) ? 1 :
            (static_cast<size_t>(current - std::begin(choices)) + 1) % std::size(choices);
        display_sleep_timeout_seconds_ = choices[index];
        display_sleep_timeout_changed_ = true;
        render();
      } else if (service_selection_ == 3) {
        toggleSetupGps();
      } else if (service_selection_ == 4) {
        keyboard_layout_selection_ = keyboard_layout_ == KeyboardLayout::PolishProgrammer ? 1 : 0;
        keyboard_layout_status_.clear();
        screen_ = UiScreen::KeyboardSettings;
        render();
      } else if (service_selection_ == 5) {
        language_selection_ = uiLanguageIndex(language_);
        language_status_.clear();
        screen_ = UiScreen::LanguageSettings;
        render();
      } else if (service_selection_ == 6) {
        theme_selection_ = theme_ == UiTheme::Dusk ? 1 : theme_ == UiTheme::Paper ? 2 : 0;
        theme_status_.clear();
        screen_ = UiScreen::ThemeSettings;
        render();
      } else {
        screen_ = UiScreen::About;
        render();
      }
    }
    return;
  }
  if (screen_ == UiScreen::Channels) {
    if (key_value == UiKey::Actions) {
      channel_notice_key_.clear();
      beginAddChannel();
      return;
    }
    if (key_value == UiKey::Refresh) {
      channel_notice_key_.clear();
      beginRemoveChannel();
      return;
    }
    if (channels_.empty()) return;
    if (key_value == UiKey::Down || key_value == UiKey::Right) {
      selected_channel_ = (selected_channel_ + 1) % channels_.size();
      channel_offset_ = offsetForVisibleSelection(selected_channel_, channel_offset_, channels_.size(), kMenuVisibleRows);
      channel_notice_key_.clear();
      render();
    } else if (key_value == UiKey::Up || key_value == UiKey::Left) {
      selected_channel_ = selected_channel_ == 0 ? channels_.size() - 1 : selected_channel_ - 1;
      channel_offset_ = offsetForVisibleSelection(selected_channel_, channel_offset_, channels_.size(), kMenuVisibleRows);
      channel_notice_key_.clear();
      render();
    } else if (key_value == UiKey::Enter) {
      openSelectedChannel();
    }
    return;
  }
  if (screen_ == UiScreen::Contacts) {
    if (key_value == UiKey::Back) { screen_ = UiScreen::Channels; render(); return; }
    if (key_value == UiKey::Actions && selected_contact_ < contacts_.size()) {
      openSelectedContactActions();
      return;
    }
    if (contacts_.empty()) return;
    if (key_value == UiKey::Down) {
      selected_contact_ = (selected_contact_ + 1) % contacts_.size();
      contact_offset_ = offsetForVisibleSelection(selected_contact_, contact_offset_, contacts_.size(), 4);
      render();
    } else if (key_value == UiKey::Up) {
      selected_contact_ = selected_contact_ == 0 ? contacts_.size() - 1 : selected_contact_ - 1;
      contact_offset_ = offsetForVisibleSelection(selected_contact_, contact_offset_, contacts_.size(), 4);
      render();
    } else if (key_value == UiKey::Enter) {
      openSelectedContact();
    }
    return;
  }
  if (screen_ == UiScreen::ContactActions) {
    if (key_value == UiKey::Back) { screen_ = UiScreen::Contacts; render(); return; }
    const size_t count = contactActionLabels().size();
    if (!count) return;
    if (key_value == UiKey::Down) {
      contact_action_selection_ = (contact_action_selection_ + 1) % count;
      contact_action_offset_ = offsetForVisibleSelection(
          contact_action_selection_, contact_action_offset_, count, 4);
      render();
    } else if (key_value == UiKey::Up) {
      contact_action_selection_ = contact_action_selection_ == 0 ? count - 1 : contact_action_selection_ - 1;
      contact_action_offset_ = offsetForVisibleSelection(
          contact_action_selection_, contact_action_offset_, count, 4);
      render();
    } else if (key_value == UiKey::Enter) {
      activateContactAction();
    }
    return;
  }
  if (screen_ == UiScreen::ContactRoute) {
    if (key_value == UiKey::Back) { screen_ = UiScreen::ContactActions; render(); return; }
    if (route_lookup_ == AdvertPathLookup::Error && key_value == UiKey::Enter) {
      querySavedAdvertPath();
      return;
    }
    if (route_lookup_ == AdvertPathLookup::Found && !saved_advert_path_.hop_ids.empty()) {
      const size_t visible = 4;
      const size_t last = saved_advert_path_.hop_ids.size() - 1;
      if (key_value == UiKey::Down) route_selected_hop_ = std::min(last, route_selected_hop_ + 1);
      else if (key_value == UiKey::Up) route_selected_hop_ = route_selected_hop_ ? route_selected_hop_ - 1 : 0;
      else if (key_value == UiKey::PageDown) route_selected_hop_ = std::min(last, route_selected_hop_ + visible);
      else if (key_value == UiKey::PageUp) route_selected_hop_ = route_selected_hop_ > visible ? route_selected_hop_ - visible : 0;
      else return;
      route_offset_ = offsetForVisibleSelection(route_selected_hop_, route_offset_,
                                                 saved_advert_path_.hop_ids.size(), visible);
      render();
    }
    return;
  }
  if (screen_ == UiScreen::RepeaterStatus) {
    if (key_value == UiKey::Back) {
      if (content_) repeater_status_scroll_y_ = lv_obj_get_scroll_y(content_);
      screen_ = UiScreen::ContactActions;
      render();
    } else if (key_value == UiKey::Up || key_value == UiKey::Down ||
               key_value == UiKey::PageUp || key_value == UiKey::PageDown) {
      if (content_) {
        const int amount = key_value == UiKey::PageUp || key_value == UiKey::PageDown ? 82 : 24;
        const int direction = key_value == UiKey::Up || key_value == UiKey::PageUp ? 1 : -1;
        lv_obj_scroll_by_bounded(content_, 0, direction * amount, LV_ANIM_OFF);
        repeater_status_scroll_y_ = lv_obj_get_scroll_y(content_);
      }
    } else if (key_value == UiKey::Refresh) {
      requestRepeaterStatus();
    }
    return;
  }
  if (screen_ == UiScreen::RepeaterNeighbours) {
    if (key_value == UiKey::Back) {
      if (content_) repeater_neighbours_scroll_y_ = lv_obj_get_scroll_y(content_);
      screen_ = UiScreen::ContactActions;
      render();
      return;
    }
    if (key_value == UiKey::Refresh) {
      requestRepeaterNeighbours(0);
      return;
    }
    if (key_value == UiKey::Up || key_value == UiKey::Down ||
        key_value == UiKey::PageUp || key_value == UiKey::PageDown) {
      if (!content_) return;
      const int amount = key_value == UiKey::PageUp || key_value == UiKey::PageDown ? 72 : 18;
      const int direction = key_value == UiKey::Up || key_value == UiKey::PageUp ? 1 : -1;
      lv_obj_update_layout(content_);
      lv_obj_scroll_by_bounded(content_, 0, direction * amount, LV_ANIM_OFF);
      repeater_neighbours_scroll_y_ = lv_obj_get_scroll_y(content_);
      if (direction < 0 && repeater_neighbours_state_ == RepeaterNeighboursState::Ready &&
          repeater_neighbours_.size() < repeater_neighbour_total_ &&
          lv_obj_get_scroll_bottom(content_) <= 0)
        requestRepeaterNeighbours(static_cast<uint16_t>(repeater_neighbours_.size()));
    }
    return;
  }
  if (screen_ == UiScreen::RepeaterLogin) {
    if (key_value == UiKey::Back) { screen_ = UiScreen::ContactActions; render(); return; }
    if (repeater_login_state_ == RepeaterLoginState::Options) {
      if (key_value == UiKey::Up || key_value == UiKey::Left) {
        login_option_selection_ = login_option_selection_ == 0 ? 2 : login_option_selection_ - 1;
        render();
      } else if (key_value == UiKey::Down || key_value == UiKey::Right) {
        login_option_selection_ = (login_option_selection_ + 1) % 3;
        render();
      } else if (key_value == UiKey::Enter) {
        if (login_option_selection_ == 0)
          startRepeaterLogin("", RepeaterPasswordChoice::Empty, true, false);
        else if (login_option_selection_ == 1)
          startRepeaterLogin("hello", RepeaterPasswordChoice::Hello, true, false);
        else {
          login_custom_password_.clear();
          login_custom_remember_ = false;
          login_custom_remember_focus_ = false;
          screen_ = UiScreen::RepeaterPassword;
          render();
        }
      }
    } else if ((repeater_login_state_ == RepeaterLoginState::Success ||
                repeater_login_state_ == RepeaterLoginState::UnexpectedResponse ||
                repeater_login_state_ == RepeaterLoginState::CommandError ||
                repeater_login_state_ == RepeaterLoginState::ResetDone) && key_value == UiKey::Enter) {
      screen_ = UiScreen::ContactActions;
      render();
    }
    return;
  }
  if (screen_ == UiScreen::RepeaterPassword) {
    if (key_value == UiKey::Back) { screen_ = UiScreen::RepeaterLogin; render(); return; }
    if (key_value == UiKey::Tab) {
      if (textarea_) login_custom_password_ = lv_textarea_get_text(textarea_);
      login_custom_remember_focus_ = !login_custom_remember_focus_;
      render();
      return;
    }
    if (key_value == UiKey::Enter || key_value == UiKey::Send) {
      if (login_custom_remember_focus_) {
        login_custom_remember_ = !login_custom_remember_;
        render();
      } else {
        if (textarea_) login_custom_password_ = lv_textarea_get_text(textarea_);
        if (login_custom_password_.empty()) {
          login_status_ = "Enter a custom password (1–15 characters)";
          render();
        } else {
          startRepeaterLogin(login_custom_password_, RepeaterPasswordChoice::Custom,
                             login_custom_remember_, false);
        }
      }
      return;
    }
    if (key_value == UiKey::Backspace && textarea_) {
      lv_textarea_delete_char(textarea_);
      login_custom_password_ = lv_textarea_get_text(textarea_);
      return;
    }
    if (key_value == UiKey::Delete && textarea_) {
      lv_textarea_delete_char_forward(textarea_);
      login_custom_password_ = lv_textarea_get_text(textarea_);
      return;
    }
    if (!login_custom_remember_focus_ && textarea_) {
      if (key_value == UiKey::Left) lv_textarea_cursor_left(textarea_);
      else if (key_value == UiKey::Right) lv_textarea_cursor_right(textarea_);
      else if (key_value == UiKey::Up) lv_textarea_cursor_up(textarea_);
      else if (key_value == UiKey::Down) lv_textarea_cursor_down(textarea_);
    }
    return;
  }
  if (screen_ == UiScreen::LoginTimeoutActions) {
    if (key_value == UiKey::Back) { screen_ = UiScreen::ContactActions; render(); return; }
    if (key_value == UiKey::Up) timeout_retry_selection_ = timeout_retry_selection_ == 0 ? 4 : timeout_retry_selection_ - 1;
    else if (key_value == UiKey::Down) timeout_retry_selection_ = (timeout_retry_selection_ + 1) % 5;
    else if (key_value == UiKey::Enter) {
      if (timeout_retry_selection_ == 0) {
        startRepeaterLogin(login_password_, login_choice_, login_custom_remember_, login_from_saved_);
      } else if (timeout_retry_selection_ == 1) {
        resetRepeaterPath(true);
      } else if (timeout_retry_selection_ == 2) {
        openLoginOptions(true);
      } else if (timeout_retry_selection_ == 3) {
        resetRepeaterPath(false);
      } else {
        screen_ = UiScreen::ContactActions;
        render();
      }
    }
    render();
    return;
  }
  if (screen_ == UiScreen::ResetPathConfirm) {
    if (key_value == UiKey::Back) { screen_ = UiScreen::ContactActions; render(); return; }
    if (key_value == UiKey::Enter) resetRepeaterPath(false);
    return;
  }
  if (key_value == UiKey::Back) {
    if (screen_ == UiScreen::Conversation && composer_focused_) {
      setFocus(false);
      return;
    }
    if (message_detail_open_ && !composer_focused_) {
      message_detail_open_ = false;
      detail_hint_visible_ = false;
      detail_scroll_position_ = 0;
      if (!direct_conversation_ && !active_reply_sender_.empty()) {
        // The sender-specific reply is already stored under its own key.
        // Return to the ordinary channel draft before list-level Tab editing.
        active_reply_sender_.clear();
        const auto ordinary = session_drafts_.find(currentDraftKey());
        draft_ = ordinary == session_drafts_.end() ? std::string() : ordinary->second;
      }
      render();
      return;
    }
    saveDraftFromWidget();
    if (direct_conversation_) session_drafts_[currentDraftKey()] = draft_;
    else if (selected_channel_ < channels_.size())
      session_drafts_[currentDraftKey()] = draft_;
    screen_ = direct_conversation_ ? UiScreen::Contacts : UiScreen::Channels;
    direct_conversation_ = false;
    active_reply_sender_.clear();
    composer_focused_ = false;
    render();
    return;
  }
  if (key_value == UiKey::Tab) {
    // Tab has a single direction: open the editor from conversation reading.
    // Esc is the only route back to reading.
    if (screen_ == UiScreen::Conversation && !composer_focused_) setFocus(true);
    return;
  }
  if (key_value == UiKey::Send) {
    if (composer_focused_) sendDraft();
    return;
  }
  if (key_value == UiKey::Enter) {
    if (composer_focused_ && textarea_) {
      lv_textarea_add_char(textarea_, '\n');
      saveDraftFromWidget();
      render();
    } else if (message_detail_open_) {
      editor_return_to_detail_ = true;
      std::string reply_prefix;
      if (!direct_conversation_ && selected_message_ < messageCount()) {
        const UiMessage& message = messageAt(selected_message_);
        std::string sender = message.outgoing ? local_node_name_ : message.sender;
        if (!message.outgoing && message.sender == "Channel")
          sender = messageDisplayParts(message, false).first;
        if (!sender.empty() && sender != "Channel") {
          reply_prefix = "@[" + sender + "] ";
          active_reply_sender_ = sender;
          const auto saved_reply = session_drafts_.find(currentDraftKey());
          if (saved_reply != session_drafts_.end() && !saved_reply->second.empty())
            draft_ = saved_reply->second;
          else
            draft_ = reply_prefix;
        } else {
          active_reply_sender_.clear();
        }
        session_drafts_[currentDraftKey()] = draft_;
      } else {
        active_reply_sender_.clear();
      }
      setFocus(true);
      if (!reply_prefix.empty() && textarea_) {
        size_t characters = 0;
        for (unsigned char ch : reply_prefix) if ((ch & 0xc0) != 0x80) ++characters;
        lv_textarea_set_cursor_pos(textarea_, static_cast<int32_t>(characters));
        updateCompositionCursor();
      }
    } else if (!message_detail_open_ && messageCount() != 0) {
      detail_scroll_position_ = 0;
      message_detail_open_ = true;
      detail_hint_visible_ = true;
      detail_hint_deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(3);
      render();
    }
    return;
  }
  if (message_detail_open_ && !composer_focused_) {
    if (key_value == UiKey::Up) scrollMessageDetail(-1);
    else if (key_value == UiKey::Down) scrollMessageDetail(1);
    else if (key_value == UiKey::PageUp) scrollMessageDetail(-1, true);
    else if (key_value == UiKey::PageDown) scrollMessageDetail(1, true);
    else if (key_value == UiKey::Home) {
      detail_scroll_position_ = 0;
      if (detail_scroll_) lv_obj_scroll_to_y(detail_scroll_, 0, LV_ANIM_OFF);
    } else if (key_value == UiKey::End) {
      if (detail_scroll_)
        lv_obj_scroll_to_y(detail_scroll_, lv_obj_get_scroll_bottom(detail_scroll_), LV_ANIM_OFF);
      detail_scroll_position_ = detail_scroll_ ? lv_obj_get_scroll_y(detail_scroll_) : detail_scroll_position_;
    }
    return;
  }
  if (composer_focused_ && textarea_) {
    if (key_value == UiKey::Backspace) {
      lv_textarea_delete_char(textarea_);
      preserved_snapshot_drafts_.erase(currentDraftKey());
      saveDraftFromWidget();
      updateMessageByteIndicator();
    } else if (key_value == UiKey::Delete) {
      lv_textarea_delete_char_forward(textarea_);
      preserved_snapshot_drafts_.erase(currentDraftKey());
      saveDraftFromWidget();
      updateMessageByteIndicator();
    } else if (key_value == UiKey::Left) {
      lv_textarea_cursor_left(textarea_);
    } else if (key_value == UiKey::Right) {
      lv_textarea_cursor_right(textarea_);
    } else if (key_value == UiKey::Up) {
      lv_textarea_cursor_up(textarea_);
    } else if (key_value == UiKey::Down) {
      lv_textarea_cursor_down(textarea_);
    }
    updateCompositionCursor();
    return;
  }
  if (key_value == UiKey::Up || key_value == UiKey::PageUp || key_value == UiKey::Home)
    moveMessageSelection(-1);
  else if (key_value == UiKey::Down || key_value == UiKey::PageDown || key_value == UiKey::End)
    moveMessageSelection(1);
}

std::string CompanionUi::currentDraftKey() const {
  if (direct_conversation_)
    return "dm:" + hex(companion_public_key_.data(), companion_public_key_.size()) + ":" + direct_contact_key_;
  if (selected_channel_ >= channels_.size()) return {};
  std::string key = channelConfigKey(channels_[selected_channel_]);
  if (!active_reply_sender_.empty()) {
    key += ":reply:";
    key += hex(reinterpret_cast<const uint8_t*>(active_reply_sender_.data()),
                active_reply_sender_.size());
  }
  return key;
}

void CompanionUi::moveMessageSelection(int direction) {
  const size_t count = messageCount();
  if (count == 0) return;
  if (direction < 0) selected_message_ = selected_message_ == 0 ? 0 : selected_message_ - 1;
  else selected_message_ = std::min(selected_message_ + 1, count - 1);
  message_offset_ = offsetForVisibleSelection(selected_message_, message_offset_, count,
                                              visibleMessageRows());
  render();
}

void CompanionUi::scrollMessageDetail(int direction, bool page) {
  if (!detail_scroll_) return;
  const int32_t distance = page ? 76 : 18;
  lv_obj_scroll_by_bounded(detail_scroll_, 0, direction < 0 ? distance : -distance, LV_ANIM_OFF);
  detail_scroll_position_ = lv_obj_get_scroll_y(detail_scroll_);
}

int32_t CompanionUi::detailScrollPosition() const {
  return detail_scroll_ ? lv_obj_get_scroll_y(detail_scroll_) : detail_scroll_position_;
}

void CompanionUi::text(uint32_t codepoint) {
  if (screen_ == UiScreen::ChannelManagement && textarea_ &&
      channel_management_state_ == ChannelManagementState::NameEntry &&
      codepoint >= 0x20 && codepoint <= 0x10ffff) {
    const size_t bytes = codepoint <= 0x7f ? 1 : codepoint <= 0x7ff ? 2 :
                         codepoint <= 0xffff ? 3 : 4;
    const std::string current = lv_textarea_get_text(textarea_);
    if (current.size() + bytes > 31) return;
    const std::string encoded = utf8ForCodepoint(codepoint);
    lv_textarea_add_text(textarea_, encoded.c_str());
    channel_name_entry_ = lv_textarea_get_text(textarea_);
    return;
  }
  if (screen_ == UiScreen::ChannelManagement && textarea_ &&
      channel_management_state_ == ChannelManagementState::SharedKeyEntry &&
      isHexDigit(codepoint)) {
    const std::string current = lv_textarea_get_text(textarea_);
    if (current.size() >= 32) return;
    const char digit = static_cast<char>(codepoint);
    lv_textarea_add_char(textarea_, digit);
    channel_secret_entry_ = lv_textarea_get_text(textarea_);
    return;
  }
  if (screen_ == UiScreen::RepeaterPassword && !login_custom_remember_focus_ && textarea_ &&
      codepoint >= 0x20 && codepoint <= 0x7e && login_custom_password_.size() < 15) {
    const std::string encoded = utf8ForCodepoint(codepoint);
    lv_textarea_add_text(textarea_, encoded.c_str());
    login_custom_password_ = lv_textarea_get_text(textarea_);
    return;
  }
  if (!composer_focused_ || !textarea_ || codepoint < 0x20 || codepoint > 0x10ffff) return;
  const size_t utf8_bytes = codepoint <= 0x7f ? 1 : codepoint <= 0x7ff ? 2 :
                            codepoint <= 0xffff ? 3 : 4;
  if (draft_.size() + utf8_bytes > 512) return;
  const std::string encoded = utf8ForCodepoint(codepoint);
  lv_textarea_add_text(textarea_, encoded.c_str());
  saveDraftFromWidget();
  updateMessageByteIndicator();
  if (codepoint == '\n') {
    render();
    return;
  }
  updateCompositionCursor();
}

void CompanionUi::updateCompositionCursor() {
  if (!textarea_ || !composition_cursor_) return;
  lv_obj_update_layout(textarea_);
  lv_obj_t* text_label = lv_textarea_get_label(textarea_);
  lv_point_t point{};
  lv_label_get_letter_pos(text_label, lv_textarea_get_cursor_pos(textarea_), &point);
  const int32_t line_height = lv_font_get_line_height(
      lv_obj_get_style_text_font(textarea_, LV_PART_MAIN));
  const int32_t visible_height = lv_obj_get_content_height(textarea_);
  const int32_t scroll_y = lv_obj_get_scroll_y(textarea_);
  if (point.y < scroll_y) {
    lv_obj_scroll_to_y(textarea_, point.y, LV_ANIM_OFF);
  } else if (point.y + line_height > scroll_y + visible_height) {
    lv_obj_scroll_to_y(textarea_, point.y + line_height - visible_height, LV_ANIM_OFF);
  }
  lv_obj_update_layout(textarea_);
  lv_label_get_letter_pos(text_label, lv_textarea_get_cursor_pos(textarea_), &point);
  lv_area_t label_area{};
  lv_obj_get_coords(text_label, &label_area);
  lv_obj_set_pos(composition_cursor_, label_area.x1 + point.x,
                 label_area.y1 + point.y + 1);
  lv_obj_set_size(composition_cursor_, 2, std::max<int32_t>(12, line_height - 1));
}

void CompanionUi::updateMessageByteIndicator() {
  const size_t over = messagePayloadBytesOver();
  if (editor_hint_label_) {
    const std::string hint = tr(over ? "hint.composer_blocked" : "hint.composer_send");
    lv_label_set_text(editor_hint_label_, hint.c_str());
  }
  if (!message_bytes_label_) return;
  const std::string byte_info = over
      ? uiFormat(language_, "message.bytes_over", {{"over", std::to_string(over)}})
      : uiFormat(language_, "message.bytes_left", {{"count", std::to_string(messagePayloadBytesRemaining())}});
  lv_label_set_text(message_bytes_label_, byte_info.c_str());
  lv_obj_set_style_text_color(message_bytes_label_,
      over ? kError : kAccent, 0);
}

void CompanionUi::saveDraftFromWidget() {
  if (textarea_) {
    if (screen_ == UiScreen::RepeaterPassword) {
      login_custom_password_ = lv_textarea_get_text(textarea_);
      return;
    }
    draft_ = lv_textarea_get_text(textarea_);
    if (screen_ == UiScreen::Conversation &&
        (direct_conversation_ || selected_channel_ < channels_.size())) {
      session_drafts_[currentDraftKey()] = draft_;
      if (active_reply_sender_.empty()) {
        std::string error;
        if (direct_conversation_) {
          auto found = direct_history_indexes_.find(direct_contact_key_);
          if (found != direct_history_indexes_.end() &&
              !direct_history_store_.setDraft(found->second, draft_, error)) status_ = "Draft save failed";
        } else {
          const uint8_t slot = channels_[selected_channel_].index;
          auto found = channel_history_indexes_.find(slot);
          if (found != channel_history_indexes_.end() &&
              !history_store_.setDraft(found->second, draft_, error)) status_ = "Draft save failed";
        }
      }
    }
  }
}

void CompanionUi::loadPersistentChannels(bool preserve_session) {
  std::map<uint8_t, std::string> current_configs;
  for (const auto& channel : channels_) current_configs[channel.index] = channelConfigKey(channel);

  for (auto it = channel_config_keys_.begin(); it != channel_config_keys_.end();) {
    const auto current = current_configs.find(it->first);
    if (current == current_configs.end() || current->second != it->second) {
      history_[it->first].clear();
      channel_history_indexes_.erase(it->first);
      unread_[it->first] = 0;
      loaded_history_keys_.erase(it->first);
      it = channel_config_keys_.erase(it);
    } else {
      ++it;
    }
  }

  for (const auto& channel : channels_) {
    const uint8_t index = channel.index;
    const std::string& config_key = current_configs[index];
    channel_config_keys_[index] = config_key;
    if (companion_public_key_.size() != 32) continue; // session-only until identity is verified

    const std::string load_key = hex(companion_public_key_.data(), companion_public_key_.size()) + ":" + config_key;
    if (loaded_history_keys_[index] == load_key) continue;
    const bool has_session_data = preserve_session && !history_[index].empty();
    ChannelHistoryIndex paged;
    bool matched = false;
    std::string error;
    const auto fingerprint = channelSecretFingerprint(channel.secret.data(), channel.secret.size());
    if (!history_store_.openPaged(companion_public_key_, index, channel.name, fingerprint,
                                  paged, matched, error)) {
      status_ = "History unavailable: " + error;
      continue;
    }
    if (matched) {
      unread_[index] = paged.unread + (has_session_data ? unread_[index] : 0);
      status_ = "History restored";
      if (!paged.draft.empty()) preserved_snapshot_drafts_[config_key] = paged.draft;
      else preserved_snapshot_drafts_.erase(config_key);
      channel_history_indexes_[index] = std::move(paged);
      if (has_session_data) {
        auto& pending = history_[index];
        for (const auto& item : pending) {
          size_t ignored = 0;
          if (!history_store_.append(channel_history_indexes_[index],
              {item.timestamp, item.outgoing, item.state, item.text}, ignored, error)) {
            status_ = "History save failed";
            break;
          }
        }
        pending.clear();
        if (unread_[index] != channel_history_indexes_[index].unread)
          history_store_.setUnread(channel_history_indexes_[index], unread_[index], error);
      }
    }
    loaded_history_keys_[index] = load_key;
  }
  invalidateMessagePage();
}

void CompanionUi::persistChannel(uint8_t channel_index) {
  if (companion_public_key_.size() != 32) return;
  const auto channel = std::find_if(channels_.begin(), channels_.end(), [&](const Channel& item) {
    return item.index == channel_index;
  });
  if (channel == channels_.end()) return;

  std::string error;
  auto found=channel_history_indexes_.find(channel_index);
  if(found==channel_history_indexes_.end()){const auto fp=channelSecretFingerprint(channel->secret.data(),channel->secret.size());ChannelHistoryIndex index;bool matched=false;if(!history_store_.openPaged(companion_public_key_,channel_index,channel->name,fp,index,matched,error)||!matched){status_="History save failed";return;}found=channel_history_indexes_.emplace(channel_index,std::move(index)).first;}
  if (found->second.unread == unread_[channel_index]) return;
  if (!history_store_.setUnread(found->second, unread_[channel_index], error)) {
    status_ = "History save failed";
    if (screen_ == UiScreen::Conversation) render();
  }
}

void CompanionUi::persistDirect(const std::string& public_key) {
  if (companion_public_key_.size() != 32) return;
  std::vector<uint8_t> remote;
  if (!parseHex(public_key, remote) || remote.size() != 32) return;
  std::string error;
  auto found=direct_history_indexes_.find(public_key);
  if(found==direct_history_indexes_.end()){DirectMessageHistoryIndex index;if(!direct_history_store_.openPaged(companion_public_key_,remote,index,error,false)){status_="Direct history save failed";return;}found=direct_history_indexes_.emplace(public_key,std::move(index)).first;}
  if (found->second.unread == direct_unread_[public_key]) return;
  if (!direct_history_store_.setUnread(found->second, direct_unread_[public_key], error)) {
    status_ = "Direct history save failed";
    if (screen_ == UiScreen::Conversation) render();
  }
}

bool CompanionUi::ensureDirectHistory(const std::string& public_key) {
  if (direct_history_indexes_.find(public_key) != direct_history_indexes_.end()) return true;
  std::vector<uint8_t> remote;
  if (companion_public_key_.size() != 32 || !parseHex(public_key, remote) || remote.size() != 32) return false;
  DirectMessageHistoryIndex index;
  std::string error;
  if (!direct_history_store_.openPaged(companion_public_key_, remote, index, error, false)) {
    status_ = "History unavailable: " + error;
    return false;
  }
  direct_unread_[public_key] = index.unread;
  direct_history_indexes_[public_key] = std::move(index);
  return true;
}

void CompanionUi::openSelectedChannel() {
  if (selected_channel_ >= channels_.size()) return;
  active_reply_sender_.clear();
  unread_[channels_[selected_channel_].index] = 0;
  persistChannel(channels_[selected_channel_].index);
  direct_conversation_ = false;
  invalidateMessagePage();
  const std::string draft_key = currentDraftKey();
  const auto saved_draft = session_drafts_.find(draft_key);
  if (saved_draft != session_drafts_.end()) draft_ = saved_draft->second;
  else {
    const uint8_t slot = channels_[selected_channel_].index;
    auto index = channel_history_indexes_.find(slot);
    if (index != channel_history_indexes_.end()) draft_ = index->second.draft;
    else {
      auto legacy = preserved_snapshot_drafts_.find(channelConfigKey(channels_[selected_channel_]));
      draft_ = legacy == preserved_snapshot_drafts_.end() ? std::string() : legacy->second;
    }
    session_drafts_[draft_key] = draft_;
  }
  screen_ = UiScreen::Conversation;
  direct_conversation_ = false;
  composer_focused_ = false;
  message_detail_open_ = false;
  editor_return_to_detail_ = false;
  detail_hint_visible_ = false;
  detail_scroll_position_ = 0;
  selected_message_ = messageCount() == 0 ? 0 : messageCount() - 1;
  message_offset_ = messageCount() > visibleMessageRows()
                        ? messageCount() - visibleMessageRows() : 0;
  render();
}

void CompanionUi::openSelectedContact() {
  if (selected_contact_ >= contacts_.size()) return;
  const auto& contact = contacts_[selected_contact_];
  if (contact.type == 2) {
    openSelectedContactActions();
    return;
  }
  if (contact.type != 1) {
    status_ = "Chat is available for Companion contacts only";
    render();
    return;
  }
  std::vector<uint8_t> remote;
  if (!parseHex(contact.public_key, remote) || remote.size() != 32 || companion_public_key_.size() != 32) {
    status_ = "Contact or Companion identity is invalid";
    render();
    return;
  }
  direct_conversation_ = true;
  active_reply_sender_.clear();
  direct_contact_key_ = contact.public_key;
  ensureDirectHistory(direct_contact_key_);
  direct_unread_[direct_contact_key_] = 0;
  persistDirect(direct_contact_key_);
  invalidateMessagePage();
  const auto saved_draft = session_drafts_.find(currentDraftKey());
  if (saved_draft != session_drafts_.end()) draft_ = saved_draft->second;
  else {
    auto index = direct_history_indexes_.find(direct_contact_key_);
    draft_ = index == direct_history_indexes_.end() ? std::string() : index->second.draft;
    session_drafts_[currentDraftKey()] = draft_;
  }
  screen_ = UiScreen::Conversation;
  composer_focused_ = false;
  message_detail_open_ = false;
  detail_hint_visible_ = false;
  detail_scroll_position_ = 0;
  selected_message_ = messageCount() == 0 ? 0 : messageCount() - 1;
  message_offset_ = messageCount() > visibleMessageRows()
      ? messageCount() - visibleMessageRows() : 0;
  render();
}

void CompanionUi::openSelectedContactActions() {
  if (selected_contact_ >= contacts_.size()) return;
  saveDraftFromWidget();
  const auto& contact = contacts_[selected_contact_];
  route_contact_key_ = contact.public_key;
  route_contact_name_ = contact.name.empty() ? tr("contact.unnamed") : contact.name;
  contact_action_selection_ = 0;
  contact_action_offset_ = 0;
  loadRepeaterLogin();
  screen_ = UiScreen::ContactActions;
  render();
}

std::vector<std::string> CompanionUi::contactActionLabels() const {
  std::vector<std::string> labels{tr("contact.action.last_advert")};
  const auto found = std::find_if(contacts_.begin(), contacts_.end(), [&](const Contact& c) {
    return c.public_key == route_contact_key_;
  });
  if (found != contacts_.end() && found->type == 2) {
    labels.push_back(tr(saved_repeater_login_found_ ? "contact.action.login_remembered" :
                                                       "contact.action.login_repeater"));
    labels.push_back(tr("contact.action.status"));
    labels.push_back(tr("contact.action.neighbours"));
    if (saved_repeater_login_found_) {
      labels.push_back(tr("contact.action.change_login"));
      labels.push_back(tr("contact.action.forget_login"));
    }
    labels.push_back(tr("contact.action.reset_path"));
  }
  labels.push_back(tr("contact.action.return_contacts"));
  return labels;
}

void CompanionUi::loadRepeaterLogin() {
  saved_repeater_login_found_ = false;
  saved_repeater_login_ = {};
  std::vector<uint8_t> remote;
  std::string error;
  bool found = false;
  if (companion_public_key_.size() == 32 && parseHex(route_contact_key_, remote) && remote.size() == 32 &&
      repeater_login_store_.load(companion_public_key_, remote, saved_repeater_login_, found, error))
    saved_repeater_login_found_ = found;
  login_status_.clear();
}

void CompanionUi::openLoginOptions(bool changing) {
  login_changing_ = changing;
  login_from_saved_ = false;
  login_option_selection_ = 0;
  repeater_login_state_ = RepeaterLoginState::Options;
  login_status_.clear();
  login_role_.clear();
  screen_ = UiScreen::RepeaterLogin;
  render();
}

void CompanionUi::activateContactAction() {
  const auto actions = contactActionLabels();
  if (contact_action_selection_ >= actions.size()) return;
  if (contact_action_selection_ == 0) { querySavedAdvertPath(); return; }
  const bool repeater = selected_contact_ < contacts_.size() && contacts_[selected_contact_].type == 2;
  if (!repeater) { screen_ = UiScreen::Contacts; render(); return; }
  const bool is_return = contact_action_selection_ + 1 == actions.size();
  if (login_outstanding_ && !is_return) {
    login_status_ = "Login request is still waiting for a response";
    screen_ = UiScreen::RepeaterLogin;
    render();
    return;
  }
  size_t row = 1;
  if (contact_action_selection_ == row) {
    if (saved_repeater_login_found_) {
      const std::string password = saved_repeater_login_.choice == RepeaterPasswordChoice::Empty ? "" :
          saved_repeater_login_.choice == RepeaterPasswordChoice::Hello ? "hello" :
          saved_repeater_login_.custom_password;
      startRepeaterLogin(password, saved_repeater_login_.choice, true, true);
    } else {
      openLoginOptions(false);
    }
    return;
  }
  ++row;
  if (contact_action_selection_ == row) {
    requestRepeaterStatus();
    return;
  }
  ++row;
  if (contact_action_selection_ == row) {
    repeater_neighbours_contact_key_ = route_contact_key_;
    repeater_neighbours_state_ = RepeaterNeighboursState::Idle;
    repeater_neighbours_message_.clear();
    repeater_neighbours_.clear();
    repeater_neighbour_total_ = 0;
    repeater_neighbours_has_data_ = false;
    repeater_neighbours_stale_ = false;
    repeater_neighbours_scroll_y_ = 0;
    screen_ = UiScreen::RepeaterNeighbours;
    render();
    requestRepeaterNeighbours(0);
    return;
  }
  ++row;
  if (saved_repeater_login_found_) {
    if (contact_action_selection_ == row) { openLoginOptions(true); return; }
    ++row;
    if (contact_action_selection_ == row) {
      std::vector<uint8_t> remote;
      std::string error;
      if (parseHex(route_contact_key_, remote) && remote.size() == 32 &&
          repeater_login_store_.erase(companion_public_key_, remote, error)) {
        saved_repeater_login_found_ = false;
        saved_repeater_login_ = {};
        login_status_ = "Saved login forgotten";
      } else {
        login_status_ = "Could not forget saved login";
      }
      render();
      return;
    }
    ++row;
  }
  if (contact_action_selection_ == row) {
    repeater_login_state_ = RepeaterLoginState::ResetConfirm;
    screen_ = UiScreen::ResetPathConfirm;
    render();
    return;
  }
  screen_ = UiScreen::Contacts;
  render();
}

void CompanionUi::startRepeaterLogin(const std::string& password,
                                     RepeaterPasswordChoice choice, bool remember,
                                     bool from_saved) {
  if (login_outstanding_) {
    login_status_ = "A repeater login is already waiting for a response";
    screen_ = UiScreen::RepeaterLogin;
    render();
    return;
  }
  std::vector<uint8_t> remote;
  if (companion_public_key_.size() != 32 || !parseHex(route_contact_key_, remote) ||
      remote.size() != 32 || password.size() > 15) {
    repeater_login_state_ = RepeaterLoginState::CommandError;
    login_status_ = "Companion or repeater identity is unavailable";
    screen_ = UiScreen::RepeaterLogin;
    render();
    return;
  }
  login_password_ = password;
  login_choice_ = choice;
  login_custom_remember_ = remember;
  login_from_saved_ = from_saved;
  pending_login_public_key_ = remote;
  login_status_ = "Submitting login request...";
  screen_ = UiScreen::RepeaterLogin;
  LoginRequestResult result;
  std::string error;
  if (!companion_.sendLogin(remote, password, result, error, 2500)) {
    login_outstanding_ = false;
    repeater_login_state_ = RepeaterLoginState::CommandError;
    login_status_ = error.empty() ? "Could not send login request" : error;
    render();
    return;
  }
  if (ambiguous_login_public_key_.size() == 32 &&
      !std::equal(ambiguous_login_public_key_.begin(), ambiguous_login_public_key_.begin() + 6,
                  remote.begin()))
    ambiguous_login_public_key_.clear();
  // Any push already observed while waiting for RESP_CODE_SENT predates this
  // accepted request and cannot confirm it.
  login_min_event_sequence_ = companion_.latestEventSequence() + 1;
  last_login_request_ = result;
  login_outstanding_ = true;
  repeater_login_state_ = RepeaterLoginState::Waiting;
  login_status_ = result.flooded ? "Waiting for reply - sent via Flood" :
                                  "Waiting for reply - sent by saved path";
  const uint32_t budget = result.timeout_ms ? result.timeout_ms : 1500;
  login_deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(budget);
  render();
}

void CompanionUi::saveLoginAfterSuccess() {
  if (login_from_saved_) return;
  std::vector<uint8_t> remote;
  if (companion_public_key_.size() != 32 || !parseHex(route_contact_key_, remote) || remote.size() != 32) return;
  // The protocol has no attempt id. A response after a timeout for this
  // repeater might belong to the timed-out credential, so keep old storage.
  if (ambiguous_login_public_key_.size() == 32 &&
      std::equal(ambiguous_login_public_key_.begin(), ambiguous_login_public_key_.begin() + 6,
                 remote.begin())) return;
  std::string error;
  if (login_choice_ != RepeaterPasswordChoice::Custom || login_custom_remember_) {
    SavedRepeaterLogin saved;
    saved.choice = login_choice_;
    if (login_choice_ == RepeaterPasswordChoice::Custom) saved.custom_password = login_password_;
    if (repeater_login_store_.save(companion_public_key_, remote, saved, error)) {
      saved_repeater_login_ = std::move(saved);
      saved_repeater_login_found_ = true;
    } else {
      login_status_ = "Login succeeded; could not save the choice";
    }
  } else if (login_changing_) {
    if (repeater_login_store_.erase(companion_public_key_, remote, error)) {
      saved_repeater_login_ = {};
      saved_repeater_login_found_ = false;
    }
  }
}

void CompanionUi::handleLoginEvent(const Event& event) {
  const auto& frame = event.frame;
  if (!login_outstanding_ || event.sequence < login_min_event_sequence_ ||
      pending_login_public_key_.size() != 32 || frame.size() < 8 ||
      !std::equal(frame.begin() + 2, frame.begin() + 8, pending_login_public_key_.begin())) return;
  login_outstanding_ = false;
  if (event.type == EventType::LoginFail) {
    repeater_login_state_ = RepeaterLoginState::UnexpectedResponse;
    login_status_ = "Unexpected login response from repeater";
  } else {
    repeater_login_state_ = RepeaterLoginState::Success;
    const uint8_t role = frame[1];
    login_role_ = role == 1 ? "Admin" : role <= 2 ? "Guest" : "Role unknown";
    login_status_ = "Login successful";
    saveLoginAfterSuccess();
  }
  if (ambiguous_login_public_key_.size() == 32 && pending_login_public_key_.size() == 32 &&
      std::equal(ambiguous_login_public_key_.begin(), ambiguous_login_public_key_.begin() + 6,
                 pending_login_public_key_.begin()))
    ambiguous_login_public_key_.clear();
  if (screen_ == UiScreen::RepeaterLogin || screen_ == UiScreen::LoginTimeoutActions) {
    screen_ = UiScreen::RepeaterLogin;
    render();
  }
}

void CompanionUi::requestRepeaterStatus() {
  std::vector<uint8_t> remote;
  if (!parseHex(route_contact_key_, remote) || remote.size() != 32) {
    repeater_status_state_ = RepeaterStatusState::CommandError;
    repeater_status_message_ = "Selected repeater identity is invalid";
    screen_ = UiScreen::RepeaterStatus;
    render();
    return;
  }
  if (repeater_status_state_ == RepeaterStatusState::Waiting) {
    screen_ = UiScreen::RepeaterStatus;
    if (pending_status_public_key_ != remote) {
      repeater_status_state_ = RepeaterStatusState::CommandError;
      repeater_status_message_ = "Another status request is still pending";
    }
    render();
    return;
  }
  if (repeater_status_contact_key_ != route_contact_key_) {
    repeater_status_data_ = {};
    repeater_status_has_data_ = false;
    repeater_status_stale_ = false;
    repeater_status_scroll_y_ = 0;
    repeater_status_contact_key_ = route_contact_key_;
  }
  pending_status_public_key_ = remote;
  repeater_status_min_event_sequence_ = companion_.latestEventSequence() + 1;
  repeater_status_state_ = RepeaterStatusState::Waiting;
  repeater_status_message_ = "Waiting for repeater";
  screen_ = UiScreen::RepeaterStatus;
  render();

  uint32_t timeout_ms = 0;
  std::string error;
  if (!companion_.beginStatusRequest(remote, timeout_ms, error)) {
    repeater_status_state_ = RepeaterStatusState::CommandError;
    repeater_status_stale_ = repeater_status_has_data_;
    repeater_status_message_ = error.empty() ? "Could not send status request" :
        "Could not send status request: " + error;
    render();
    return;
  }
  repeater_status_timeout_ms_ = timeout_ms ? timeout_ms : 1000;
  repeater_status_deadline_ = std::chrono::steady_clock::now() +
      std::chrono::milliseconds(repeater_status_timeout_ms_);
  repeater_status_message_ = "Waiting for repeater";
  render();
}

void CompanionUi::handleRepeaterStatusEvent(const Event& event) {
  const auto& frame = event.frame;
  if (repeater_status_state_ != RepeaterStatusState::Waiting ||
      event.sequence < repeater_status_min_event_sequence_ ||
      pending_status_public_key_.size() != 32 || frame.size() < 8 ||
      !std::equal(frame.begin() + 2, frame.begin() + 8, pending_status_public_key_.begin())) return;
  RepeaterStatus decoded;
  std::string error;
  if (!CompanionTools::decodeRepeaterStatus(frame, decoded, error)) {
    repeater_status_state_ = RepeaterStatusState::InvalidResponse;
    repeater_status_message_ = error;
    repeater_status_stale_ = repeater_status_has_data_;
  } else {
    repeater_status_data_ = std::move(decoded);
    repeater_status_has_data_ = true;
    repeater_status_stale_ = false;
    repeater_status_state_ = RepeaterStatusState::Ready;
    repeater_status_message_.clear();
  }
  if (screen_ == UiScreen::RepeaterStatus) render();
}

void CompanionUi::requestRepeaterNeighbours(uint16_t offset) {
  std::vector<uint8_t> remote;
  if (!parseHex(repeater_neighbours_contact_key_, remote) || remote.size() != 32) {
    repeater_neighbours_state_ = RepeaterNeighboursState::CommandError;
    repeater_neighbours_message_ = "Selected repeater identity is invalid";
    repeater_neighbours_stale_ = repeater_neighbours_has_data_;
    screen_ = UiScreen::RepeaterNeighbours;
    render();
    return;
  }
  if (repeater_neighbours_state_ == RepeaterNeighboursState::Waiting) return;

  repeater_neighbours_pending_offset_ = offset;
  repeater_neighbours_min_event_sequence_ = companion_.latestEventSequence() + 1;
  repeater_neighbours_state_ = RepeaterNeighboursState::Waiting;
  repeater_neighbours_message_ = "Waiting for repeater";
  repeater_neighbours_stale_ = false;
  screen_ = UiScreen::RepeaterNeighbours;
  render();

  NeighboursRequestResult result;
  std::string error;
  if (!companion_.beginNeighboursRequest(remote, offset, result, error)) {
    repeater_neighbours_state_ = RepeaterNeighboursState::CommandError;
    repeater_neighbours_stale_ = repeater_neighbours_has_data_;
    repeater_neighbours_message_ = error.empty() ? "Could not send neighbours request" :
        "Could not send neighbours request: " + error;
    render();
    return;
  }
  repeater_neighbours_pending_tag_ = result.tag;
  repeater_neighbours_timeout_ms_ = result.timeout_ms ? result.timeout_ms : 1000;
  repeater_neighbours_deadline_ = std::chrono::steady_clock::now() +
      std::chrono::milliseconds(repeater_neighbours_timeout_ms_);
  repeater_neighbours_message_ = "Waiting for repeater";
  render();
}

void CompanionUi::handleRepeaterNeighboursEvent(const Event& event) {
  if (repeater_neighbours_state_ != RepeaterNeighboursState::Waiting ||
      event.sequence < repeater_neighbours_min_event_sequence_ || event.frame.size() < 6 ||
      event.frame[0] != 0x8c) return;
  uint32_t response_tag = 0;
  for (int i = 0; i < 4; ++i)
    response_tag |= static_cast<uint32_t>(event.frame[2 + i]) << (8 * i);
  if (response_tag != repeater_neighbours_pending_tag_) return;
  RepeaterNeighboursPage page;
  std::string error;
  if (!CompanionTools::decodeRepeaterNeighbours(event.frame, page, error)) {
    repeater_neighbours_state_ = RepeaterNeighboursState::InvalidResponse;
    repeater_neighbours_message_ = error;
    repeater_neighbours_stale_ = repeater_neighbours_has_data_;
    if (screen_ == UiScreen::RepeaterNeighbours) render();
    return;
  }
  if (page.request_tag != repeater_neighbours_pending_tag_) return;

  if (repeater_neighbours_pending_offset_ == 0) {
    repeater_neighbours_.clear();
    repeater_neighbour_total_ = page.total_count;
    repeater_neighbours_scroll_y_ = 0;
  } else if (page.total_count != repeater_neighbour_total_) {
    // The repeater's in-memory neighbour table changed while pages were read.
    // Keep the coherent prior page set and make refresh the recovery action.
    repeater_neighbours_state_ = RepeaterNeighboursState::InvalidResponse;
    repeater_neighbours_message_ = "Neighbour list changed; refresh to reload";
    repeater_neighbours_stale_ = true;
    if (screen_ == UiScreen::RepeaterNeighbours) render();
    return;
  }
  repeater_neighbours_.insert(repeater_neighbours_.end(), page.entries.begin(), page.entries.end());
  repeater_neighbours_has_data_ = true;
  repeater_neighbours_has_more_ = !page.entries.empty() &&
      repeater_neighbours_.size() < repeater_neighbour_total_;
  repeater_neighbours_stale_ = false;
  repeater_neighbours_state_ = repeater_neighbour_total_ == 0
      ? RepeaterNeighboursState::Empty : RepeaterNeighboursState::Ready;
  repeater_neighbours_message_.clear();
  if (screen_ == UiScreen::RepeaterNeighbours) render();
}

void CompanionUi::resetRepeaterPath(bool retry_after_reset) {
  std::vector<uint8_t> remote;
  std::string error;
  if (!parseHex(route_contact_key_, remote) || remote.size() != 32 ||
      !companion_.resetContactPath(remote, error, 2500)) {
    repeater_login_state_ = RepeaterLoginState::CommandError;
    login_status_ = error.empty() ? "Companion path reset failed" : error;
    screen_ = UiScreen::RepeaterLogin;
    render();
    return;
  }
  auto contact = std::find_if(contacts_.begin(), contacts_.end(), [&](const Contact& c) {
    return c.public_key == route_contact_key_;
  });
  if (contact != contacts_.end()) {
    contact->path_len = 0xff;
    contact->path.clear();
    if (contact->frame.size() > 35) contact->frame[35] = 0xff;
  }
  if (retry_after_reset) {
    startRepeaterLogin(login_password_, login_choice_, login_custom_remember_, login_from_saved_);
  } else {
    repeater_login_state_ = RepeaterLoginState::ResetDone;
    login_status_ = "Saved outgoing path reset; next login will Flood";
    screen_ = UiScreen::RepeaterLogin;
    render();
  }
}

void CompanionUi::querySavedAdvertPath() {
  std::vector<uint8_t> key;
  SavedAdvertPath path;
  std::string error;
  screen_ = UiScreen::ContactRoute;
  route_lookup_ = AdvertPathLookup::Error;
  route_message_ = "Querying saved Advert path...";
  route_offset_ = 0;
  route_selected_hop_ = 0;
  render();
  if (!parseHex(route_contact_key_, key)) {
    route_message_ = "Contact public key is invalid";
  } else {
    route_lookup_ = companion_.getSavedAdvertPath(key, path, error, 2500);
    if (route_lookup_ == AdvertPathLookup::Found) {
      saved_advert_path_ = std::move(path);
      route_message_.clear();
    } else if (route_lookup_ == AdvertPathLookup::NotFound) {
      route_message_ = "No saved Advert route for this contact";
    } else {
      route_message_ = error.empty() ? "Companion route query failed" : error;
    }
  }
  if (route_lookup_ != AdvertPathLookup::Found) saved_advert_path_ = {};
  render();
}

void CompanionUi::sendDraft() {
  saveDraftFromWidget();
  if (draft_.empty()) return;
  if (messagePayloadByteCount() > kCompanionTextPayloadLimit) {
    const size_t over = messagePayloadBytesOver();
    status_ = uiFormat(language_, "message.bytes_blocked", {{"over", std::to_string(over)}});
    render();
    return;
  }
  std::string error;
  const uint32_t sent_timestamp = static_cast<uint32_t>(std::time(nullptr));
  if (direct_conversation_) {
    std::vector<uint8_t> remote;
    MessageDiagnostic diagnostic;
    const bool valid_key = parseHex(direct_contact_key_, remote);
    if (!valid_key || !ensureDirectHistory(direct_contact_key_) ||
        !companion_.submitDirectMessage(remote, draft_, sent_timestamp, diagnostic, error, 1500)) {
      if (!valid_key) error = "message requires a 32-byte public key";
      if (valid_key && error.empty()) error = "direct history unavailable";
      if (!valid_key || explicitMessageSendFailure(error)) {
        if (ensureDirectHistory(direct_contact_key_)) {
          auto& index = direct_history_indexes_.at(direct_contact_key_);
          size_t message_index = 0;
          if (!direct_history_store_.append(index,
              {sent_timestamp, 0, true, 0xff, "Failed", draft_}, message_index, error)) {
            status_ = "Direct history save failed";
          }
        }
      }
      if (error.empty()) error = "Companion rejected message";
      status_ = "Send failed: " + error;
      render();
      return;
    }
    const std::string state = diagnostic.state == DeliveryState::Delivered ? "Delivered" :
        diagnostic.state == DeliveryState::Unconfirmed ? "Unconfirmed" : "Accepted";
    auto& index = direct_history_indexes_.at(direct_contact_key_);
    size_t message_index = 0;
    if (!direct_history_store_.append(index,
        {sent_timestamp, 0, true, 0xff, state, draft_}, message_index, error)) {
      status_ = "Direct history save failed: " + error;
      render();
      return;
    }
    if (diagnostic.id != 0 && diagnostic.state == DeliveryState::AwaitingAck)
      direct_diagnostic_locations_[diagnostic.id] = {direct_contact_key_, message_index};
    selected_message_ = message_index;
    composer_focused_ = false;
    has_reading_offset_snapshot_ = false;
    message_offset_ = offsetForVisibleSelection(selected_message_, message_offset_,
                                                messageCount(), visibleMessageRows());
    message_detail_open_ = false;
    editor_return_to_detail_ = false;
    detail_hint_visible_ = false;
    const std::string sent_draft_key = currentDraftKey();
    draft_.clear();
    session_drafts_[sent_draft_key].clear();
    { std::string draft_error; auto stored = direct_history_indexes_.find(direct_contact_key_); if (stored != direct_history_indexes_.end()) direct_history_store_.setDraft(stored->second, "", draft_error); }
    active_reply_sender_.clear();
    const auto ordinary_draft = session_drafts_.find(currentDraftKey());
    draft_ = ordinary_draft == session_drafts_.end() ? std::string() : ordinary_draft->second;
    direct_unread_[direct_contact_key_] = index.unread;
    invalidateMessagePage();
    render();
    return;
  }
  if (selected_channel_ >= channels_.size()) return;
  const uint8_t slot = channels_[selected_channel_].index;
  if (!companion_.sendChannelMessage(slot, draft_, sent_timestamp, error, 1500)) {
    if (explicitMessageSendFailure(error) && channel_history_indexes_.find(slot) != channel_history_indexes_.end()) {
      auto& index = channel_history_indexes_.at(slot);
      size_t ignored = 0;
      if (!history_store_.append(index, {sent_timestamp, true, "Failed", draft_}, ignored, error))
        status_ = "History save failed";
    }
    status_ = "Send failed: " + error;
    render();
    return;
  }
  auto found = channel_history_indexes_.find(slot);
  if (found == channel_history_indexes_.end()) {
    status_ = "History unavailable";
    render();
    return;
  }
  size_t message_index = 0;
  if (!history_store_.append(found->second, {sent_timestamp, true, "Accepted", draft_},
                             message_index, error)) {
    status_ = "History save failed: " + error;
    render();
    return;
  }
  selected_message_ = message_index;
  composer_focused_ = false;
  has_reading_offset_snapshot_ = false;
  message_offset_ = offsetForVisibleSelection(selected_message_, message_offset_,
                                              messageCount(), visibleMessageRows());
  const std::string sent_draft_key = currentDraftKey();
  preserved_snapshot_drafts_.erase(sent_draft_key);
  draft_.clear();
  session_drafts_[sent_draft_key].clear();
  { std::string draft_error; auto stored = channel_history_indexes_.find(channels_[selected_channel_].index); if (stored != channel_history_indexes_.end()) history_store_.setDraft(stored->second, "", draft_error); }
  active_reply_sender_.clear();
  const auto ordinary_draft = session_drafts_.find(currentDraftKey());
  draft_ = ordinary_draft == session_drafts_.end() ? std::string() : ordinary_draft->second;
  message_detail_open_ = false;
  editor_return_to_detail_ = false;
  status_ = "TCP connected";
  invalidateMessagePage();
  render();
}

void CompanionUi::appendIncoming(const IncomingMessage& incoming) {
  if (!incoming.channel) {
    if (incoming.sender_prefix.size() != 6) return;
    const std::string prefix = hex(incoming.sender_prefix.data(), incoming.sender_prefix.size());
    std::vector<const Contact*> matches;
    for (const auto& contact : contacts_)
      if (contact.public_key.compare(0, prefix.size(), prefix) == 0) matches.push_back(&contact);
    if (matches.size() != 1) {
      status_ = matches.empty() ? "Direct message from unknown contact" :
                                  "Direct message sender prefix is ambiguous";
      return;
    }
    const Contact& contact = *matches.front();
    if (contact.type != 1) { status_ = "Direct message sender is not a Chat contact"; return; }
    if (incoming_message_activity_) incoming_message_activity_("incoming direct message");
    const uint32_t received_at = static_cast<uint32_t>(std::time(nullptr));
    const bool current = screen_ == UiScreen::Conversation && direct_conversation_ &&
                         direct_contact_key_ == contact.public_key;
    const size_t old_count = current ? messageCount() : 0;
    const bool following_tail = current && !composer_focused_ &&
        (old_count == 0 || selected_message_ >= old_count - 1);
    StoredDirectMessage stored{incoming.timestamp, received_at, false,
                               incoming.path_len, "", incoming.text};
    if (!ensureDirectHistory(contact.public_key)) {
      direct_history_[contact.public_key].push_back({incoming.text, "", contact.name, false,
          incoming.timestamp, incoming.path_len, received_at, 0});
      status_ = "Direct history unavailable";
    } else {
      auto& index = direct_history_indexes_.at(contact.public_key);
      size_t message_index = 0;
      std::string error;
      if (!direct_history_store_.append(index, stored, message_index, error)) {
        direct_history_[contact.public_key].push_back({incoming.text, "", contact.name, false,
            incoming.timestamp, incoming.path_len, received_at, 0});
        status_ = "Direct history save failed: " + error;
      }
      if (!current) {
        ++direct_unread_[contact.public_key];
        if (index.file_exists && !direct_history_store_.setUnread(index, direct_unread_[contact.public_key], error))
          status_ = "Direct unread count save failed: " + error;
      }
    }
    if (current && following_tail) {
      selected_message_ = messageCount() - 1;
      message_offset_ = messageCount() > visibleMessageRows() ? messageCount() - visibleMessageRows() : 0;
    } else if (!current && direct_history_indexes_.find(contact.public_key) == direct_history_indexes_.end()) {
      ++direct_unread_[contact.public_key];
    }
    invalidateMessagePage();
    sortContactsByActivity();
    if (current) render();
    return;
  }
  auto channel = std::find_if(channels_.begin(), channels_.end(), [&](const Channel& item) {
    return item.index == incoming.channel_index;
  });
  if (channel == channels_.end()) return;
  if (incoming_message_activity_) incoming_message_activity_("incoming channel message");
  const uint8_t slot = incoming.channel_index;
  const bool current = screen_ == UiScreen::Conversation && !direct_conversation_ &&
      selected_channel_ < channels_.size() && channels_[selected_channel_].index == slot;
  const size_t old_count = current ? messageCount() : 0;
  const bool following_tail = current && !composer_focused_ &&
      (old_count == 0 || selected_message_ >= old_count - 1);
  auto found = channel_history_indexes_.find(slot);
  if (found == channel_history_indexes_.end()) {
    history_[slot].push_back({incoming.text, "", "Channel", false, incoming.timestamp,
                              incoming.path_len});
    ++unread_[slot];
    status_ = "History unavailable";
  } else {
    size_t message_index = 0;
    std::string error;
    if (!history_store_.append(found->second,
        {incoming.timestamp, false, "", incoming.text}, message_index, error)) {
      history_[slot].push_back({incoming.text, "", "Channel", false, incoming.timestamp,
                                incoming.path_len});
      status_ = "History save failed: " + error;
    }
    if (!current) {
      ++unread_[slot];
      if (found->second.file_exists && !history_store_.setUnread(found->second, unread_[slot], error))
        status_ = "Unread count save failed: " + error;
    }
  }
  if (current && following_tail) {
    selected_message_ = messageCount() - 1;
    message_offset_ = messageCount() > visibleMessageRows() ? messageCount() - visibleMessageRows() : 0;
  }
  invalidateMessagePage();
  if (current) render();
}

void CompanionUi::refreshDirectDeliveryStates() {
  companion_.expirePendingMessages();
  bool changed = false;
  const auto& diagnostics = companion_.messages();
  for (auto it = direct_diagnostic_locations_.begin(); it != direct_diagnostic_locations_.end();) {
    const auto diagnostic = diagnostics.find(it->first);
    if (diagnostic == diagnostics.end()) { ++it; continue; }
    if (diagnostic->second.state == DeliveryState::AwaitingAck) { ++it; continue; }
    const std::string state = diagnostic->second.state == DeliveryState::Delivered ? "Delivered" : "Unconfirmed";
    auto index = direct_history_indexes_.find(it->second.first);
    if (index != direct_history_indexes_.end()) {
      std::string error;
      if (direct_history_store_.updateState(index->second, it->second.second, state, error)) {
        changed = true;
        it = direct_diagnostic_locations_.erase(it);
      } else {
        status_ = "Delivery state save failed: " + error;
        ++it;
      }
    } else it = direct_diagnostic_locations_.erase(it);
  }
  if (changed) {
    invalidateMessagePage();
    if (screen_ == UiScreen::Conversation && direct_conversation_) render();
  }
}

void CompanionUi::drainIncomingQueue() {
  if (queue_drain_active_) return;
  queue_drain_active_ = true;
  // CMD_SYNC_NEXT_MESSAGE consumes the shared runtime offline queue. Startup
  // and reconnect invoke this directly; live traffic still uses 0x83 pushes.
  for (;;) {
    IncomingMessage message;
    bool available = false;
    std::string error;
    if (!companion_.syncNextMessage(message, available, error, 1000)) {
      status_ = "Queue read failed: " + error;
      break;
    }
    if (!available) break;
    appendIncoming(message);
  }
  queue_drain_active_ = false;
  if (screen_ != UiScreen::Service) render();
}

void CompanionUi::syncQueuedMessages() { drainIncomingQueue(); }

void CompanionUi::pollCompanion(int timeout_ms) {
  const auto now = std::chrono::steady_clock::now();
  if ((setup_gps_status_pending_ || setup_gps_action_pending_) &&
      now >= setup_gps_deadline_) {
    setup_gps_status_pending_ = false;
    setup_gps_action_pending_ = false;
    setup_gps_busy_ = false;
    setup_gps_error_ = true;
    if (screen_ == UiScreen::Service) render();
  }
  if (gnss_request_pending_ && now >= gnss_request_deadline_) {
    gnss_request_pending_ = false;
    if (advert_status_pending_) {
      advert_status_pending_ = false;
      showAdvertNoFix();
    } else if (share_status_pending_) {
      share_status_pending_ = false;
      cancelSharePosition("share.gps_unavailable", false);
    } else {
    GnssStatus unavailable;
    unavailable.state = GnssFixState::ReceiverUnavailable;
    gnss_status_ = std::move(unavailable);
    gnss_status_error_ = "timeout";
    // Do not automatically retry after an unanswered CLI request: without a
    // request ID, a delayed response could otherwise be mistaken for the
    // response to a second poll. R starts a fresh, user-controlled request.
    gnss_next_refresh_ = std::chrono::steady_clock::time_point::max();
    if (screen_ == UiScreen::GnssStatus) render();
    }
  }
  if (screen_ == UiScreen::SharePositionWaiting && share_active_) {
    if (now >= share_deadline_) {
      cancelSharePosition("share.timeout", false);
    } else if (share_command_pending_ && now >= share_command_deadline_) {
      cancelSharePosition("share.gps_unavailable");
    } else if (!share_command_pending_ && !share_status_pending_ &&
               !gnss_request_pending_ && now >= share_next_poll_) {
      requestShareGnssStatus();
    }
  }
  if (screen_ == UiScreen::AdvertLocationWaiting && advert_location_active_) {
    if (now >= advert_location_deadline_) {
      showAdvertNoFix();
    } else if (advert_command_pending_ && now >= advert_command_deadline_) {
      advert_command_pending_ = false;
      showAdvertNoFix();
    } else if (!advert_command_pending_ && !advert_status_pending_ &&
               !gnss_request_pending_ && now >= advert_next_poll_) {
      requestAdvertGnssStatus();
    }
  }
  if (screen_ == UiScreen::GnssStatus && gnss_status_ && gnss_status_->fix_age_ms) {
    uint64_t age_ms = *gnss_status_->fix_age_ms;
    if (gnss_status_->state == GnssFixState::FixValid) {
      age_ms += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
          now - gnss_last_response_).count());
      if (age_ms > 5000) {
        gnss_status_->state = GnssFixState::FixStale;
        render();
      } else if (gnss_age_label_) {
        lv_label_set_text(gnss_age_label_, uiFormat(language_, "gnss.age_seconds",
            {{"count", std::to_string(age_ms / 1000)}}).c_str());
      }
    }
  }
  if (screen_ == UiScreen::GnssStatus && !gnss_request_pending_ && now >= gnss_next_refresh_)
    requestGnssStatus();
  if (detail_hint_visible_ && std::chrono::steady_clock::now() >= detail_hint_deadline_) {
    detail_hint_visible_ = false;
    if (detail_hint_) lv_obj_add_flag(detail_hint_, LV_OBJ_FLAG_HIDDEN);
  }
  refreshDirectDeliveryStates();
  if (login_outstanding_ && std::chrono::steady_clock::now() >= login_deadline_) {
    login_outstanding_ = false;
    ambiguous_login_public_key_ = pending_login_public_key_;
    repeater_login_state_ = RepeaterLoginState::Timeout;
    login_status_ = "No response from repeater";
    timeout_retry_selection_ = 0;
    if (screen_ == UiScreen::RepeaterLogin) screen_ = UiScreen::LoginTimeoutActions;
    render();
  }
  if (repeater_status_state_ == RepeaterStatusState::Waiting &&
      std::chrono::steady_clock::now() >= repeater_status_deadline_) {
    repeater_status_state_ = RepeaterStatusState::Timeout;
    repeater_status_stale_ = repeater_status_has_data_;
    repeater_status_message_ = "No response from repeater";
    if (screen_ == UiScreen::RepeaterStatus) render();
  }
  if (repeater_neighbours_state_ == RepeaterNeighboursState::Waiting &&
      std::chrono::steady_clock::now() >= repeater_neighbours_deadline_) {
    repeater_neighbours_state_ = RepeaterNeighboursState::Timeout;
    repeater_neighbours_stale_ = repeater_neighbours_has_data_;
    repeater_neighbours_message_ = "No response from repeater";
    if (screen_ == UiScreen::RepeaterNeighbours) render();
  }
  if (repeater_discovery_state_ == RepeaterDiscoveryState::Scanning &&
      std::chrono::steady_clock::now() >= repeater_discovery_deadline_) {
    repeater_discovery_state_ = repeater_discovery_results_.empty()
        ? RepeaterDiscoveryState::NoReplies : RepeaterDiscoveryState::Results;
    repeater_discovery_message_ = repeater_discovery_results_.empty()
        ? "No replies" : uiFormat(language_, "discovery.found_count",
            {{"count", std::to_string(repeater_discovery_results_.size())}});
    if (screen_ == UiScreen::RepeaterDiscovery) render();
  }
  Event event;
  if (!companion_.nextEvent(event, timeout_ms)) return;
  if (event.type == EventType::LoginSuccess || event.type == EventType::LoginFail)
    handleLoginEvent(event);
  if (event.type == EventType::StatusResponse) handleRepeaterStatusEvent(event);
  if (event.type == EventType::BinaryResponse) handleRepeaterNeighboursEvent(event);
  if (event.type == EventType::CliReply) handleGnssStatusEvent(event);
  if (event.type == EventType::ControlData) handleRepeaterDiscoveryEvent(event);
  if (event.type == EventType::MessageWaiting) drainIncomingQueue();
  if (event.type == EventType::SendConfirmed) refreshDirectDeliveryStates();
  if (event.type == EventType::AdvertUpdated && event.frame.size() >= 33) {
    std::vector<uint8_t> public_key(event.frame.begin() + 1, event.frame.begin() + 33);
    noteAdvertActivity(public_key, static_cast<uint32_t>(std::time(nullptr)));
  }
  if (event.type == EventType::NewAdvert) {
    Contact discovered;
    if (decodeContact(event.frame, discovered)) {
      std::vector<uint8_t> public_key;
      if (parseHex(discovered.public_key, public_key)) {
        const uint32_t received = discovered.lastmod_timestamp != 0
            ? discovered.lastmod_timestamp : static_cast<uint32_t>(std::time(nullptr));
        noteAdvertActivity(public_key, received);
      }
    }
  }
}

void CompanionUi::requestGnssStatus() {
  if (gnss_request_pending_) return;
  std::string error;
  if (!companion_.requestGnssStatus(error)) {
    GnssStatus unavailable;
    unavailable.state = GnssFixState::ReceiverUnavailable;
    gnss_status_ = std::move(unavailable);
    gnss_status_error_ = "companion";
    gnss_next_refresh_ = std::chrono::steady_clock::time_point::max();
    if (screen_ == UiScreen::GnssStatus) render();
    return;
  }
  gnss_request_pending_ = true;
  gnss_request_deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
  if (!gnss_status_) {
    GnssStatus searching;
    searching.state = GnssFixState::Searching;
    gnss_status_ = std::move(searching);
  }
  if (screen_ == UiScreen::GnssStatus) render();
}

void CompanionUi::handleGnssStatusEvent(const Event& event) {
  GnssStatus decoded;
  std::string error;
  if (setup_gps_action_pending_) {
    setup_gps_action_pending_ = false;
    setup_gps_busy_ = false;
    const std::string_view reply(reinterpret_cast<const char*>(event.frame.data() + 1),
                                 event.frame.size() > 0 ? event.frame.size() - 1 : 0);
    if (reply.rfind("OK", 0) == 0) {
      setup_gps_error_ = false;
      requestSetupGpsStatus();
    } else {
      setup_gps_error_ = true;
      if (screen_ == UiScreen::Service) render();
    }
    return;
  }
  if (setup_gps_status_pending_) {
    setup_gps_status_pending_ = false;
    gnss_request_pending_ = false;
    if (CompanionTools::decodeGnssStatus(event.frame, decoded, error) && decoded.enabled) {
      setup_gps_enabled_ = *decoded.enabled;
      setup_gps_error_ = false;
    } else {
      setup_gps_error_ = true;
    }
    if (screen_ == UiScreen::Service) render();
    return;
  }
  if (advert_command_pending_) {
    advert_command_pending_ = false;
    const std::string_view reply(reinterpret_cast<const char*>(event.frame.data() + 1),
                                 event.frame.size() > 0 ? event.frame.size() - 1 : 0);
    if (reply.rfind("OK", 0) != 0) {
      showAdvertNoFix();
    } else {
      advert_next_poll_ = std::chrono::steady_clock::now();
    }
    return;
  }
  if (advert_status_pending_) {
    advert_status_pending_ = false;
    gnss_request_pending_ = false;
    if (!CompanionTools::decodeGnssStatus(event.frame, decoded, error)) {
      showAdvertNoFix();
      return;
    }
    handleAdvertGnssStatus(decoded);
    return;
  }
  if (share_command_pending_) {
    share_command_pending_ = false;
    const std::string_view reply(reinterpret_cast<const char*>(event.frame.data() + 1),
                                 event.frame.size() > 0 ? event.frame.size() - 1 : 0);
    if (reply.rfind("OK", 0) != 0) {
      cancelSharePosition("share.gps_unavailable", false);
      return;
    }
    share_next_poll_ = std::chrono::steady_clock::now();
    return;
  }
  if (share_status_pending_) {
    share_status_pending_ = false;
    gnss_request_pending_ = false;
    if (!CompanionTools::decodeGnssStatus(event.frame, decoded, error)) {
      share_result_detail_ = error;
      cancelSharePosition("share.gps_unavailable", false);
      return;
    }
    handleShareGnssStatus(decoded);
    return;
  }
  if (!gnss_request_pending_) return;
  gnss_request_pending_ = false;
  if (!CompanionTools::decodeGnssStatus(event.frame, decoded, error)) {
    GnssStatus unavailable;
    unavailable.state = GnssFixState::ReceiverUnavailable;
    gnss_status_ = std::move(unavailable);
    gnss_status_error_ = "generic";
  } else {
    gnss_status_ = std::move(decoded);
    gnss_status_error_ = gnss_status_->error;
    gnss_last_response_ = std::chrono::steady_clock::now();
  }
  gnss_next_refresh_ = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  if (screen_ == UiScreen::GnssStatus) render();
}

void CompanionUi::beginSharePosition() {
  share_destinations_.clear();
  share_destination_selection_ = 0;
  share_destination_offset_ = 0;
  for (const auto& channel : channels_)
    share_destinations_.push_back({true, channel.index, {}, channel.name});
  for (const auto& contact : contacts_) {
    if (contact.type == 1)
      share_destinations_.push_back({false, 0, contact.public_key, contact.name});
  }
  tools_result_key_.clear();
  if (share_destinations_.empty()) {
    tools_result_key_ = "share.no_destinations";
    render();
    return;
  }
  screen_ = UiScreen::SharePositionDestinations;
  render();
}

void CompanionUi::chooseShareDestination() {
  if (share_destination_selection_ >= share_destinations_.size()) return;
  share_destination_ = share_destinations_[share_destination_selection_];
  share_confirm_selection_ = 1; // require an explicit move to Send
  share_result_key_.clear();
  share_result_detail_.clear();
  screen_ = UiScreen::SharePositionConfirm;
  render();
}

void CompanionUi::confirmSharePosition() {
  if (screen_ != UiScreen::SharePositionConfirm || share_active_) return;
  if (!companion_ready_) {
    share_result_key_ = "share.connection_lost";
    screen_ = UiScreen::SharePositionResult;
    render();
    return;
  }
  if (!share_destination_.channel) {
    std::vector<uint8_t> key;
    if (!parseHex(share_destination_.public_key, key) || key.size() != 32) {
      share_result_key_ = "share.send_failed";
      share_result_detail_ = "Contact public key is invalid";
      screen_ = UiScreen::SharePositionResult;
      render();
      return;
    }
  }
  share_active_ = true;
  share_send_started_ = false;
  share_status_pending_ = false;
  share_command_pending_ = false;
  share_temporary_gps_ = false;
  share_initial_status_seen_ = false;
  share_gps_on_before_ = false;
  share_gps_preference_on_ = false;
  share_deadline_ = std::chrono::steady_clock::now() + std::chrono::minutes(2);
  share_next_poll_ = std::chrono::steady_clock::now();
  screen_ = UiScreen::SharePositionWaiting;
  render();
  requestShareGnssStatus();
}

void CompanionUi::requestShareGnssStatus() {
  if (!share_active_ || share_status_pending_ || share_command_pending_ ||
      gnss_request_pending_) return;
  std::string error;
  if (!companion_ready_ || !companion_.requestGnssStatus(error)) {
    share_result_detail_ = error;
    cancelSharePosition("share.connection_lost", false);
    return;
  }
  gnss_request_pending_ = true;
  share_status_pending_ = true;
  gnss_request_deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
}

bool CompanionUi::freshShareFix(const GnssStatus& status) const {
  const bool fix_state = status.state == GnssFixState::FixValid ||
                         status.state == GnssFixState::ReceiverOff;
  return fix_state && status.latitude && status.longitude && status.fix_age_ms &&
         *status.fix_age_ms <= 5000 && std::isfinite(*status.latitude) &&
         std::isfinite(*status.longitude) && *status.latitude >= -90.0 &&
         *status.latitude <= 90.0 && *status.longitude >= -180.0 &&
         *status.longitude <= 180.0;
}

std::optional<std::pair<double, double>> CompanionUi::cachedFreshGnssLocation() const {
  if (!gnss_status_ || gnss_last_response_ == std::chrono::steady_clock::time_point{})
    return std::nullopt;
  if (!freshShareFix(*gnss_status_)) return std::nullopt;
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - gnss_last_response_).count();
  if (elapsed < 0 || static_cast<uint64_t>(*gnss_status_->fix_age_ms) +
                         static_cast<uint64_t>(elapsed) > 5000)
    return std::nullopt;
  return std::make_pair(*gnss_status_->latitude, *gnss_status_->longitude);
}

void CompanionUi::handleShareGnssStatus(const GnssStatus& status) {
  if (!share_active_ || share_send_started_) return;
  if (!share_initial_status_seen_) {
    share_gps_preference_on_ = status.enabled.value_or(false);
    const bool state_on = status.receiver_enabled.value_or(
        status.state != GnssFixState::ReceiverOff &&
        status.state != GnssFixState::ReceiverUnavailable);
    share_gps_on_before_ = share_gps_preference_on_ || state_on;
    share_initial_status_seen_ = true;
  }
  if (freshShareFix(status)) {
    sendSharePosition(status);
    return;
  }
  if (!share_gps_on_before_ && !share_temporary_gps_) {
    startShareGpsOneShot();
    return;
  }
  if (share_gps_preference_on_ && status.state == GnssFixState::ReceiverOff &&
      !share_command_pending_) {
    std::string error;
    if (!companion_.setGpsEnabled(true, error)) {
      share_result_detail_ = error;
      cancelSharePosition("share.gps_unavailable", false);
      return;
    }
    share_command_pending_ = true;
    share_command_deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    share_next_poll_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
    return;
  }
  share_next_poll_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
}

void CompanionUi::beginAdvertLocationChoice(bool flood) {
  advert_flood_mode_ = flood;
  advert_location_selection_ = 2; // Cancel is selected until the user chooses.
  advert_fallback_selection_ = 1;
  advert_send_started_ = false;
  tools_result_key_.clear();
  tools_result_error_ = false;
  screen_ = UiScreen::AdvertLocationChoice;
  render();
}

void CompanionUi::chooseAdvertLocationOption() {
  if (screen_ != UiScreen::AdvertLocationChoice) return;
  if (advert_location_selection_ == 0) {
    sendAdvertWithLocation(std::nullopt);
  } else if (advert_location_selection_ == 1) {
    beginAdvertLocationWait();
  } else {
    screen_ = UiScreen::Tools;
    render();
  }
}

void CompanionUi::sendAdvertWithLocation(
    const std::optional<std::pair<double, double>>& location) {
  if (advert_send_started_) return;
  advert_send_started_ = true;
  std::string error;
  const bool accepted = companion_.sendSelfAdvertWithLocation(
      advert_flood_mode_, location, error);
  tools_result_key_ = accepted
      ? (advert_flood_mode_ ? "tools.flood_accepted" : "tools.zero_accepted")
      : "tools.advert_error";
  tools_result_error_ = !accepted;
  stopTemporaryAdvertGps();
  advert_location_active_ = false;
  advert_status_pending_ = false;
  advert_command_pending_ = false;
  screen_ = UiScreen::Tools;
  render();
}

void CompanionUi::beginAdvertLocationWait() {
  if (!companion_ready_) {
    tools_result_key_ = "tools.advert_error";
    tools_result_error_ = true;
    screen_ = UiScreen::Tools;
    render();
    return;
  }
  if (const auto location = cachedFreshGnssLocation()) {
    sendAdvertWithLocation(location);
    return;
  }
  advert_location_active_ = true;
  advert_send_started_ = false;
  advert_temporary_gps_ = false;
  advert_status_pending_ = false;
  advert_command_pending_ = false;
  advert_initial_status_seen_ = false;
  advert_gps_was_on_ = false;
  advert_location_deadline_ = std::chrono::steady_clock::now() + std::chrono::minutes(2);
  advert_next_poll_ = std::chrono::steady_clock::now();
  screen_ = UiScreen::AdvertLocationWaiting;
  render();
  requestAdvertGnssStatus();
}

void CompanionUi::requestAdvertGnssStatus() {
  if (!advert_location_active_ || advert_status_pending_ ||
      advert_command_pending_ || gnss_request_pending_) return;
  std::string error;
  if (!companion_ready_ || !companion_.requestGnssStatus(error)) {
    showAdvertNoFix();
    return;
  }
  advert_status_pending_ = true;
  gnss_request_pending_ = true;
  // Keep the operation alive for its full two-minute budget if a diagnostic
  // reply is delayed; do not overlap an unanswered CLI request.
  gnss_request_deadline_ = advert_location_deadline_;
}

void CompanionUi::handleAdvertGnssStatus(const GnssStatus& status) {
  if (!advert_location_active_ || advert_send_started_) return;
  if (!advert_initial_status_seen_) {
    const bool preference_on = status.enabled.value_or(false);
    const bool receiver_on = status.receiver_enabled.value_or(
        status.state != GnssFixState::ReceiverOff &&
        status.state != GnssFixState::ReceiverUnavailable);
    advert_gps_was_on_ = preference_on || receiver_on;
    advert_initial_status_seen_ = true;
  }
  if (freshShareFix(status)) {
    sendAdvertWithLocation(std::make_pair(*status.latitude, *status.longitude));
    return;
  }
  if (!advert_gps_was_on_ && !advert_temporary_gps_) {
    startAdvertGpsOneShot();
    return;
  }
  if (advert_gps_was_on_ && status.state == GnssFixState::ReceiverOff &&
      !advert_command_pending_) {
    std::string error;
    if (!companion_.setGpsEnabled(true, error)) {
      showAdvertNoFix();
      return;
    }
    advert_command_pending_ = true;
    advert_command_deadline_ = std::chrono::steady_clock::now() +
        std::chrono::milliseconds(1500);
    return;
  }
  advert_next_poll_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
}

void CompanionUi::startAdvertGpsOneShot() {
  if (!advert_location_active_ || advert_temporary_gps_ || advert_command_pending_) return;
  std::string error;
  if (!companion_.startGpsOneShot(error)) {
    showAdvertNoFix();
    return;
  }
  // gps once is Companion-owned, auto-stops after its bounded acquisition
  // lease, and does not change the stored GPS preference.
  advert_temporary_gps_ = true;
  advert_command_pending_ = true;
  advert_command_deadline_ = std::chrono::steady_clock::now() +
      std::chrono::milliseconds(1500);
}

void CompanionUi::stopTemporaryAdvertGps() {
  if (!advert_temporary_gps_) return;
  std::string ignored;
  // A temporary start is used only when the saved preference was Off.
  // Turning it back Off therefore restores, rather than changes, that choice.
  if (companion_ready_) companion_.setGpsEnabled(false, ignored);
  advert_temporary_gps_ = false;
}

void CompanionUi::showAdvertNoFix() {
  advert_status_pending_ = false;
  advert_command_pending_ = false;
  gnss_request_pending_ = false;
  stopTemporaryAdvertGps();
  advert_location_active_ = false;
  advert_fallback_selection_ = 1; // Cancel is the safe default.
  screen_ = UiScreen::AdvertLocationFallback;
  render();
}

void CompanionUi::cancelAdvertLocation() {
  advert_status_pending_ = false;
  advert_command_pending_ = false;
  gnss_request_pending_ = false;
  stopTemporaryAdvertGps();
  advert_location_active_ = false;
  tools_result_key_ = "advert.cancelled";
  tools_result_error_ = false;
  screen_ = UiScreen::Tools;
  render();
}

void CompanionUi::startShareGpsOneShot() {
  if (!share_active_ || share_temporary_gps_ || share_command_pending_) return;
  std::string error;
  if (!companion_.startGpsOneShot(error)) {
    share_result_detail_ = error;
    cancelSharePosition("share.gps_unavailable", false);
    return;
  }
  // `gps once` is a Companion-owned, non-persistent acquisition. Mark it
  // before awaiting the CLI reply so Esc or disconnect can issue best-effort
  // cancellation; the provider also enforces its two-minute auto-stop lease.
  share_temporary_gps_ = true;
  share_command_pending_ = true;
  share_command_deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
}

void CompanionUi::cancelSharePosition(const char* result_key, bool return_to_tools) {
  share_status_pending_ = false;
  gnss_request_pending_ = false;
  share_command_pending_ = false;
  if (share_temporary_gps_) {
    std::string error;
    if (!companion_.setGpsEnabled(false, error) && !error.empty())
      share_result_detail_ = error;
  }
  share_temporary_gps_ = false;
  share_active_ = false;
  share_send_started_ = true;
  share_result_key_ = result_key ? result_key : "share.cancelled";
  if (return_to_tools) {
    tools_result_key_ = share_result_key_;
    tools_result_error_ = share_result_key_ != "share.sent";
    screen_ = UiScreen::Tools;
  } else {
    screen_ = UiScreen::SharePositionResult;
  }
  render();
}

void CompanionUi::sendSharePosition(const GnssStatus& status) {
  if (!share_active_ || share_send_started_ || !freshShareFix(status)) return;
  share_send_started_ = true; // Guard key repeat and any duplicate diagnostic reply.
  char coordinates[48];
  std::snprintf(coordinates, sizeof(coordinates), "%.5f,%.5f",
                *status.latitude, *status.longitude);
  std::string text = std::string("[LOC]") + coordinates;
  if (!share_destination_.channel && !local_node_name_.empty())
    text += " " + local_node_name_;

  std::string error;
  bool accepted = false;
  const uint32_t timestamp = static_cast<uint32_t>(std::time(nullptr));
  if (share_destination_.channel) {
    const auto index = channel_history_indexes_.find(share_destination_.channel_index);
    if (index == channel_history_indexes_.end()) {
      error = "channel history unavailable";
    } else if (companion_.sendChannelMessage(share_destination_.channel_index, text,
                                              timestamp, error, 1500)) {
      size_t ignored = 0;
      accepted = history_store_.append(index->second,
          {timestamp, true, "Accepted", text}, ignored, error);
      if (!accepted && error.empty()) error = "history save failed";
      invalidateMessagePage();
    }
  } else {
    std::vector<uint8_t> remote;
    if (!parseHex(share_destination_.public_key, remote) || remote.size() != 32) {
      error = "contact public key is invalid";
    } else if (!ensureDirectHistory(share_destination_.public_key)) {
      error = "direct history unavailable";
    } else {
      MessageDiagnostic diagnostic;
      if (companion_.submitDirectMessage(remote, text, timestamp, diagnostic, error, 1500)) {
        auto& index = direct_history_indexes_.at(share_destination_.public_key);
        size_t message_index = 0;
        const std::string state = diagnostic.state == DeliveryState::Delivered ? "Delivered" :
            diagnostic.state == DeliveryState::Unconfirmed ? "Unconfirmed" : "Accepted";
        accepted = direct_history_store_.append(index,
            {timestamp, 0, true, 0xff, state, text}, message_index, error);
        if (accepted && diagnostic.id != 0 && diagnostic.state == DeliveryState::AwaitingAck)
          direct_diagnostic_locations_[diagnostic.id] =
              {share_destination_.public_key, message_index};
        direct_unread_[share_destination_.public_key] = index.unread;
      }
    }
  }
  if (share_temporary_gps_) {
    std::string stop_error;
    if (!companion_.setGpsEnabled(false, stop_error) && error.empty()) error = stop_error;
    share_temporary_gps_ = false;
  }
  share_active_ = false;
  share_result_detail_ = accepted ? std::string() : error;
  share_result_key_ = accepted ? "share.sent" : "share.send_failed";
  screen_ = UiScreen::SharePositionResult;
  render();
}

void CompanionUi::requestSetupGpsStatus() {
  if (setup_gps_status_pending_ || setup_gps_action_pending_) return;
  if (!companion_ready_) {
    setup_gps_error_ = true;
    return;
  }
  if (gnss_request_pending_) {
    setup_gps_status_pending_ = true;
    setup_gps_deadline_ = gnss_request_deadline_;
    return;
  }
  std::string error;
  if (!companion_.requestGnssStatus(error)) {
    setup_gps_error_ = true;
    if (screen_ == UiScreen::Service) render();
    return;
  }
  setup_gps_error_ = false;
  setup_gps_status_pending_ = true;
  setup_gps_deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
}

void CompanionUi::toggleSetupGps() {
  if (setup_gps_busy_ || setup_gps_status_pending_ || gnss_request_pending_) return;
  if (!companion_ready_) {
    setup_gps_error_ = true;
    render();
    return;
  }
  std::string error;
  if (!companion_.setGpsEnabled(!setup_gps_enabled_, error)) {
    setup_gps_error_ = true;
    render();
    return;
  }
  setup_gps_busy_ = true;
  setup_gps_error_ = false;
  setup_gps_action_pending_ = true;
  setup_gps_deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
  render();
}

void CompanionUi::render() {
  if (!root_) return;
  lv_obj_set_style_bg_color(root_, kBg, 0);
  ++render_generation_;
  if (message_detail_open_ && detail_scroll_)
    detail_scroll_position_ = lv_obj_get_scroll_y(detail_scroll_);
  if (screen_ == UiScreen::RepeaterStatus && content_)
    repeater_status_scroll_y_ = lv_obj_get_scroll_y(content_);
  if (screen_ == UiScreen::RepeaterNeighbours && content_)
    repeater_neighbours_scroll_y_ = lv_obj_get_scroll_y(content_);
  if (content_) {
    lv_obj_delete(content_);
    content_ = nullptr;
  }
  if (footer_) {
    lv_obj_delete(footer_);
    footer_ = nullptr;
  }
  textarea_ = nullptr;
  message_bytes_label_ = nullptr;
  editor_hint_label_ = nullptr;
  focus_target_ = nullptr;
  detail_scroll_ = nullptr;
  detail_hint_ = nullptr;
  composition_cursor_ = nullptr;
  gnss_age_label_ = nullptr;

  const bool top_level = screen_ == UiScreen::Channels || screen_ == UiScreen::Contacts ||
      screen_ == UiScreen::Tools || screen_ == UiScreen::Service ||
      screen_ == UiScreen::KeyboardSettings || screen_ == UiScreen::LanguageSettings ||
      screen_ == UiScreen::ThemeSettings;
  std::string header_title;
  if (screen_ == UiScreen::Channels) header_title = tr("nav.channels");
  else if (screen_ == UiScreen::ChannelManagement) {
    switch (channel_management_state_) {
      case ChannelManagementState::AddTypeChoice: header_title = tr("nav.channel_add"); break;
      case ChannelManagementState::NameEntry: header_title = tr("nav.channel_name"); break;
      case ChannelManagementState::PrivateKeyChoice: header_title = tr("nav.channel_key"); break;
      case ChannelManagementState::SharedKeyEntry: header_title = tr("nav.channel_key"); break;
      case ChannelManagementState::GeneratedKey: header_title = tr("nav.channel_share_key"); break;
      case ChannelManagementState::RemoveConfirm: header_title = tr("nav.channel_remove"); break;
      case ChannelManagementState::Notice: header_title = tr("nav.channel_add"); break;
    }
  }
  else if (screen_ == UiScreen::Contacts) header_title = tr("nav.contacts");
  else if (screen_ == UiScreen::Tools) header_title = tr("nav.tools");
  else if (screen_ == UiScreen::Service || screen_ == UiScreen::KeyboardSettings ||
           screen_ == UiScreen::LanguageSettings || screen_ == UiScreen::ThemeSettings ||
           screen_ == UiScreen::About)
    header_title = tr("nav.setup");
  else if (screen_ == UiScreen::RepeaterDiscovery) header_title = tr("nav.repeater_discovery");
  else if (screen_ == UiScreen::GnssStatus) header_title = tr("nav.gnss");
  else if (screen_ == UiScreen::SharePositionDestinations ||
           screen_ == UiScreen::SharePositionConfirm ||
           screen_ == UiScreen::SharePositionWaiting ||
           screen_ == UiScreen::SharePositionResult) header_title = tr("nav.share_position");
  else if (screen_ == UiScreen::AdvertLocationChoice ||
           screen_ == UiScreen::AdvertLocationWaiting ||
           screen_ == UiScreen::AdvertLocationFallback) header_title = tr("nav.advert_location");
  else if (screen_ == UiScreen::Conversation) {
    if (direct_conversation_) {
      const auto contact = std::find_if(contacts_.begin(), contacts_.end(), [&](const Contact& c) {
        return c.public_key == direct_contact_key_;
      });
      header_title = contact == contacts_.end() ? tr("nav.direct_message") : contact->name;
    } else {
      header_title = selected_channel_ < channels_.size()
          ? channels_[selected_channel_].name : tr("nav.conversation");
    }
  } else if (screen_ == UiScreen::ContactActions || screen_ == UiScreen::ContactRoute ||
             screen_ == UiScreen::RepeaterLogin || screen_ == UiScreen::RepeaterPassword ||
             screen_ == UiScreen::LoginTimeoutActions || screen_ == UiScreen::ResetPathConfirm ||
             screen_ == UiScreen::RepeaterStatus || screen_ == UiScreen::RepeaterNeighbours) {
    const std::string section = screen_ == UiScreen::ContactActions ? tr("nav.actions") :
        screen_ == UiScreen::ContactRoute ? tr("nav.route") :
        screen_ == UiScreen::RepeaterStatus ? tr("nav.status") :
        screen_ == UiScreen::RepeaterNeighbours ? tr("nav.neighbours") :
        screen_ == UiScreen::RepeaterPassword ? tr("nav.password") :
        screen_ == UiScreen::LoginTimeoutActions ? tr("nav.timeout") :
        screen_ == UiScreen::ResetPathConfirm ? tr("nav.reset") : tr("nav.login");
    header_title = route_contact_name_.empty() ? section : route_contact_name_ + " · " + section;
  } else {
    header_title = tr("nav.message");
  }
  if (status_header_) status_header_->setPageTitle(header_title, top_level);
  content_ = lv_obj_create(root_);
  lv_obj_remove_style_all(content_);
  lv_obj_set_pos(content_, 5, 30);
  const bool full_message = screen_ == UiScreen::Conversation && message_detail_open_ && !composer_focused_;
  const bool conversation = screen_ == UiScreen::Conversation;
  const bool editing = conversation && composer_focused_ && !full_message;
  composer_height_ = editing ? 113 : 26;
  composer_y_ = 143 - composer_height_;
  const int content_height = full_message ? 140 : conversation ? 113 : 107;
  lv_obj_set_size(content_, 310, content_height);
  // Child rendering uses the resolved viewport height to choose how many
  // message rows fit and to size the full-message scroll area.
  lv_obj_update_layout(content_);
  lv_obj_set_style_bg_opa(content_, LV_OPA_TRANSP, 0);
  lv_obj_clear_flag(content_, LV_OBJ_FLAG_SCROLLABLE);
  if (screen_ == UiScreen::Service) {
    lv_obj_add_flag(content_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(content_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(content_, LV_SCROLLBAR_MODE_OFF);
  }
  if (screen_ == UiScreen::Tools || screen_ == UiScreen::RepeaterDiscovery ||
      screen_ == UiScreen::GnssStatus ||
      screen_ == UiScreen::SharePositionDestinations ||
      screen_ == UiScreen::KeyboardSettings || screen_ == UiScreen::LanguageSettings ||
      screen_ == UiScreen::ThemeSettings) {
    lv_obj_add_flag(content_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(content_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(content_, LV_SCROLLBAR_MODE_OFF);
  }
  if (screen_ == UiScreen::Channels) renderChannels();
  else if (screen_ == UiScreen::ChannelManagement) renderChannelManagement();
  else if (screen_ == UiScreen::Contacts) renderContacts();
  else if (screen_ == UiScreen::Tools) renderTools();
  else if (screen_ == UiScreen::RepeaterDiscovery) renderRepeaterDiscovery();
  else if (screen_ == UiScreen::ContactActions) renderContactActions();
  else if (screen_ == UiScreen::ContactRoute) renderContactRoute();
  else if (screen_ == UiScreen::RepeaterLogin) renderRepeaterLogin();
  else if (screen_ == UiScreen::RepeaterPassword) renderRepeaterPassword();
  else if (screen_ == UiScreen::LoginTimeoutActions) renderLoginTimeoutActions();
  else if (screen_ == UiScreen::ResetPathConfirm) renderResetPathConfirm();
  else if (screen_ == UiScreen::RepeaterStatus) renderRepeaterStatus();
  else if (screen_ == UiScreen::RepeaterNeighbours) renderRepeaterNeighbours();
  else if (screen_ == UiScreen::GnssStatus) renderGnssStatus();
  else if (screen_ == UiScreen::SharePositionDestinations) renderSharePositionDestinations();
  else if (screen_ == UiScreen::SharePositionConfirm) renderSharePositionConfirm();
  else if (screen_ == UiScreen::SharePositionWaiting) renderSharePositionWaiting();
  else if (screen_ == UiScreen::SharePositionResult) renderSharePositionResult();
  else if (screen_ == UiScreen::AdvertLocationChoice) renderAdvertLocationChoice();
  else if (screen_ == UiScreen::AdvertLocationWaiting) renderAdvertLocationWaiting();
  else if (screen_ == UiScreen::AdvertLocationFallback) renderAdvertLocationFallback();
  else if (screen_ == UiScreen::Service) renderService();
  else if (screen_ == UiScreen::About) renderAbout();
  else if (screen_ == UiScreen::KeyboardSettings) renderKeyboardSettings();
  else if (screen_ == UiScreen::LanguageSettings) renderLanguageSettings();
  else if (screen_ == UiScreen::ThemeSettings) renderThemeSettings();
  else renderConversation();

  if (!full_message) {
    lv_obj_t* footer = lv_obj_create(root_);
    footer_ = footer;
    lv_obj_remove_style_all(footer);
    lv_obj_set_pos(footer, 0, 143); lv_obj_set_size(footer, kWidth, 27);
    lv_obj_set_style_bg_color(footer, kPanel, 0); lv_obj_set_style_bg_opa(footer, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(footer, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_color(footer, kLine, 0); lv_obj_set_style_border_width(footer, 1, 0);
    const bool editor_over_limit = editing && messagePayloadBytesOver() != 0;
    const bool history_save_error = screen_ == UiScreen::Conversation &&
        (status_ == "History save failed" || status_ == "Direct history save failed");
    const bool tools_status = screen_ == UiScreen::Tools && !tools_result_key_.empty();
    const bool channel_status = screen_ == UiScreen::Channels && !channel_notice_key_.empty();
    const std::string channel_management_hint = channel_management_state_ == ChannelManagementState::RemoveConfirm
        ? tr("hint.channel_confirm") :
        channel_management_state_ == ChannelManagementState::NameEntry
            ? tr("hint.channel_name") :
        channel_management_state_ == ChannelManagementState::SharedKeyEntry
            ? tr("hint.channel_key") :
        channel_management_state_ == ChannelManagementState::GeneratedKey
            ? tr("hint.channel_share") :
        channel_management_state_ == ChannelManagementState::PrivateKeyChoice
            ? tr("hint.channel_choice") :
        channel_management_state_ == ChannelManagementState::AddTypeChoice
            ? tr("hint.channel_choice") : tr("hint.channel_back");
    const std::string hint = history_save_error
        ? tr(status_ == "History save failed" ? "message.history_save_failed" :
                                                 "message.direct_history_save_failed") :
        tools_status ? tr(tools_result_key_.c_str()) :
        channel_status ? tr(channel_notice_key_.c_str()) :
        screen_ == UiScreen::ChannelManagement ? channel_management_hint : screen_ == UiScreen::Channels
        ? tr("hint.channels") :
        screen_ == UiScreen::Contacts && selected_contact_ < contacts_.size() && contacts_[selected_contact_].type == 2
            ? tr("hint.contacts_repeater") :
        screen_ == UiScreen::Tools ? tr("hint.tools") :
        screen_ == UiScreen::RepeaterDiscovery ? tr("hint.discovery") :
        screen_ == UiScreen::SharePositionDestinations ? tr("share.hint_destinations") :
        screen_ == UiScreen::SharePositionConfirm ? tr("share.hint_confirm") :
        screen_ == UiScreen::SharePositionWaiting ? tr("share.hint_waiting") :
        screen_ == UiScreen::SharePositionResult ? tr("share.hint_result") :
        screen_ == UiScreen::AdvertLocationChoice ? tr("advert.hint_choice") :
        screen_ == UiScreen::AdvertLocationWaiting ? tr("advert.hint_waiting") :
        screen_ == UiScreen::AdvertLocationFallback ? tr("advert.hint_fallback") :
        screen_ == UiScreen::Contacts ? tr("hint.contacts") :
        screen_ == UiScreen::ContactActions ? tr("hint.actions") :
        screen_ == UiScreen::ContactRoute ?
            (route_lookup_ == AdvertPathLookup::Error ? tr("hint.route_retry") :
             route_lookup_ == AdvertPathLookup::Found && !saved_advert_path_.hop_ids.empty()
                ? tr("hint.route_scroll") : tr("hint.back")) :
        screen_ == UiScreen::RepeaterStatus ?
            (repeater_status_state_ == RepeaterStatusState::Waiting
                ? tr("hint.status_wait")
                : tr("hint.refresh")) :
        screen_ == UiScreen::GnssStatus ? tr("hint.gnss") :
        screen_ == UiScreen::RepeaterNeighbours ?
            tr("hint.refresh") :
        screen_ == UiScreen::RepeaterLogin && repeater_login_state_ == RepeaterLoginState::Options
            ? tr("hint.login_options") :
        screen_ == UiScreen::RepeaterPassword
            ? tr("hint.password") :
        screen_ == UiScreen::LoginTimeoutActions
            ? tr("hint.login_timeout") :
        screen_ == UiScreen::ResetPathConfirm
            ? tr("hint.confirm") :
        screen_ == UiScreen::RepeaterLogin
            ? (repeater_login_state_ == RepeaterLoginState::Waiting ? tr("hint.login_wait") : tr("hint.login_back")) :
        screen_ == UiScreen::About ? tr("hint.back") :
        screen_ == UiScreen::Service ? tr("hint.setup") :
        screen_ == UiScreen::KeyboardSettings || screen_ == UiScreen::LanguageSettings || screen_ == UiScreen::ThemeSettings ? tr("hint.settings") :
        (composer_focused_ ? tr(editor_over_limit ? "hint.composer_blocked" : "hint.composer_send")
                           : tr("hint.reading"));
    lv_obj_t* hint_label = label(footer, hint.c_str(), 7, 5,
        editing ? 194 : 306, 17, &lv_font_montserrat_10,
        tools_status ? (tools_result_error_ ? kError : kAccent) :
        channel_status ? (channel_notice_error_ ? kError : kAccent) :
        history_save_error ? kError : kFooterText);
    if (editing) {
      editor_hint_label_ = hint_label;
      message_bytes_label_ = label(footer, "", 205, 5, 108, 17,
                                   &lv_font_montserrat_10, kFooterText);
      lv_obj_set_style_text_align(message_bytes_label_, LV_TEXT_ALIGN_RIGHT, 0);
      updateMessageByteIndicator();
    }
  }
}

void CompanionUi::renderChannels() {
  if (channels_.empty()) {
    auto* empty = lv_obj_create(content_); lv_obj_remove_style_all(empty);
    lv_obj_set_pos(empty, 2, 4); lv_obj_set_size(empty, 306, 86); stylePanel(empty, kRow);
    const std::string title = tr("empty.no_channels"), help = tr("empty.channels_help");
    label(empty, title.c_str(), 12, 15, 275, 20, &lv_font_montserrat_14, kText);
    label(empty, help.c_str(), 12, 43, 285, 17, &lv_font_montserrat_12, kMuted);
    return;
  }
  for (size_t row = 0; row < kMenuVisibleRows && channel_offset_ + row < channels_.size(); ++row) {
    const size_t index = channel_offset_ + row;
    const auto& channel = channels_[index];
    auto* item = lv_obj_create(content_);
    lv_obj_remove_style_all(item);
    lv_obj_set_pos(item, 1, static_cast<int>(row) * kMenuRowStep);
    lv_obj_set_size(item, 308, kMenuRowHeight);
    const bool selected = index == selected_channel_;
    const int row_border_width = selected ? 2 : 1;
    stylePanel(item, selected ? kFocus : kRow);
    lv_obj_set_style_border_color(item, selected ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(item, row_border_width, 0);
    label(item, selected ? ">" : " ", 6, 6, 15, 18, &lv_font_montserrat_14, kAccent);
    const std::string name = channel.name.empty() ? tr("contact.unnamed") : channel.name;
    const auto unread_it = unread_.find(channel.index);
    const size_t unread = unread_it == unread_.end() ? 0 : unread_it->second;
    const auto history_it = history_.find(channel.index);
    const auto index_it = channel_history_indexes_.find(channel.index);
    const bool has_history = (index_it != channel_history_indexes_.end() && !index_it->second.record_offsets.empty()) ||
        (history_it != history_.end() && !history_it->second.empty());
    const std::string badge_text = unread
        ? uiFormat(language_, "channel.badge.unread", {{"count", std::to_string(unread)}})
        : tr(has_history ? "channel.badge.read" : "channel.badge.empty");
    const int badge_text_width = std::max(1, lv_text_get_width(
        badge_text.c_str(), static_cast<uint32_t>(badge_text.size()),
        &lv_font_montserrat_12, 0));
    constexpr int kBadgeHorizontalPadding = 3;
    constexpr int kBadgeHeight = 19;
    constexpr int kBadgeRightInset = 20;
    constexpr int kNameBadgeGap = 7;
    const int badge_width = badge_text_width + 2 * kBadgeHorizontalPadding;
    // Convert display-space edges into the row's content space. The selected
    // row has a 2px border; other rows have 1px, and both inset child geometry.
    constexpr int kContentLeftOnDisplay = 5;
    constexpr int kItemLeftInContent = 1;
    const int row_origin_on_display = kContentLeftOnDisplay + kItemLeftInContent + row_border_width;
    const int badge_right = kWidth - kBadgeRightInset - row_origin_on_display;
    const int badge_x = badge_right - badge_width;
    const int name_width = std::max(0, badge_x - kNameBadgeGap - 25);
    label(item, name.c_str(), 25, 5, name_width, 20,
          &lv_font_montserrat_16, kText);
    auto* badge = lv_obj_create(item);
    lv_obj_remove_style_all(badge);
    const int badge_y = (kMenuRowHeight - kBadgeHeight) / 2 - row_border_width;
    lv_obj_set_pos(badge, badge_x, badge_y);
    lv_obj_set_size(badge, badge_width, kBadgeHeight);
    const lv_color_t badge_bg = unread ? kAccent : kBadgeMuted;
    lv_obj_set_style_bg_color(badge, badge_bg, 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(badge, unread ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(badge, 1, 0);
    lv_obj_set_style_radius(badge, 9, 0);
    lv_obj_set_style_pad_all(badge, 0, 0);
    auto* badge_label = label(badge, badge_text.c_str(), 0, 0, badge_text_width, 16,
                              &lv_font_montserrat_12, unread ? kBg : kMuted);
    lv_obj_align(badge_label, LV_ALIGN_CENTER, 0, 0);
  }
}

void CompanionUi::renderChannelManagement() {
  auto option_row = [&](size_t row, size_t selected, const std::string& text) {
    auto* item = lv_obj_create(content_);
    lv_obj_remove_style_all(item);
    lv_obj_set_pos(item, 1, static_cast<int>(row) * kMenuRowStep);
    lv_obj_set_size(item, 308, kMenuRowHeight);
    const bool focused = row == selected;
    stylePanel(item, focused ? kFocus : kRow);
    lv_obj_set_style_border_color(item, focused ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(item, focused ? 2 : 1, 0);
    label(item, focused ? ">" : " ", 5, 2, 18, 20, &lv_font_montserrat_16, kAccent);
    auto* title = label(item, text.c_str(), 27, 2, 274, 20, &lv_font_montserrat_16, kText);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
  };

  switch (channel_management_state_) {
    case ChannelManagementState::AddTypeChoice:
      option_row(0, channel_management_selection_, tr("channel.type_hashtag"));
      option_row(1, channel_management_selection_, tr("channel.type_private"));
      break;
    case ChannelManagementState::NameEntry: {
      const std::string prompt = tr(channel_add_is_hashtag_ ? "channel.hashtag_name" : "channel.private_name");
      label(content_, prompt.c_str(), 8, 2, 294, 22, &lv_font_montserrat_16, kText);
      textarea_ = lv_textarea_create(content_);
      lv_textarea_set_one_line(textarea_, true);
      lv_textarea_set_max_length(textarea_, 31);
      lv_textarea_set_placeholder_text(textarea_, tr("channel.name_placeholder").c_str());
      lv_textarea_set_text(textarea_, channel_name_entry_.c_str());
      lv_obj_set_pos(textarea_, 3, 30);
      lv_obj_set_size(textarea_, 304, 34);
      lv_obj_set_style_bg_color(textarea_, kEditorBg, 0);
      lv_obj_set_style_bg_opa(textarea_, LV_OPA_COVER, 0);
      lv_obj_set_style_text_color(textarea_, kEditorText, 0);
      lv_obj_set_style_text_font(textarea_, &lv_font_montserrat_16, 0);
      lv_obj_set_style_border_color(textarea_, kAccent, 0);
      lv_obj_set_style_border_width(textarea_, 2, 0);
      lv_obj_set_style_radius(textarea_, 4, 0);
      lv_obj_set_style_pad_left(textarea_, 7, 0);
      lv_obj_set_style_pad_right(textarea_, 6, 0);
      lv_textarea_set_cursor_pos(textarea_, LV_TEXTAREA_CURSOR_LAST);
      lv_obj_add_state(textarea_, LV_STATE_FOCUSED);
      const std::string note = tr(channel_add_is_hashtag_ ? "channel.hashtag_hint" : "channel.private_hint");
      auto* note_label = label(content_, note.c_str(), 8, 71, 294, 28, &lv_font_montserrat_12, kMuted);
      lv_label_set_long_mode(note_label, LV_LABEL_LONG_WRAP);
      break;
    }
    case ChannelManagementState::PrivateKeyChoice:
      option_row(0, channel_management_selection_, tr("channel.generate_key"));
      option_row(1, channel_management_selection_, tr("channel.join_key"));
      break;
    case ChannelManagementState::SharedKeyEntry: {
      label(content_, tr("channel.shared_key_prompt").c_str(), 8, 2, 294, 22,
            &lv_font_montserrat_16, kText);
      textarea_ = lv_textarea_create(content_);
      lv_textarea_set_one_line(textarea_, true);
      lv_textarea_set_password_mode(textarea_, true);
      lv_textarea_set_max_length(textarea_, 32);
      lv_textarea_set_placeholder_text(textarea_, "32 hex");
      lv_textarea_set_text(textarea_, channel_secret_entry_.c_str());
      lv_obj_set_pos(textarea_, 3, 30);
      lv_obj_set_size(textarea_, 304, 34);
      lv_obj_set_style_bg_color(textarea_, kEditorBg, 0);
      lv_obj_set_style_bg_opa(textarea_, LV_OPA_COVER, 0);
      lv_obj_set_style_text_color(textarea_, kEditorText, 0);
      lv_obj_set_style_text_font(textarea_, &lv_font_montserrat_16, 0);
      lv_obj_set_style_border_color(textarea_, kAccent, 0);
      lv_obj_set_style_border_width(textarea_, 2, 0);
      lv_obj_set_style_radius(textarea_, 4, 0);
      lv_textarea_set_cursor_pos(textarea_, LV_TEXTAREA_CURSOR_LAST);
      lv_obj_add_state(textarea_, LV_STATE_FOCUSED);
      label(content_, tr("channel.key_hex_hint").c_str(), 8, 72, 294, 20,
            &lv_font_montserrat_12, kMuted);
      break;
    }
    case ChannelManagementState::GeneratedKey: {
      auto* title = label(content_, channel_pending_name_.c_str(), 8, 2, 294, 22,
                          &lv_font_montserrat_16, kAccent);
      lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
      label(content_, tr("channel.share_key").c_str(), 8, 31, 294, 20,
            &lv_font_montserrat_14, kText);
      std::string grouped;
      for (size_t i = 0; i < channel_generated_secret_hex_.size(); ++i) {
        if (i && i % 8 == 0) grouped.push_back(' ');
        grouped.push_back(channel_generated_secret_hex_[i]);
      }
      auto* key = label(content_, grouped.c_str(), 8, 57, 294, 20,
                        &lv_font_montserrat_12, kAccent);
      lv_label_set_long_mode(key, LV_LABEL_LONG_CLIP);
      label(content_, tr("channel.share_warning").c_str(), 8, 82, 294, 20,
            &lv_font_montserrat_12, kMuted);
      break;
    }
    case ChannelManagementState::RemoveConfirm: {
      const auto channel = std::find_if(channels_.begin(), channels_.end(), [&](const Channel& item) {
        return item.index == channel_remove_index_;
      });
      const std::string name = channel == channels_.end() ? std::string() : channel->name;
      const std::string prompt = uiFormat(language_, "channel.remove_confirm", {{"name", name}});
      auto* question = label(content_, prompt.c_str(), 8, 2, 294, 26, &lv_font_montserrat_16, kText);
      lv_label_set_long_mode(question, LV_LABEL_LONG_DOT);
      option_row(0, channel_management_selection_, tr("channel.cancel"));
      option_row(1, channel_management_selection_, tr("channel.remove"));
      // Move confirmation choices down to leave room for the channel name.
      lv_obj_set_y(lv_obj_get_child(content_, lv_obj_get_child_count(content_) - 2), 34);
      lv_obj_set_y(lv_obj_get_child(content_, lv_obj_get_child_count(content_) - 1), 60);
      break;
    }
    case ChannelManagementState::Notice: {
      const std::string title = tr(channel_notice_key_.empty() ? "channel.command_error" : channel_notice_key_.c_str());
      auto* notice = label(content_, title.c_str(), 8, 9, 294, channel_notice_detail_.empty() ? 42 : 36,
                           &lv_font_montserrat_16, channel_notice_error_ ? kError : kAccent);
      lv_label_set_long_mode(notice, LV_LABEL_LONG_WRAP);
      if (!channel_notice_detail_.empty()) {
        auto* detail = label(content_, channel_notice_detail_.c_str(), 8, 52, 294, 43,
                             &lv_font_montserrat_12, kMuted);
        lv_label_set_long_mode(detail, LV_LABEL_LONG_WRAP);
      }
      break;
    }
  }
}

int CompanionUi::findFreeChannelSlot() const {
  for (uint8_t index = 0; index < channel_slot_count_; ++index) {
    const bool occupied = std::any_of(channels_.begin(), channels_.end(), [index](const Channel& channel) {
      return channel.index == index;
    });
    if (!occupied) return index;
  }
  return -1;
}

bool CompanionUi::refreshChannelsFromCompanion(std::string& error) {
  std::vector<Channel> fresh;
  if (!companion_.getChannels(channel_slot_count_, fresh, error, 3500)) return false;
  setChannels(std::move(fresh));
  return true;
}

void CompanionUi::beginAddChannel() {
  channel_name_entry_.clear();
  channel_pending_name_.clear();
  channel_pending_secret_.clear();
  channel_generated_secret_hex_.clear();
  channel_management_selection_ = 0;
  if (findFreeChannelSlot() < 0) {
    channel_management_state_ = ChannelManagementState::Notice;
    channel_notice_key_ = "channel.no_slots";
    channel_notice_error_ = true;
  } else {
    channel_management_state_ = ChannelManagementState::AddTypeChoice;
  }
  screen_ = UiScreen::ChannelManagement;
  render();
}

void CompanionUi::beginRemoveChannel() {
  if (selected_channel_ >= channels_.size()) return;
  if (channels_[selected_channel_].index == 0) {
    channel_notice_key_ = "channel.public_protected";
    channel_notice_error_ = true;
    render();
    return;
  }
  channel_remove_index_ = channels_[selected_channel_].index;
  channel_management_selection_ = 0; // Cancel is the safe default.
  channel_management_state_ = ChannelManagementState::RemoveConfirm;
  screen_ = UiScreen::ChannelManagement;
  render();
}

void CompanionUi::savePendingChannel(bool generated_key) {
  if (channel_pending_name_.empty() || channel_pending_name_.size() > 31 ||
      channel_pending_secret_.size() != 16) {
    channel_management_state_ = ChannelManagementState::Notice;
    channel_notice_key_ = "channel.invalid";
    channel_notice_error_ = true;
    render();
    return;
  }
  if (std::any_of(channels_.begin(), channels_.end(), [&](const Channel& channel) {
        return channel.name == channel_pending_name_ && channel.secret == channel_pending_secret_;
      })) {
    channel_management_state_ = ChannelManagementState::Notice;
    channel_notice_key_ = "channel.already_exists";
    channel_notice_error_ = true;
    render();
    return;
  }
  const int slot = findFreeChannelSlot();
  if (slot < 0) {
    channel_management_state_ = ChannelManagementState::Notice;
    channel_notice_key_ = "channel.no_slots";
    channel_notice_error_ = true;
    render();
    return;
  }
  std::string error;
  if (!companion_.setChannel(static_cast<uint8_t>(slot), channel_pending_name_,
                             channel_pending_secret_, error, 3500)) {
    channel_management_state_ = ChannelManagementState::Notice;
    channel_notice_key_ = "channel.command_error";
    channel_notice_detail_ = error;
    channel_notice_error_ = true;
    render();
    return;
  }

  const uint8_t saved_slot = static_cast<uint8_t>(slot);
  if (generated_key) channel_generated_secret_hex_ = hex(channel_pending_secret_.data(), channel_pending_secret_.size());
  std::string refresh_error;
  const bool refreshed = refreshChannelsFromCompanion(refresh_error);
  if (!refreshed) {
    Channel added{saved_slot, channel_pending_name_, channel_pending_secret_};
    auto updated = channels_;
    updated.push_back(std::move(added));
    setChannels(std::move(updated));
    channel_notice_key_ = "channel.saved_refresh_failed";
    channel_notice_detail_ = refresh_error;
    channel_notice_error_ = true;
  } else {
    const auto added = std::find_if(channels_.begin(), channels_.end(), [saved_slot](const Channel& channel) {
      return channel.index == saved_slot;
    });
    if (added != channels_.end()) selected_channel_ = static_cast<size_t>(added - channels_.begin());
    channel_offset_ = offsetForVisibleSelection(selected_channel_, channel_offset_, channels_.size(), kMenuVisibleRows);
    channel_notice_key_ = "channel.added";
    channel_notice_detail_.clear();
    channel_notice_error_ = false;
  }
  channel_pending_secret_.clear();
  if (generated_key) {
    channel_management_state_ = ChannelManagementState::GeneratedKey;
    screen_ = UiScreen::ChannelManagement;
  } else {
    screen_ = UiScreen::Channels;
  }
  render();
}

void CompanionUi::completeChannelRemoval() {
  const auto current = std::find_if(channels_.begin(), channels_.end(), [&](const Channel& channel) {
    return channel.index == channel_remove_index_;
  });
  if (current == channels_.end()) {
    screen_ = UiScreen::Channels;
    render();
    return;
  }
  std::vector<uint8_t> empty_secret(16, 0);
  std::string error;
  if (!companion_.setChannel(channel_remove_index_, "", empty_secret, error, 3500)) {
    channel_management_state_ = ChannelManagementState::Notice;
    channel_notice_key_ = "channel.remove_error";
    channel_notice_detail_ = error;
    channel_notice_error_ = true;
    render();
    return;
  }
  auto updated = channels_;
  updated.erase(std::remove_if(updated.begin(), updated.end(), [&](const Channel& channel) {
    return channel.index == channel_remove_index_;
  }), updated.end());
  setChannels(std::move(updated)); // clears slot-scoped in-memory history and unread state
  std::string refresh_error;
  if (!refreshChannelsFromCompanion(refresh_error)) {
    channel_notice_key_ = "channel.removed_refresh_failed";
    channel_notice_detail_ = refresh_error;
    channel_notice_error_ = true;
  } else {
    channel_notice_key_ = "channel.removed";
    channel_notice_detail_.clear();
    channel_notice_error_ = false;
  }
  screen_ = UiScreen::Channels;
  render();
}

void CompanionUi::handleChannelManagementKey(UiKey key_value) {
  if ((key_value == UiKey::Back || key_value == UiKey::Enter) &&
      channel_management_state_ == ChannelManagementState::Notice) {
    screen_ = UiScreen::Channels;
    channel_notice_detail_.clear();
    render();
    return;
  }
  if (channel_management_state_ == ChannelManagementState::GeneratedKey &&
      (key_value == UiKey::Back || key_value == UiKey::Enter)) {
    screen_ = UiScreen::Channels;
    channel_generated_secret_hex_.clear();
    channel_pending_name_.clear();
    render();
    return;
  }
  if (channel_management_state_ == ChannelManagementState::RemoveConfirm) {
    if (key_value == UiKey::Back) { screen_ = UiScreen::Channels; render(); return; }
    if (key_value == UiKey::Up || key_value == UiKey::Down) {
      channel_management_selection_ = (channel_management_selection_ + 1) % 2;
      render();
    } else if (key_value == UiKey::Enter || key_value == UiKey::Send) {
      if (channel_management_selection_ == 0) {
        screen_ = UiScreen::Channels;
        render();
      } else {
        completeChannelRemoval();
      }
    }
    return;
  }
  if (channel_management_state_ == ChannelManagementState::AddTypeChoice) {
    if (key_value == UiKey::Back) { screen_ = UiScreen::Channels; render(); return; }
    if (key_value == UiKey::Up || key_value == UiKey::Down) {
      channel_management_selection_ = (channel_management_selection_ + 1) % 2;
      render();
    } else if (key_value == UiKey::Enter || key_value == UiKey::Send) {
      channel_add_is_hashtag_ = channel_management_selection_ == 0;
      channel_management_state_ = ChannelManagementState::NameEntry;
      channel_name_entry_.clear();
      render();
    }
    return;
  }
  if (channel_management_state_ == ChannelManagementState::NameEntry) {
    if (key_value == UiKey::Back) {
      channel_management_state_ = ChannelManagementState::AddTypeChoice;
      channel_management_selection_ = channel_add_is_hashtag_ ? 0 : 1;
      render();
      return;
    }
    if (!textarea_) return;
    if (key_value == UiKey::Backspace) {
      lv_textarea_delete_char(textarea_);
      channel_name_entry_ = lv_textarea_get_text(textarea_);
      return;
    }
    if (key_value == UiKey::Delete) {
      lv_textarea_delete_char_forward(textarea_);
      channel_name_entry_ = lv_textarea_get_text(textarea_);
      return;
    }
    if (key_value == UiKey::Left) { lv_textarea_cursor_left(textarea_); return; }
    if (key_value == UiKey::Right) { lv_textarea_cursor_right(textarea_); return; }
    if (key_value == UiKey::Up) { lv_textarea_cursor_up(textarea_); return; }
    if (key_value == UiKey::Down) { lv_textarea_cursor_down(textarea_); return; }
    if (key_value == UiKey::Enter || key_value == UiKey::Send) {
      channel_name_entry_ = lv_textarea_get_text(textarea_);
      if (channel_name_entry_.empty()) {
        channel_management_state_ = ChannelManagementState::Notice;
        channel_notice_key_ = "channel.name_required";
        channel_notice_error_ = true;
        render();
        return;
      }
      if (channel_add_is_hashtag_) {
        channel_pending_name_ = channel_name_entry_[0] == '#'
            ? channel_name_entry_ : "#" + channel_name_entry_;
        if (channel_pending_name_.size() > 31) {
          channel_management_state_ = ChannelManagementState::Notice;
          channel_notice_key_ = "channel.name_too_long";
          channel_notice_error_ = true;
          render();
          return;
        }
        SHA256 hash;
        std::array<uint8_t, SHA256::HASH_SIZE> digest{};
        hash.update(channel_pending_name_.data(), channel_pending_name_.size());
        hash.finalize(digest.data(), digest.size());
        channel_pending_secret_.assign(digest.begin(), digest.begin() + 16);
        savePendingChannel(false);
      } else {
        if (channel_name_entry_.size() > 31) {
          channel_management_state_ = ChannelManagementState::Notice;
          channel_notice_key_ = "channel.name_too_long";
          channel_notice_error_ = true;
          render();
          return;
        }
        channel_pending_name_ = channel_name_entry_;
        channel_management_selection_ = 0;
        channel_management_state_ = ChannelManagementState::PrivateKeyChoice;
        render();
      }
    }
    return;
  }
  if (channel_management_state_ == ChannelManagementState::PrivateKeyChoice) {
    if (key_value == UiKey::Back) {
      channel_management_state_ = ChannelManagementState::NameEntry;
      channel_add_is_hashtag_ = false;
      render();
    } else if (key_value == UiKey::Up || key_value == UiKey::Down) {
      channel_management_selection_ = (channel_management_selection_ + 1) % 2;
      render();
    } else if (key_value == UiKey::Enter || key_value == UiKey::Send) {
      if (channel_management_selection_ == 0) {
        if (!randomChannelSecret(channel_pending_secret_)) {
          channel_management_state_ = ChannelManagementState::Notice;
          channel_notice_key_ = "channel.random_error";
          channel_notice_error_ = true;
          render();
        } else {
          savePendingChannel(true);
        }
      } else {
        channel_secret_entry_.clear();
        channel_management_state_ = ChannelManagementState::SharedKeyEntry;
        render();
      }
    }
    return;
  }
  if (channel_management_state_ == ChannelManagementState::SharedKeyEntry) {
    if (key_value == UiKey::Back) {
      channel_management_state_ = ChannelManagementState::PrivateKeyChoice;
      render();
      return;
    }
    if (!textarea_) return;
    if (key_value == UiKey::Backspace) {
      lv_textarea_delete_char(textarea_);
      channel_secret_entry_ = lv_textarea_get_text(textarea_);
      return;
    }
    if (key_value == UiKey::Delete) {
      lv_textarea_delete_char_forward(textarea_);
      channel_secret_entry_ = lv_textarea_get_text(textarea_);
      return;
    }
    if (key_value == UiKey::Left) { lv_textarea_cursor_left(textarea_); return; }
    if (key_value == UiKey::Right) { lv_textarea_cursor_right(textarea_); return; }
    if (key_value == UiKey::Enter || key_value == UiKey::Send) {
      channel_secret_entry_ = lv_textarea_get_text(textarea_);
      std::vector<uint8_t> secret;
      if (channel_secret_entry_.size() != 32 || !parseHex(channel_secret_entry_, secret) || secret.size() != 16) {
        channel_management_state_ = ChannelManagementState::Notice;
        channel_notice_key_ = "channel.key_invalid";
        channel_notice_error_ = true;
        render();
        return;
      }
      channel_pending_secret_ = std::move(secret);
      savePendingChannel(false);
    }
  }
}

void CompanionUi::renderContacts() {
  if (contacts_.empty()) {
    auto* empty = lv_obj_create(content_); lv_obj_remove_style_all(empty);
    lv_obj_set_pos(empty, 2, 4); lv_obj_set_size(empty, 306, 86); stylePanel(empty, kRow);
    const std::string title = tr("empty.no_contacts"), help = tr("empty.contacts_help");
    label(empty, title.c_str(), 12, 15, 275, 20, &lv_font_montserrat_14, kText);
    label(empty, help.c_str(), 12, 43, 285, 17, &lv_font_montserrat_12, kMuted);
    return;
  }
  for (size_t row = 0; row < kMenuVisibleRows && contact_offset_ + row < contacts_.size(); ++row) {
    const size_t index = contact_offset_ + row;
    const auto& contact = contacts_[index];
    auto* item = lv_obj_create(content_); lv_obj_remove_style_all(item);
    lv_obj_set_pos(item, 1, static_cast<int>(row) * kMenuRowStep);
    lv_obj_set_size(item, 308, kMenuRowHeight);
    const bool selected = index == selected_contact_;
    const bool chat = contact.type == kAdvertTypeChat;
    stylePanel(item, selected ? kFocus : kRow);
    lv_obj_set_style_border_color(item, selected ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(item, selected ? 2 : 1, 0);
    label(item, selected ? ">" : " ", 4, 4, 12, 17, &lv_font_montserrat_12, kAccent);
    const std::string name = contact.name.empty() ? tr("contact.unnamed") : contact.name;
    label(item, name.c_str(), 20, 2, 175, 20, &lv_font_montserrat_16, kText);
    std::string type_label = tr("contact.other");
    switch (contact.type) {
      case kAdvertTypeChat: type_label = tr("contact.chat"); break;
      case kAdvertTypeRepeater: type_label = tr("contact.repeater"); break;
      case kAdvertTypeRoom: type_label = tr("contact.room"); break;
      case kAdvertTypeSensor: type_label = tr("contact.sensor"); break;
      default: break;
    }
    const lv_color_t type_color = chat || contact.type == kAdvertTypeRepeater || contact.type == kAdvertTypeRoom
        ? kAccent : kMuted;
    label(item, type_label.c_str(), 199, 5, 43, 14, &lv_font_montserrat_10, type_color);
    const size_t unread = direct_unread_[contact.public_key];
    const std::string state = unread ? uiFormat(language_, "badge.new", {{"count", std::to_string(unread)}}) :
        contact.public_key.size() >= 6 ? contact.public_key.substr(0, 6) : "------";
    label(item, state.c_str(), 246, 5, 55, 14, &lv_font_montserrat_10, unread ? kAccent : kMuted);
  }
}

void CompanionUi::renderContactActions() {
  const auto actions = contactActionLabels();
  for (size_t row = 0; row < 4 && contact_action_offset_ + row < actions.size(); ++row) {
    const size_t index = contact_action_offset_ + row;
    auto* item = lv_obj_create(content_);
    lv_obj_remove_style_all(item);
    lv_obj_set_pos(item, 1, static_cast<int>(row) * 25);
    lv_obj_set_size(item, 308, 23);
    const bool selected = contact_action_selection_ == index;
    stylePanel(item, selected ? kFocus : kRow);
    lv_obj_set_style_border_color(item, selected ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(item, selected ? 2 : 1, 0);
    label(item, selected ? ">" : " ", 6, 2, 16, 18, &lv_font_montserrat_14, kAccent);
    label(item, actions[index].c_str(), 26, 2, 276, 18, &lv_font_montserrat_12, kText);
  }
}

void CompanionUi::renderRepeaterLogin() {
  if (repeater_login_state_ == RepeaterLoginState::Options) {
    const std::string options[] = {tr("login.option.empty"), tr("login.option.hello"), tr("login.option.custom")};
    for (size_t i = 0; i < 3; ++i) {
      auto* row = lv_obj_create(content_);
      lv_obj_remove_style_all(row);
      lv_obj_set_pos(row, 1, static_cast<int>(i) * 29);
      lv_obj_set_size(row, 308, 26);
      const bool selected = i == login_option_selection_;
      stylePanel(row, selected ? kFocus : kRow);
      lv_obj_set_style_border_color(row, selected ? kAccent : kLine, 0);
      lv_obj_set_style_border_width(row, selected ? 2 : 1, 0);
      label(row, selected ? ">" : " ", 6, 4, 16, 18, &lv_font_montserrat_14, kAccent);
      label(row, options[i].c_str(), 27, 4, 268, 18, &lv_font_montserrat_14, kText);
    }
    if (login_changing_) {
      const std::string note = tr("login.save_only_on_success");
      label(content_, note.c_str(), 4, 91, 300, 15,
            &lv_font_montserrat_10, kMuted);
    }
    return;
  }
  std::string title;
  lv_color_t color = kAccent;
  switch (repeater_login_state_) {
    case RepeaterLoginState::Waiting: title = tr("login.waiting"); break;
    case RepeaterLoginState::Success: title = tr("login.logged_in"); break;
    case RepeaterLoginState::UnexpectedResponse: title = tr("login.unexpected"); color = kError; break;
    case RepeaterLoginState::Timeout: title = tr("login.no_response"); color = kWarning; break;
    case RepeaterLoginState::CommandError: title = tr("login.send_error"); color = kError; break;
    case RepeaterLoginState::ResetDone: title = tr("login.path_reset"); break;
    case RepeaterLoginState::ResetConfirm: title = tr("login.reset_question"); color = kWarning; break;
    case RepeaterLoginState::Options: break;
  }
  label(content_, title.c_str(), 8, 8, 294, 22, &lv_font_montserrat_16, color);
  const std::string login_status = trKnown(login_status_);
  label(content_, login_status.c_str(), 8, 36, 294, 30, &lv_font_montserrat_12, kText);
  if (repeater_login_state_ == RepeaterLoginState::Success && !login_role_.empty())
    label(content_, trKnown(login_role_).c_str(), 8, 69, 294, 20, &lv_font_montserrat_14, kAccent);
  if (repeater_login_state_ == RepeaterLoginState::Waiting)
    label(content_, tr(last_login_request_.flooded ? "login.selected_flood" : "login.selected_saved_path").c_str(),
          8, 72, 294, 20, &lv_font_montserrat_10, kMuted);
  if (repeater_login_state_ == RepeaterLoginState::ResetConfirm)
    label(content_, tr("login.reset_explanation").c_str(),
          8, 36, 294, 46, &lv_font_montserrat_12, kText);
}

void CompanionUi::renderRepeaterPassword() {
  label(content_, tr("login.custom_title").c_str(), 5, 2, 300, 20,
        &lv_font_montserrat_12, kAccent);
  auto* password = lv_textarea_create(root_);
  textarea_ = password;
  lv_obj_set_pos(password, 13, 57);
  lv_obj_set_size(password, 294, 29);
  lv_textarea_set_one_line(password, true);
  lv_textarea_set_max_length(password, 15);
  lv_textarea_set_password_mode(password, true);
  lv_textarea_set_password_show_time(password, 0);
  lv_textarea_set_text(password, login_custom_password_.c_str());
  lv_textarea_set_cursor_pos(password, LV_TEXTAREA_CURSOR_LAST);
  lv_obj_set_style_bg_color(password, kPanel, LV_PART_MAIN);
  lv_obj_set_style_text_color(password, kText, LV_PART_MAIN);
  lv_obj_set_style_border_color(password, login_custom_remember_focus_ ? kLine : kAccent, LV_PART_MAIN);
  lv_obj_set_style_border_width(password, login_custom_remember_focus_ ? 1 : 2, LV_PART_MAIN);
  auto* remember = lv_obj_create(content_);
  lv_obj_remove_style_all(remember);
  lv_obj_set_pos(remember, 3, 58);
  lv_obj_set_size(remember, 300, 24);
  const std::string remember_text = std::string(login_custom_remember_ ? "[x] " : "[ ] ") + tr("login.remember");
  label(remember, remember_text.c_str(), 5, 3, 286, 18, &lv_font_montserrat_12,
        login_custom_remember_focus_ ? kAccent : kMuted);
  if (login_custom_remember_focus_) {
    stylePanel(remember, kFocus);
    lv_obj_set_style_border_color(remember, kAccent, 0);
    lv_obj_set_style_border_width(remember, 1, 0);
  }
  if (!login_status_.empty())
    label(content_, trKnown(login_status_).c_str(), 4, 86, 300, 17, &lv_font_montserrat_10,
          kWarning);
}

void CompanionUi::renderLoginTimeoutActions() {
  label(content_, tr("login.no_response").c_str(), 6, 0, 296, 17, &lv_font_montserrat_12,
        kWarning);
  const std::string options[] = {tr("login.retry_saved"), tr("login.retry_flood"),
                                  tr("login.change"), tr("login.reset_only"), tr("action.back")};
  for (size_t i = 0; i < 5; ++i) {
    auto* row = lv_obj_create(content_);
    lv_obj_remove_style_all(row);
    lv_obj_set_pos(row, 1, 16 + static_cast<int>(i) * 19);
    lv_obj_set_size(row, 308, 17);
    const bool selected = i == timeout_retry_selection_;
    stylePanel(row, selected ? kFocus : kRow);
    lv_obj_set_style_border_color(row, selected ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(row, selected ? 2 : 1, 0);
    label(row, selected ? ">" : " ", 5, 2, 15, 18, &lv_font_montserrat_12, kAccent);
    label(row, options[i].c_str(), 24, 2, 278, 18, &lv_font_montserrat_12, kText);
  }
}

void CompanionUi::renderResetPathConfirm() {
  label(content_, tr("login.reset_question").c_str(), 8, 8, 294, 22,
        &lv_font_montserrat_16, kWarning);
  label(content_, tr("login.reset_saved_explanation").c_str(),
        8, 38, 294, 44, &lv_font_montserrat_12, kText);
  label(content_, tr("login.confirm_cancel").c_str(), 8, 84, 294, 18,
        &lv_font_montserrat_10, kMuted);
}

void CompanionUi::renderContactRoute() {
  if (route_lookup_ != AdvertPathLookup::Found) {
    auto* panel = lv_obj_create(content_);
    lv_obj_remove_style_all(panel);
    lv_obj_set_pos(panel, 1, 3);
    lv_obj_set_size(panel, 308, 96);
    stylePanel(panel, kRow);
    const bool failure = route_lookup_ == AdvertPathLookup::Error;
    const std::string title = tr(failure ? "route.query_failed" : "route.none");
    label(panel, title.c_str(), 8, 7, 290, 20, &lv_font_montserrat_14,
          failure ? kError : kAccent);
    label(panel, trKnown(route_message_).c_str(), 8, 32, 290, 52, &lv_font_montserrat_12, kText);
    return;
  }

  auto* summary = lv_obj_create(content_);
  lv_obj_remove_style_all(summary);
  lv_obj_set_pos(summary, 1, 1);
  lv_obj_set_size(summary, 308, 22);
  stylePanel(summary, kFocus);
  const std::string count = saved_advert_path_.hop_ids.empty()
      ? tr("route.direct_hops")
      : uiFormat(language_, "route.last_advert_hops",
                 {{"count", std::to_string(saved_advert_path_.hop_ids.size())}});
  label(summary, count.c_str(), 7, 2, 294, 17, &lv_font_montserrat_12, kAccent);
  if (saved_advert_path_.hop_ids.empty()) {
    label(content_, tr("empty.no_route_ids").c_str(), 8, 36, 296, 22,
          &lv_font_montserrat_12, kMuted);
    return;
  }

  for (size_t row = 0; row < 4 && route_offset_ + row < saved_advert_path_.hop_ids.size(); ++row) {
    const size_t index = route_offset_ + row;
    const auto& id = saved_advert_path_.hop_ids[index];
    const std::string text = (index + 1 < 10 ? "0" : "") + std::to_string(index + 1) +
        "  " + hex(id.data(), id.size());
    auto* item = lv_obj_create(content_);
    lv_obj_remove_style_all(item);
    lv_obj_set_pos(item, 1, 25 + static_cast<int>(row) * 19);
    lv_obj_set_size(item, 308, 18);
    const bool selected = index == route_selected_hop_;
    stylePanel(item, selected ? kFocus : kRow);
    lv_obj_set_style_border_color(item, selected ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(item, selected ? 1 : 0, 0);
    label(item, text.c_str(), 7, 0, 286, 17, &lv_font_montserrat_12,
          selected ? kAccent : kText);
  }
}

void CompanionUi::renderRepeaterStatus() {
  lv_obj_add_flag(content_, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(content_, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(content_, LV_SCROLLBAR_MODE_OFF);
  if (!repeater_status_has_data_) {
    const bool waiting = repeater_status_state_ == RepeaterStatusState::Waiting;
    const bool timeout = repeater_status_state_ == RepeaterStatusState::Timeout;
    const std::string title = tr(waiting ? "status.waiting_repeater" :
                                  timeout ? "status.no_response" : "status.could_not_load_status");
    const lv_color_t color = waiting ? kAccent : kError;
    label(content_, title.c_str(), 8, 18, 294, 22, &lv_font_montserrat_14, color);
    if (!waiting && !repeater_status_message_.empty())
      label(content_, trKnown(repeater_status_message_).c_str(), 8, 46, 294, 48,
            &lv_font_montserrat_10, kMuted);
    return;
  }

  auto number = [](const auto& value) {
    return value ? std::to_string(*value) : std::string("—");
  };
  auto unit = [&](const auto& value, const char* suffix) {
    return value ? std::to_string(*value) + suffix : std::string("—");
  };
  auto duration = [](const std::optional<uint32_t>& value) {
    return value ? formatRepeaterDuration(*value) : std::string("—");
  };
  auto signedDbm = [](const std::optional<int16_t>& value) {
    return value ? std::to_string(*value) + " dBm" : std::string("—");
  };
  auto snr = [](const std::optional<int16_t>& value) {
    if (!value) return std::string("—");
    char text[24];
    std::snprintf(text, sizeof(text), "%.2f dB", static_cast<double>(*value) / 4.0);
    return std::string(text);
  };
  auto flags = [](const std::optional<uint16_t>& value) {
    if (!value) return std::string("—");
    char text[12];
    std::snprintf(text, sizeof(text), "0x%04X", static_cast<unsigned>(*value));
    return std::string(text);
  };
  struct Row { std::string group; std::string name; std::string value; };
  std::vector<Row> rows;
  rows.push_back({tr("status.group_system"), {}, {}});
  rows.push_back({{}, tr("status.battery"), unit(repeater_status_data_.battery_mv, " mV")});
  rows.push_back({{}, tr("status.uptime"), duration(repeater_status_data_.uptime_secs)});
  rows.push_back({{}, tr("status.tx_queue"), number(repeater_status_data_.tx_queue_length)});
  rows.push_back({{}, tr("status.error_flags"), flags(repeater_status_data_.error_flags)});
  rows.push_back({tr("status.group_radio"), {}, {}});
  rows.push_back({{}, tr("status.tx_airtime"), duration(repeater_status_data_.tx_airtime_secs)});
  rows.push_back({{}, tr("status.rx_airtime"), duration(repeater_status_data_.rx_airtime_secs)});
  rows.push_back({{}, tr("status.last_rssi"), signedDbm(repeater_status_data_.last_rssi_dbm)});
  rows.push_back({{}, tr("status.last_snr"), snr(repeater_status_data_.last_snr_quarters)});
  rows.push_back({{}, tr("status.noise_floor"), signedDbm(repeater_status_data_.noise_floor_dbm)});
  rows.push_back({tr("status.group_packets"), {}, {}});
  rows.push_back({{}, tr("status.sent_total"), number(repeater_status_data_.packets_sent)});
  rows.push_back({{}, tr("status.sent_flood"), number(repeater_status_data_.flood_sent)});
  rows.push_back({{}, tr("status.sent_direct"), number(repeater_status_data_.direct_sent)});
  rows.push_back({{}, tr("status.received_total"), number(repeater_status_data_.packets_received)});
  rows.push_back({{}, tr("status.received_flood"), number(repeater_status_data_.flood_received)});
  rows.push_back({{}, tr("status.received_direct"), number(repeater_status_data_.direct_received)});
  rows.push_back({{}, tr("status.flood_duplicates"), number(repeater_status_data_.flood_duplicates)});
  rows.push_back({{}, tr("status.direct_duplicates"), number(repeater_status_data_.direct_duplicates)});
  rows.push_back({{}, tr("status.receive_errors"), number(repeater_status_data_.receive_errors)});

  int y = 0;
  for (const auto& entry : rows) {
    if (!entry.group.empty()) {
      auto* group = lv_obj_create(content_);
      lv_obj_remove_style_all(group);
      lv_obj_set_pos(group, 1, y);
      lv_obj_set_size(group, 304, 19);
      stylePanel(group, kFocus);
      label(group, entry.group.c_str(), 6, 1, 290, 17, &lv_font_montserrat_12, kAccent);
      y += 20;
      continue;
    }
    auto* row = lv_obj_create(content_);
    lv_obj_remove_style_all(row);
    lv_obj_set_pos(row, 1, y);
    lv_obj_set_size(row, 304, 19);
    stylePanel(row, (y / 20) % 2 ? kRow : kPanel);
    label(row, entry.name.c_str(), 7, 1, 176, 17, &lv_font_montserrat_12, kText);
    auto* value = label(row, entry.value.c_str(), 185, 1, 111, 17,
                        &lv_font_montserrat_12, kAccent);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
    y += 20;
  }
  lv_obj_update_layout(content_);
  lv_obj_scroll_to_y(content_, repeater_status_scroll_y_, LV_ANIM_OFF);
}

void CompanionUi::renderRepeaterNeighbours() {
  lv_obj_add_flag(content_, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(content_, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(content_, LV_SCROLLBAR_MODE_OFF);
  if (!repeater_neighbours_has_data_) {
    const bool waiting = repeater_neighbours_state_ == RepeaterNeighboursState::Waiting;
    const bool timeout = repeater_neighbours_state_ == RepeaterNeighboursState::Timeout;
    const bool command_error = repeater_neighbours_state_ == RepeaterNeighboursState::CommandError ||
        repeater_neighbours_state_ == RepeaterNeighboursState::InvalidResponse;
    const std::string title = tr(waiting ? "status.waiting_repeater" :
                        timeout ? "status.no_response" :
                        repeater_neighbours_state_ == RepeaterNeighboursState::Empty
                            ? "status.neighbour_count" : "status.could_not_load_neighbours");
    label(content_, title.c_str(), 8, 18, 294, 22, &lv_font_montserrat_14,
          (waiting || (!command_error && !timeout)) ? kAccent : kError);
    if (!repeater_neighbours_message_.empty() && !waiting && !timeout &&
        repeater_neighbours_state_ != RepeaterNeighboursState::Empty)
      label(content_, trKnown(repeater_neighbours_message_).c_str(), 8, 46, 294, 42,
            &lv_font_montserrat_10, kMuted);
    return;
  }

  if (repeater_neighbours_.empty()) {
    const std::string summary = tr(repeater_neighbours_stale_ ? "status.stale_zero" : "status.zero_neighbours");
    label(content_, summary.c_str(), 4, 0, 302, 14, &lv_font_montserrat_10,
          repeater_neighbours_stale_ ? kWarning : kMuted);
    if (repeater_neighbours_state_ == RepeaterNeighboursState::Waiting)
      label(content_, tr("nav.wait").c_str(), 232, 0, 72, 16, &lv_font_montserrat_10, kAccent);
    else if (repeater_neighbours_state_ == RepeaterNeighboursState::Timeout)
      label(content_, tr("status.query_timeout").c_str(), 232, 0, 72, 16, &lv_font_montserrat_10,
            kWarning);
    else if (repeater_neighbours_state_ == RepeaterNeighboursState::CommandError)
      label(content_, tr("status.local_error").c_str(), 232, 0, 72, 16, &lv_font_montserrat_10,
            kError);
    else if (repeater_neighbours_state_ == RepeaterNeighboursState::InvalidResponse)
      label(content_, tr("status.bad_reply").c_str(), 232, 0, 72, 16, &lv_font_montserrat_10,
            kError);
    label(content_, tr("status.neighbour_count").c_str(), 8, 35, 294, 22,
          &lv_font_montserrat_14, kMuted);
    return;
  }

  const std::string summary = std::to_string(repeater_neighbours_.size()) + "/" +
      std::to_string(repeater_neighbour_total_) +
      tr(repeater_neighbours_stale_ ? "status.cached_stale" : "status.newest_first");
  label(content_, summary.c_str(), 4, 0, 302, 14, &lv_font_montserrat_10,
        repeater_neighbours_stale_ ? kWarning : kMuted);
  if (repeater_neighbours_state_ == RepeaterNeighboursState::Waiting)
    label(content_, tr("nav.wait").c_str(), 232, 0, 72, 16, &lv_font_montserrat_10, kAccent);
  else if (repeater_neighbours_state_ == RepeaterNeighboursState::Timeout)
    label(content_, tr("status.query_timeout").c_str(), 232, 0, 72, 16, &lv_font_montserrat_10,
          kWarning);
  else if (repeater_neighbours_state_ == RepeaterNeighboursState::CommandError ||
           repeater_neighbours_state_ == RepeaterNeighboursState::InvalidResponse)
    label(content_, repeater_neighbours_state_ == RepeaterNeighboursState::CommandError
              ? tr("status.local_error").c_str() : tr("status.bad_reply").c_str(), 232, 0, 72, 16, &lv_font_montserrat_10,
          kError);

  auto* headings = lv_obj_create(content_);
  lv_obj_remove_style_all(headings);
  lv_obj_set_pos(headings, 1, 15);
  lv_obj_set_size(headings, 304, 15);
  stylePanel(headings, kFocus);
  label(headings, tr("status.neighbour_head_name").c_str(), 6, 0, 180, 15, &lv_font_montserrat_10, kAccent);
  label(headings, tr("status.neighbour_head_snr").c_str(), 188, 0, 48, 15, &lv_font_montserrat_10, kAccent);
  label(headings, tr("status.neighbour_head_heard").c_str(), 240, 0, 60, 15, &lv_font_montserrat_10, kAccent);

  int y = 32;
  for (size_t index = 0; index < repeater_neighbours_.size(); ++index) {
    const auto& entry = repeater_neighbours_[index];
    const std::string identity = repeaterNeighbourLabel(index);
    char snr_text[20];
    std::snprintf(snr_text, sizeof(snr_text), "%.2f", static_cast<double>(entry.snr_quarters) / 4.0);
    std::string age;
    if (entry.seconds_since_heard < 60) age = std::to_string(entry.seconds_since_heard) + "s";
    else if (entry.seconds_since_heard < 3600) age = std::to_string(entry.seconds_since_heard / 60) + "m";
    else if (entry.seconds_since_heard < 86400) age = std::to_string(entry.seconds_since_heard / 3600) + "h";
    else age = std::to_string(entry.seconds_since_heard / 86400) + "d";

    auto* row = lv_obj_create(content_);
    lv_obj_remove_style_all(row);
    lv_obj_set_pos(row, 1, y);
    lv_obj_set_size(row, 304, 17);
    stylePanel(row, index % 2 ? kRow : kPanel);
    label(row, identity.c_str(), 6, 0, 178, 17, &lv_font_montserrat_12, kText);
    label(row, snr_text, 188, 0, 48, 17, &lv_font_montserrat_12, kAccent);
    label(row, age.c_str(), 240, 0, 60, 17, &lv_font_montserrat_12, kMuted);
    y += 18;
  }
  if (repeater_neighbours_has_more_) {
    auto* more = lv_obj_create(content_);
    lv_obj_remove_style_all(more);
    lv_obj_set_pos(more, 1, y);
    lv_obj_set_size(more, 304, 17);
    stylePanel(more, kFocus);
    label(more, tr("status.scroll_more").c_str(), 6, 0, 288, 17,
          &lv_font_montserrat_10, kAccent);
  }
  lv_obj_update_layout(content_);
  lv_obj_scroll_to_y(content_, repeater_neighbours_scroll_y_, LV_ANIM_OFF);
}

std::string CompanionUi::repeaterNeighbourLabel(size_t index) const {
  if (index >= repeater_neighbours_.size()) return {};
  const auto& identifier = repeater_neighbours_[index].identifier;
  size_t matches = 0;
  std::string unique_name;
  for (const auto& contact : contacts_) {
    std::vector<uint8_t> key;
    if (contact.public_key.empty() || !parseHex(contact.public_key, key) ||
        key.size() < identifier.size() ||
        !std::equal(identifier.begin(), identifier.end(), key.begin())) continue;
    ++matches;
    unique_name = contact.name;
  }
  return matches == 1 && !unique_name.empty()
      ? unique_name : hex(identifier.data(), identifier.size());
}

std::string CompanionUi::repeaterDiscoveryLabel(size_t index) const {
  if (index >= repeater_discovery_results_.size()) return {};
  const auto& prefix = repeater_discovery_results_[index].public_key_prefix;
  const std::string identifier = hex(prefix.data(), prefix.size());
  const Contact* match = nullptr;
  size_t matches = 0;
  for (const auto& contact : contacts_) {
    if (contact.public_key.size() < identifier.size() ||
        contact.public_key.compare(0, identifier.size(), identifier) != 0) continue;
    match = &contact;
    ++matches;
  }
  return matches == 1 && match && match->type == 2 && !match->name.empty()
      ? match->name : identifier;
}

void CompanionUi::startRepeaterDiscovery() {
  repeater_discovery_results_.clear();
  repeater_discovery_selection_ = 0;
  repeater_discovery_offset_ = 0;
  repeater_discovery_tag_ = 0;
  repeater_discovery_message_ = "Starting scan";
  repeater_discovery_state_ = RepeaterDiscoveryState::Scanning;
  screen_ = UiScreen::RepeaterDiscovery;
  render();

  std::string error;
  if (!companion_.sendRepeaterDiscoveryRequest(repeater_discovery_tag_, error, 2500)) {
    repeater_discovery_state_ = RepeaterDiscoveryState::CommandError;
    repeater_discovery_message_ = error.empty() ? "Could not send discovery request" : error;
  } else {
    repeater_discovery_deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    repeater_discovery_message_ = "Scanning for 5 seconds";
  }
  render();
}

void CompanionUi::handleRepeaterDiscoveryEvent(const Event& event) {
  if (repeater_discovery_state_ != RepeaterDiscoveryState::Scanning) return;
  RepeaterDiscoveryReply reply;
  if (!CompanionTools::decodeRepeaterDiscoveryReply(
          event.frame, repeater_discovery_tag_, reply)) return;
  const auto found = std::find_if(repeater_discovery_results_.begin(),
      repeater_discovery_results_.end(), [&](const RepeaterDiscoveryReply& existing) {
        return existing.public_key_prefix == reply.public_key_prefix;
      });
  if (found == repeater_discovery_results_.end()) {
    if (repeater_discovery_results_.size() < kMaxRepeaterDiscoveryResults)
      repeater_discovery_results_.push_back(std::move(reply));
  } else {
    *found = std::move(reply); // refresh signal/path fields without duplicating the node
  }
  repeater_discovery_offset_ = offsetForVisibleSelection(
      repeater_discovery_selection_, repeater_discovery_offset_,
      repeater_discovery_results_.size(), 2);
  repeater_discovery_message_ = uiFormat(language_, "discovery.found_count",
      {{"count", std::to_string(repeater_discovery_results_.size())}});
  if (screen_ == UiScreen::RepeaterDiscovery) render();
}

void CompanionUi::renderService() {
  lv_obj_t* selected_row = nullptr;
  auto row = [&](int index, const std::string& title, const std::string& value) {
    lv_obj_t* item = lv_obj_create(content_);
    lv_obj_remove_style_all(item);
    lv_obj_set_pos(item, 1, 1 + index * kMenuRowStep);
    lv_obj_set_size(item, 308, kMenuRowHeight);
    const bool selected = service_selection_ == static_cast<size_t>(index);
    stylePanel(item, selected ? kFocus : kRow);
    lv_obj_set_style_border_color(item, selected ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(item, selected ? 2 : 1, 0);
    if (selected) selected_row = item;
    label(item, selected ? ">" : " ", 5, 2, 18, 20,
          &lv_font_montserrat_16, kAccent);

    int value_width = 0;
    int title_width = 268;
    if (!value.empty()) {
      const int measured_value = static_cast<int>(lv_text_get_width(
          value.c_str(), static_cast<uint32_t>(value.size()), &lv_font_montserrat_16, 0)) + 4;
      if (index == 6) {
        const int measured_title = static_cast<int>(lv_text_get_width(
            title.c_str(), static_cast<uint32_t>(title.size()), &lv_font_montserrat_16, 0));
        if (measured_value + measured_title + 5 <= 268) value_width = measured_value;
      } else {
        value_width = std::min(150, std::max(42, measured_value));
      }
      if (value_width > 0) title_width = 268 - value_width - 5;
    }
    lv_obj_t* title_label = label(item, title.c_str(), 27, 2, title_width, 20,
                                  &lv_font_montserrat_16, kText);
    lv_label_set_long_mode(title_label, LV_LABEL_LONG_DOT);
    if (value_width > 0) {
      lv_obj_t* value_label = label(item, value.c_str(), 27 + title_width + 5, 2,
                                    value_width, 20, &lv_font_montserrat_16,
                                    selected ? kAccent : kMuted);
      lv_obj_set_style_text_align(value_label, LV_TEXT_ALIGN_RIGHT, 0);
      lv_label_set_long_mode(value_label, LV_LABEL_LONG_DOT);
    }
  };
  row(0, tr(service_running_ ? "setup.stop" : "setup.start"),
      tr(service_busy_ ? "setup.working" : service_running_ ? "setup.running" : "setup.stopped"));
  row(1, tr("setup.start_boot"), tr(service_autostart_ ? "setup.enabled" : "setup.disabled"));
  row(2, tr("setup.display_sleep"), display_sleep_timeout_seconds_ == 0 ? tr("setup.off") :
      uiFormat(language_, "setup.seconds", {{"count", std::to_string(display_sleep_timeout_seconds_)}}));
  row(3, tr("setup.gps"), tr((setup_gps_busy_ || setup_gps_status_pending_) ? "setup.working" :
      setup_gps_error_ ? "setup.error" : setup_gps_enabled_ ? "setup.gps_on" : "setup.off"));
  row(4, tr("setup.keyboard"), tr(keyboard_layout_ == KeyboardLayout::US
      ? "setup.keyboard_us" : "setup.keyboard_summary_polish"));
  row(5, tr("setup.language"), tr(uiLanguages()[uiLanguageIndex(language_)].label_key));
  row(6, tr("setup.theme"), tr(uiThemeLabelKey(theme_)));
  row(7, tr("setup.about"), app_version_);
  const std::string companion_detail = companion_ready_
      ? tr("message.tcp_connected")
      : (status_.empty() || status_ == "TCP companion"
          ? tr("status.connection_not_ready")
          : uiFormat(language_, "status.connection_error", {{"detail", trKnown(status_)}}));
  lv_obj_update_layout(content_);
  if (selected_row) {
    lv_obj_scroll_to_view(selected_row, LV_ANIM_OFF);
  }
  auto* detail = label(content_, companion_detail.c_str(), 7, 2 + 8 * kMenuRowStep + 3,
        295, 40, &lv_font_montserrat_16, companion_ready_ ? kAccent : kError);
  lv_label_set_long_mode(detail, LV_LABEL_LONG_WRAP);
  lv_obj_update_layout(content_);
  if (selected_row) {
    if (service_selection_ == 7)
      lv_obj_scroll_to_y(content_, 149, LV_ANIM_OFF); // Show About and the wrapped connection detail.
    else
      lv_obj_scroll_to_view(selected_row, LV_ANIM_OFF);
  }
}

void CompanionUi::renderAbout() {
  lv_obj_t* panel = lv_obj_create(content_);
  lv_obj_remove_style_all(panel);
  lv_obj_set_pos(panel, 1, 1);
  lv_obj_set_size(panel, 308, 104);
  stylePanel(panel, kRow);
  const std::string product = tr("about.product");
  const AppReleaseInfo release = appReleaseInfo(app_version_);
  const std::string companion = uiFormat(language_, "about.companion_version",
      {{"version", release.companion_version}});
  const std::string cardputer = uiFormat(language_, "about.cardputer_release",
      {{"release", release.cardputer_release}});
  const std::string gui = uiFormat(language_, "about.gui_version",
      {{"version", appGuiVersion()}});
  const std::string license = tr("about.core_license");
  label(panel, product.c_str(), 9, 2, 286, 20, &lv_font_montserrat_16, kText);
  label(panel, companion.c_str(), 9, 22, 286, 20, &lv_font_montserrat_16, kAccent);
  label(panel, cardputer.c_str(), 9, 42, 286, 20, &lv_font_montserrat_16, kText);
  label(panel, gui.c_str(), 9, 62, 286, 20, &lv_font_montserrat_16, kText);
  label(panel, license.c_str(), 9, 82, 286, 20, &lv_font_montserrat_16, kText);
}

void CompanionUi::renderKeyboardSettings() {
  lv_obj_t* selected_row = nullptr;
  auto row = [&](size_t index, const char* title, KeyboardLayout value) {
    lv_obj_t* item = lv_obj_create(content_);
    lv_obj_remove_style_all(item);
    lv_obj_set_pos(item, 1, 1 + static_cast<int>(index) * kMenuRowStep);
    lv_obj_set_size(item, 308, kMenuRowHeight);
    const bool focused = keyboard_layout_selection_ == index;
    const bool active = keyboard_layout_ == value;
    if (focused) selected_row = item;
    stylePanel(item, focused ? kFocus : kRow);
    lv_obj_set_style_border_color(item, focused ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(item, focused ? 2 : 1, 0);
    label(item, focused ? ">" : " ", 5, 2, 18, 20, &lv_font_montserrat_16, kAccent);
    auto* title_label = label(item, title, 27, 2, 190, 20, &lv_font_montserrat_16, kText);
    lv_label_set_long_mode(title_label, LV_LABEL_LONG_DOT);
    const std::string active_text = tr("setup.active");
    label(item, active ? active_text.c_str() : "", 222, 2, 76, 20,
          &lv_font_montserrat_16, active ? kAccent : kMuted);
  };
  const std::string us = tr("setup.keyboard_us");
  const std::string polish_programmer = tr("setup.keyboard_polish");
  row(0, us.c_str(), KeyboardLayout::US);
  row(1, polish_programmer.c_str(), KeyboardLayout::PolishProgrammer);
  if (selected_row) lv_obj_scroll_to_view(selected_row, LV_ANIM_OFF);
  if (!keyboard_layout_status_.empty()) {
    auto* status = label(content_, trKnown(keyboard_layout_status_).c_str(), 7, 2 + 2 * kMenuRowStep + 3,
          292, 38, &lv_font_montserrat_16, kAccent);
    lv_label_set_long_mode(status, LV_LABEL_LONG_WRAP);
  }
}

void CompanionUi::renderLanguageSettings() {
  lv_obj_t* selected_row = nullptr;
  const std::string active = tr("setup.active");
  const auto& languages = uiLanguages();
  for (size_t index = 0; index < languages.size(); ++index) {
    auto* item = lv_obj_create(content_);
    lv_obj_remove_style_all(item);
    lv_obj_set_pos(item, 1, 1 + static_cast<int>(index) * kMenuRowStep);
    lv_obj_set_size(item, 308, kMenuRowHeight);
    const bool focused = language_selection_ == index;
    const bool selected_language = language_ == languages[index].id;
    if (focused) selected_row = item;
    stylePanel(item, focused ? kFocus : kRow);
    lv_obj_set_style_border_color(item, focused ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(item, focused ? 2 : 1, 0);
    label(item, focused ? ">" : " ", 5, 2, 18, 20, &lv_font_montserrat_16, kAccent);
    const std::string title = tr(languages[index].label_key);
    auto* title_label = label(item, title.c_str(), 27, 2, 190, 20, &lv_font_montserrat_16, kText);
    lv_label_set_long_mode(title_label, LV_LABEL_LONG_DOT);
    label(item, selected_language ? active.c_str() : "", 222, 2, 76, 20,
          &lv_font_montserrat_16, selected_language ? kAccent : kMuted);
  }
  if (selected_row) lv_obj_scroll_to_view(selected_row, LV_ANIM_OFF);
  if (!language_status_.empty()) {
    auto* status = label(content_, trKnown(language_status_).c_str(), 7, 2 + 2 * kMenuRowStep + 3,
          292, 38, &lv_font_montserrat_16, kError);
    lv_label_set_long_mode(status, LV_LABEL_LONG_WRAP);
  }
}

void CompanionUi::renderThemeSettings() {
  lv_obj_t* selected_row = nullptr;
  const std::string active = tr("setup.active");
  for (size_t index = 0; index < kUiThemes.size(); ++index) {
    auto* item = lv_obj_create(content_);
    lv_obj_remove_style_all(item);
    lv_obj_set_pos(item, 1, 1 + static_cast<int>(index) * kMenuRowStep);
    lv_obj_set_size(item, 308, kMenuRowHeight);
    const bool focused = theme_selection_ == index;
    const bool selected = theme_ == kUiThemes[index];
    if (focused) selected_row = item;
    stylePanel(item, focused ? kFocus : kRow);
    lv_obj_set_style_border_color(item, focused ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(item, focused ? 2 : 1, 0);
    label(item, focused ? ">" : " ", 5, 2, 18, 20, &lv_font_montserrat_16, kAccent);
    const std::string title = tr(uiThemeLabelKey(kUiThemes[index]));
    auto* title_label = label(item, title.c_str(), 27, 2, 190, 20, &lv_font_montserrat_16, kText);
    lv_label_set_long_mode(title_label, LV_LABEL_LONG_DOT);
    label(item, selected ? active.c_str() : "", 222, 2, 76, 20,
          &lv_font_montserrat_16, selected ? kAccent : kMuted);
  }
  if (selected_row) lv_obj_scroll_to_view(selected_row, LV_ANIM_OFF);
  if (!theme_status_.empty()) {
    auto* status = label(content_, theme_status_.c_str(), 7, 1 + 3 * kMenuRowStep + 2,
          292, 24, &lv_font_montserrat_16, kError);
    lv_label_set_long_mode(status, LV_LABEL_LONG_WRAP);
  }
}

void CompanionUi::renderTools() {
  const char* keys[] = {"tools.flood_advert", "tools.zero_advert", "tools.discover",
                        "tools.gnss", "tools.share_position"};
  lv_obj_t* selected_row = nullptr;
  for (size_t index = 0; index < std::size(keys); ++index) {
    const bool selected = tools_selection_ == index;
    auto* item = lv_obj_create(content_);
    lv_obj_remove_style_all(item);
    // Keep the 16 px menu text while matching the four-row list density.
    lv_obj_set_pos(item, 1, static_cast<int>(index) * kMenuRowStep);
    lv_obj_set_size(item, 308, kMenuRowHeight);
    stylePanel(item, selected ? kFocus : kRow);
    lv_obj_set_style_border_color(item, selected ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(item, selected ? 2 : 1, 0);
    if (selected) selected_row = item;
      label(item, selected ? ">" : " ", 5, 2, 18, 20,
          &lv_font_montserrat_16, kAccent);
    const std::string title = tr(keys[index]);
    auto* title_label = label(item, title.c_str(), 27, 2, 268, 20,
          &lv_font_montserrat_16, kText);
    lv_label_set_long_mode(title_label, LV_LABEL_LONG_DOT);
  }
  if (selected_row) lv_obj_scroll_to_view(selected_row, LV_ANIM_OFF);
}

void CompanionUi::renderSharePositionDestinations() {
  if (share_destinations_.empty()) {
    label(content_, tr("share.no_destinations").c_str(), 8, 24, 294, 42,
          &lv_font_montserrat_16, kMuted);
    return;
  }
  lv_obj_add_flag(content_, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(content_, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(content_, LV_SCROLLBAR_MODE_OFF);
  lv_obj_t* selected_row = nullptr;
  for (size_t row = 0; row < share_destinations_.size(); ++row) {
    const auto& destination = share_destinations_[row];
    auto* item = lv_obj_create(content_);
    lv_obj_remove_style_all(item);
    lv_obj_set_pos(item, 1, static_cast<int>(row) * kMenuRowStep);
    lv_obj_set_size(item, 308, kMenuRowHeight);
    const bool selected = row == share_destination_selection_;
    stylePanel(item, selected ? kFocus : kRow);
    lv_obj_set_style_border_color(item, selected ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(item, selected ? 2 : 1, 0);
    if (selected) selected_row = item;
    label(item, selected ? ">" : " ", 5, 2, 18, 20, &lv_font_montserrat_16, kAccent);
    const std::string title = destination.channel ? "#" + destination.name : destination.name;
    auto* title_label = label(item, title.c_str(), 27, 2, 268, 20,
                              &lv_font_montserrat_16, kText);
    lv_label_set_long_mode(title_label, LV_LABEL_LONG_DOT);
  }
  if (selected_row) lv_obj_scroll_to_view(selected_row, LV_ANIM_OFF);
}

void CompanionUi::renderSharePositionConfirm() {
  label(content_, tr("share.confirm_heading").c_str(), 7, 3, 296, 19,
        &lv_font_montserrat_14, kAccent);
  const std::string destination = (share_destination_.channel ? "#" : "") +
      share_destination_.name;
  auto* name = label(content_, destination.c_str(), 7, 25, 296, 22,
                     &lv_font_montserrat_16, kText);
  lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
  const std::string kind = tr(share_destination_.channel ? "share.channel" : "share.contact");
  label(content_, kind.c_str(), 7, 49, 296, 17, &lv_font_montserrat_12, kMuted);
  const std::string options[] = {tr("share.send"), tr("share.cancel")};
  for (size_t row = 0; row < std::size(options); ++row) {
    auto* item = lv_obj_create(content_);
    lv_obj_remove_style_all(item);
    lv_obj_set_pos(item, 1, 71 + static_cast<int>(row) * 22);
    lv_obj_set_size(item, 308, 20);
    const bool selected = share_confirm_selection_ == row;
    stylePanel(item, selected ? kFocus : kRow);
    lv_obj_set_style_border_color(item, selected ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(item, selected ? 2 : 1, 0);
    label(item, selected ? ">" : " ", 5, 1, 18, 18, &lv_font_montserrat_14, kAccent);
    label(item, options[row].c_str(), 27, 1, 268, 18, &lv_font_montserrat_14, kText);
  }
}

void CompanionUi::renderSharePositionWaiting() {
  label(content_, tr("share.waiting").c_str(), 8, 9, 294, 24,
        &lv_font_montserrat_16, kAccent);
  const std::string destination = (share_destination_.channel ? "#" : "") +
      share_destination_.name;
  auto* name = label(content_, destination.c_str(), 8, 39, 294, 21,
                     &lv_font_montserrat_16, kText);
  lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
  const auto left = share_deadline_ > std::chrono::steady_clock::now()
      ? std::chrono::duration_cast<std::chrono::seconds>(share_deadline_ -
            std::chrono::steady_clock::now()).count() : 0;
  label(content_, uiFormat(language_, "share.timeout_hint", {{"seconds", std::to_string(left)}}).c_str(),
        8, 65, 294, 18, &lv_font_montserrat_12, kMuted);
}

void CompanionUi::renderSharePositionResult() {
  const bool success = share_result_key_ == "share.sent";
  label(content_, tr(share_result_key_.empty() ? "share.send_failed" : share_result_key_).c_str(),
        8, 10, 294, 25, &lv_font_montserrat_16, success ? kAccent : kWarning);
  const std::string destination = (share_destination_.channel ? "#" : "") +
      share_destination_.name;
  auto* name = label(content_, destination.c_str(), 8, 41, 294, 21,
                     &lv_font_montserrat_16, kText);
  lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
  if (!share_result_detail_.empty()) {
    auto* detail = label(content_, trKnown(share_result_detail_).c_str(), 8, 68, 294, 30,
                         &lv_font_montserrat_12, kMuted);
    lv_label_set_long_mode(detail, LV_LABEL_LONG_WRAP);
  }
}

void CompanionUi::renderAdvertLocationChoice() {
  label(content_, tr("advert.include_heading").c_str(), 7, 1, 296, 20,
        &lv_font_montserrat_16, kAccent);
  const char* keys[] = {"advert.without", "advert.with", "advert.cancel"};
  for (size_t row = 0; row < 3; ++row) {
    auto* item = lv_obj_create(content_);
    lv_obj_remove_style_all(item);
    lv_obj_set_pos(item, 1, 24 + static_cast<int>(row) * 26);
    lv_obj_set_size(item, 308, 24);
    const bool selected = advert_location_selection_ == row;
    stylePanel(item, selected ? kFocus : kRow);
    lv_obj_set_style_border_color(item, selected ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(item, selected ? 2 : 1, 0);
    label(item, selected ? ">" : " ", 5, 1, 18, 20,
          &lv_font_montserrat_16, kAccent);
    label(item, tr(keys[row]).c_str(), 27, 1, 268, 20,
          &lv_font_montserrat_16, kText);
  }
}

void CompanionUi::renderAdvertLocationWaiting() {
  label(content_, tr("advert.waiting").c_str(), 8, 12, 294, 24,
        &lv_font_montserrat_16, kAccent);
  const std::string mode = tr(advert_flood_mode_ ? "tools.flood_advert" : "tools.zero_advert");
  label(content_, mode.c_str(), 8, 44, 294, 22, &lv_font_montserrat_16, kText);
  const auto left = advert_location_deadline_ > std::chrono::steady_clock::now()
      ? std::chrono::duration_cast<std::chrono::seconds>(advert_location_deadline_ -
            std::chrono::steady_clock::now()).count() : 0;
  label(content_, uiFormat(language_, "share.timeout_hint", { {"seconds", std::to_string(left)} }).c_str(),
        8, 73, 294, 18, &lv_font_montserrat_12, kMuted);
}

void CompanionUi::renderAdvertLocationFallback() {
  label(content_, tr("advert.no_fix").c_str(), 7, 2, 296, 22,
        &lv_font_montserrat_16, kWarning);
  label(content_, tr("advert.fallback_heading").c_str(), 7, 27, 296, 21,
        &lv_font_montserrat_14, kText);
  const char* keys[] = {"advert.fallback_send", "advert.cancel"};
  for (size_t row = 0; row < 2; ++row) {
    auto* item = lv_obj_create(content_);
    lv_obj_remove_style_all(item);
    lv_obj_set_pos(item, 1, 55 + static_cast<int>(row) * 27);
    lv_obj_set_size(item, 308, 25);
    const bool selected = advert_fallback_selection_ == row;
    stylePanel(item, selected ? kFocus : kRow);
    lv_obj_set_style_border_color(item, selected ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(item, selected ? 2 : 1, 0);
    label(item, selected ? ">" : " ", 5, 1, 18, 20,
          &lv_font_montserrat_16, kAccent);
    label(item, tr(keys[row]).c_str(), 27, 1, 268, 20,
          &lv_font_montserrat_16, kText);
  }
}

void CompanionUi::renderGnssStatus() {
  lv_obj_set_size(content_, 310, 113);
  const GnssFixState state = gnss_status_ ? gnss_status_->state : GnssFixState::Searching;
  const char* state_key = state == GnssFixState::ReceiverUnavailable ? "gnss.unavailable" :
      state == GnssFixState::ReceiverOff ? "gnss.off" :
      state == GnssFixState::FixValid ? "gnss.fix_valid" :
      state == GnssFixState::FixStale ? "gnss.fix_stale" : "gnss.searching";
  const lv_color_t state_color = state == GnssFixState::ReceiverUnavailable ? kError :
      state == GnssFixState::ReceiverOff ? kMuted :
      state == GnssFixState::FixValid ? kAccent : kWarning;
  auto* state_label = label(content_, tr(state_key).c_str(), 6, 1, 174, 19,
                            &lv_font_montserrat_14, state_color);
  lv_label_set_long_mode(state_label, LV_LABEL_LONG_DOT);
  if (state == GnssFixState::ReceiverUnavailable && !gnss_status_error_.empty()) {
    const char* error_key = gnss_status_error_ == "busy" ? "gnss.error_busy" :
        gnss_status_error_ == "permission" ? "gnss.error_permission" :
        gnss_status_error_ == "missing" ? "gnss.error_missing" :
        gnss_status_error_ == "timeout" ? "gnss.error_timeout" :
        gnss_status_error_ == "companion" ? "gnss.error_companion" : "gnss.error_generic";
    auto* detail = label(content_, tr(error_key).c_str(), 181, 2, 120, 17,
                         &lv_font_montserrat_12, kMuted);
    lv_label_set_long_mode(detail, LV_LABEL_LONG_DOT);
  }

  int row_y = 22;

  const int value_x = 128;
  auto row = [&](int y, const char* label_key, const std::string& value, lv_color_t color = kText) {
    auto* title = label(content_, tr(label_key).c_str(), 7, y, value_x - 12, 19,
                        &lv_font_montserrat_14, kMuted);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    auto* result = label(content_, value.c_str(), value_x, y, 174, 19,
                         &lv_font_montserrat_16, color);
    lv_label_set_long_mode(result, LV_LABEL_LONG_DOT);
    return result;
  };

  row(row_y, "gnss.satellites", std::to_string(gnss_status_ ? gnss_status_->satellites_used : 0));
  row_y += 19;
  const std::string unavailable = tr("gnss.value_unavailable");
  auto coordinate = [&](const std::optional<double>& value) {
    if (!value) return unavailable;
    char text[24];
    std::snprintf(text, sizeof(text), "%.6f", *value);
    return std::string(text);
  };
  row(row_y, "gnss.latitude", coordinate(gnss_status_ ? gnss_status_->latitude : std::nullopt));
  row_y += 19;
  row(row_y, "gnss.longitude", coordinate(gnss_status_ ? gnss_status_->longitude : std::nullopt));
  row_y += 19;

  uint64_t age_ms = 0;
  const bool has_age = gnss_status_ && gnss_status_->fix_age_ms.has_value();
  if (has_age) {
    age_ms = *gnss_status_->fix_age_ms;
    if (gnss_status_->state == GnssFixState::FixValid) {
      const auto elapsed = std::chrono::steady_clock::now() - gnss_last_response_;
      age_ms += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
    }
  }
  const std::string age = has_age
      ? uiFormat(language_, "gnss.age_seconds", {{"count", std::to_string(age_ms / 1000)}})
      : unavailable;
  gnss_age_label_ = row(row_y, "gnss.age", age,
                        state == GnssFixState::FixStale ? kWarning : kText);
}

void CompanionUi::renderRepeaterDiscovery() {
  if (repeater_discovery_results_.empty()) {
    const std::string title = tr(repeater_discovery_state_ == RepeaterDiscoveryState::Scanning
        ? "discovery.scanning_title" : repeater_discovery_state_ == RepeaterDiscoveryState::NoReplies
            ? "empty.no_replies" : "empty.no_discovery");
    auto* title_label = label(content_, title.c_str(), 8, 8, 294, 25, &lv_font_montserrat_16,
          repeater_discovery_state_ == RepeaterDiscoveryState::CommandError
              ? kError : kAccent);
    lv_label_set_long_mode(title_label, LV_LABEL_LONG_WRAP);
    if (repeater_discovery_state_ == RepeaterDiscoveryState::CommandError) {
      auto* detail = label(content_, trKnown(repeater_discovery_message_).c_str(), 8, 40, 294, 60,
            &lv_font_montserrat_16, kText);
      lv_label_set_long_mode(detail, LV_LABEL_LONG_WRAP);
    } else if (repeater_discovery_state_ == RepeaterDiscoveryState::Scanning) {
      auto* detail = label(content_, trKnown(repeater_discovery_message_).c_str(), 8, 40, 294, 28,
            &lv_font_montserrat_16, kMuted);
      lv_label_set_long_mode(detail, LV_LABEL_LONG_WRAP);
    }
    return;
  }
  auto* summary = label(content_, repeater_discovery_message_.c_str(), 4, 1, 302, 22,
                        &lv_font_montserrat_16, kAccent);
  lv_label_set_long_mode(summary, LV_LABEL_LONG_DOT);
  lv_obj_t* selected_row = nullptr;
  for (size_t row = 0; row < 2 && repeater_discovery_offset_ + row < repeater_discovery_results_.size(); ++row) {
    const size_t index = repeater_discovery_offset_ + row;
    const auto& result = repeater_discovery_results_[index];
    auto* item = lv_obj_create(content_);
    lv_obj_remove_style_all(item);
    lv_obj_set_pos(item, 1, 25 + static_cast<int>(row) * 40);
    lv_obj_set_size(item, 308, 38);
    const bool selected = repeater_discovery_selection_ == index;
    stylePanel(item, selected ? kFocus : kRow);
    lv_obj_set_style_border_color(item, selected ? kAccent : kLine, 0);
    lv_obj_set_style_border_width(item, selected ? 2 : 1, 0);
    const std::string name = repeaterDiscoveryLabel(index);
    auto* name_label = label(item, name.c_str(), 7, 0, 292, 20, &lv_font_montserrat_16,
          selected ? kAccent : kText);
    lv_label_set_long_mode(name_label, LV_LABEL_LONG_DOT);
    char signal[64];
    std::snprintf(signal, sizeof(signal), "RSSI %d dBm  SNR %+.1f dB",
                  static_cast<int>(result.rssi_dbm),
                  static_cast<double>(result.received_snr_quarters) / 4.0);
    label(item, signal, 8, 20, 290, 17, &lv_font_montserrat_14, kMuted);
    if (selected) selected_row = item;
  }
  lv_obj_update_layout(content_);
  if (selected_row) lv_obj_scroll_to_view(selected_row, LV_ANIM_OFF);
}

void CompanionUi::renderConversation() {
  const size_t log_size = messageCount();
  if (message_detail_open_ && !composer_focused_ && selected_message_ < log_size) {
    const auto& message = messageAt(selected_message_);
    const auto [display_sender, display_body] = messageDisplayParts(message, direct_conversation_);
    auto* metadata_panel = lv_obj_create(content_);
    lv_obj_remove_style_all(metadata_panel);
    lv_obj_set_pos(metadata_panel, 1, 0); lv_obj_set_size(metadata_panel, 308, 34);
    stylePanel(metadata_panel, message.outgoing ? kFocus : kRow);
    const std::string sender = uiDisplaySender(language_, display_sender, message.outgoing,
                                               direct_conversation_);
    label(metadata_panel, sender.c_str(), 6, 1, 272, 16, &lv_font_montserrat_12, kMuted);
    const bool delivered = direct_conversation_ && message.outgoing && message.state == "Delivered";
    const bool failed = message.outgoing && message.state == "Failed";
    addDeliveryIndicator(metadata_panel, 286, 10, delivered, failed);
    std::string timing;
    if (direct_conversation_) {
      timing = message.outgoing
          ? uiFormat(language_, "message.sent_time", {{"time", messageDateTime(message.timestamp, language_)}})
          : uiFormat(language_, "message.received_times", {{"sent", messageDateTime(message.timestamp, language_)},
                                                             {"received", messageDateTime(message.received_timestamp, language_)}});
    } else {
      timing = uiFormat(language_, "message.sent_rx_time", {{"time", messageDateTime(message.timestamp, language_)},
                                                              {"hops", messageHops(message.path_len)}});
    }
    label(metadata_panel, timing.c_str(), 6, 17, 296, 14, &lv_font_montserrat_10, kMuted);

    detail_scroll_ = lv_obj_create(content_);
    lv_obj_remove_style_all(detail_scroll_);
    lv_obj_set_pos(detail_scroll_, 1, 36);
    lv_obj_set_size(detail_scroll_, 308, std::max(1, lv_obj_get_height(content_) - 37));
    lv_obj_set_style_bg_color(detail_scroll_, kRow, 0);
    lv_obj_set_style_bg_opa(detail_scroll_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(detail_scroll_, kLine, 0);
    lv_obj_set_style_border_width(detail_scroll_, 1, 0);
    lv_obj_set_style_radius(detail_scroll_, 4, 0);
    lv_obj_set_style_pad_left(detail_scroll_, 7, 0);
    lv_obj_set_style_pad_right(detail_scroll_, 8, 0);
    lv_obj_set_style_pad_top(detail_scroll_, 4, 0);
    lv_obj_set_style_pad_bottom(detail_scroll_, 4, 0);
    lv_obj_add_flag(detail_scroll_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(detail_scroll_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(detail_scroll_, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_text_color(detail_scroll_, kText, 0);
    lv_obj_set_style_text_font(detail_scroll_, &lv_font_montserrat_16, 0);
    addRichMessageBody(detail_scroll_, display_body, 286, &lv_font_montserrat_16, 16);
    lv_obj_update_layout(detail_scroll_);
    lv_obj_scroll_to_y(detail_scroll_, detail_scroll_position_, LV_ANIM_OFF);
    if (detail_hint_visible_) {
      detail_hint_ = lv_obj_create(content_);
      lv_obj_remove_style_all(detail_hint_);
      lv_obj_set_pos(detail_hint_, 2, 0); lv_obj_set_size(detail_hint_, 306, 34);
      stylePanel(detail_hint_, kFocus);
      label(detail_hint_, tr("hint.message_detail").c_str(), 5, 8, 296, 16,
            &lv_font_montserrat_10, kAccent);
    }
  } else if (!composer_focused_) {
    const size_t start = std::min(message_offset_, log_size);
    const size_t visible_rows = static_cast<size_t>(std::clamp(
        lv_obj_get_height(content_) / static_cast<int>(kMessageRowHeight), 1,
        static_cast<int>(kReadingMessageRows)));
    for (size_t row = 0; row < visible_rows && start + row < log_size; ++row) {
      const size_t index = start + row;
      const auto& message = messageAt(index);
      const auto [display_sender, display_body] = messageDisplayParts(message, direct_conversation_);
      const bool mentioned = !direct_conversation_ && messageMentionsLocalName(index);
      auto* item = lv_obj_create(content_);
      lv_obj_remove_style_all(item);
      lv_obj_set_pos(item, 1, static_cast<int>(row) * static_cast<int>(kMessageRowHeight));
      lv_obj_set_size(item, 308, 25);
      const bool selected = !composer_focused_ && index == selected_message_;
      const int row_border_width = selected ? 2 : 1;
      stylePanel(item, selected ? kFocus : mentioned ? kMentionRow : kRow);
      lv_obj_set_style_border_color(item, selected ? kAccent : kLine, 0);
      lv_obj_set_style_border_width(item, row_border_width, 0);
      const std::string sender = uiDisplaySender(language_, display_sender, message.outgoing,
                                                 direct_conversation_);
      std::string sender_prefix = sender;
      sender_prefix += ":";
      const std::string sender_display = emojiDisplayText(sender_prefix);
      constexpr int kMessageRowLeft = 5;
      constexpr int kMessageLabelHeight = 20;
      constexpr int kMessageSenderMaxWidth = 100;
      constexpr int kMessageSenderGap = 4;
      constexpr int kRowBaselineFromTop = 18;
      const int sender_width = std::clamp(lv_text_get_width(
          sender_display.c_str(), static_cast<uint32_t>(sender_display.size()),
          &lv_font_montserrat_12, 0), 1, kMessageSenderMaxWidth);
      labelOnBaseline(item, sender_prefix.c_str(), kMessageRowLeft,
                      kRowBaselineFromTop, row_border_width, sender_width,
                      kMessageLabelHeight, &lv_font_montserrat_12, kMuted);
      const int preview_x = kMessageRowLeft + sender_width + kMessageSenderGap;
      const bool delivered = direct_conversation_ && message.outgoing && message.state == "Delivered";
      const bool failed = message.outgoing && message.state == "Failed";
      const int indicator_right = 305;
      const int preview_right = delivered || failed ? indicator_right - 5 : 301;
      const int preview_width = std::max(1, preview_right - preview_x);
      if (mentioned && selected) {
        lv_obj_t* marker = lv_obj_create(item);
        lv_obj_remove_style_all(marker);
        lv_obj_set_pos(marker, 1, 1);
        lv_obj_set_size(marker, 3, 21);
        lv_obj_set_style_bg_color(marker, kAccent, 0);
        lv_obj_set_style_bg_opa(marker, LV_OPA_COVER, 0);
      }
      if (!direct_conversation_) {
        renderMentionPreview(item, display_body, preview_x, 0, preview_width, row_border_width);
      } else {
        std::string preview = display_body;
        std::replace(preview.begin(), preview.end(), '\n', ' ');
        labelOnBaseline(item, preview.c_str(), preview_x, kRowBaselineFromTop,
                        row_border_width, preview_width, kMessageLabelHeight,
                        &lv_font_montserrat_16, kText);
      }
      if (delivered || failed) addDeliveryIndicator(item, 290, 7 - row_border_width,
                                                    delivered, failed);
    }
  }
  if (log_size == 0 && !composer_focused_) {
    auto* empty = lv_obj_create(content_); lv_obj_remove_style_all(empty);
    lv_obj_set_pos(empty, 3, 5); lv_obj_set_size(empty, 304, 42); stylePanel(empty, kRow);
    label(empty, tr("empty.no_messages").c_str(), 11, 12, 280, 20, &lv_font_montserrat_14, kMuted);
  }
  if (!composer_focused_) return;
  auto* composer = lv_textarea_create(content_);
  textarea_ = composer;
  lv_textarea_set_one_line(composer, false);
  lv_textarea_set_max_length(composer, 512);
  const std::string placeholder = tr(direct_conversation_ ? "message.write_dm" : "message.write_channel");
  lv_textarea_set_placeholder_text(composer, placeholder.c_str());
  lv_textarea_set_text(composer, draft_.c_str());
  lv_obj_set_pos(composer, 1, 0); lv_obj_set_size(composer, 308, composer_height_);
  lv_obj_set_style_bg_color(composer, kEditorBg, 0);
  lv_obj_set_style_bg_opa(composer, LV_OPA_COVER, 0);
  lv_obj_set_style_text_color(composer, kEditorText, 0);
  lv_obj_set_style_text_font(composer, &lv_font_montserrat_14, 0);
  lv_obj_set_style_anim_duration(composer, 0, LV_PART_CURSOR);
  lv_obj_set_style_bg_color(composer, kAccent, LV_PART_CURSOR);
  lv_obj_set_style_border_color(composer, composer_focused_ ? kAccent : kLine, 0);
  lv_obj_set_style_border_width(composer, composer_focused_ ? 2 : 1, 0);
  lv_obj_set_style_radius(composer, 4, 0);
  lv_obj_set_style_pad_left(composer, 8, 0); lv_obj_set_style_pad_right(composer, 6, 0);
  lv_obj_set_style_pad_top(composer, 2, 0); lv_obj_set_style_pad_bottom(composer, 2, 0);
  lv_obj_set_style_text_color(composer, kMuted, LV_PART_TEXTAREA_PLACEHOLDER);
  lv_obj_set_scrollbar_mode(composer, LV_SCROLLBAR_MODE_AUTO);
  if (composer_focused_) {
    lv_obj_add_state(composer, LV_STATE_FOCUSED);
    lv_textarea_set_cursor_click_pos(composer, true);
    lv_textarea_set_cursor_pos(composer, LV_TEXTAREA_CURSOR_LAST);
    composition_cursor_ = lv_obj_create(root_);
    lv_obj_remove_style_all(composition_cursor_);
    lv_obj_set_style_bg_color(composition_cursor_, kAccent, 0);
    lv_obj_set_style_bg_opa(composition_cursor_, LV_OPA_COVER, 0);
    lv_obj_clear_flag(composition_cursor_, LV_OBJ_FLAG_SCROLLABLE);
    updateCompositionCursor();
  }
  focus_target_ = composer;
}

bool EvdevKeyboard::openDevice(const std::string& path, std::string& error) {
  close();
  fd_ = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd_ < 0) { error = "cannot open " + path + ": " + std::strerror(errno); return false; }
  unsigned long key_bits[(KEY_MAX + sizeof(unsigned long) * 8) / (sizeof(unsigned long) * 8)]{};
  if (::ioctl(fd_, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) < 0 ||
      !(key_bits[KEY_A / (sizeof(unsigned long) * 8)] & (1UL << (KEY_A % (sizeof(unsigned long) * 8)))) ||
      !(key_bits[KEY_ENTER / (sizeof(unsigned long) * 8)] & (1UL << (KEY_ENTER % (sizeof(unsigned long) * 8))))) {
    error = path + " is not a keyboard-like evdev device (KEY_A and KEY_ENTER required)";
    close();
    return false;
  }
  return true;
}
void EvdevKeyboard::close() { if (fd_ >= 0) ::close(fd_); fd_ = -1; }

bool EvdevKeyboard::dispatchKeyEvent(int code, int value, bool shift, bool compose,
                                    CompanionUi& ui, bool fn,
                                    DisplaySleepControl* display_sleep) {
  auto held = std::find(held_keys_.begin(), held_keys_.end(), code);
  if (value == 1 || value == 2) {
    if (held == held_keys_.end()) held_keys_.push_back(code);
  } else if (value == 0 && held != held_keys_.end()) {
    held_keys_.erase(held);
  }
  if (code == KEY_LEFTALT) {
    left_alt_ = value != 0;
    return true;
  }
  // Cardputer's blue Sym layer is a distinct KEY_CD event. It is a hardware
  // modifier handled by the keyboard controller, not text or navigation.
  if (code == KEY_CD) return true;
  if (display_sleep && display_sleep->sleeping()) {
    if (value == 1 || value == 2) {
      display_sleep->wake();
      wake_gesture_suppressing_ = true;
    }
    return true;
  }
  if (wake_gesture_suppressing_) {
    if (value == 0 && held_keys_.empty()) wake_gesture_suppressing_ = false;
    return true;
  }
  if (display_sleep && (value == 1 || value == 2)) display_sleep->activity();
  if (value == 0 && (code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT ||
                     code == KEY_FN || code == KEY_CAPSLOCK)) return false;
  if (code == KEY_ENTER || code == KEY_KPENTER) {
    if (value == 0) {
      enter_down_ = false;
      return true;
    }
    if (enter_down_ || value == 2) return true;
    enter_down_ = true;
  }
  const bool physical_fn = fn || std::find(held_keys_.begin(), held_keys_.end(), KEY_FN) != held_keys_.end();
  return keyEvent(code, value, shift, compose, ui, physical_fn, left_alt_, ui.keyboardLayout());
}

bool EvdevKeyboard::keyEvent(int code, int value, bool shift, bool compose, CompanionUi& ui,
                             bool fn, bool alt, KeyboardLayout layout) {
  if (value == 0) return true;
  // Linux value=2 is key repeat. Never let a held Enter re-submit after an
  // accepted send clears the draft, or retry repeatedly while a send fails.
  if (value == 2 && (code == KEY_ENTER || code == KEY_KPENTER)) return true;
  auto nav = [&](UiKey key) { ui.key(key); return true; };
  if (compose && fn) {
    if (code == KEY_F) return nav(UiKey::Up);
    if (code == KEY_X) return nav(UiKey::Down);
    if (code == KEY_Z) return nav(UiKey::Left);
    if (code == KEY_C) return nav(UiKey::Right);
  }
  if (layout == KeyboardLayout::PolishProgrammer && alt) {
    static constexpr std::pair<int, std::pair<uint32_t, uint32_t>> polish_keys[] = {
        {KEY_A, {0x0105, 0x0104}}, {KEY_C, {0x0107, 0x0106}},
        {KEY_E, {0x0119, 0x0118}}, {KEY_L, {0x0142, 0x0141}},
        {KEY_N, {0x0144, 0x0143}}, {KEY_O, {0x00f3, 0x00d3}},
        {KEY_S, {0x015b, 0x015a}}, {KEY_X, {0x017a, 0x0179}},
        {KEY_Z, {0x017c, 0x017b}},
    };
    for (const auto& item : polish_keys) {
      if (code != item.first) continue;
      if (compose) ui.text(shift ? item.second.second : item.second.first);
      return true; // these chords must not become navigation/actions outside the editor
    }
  }
  if (code == KEY_ENTER || code == KEY_KPENTER)
    return nav(shift && compose ? UiKey::Send : UiKey::Enter);
  if (code == KEY_ESC) return nav(UiKey::Back);
  if (code == KEY_TAB) return nav(UiKey::Tab);
  if (code == KEY_S && !compose) return nav(UiKey::Service);
  if (code == KEY_A && !compose) return nav(UiKey::Actions);
  if (code == KEY_R && !compose) return nav(UiKey::Refresh);
  if (code == KEY_BACKSPACE) return nav(UiKey::Backspace);
  if (code == KEY_DELETE) return nav(UiKey::Delete);
  if (code == KEY_UP || (code == KEY_F && !compose)) return nav(UiKey::Up);
  if (code == KEY_DOWN || (code == KEY_X && !compose)) return nav(UiKey::Down);
  if (code == KEY_LEFT || (code == KEY_Z && !compose)) return nav(UiKey::Left);
  if (code == KEY_RIGHT || (code == KEY_C && !compose)) return nav(UiKey::Right);
  if (code == KEY_PAGEUP) return nav(UiKey::PageUp);
  if (code == KEY_PAGEDOWN) return nav(UiKey::PageDown);
  if (code == KEY_HOME) return nav(UiKey::Home);
  if (code == KEY_END) return nav(UiKey::End);
  if (!compose) return false;
  if (code == KEY_SPACE) { ui.text(' '); return true; }
  static const std::pair<int, char> letters[] = {
      {KEY_A,'a'}, {KEY_B,'b'}, {KEY_C,'c'}, {KEY_D,'d'}, {KEY_E,'e'}, {KEY_F,'f'},
      {KEY_G,'g'}, {KEY_H,'h'}, {KEY_I,'i'}, {KEY_J,'j'}, {KEY_K,'k'}, {KEY_L,'l'},
      {KEY_M,'m'}, {KEY_N,'n'}, {KEY_O,'o'}, {KEY_P,'p'}, {KEY_Q,'q'}, {KEY_R,'r'},
      {KEY_S,'s'}, {KEY_T,'t'}, {KEY_U,'u'}, {KEY_V,'v'}, {KEY_W,'w'}, {KEY_X,'x'},
      {KEY_Y,'y'}, {KEY_Z,'z'}};
  for (const auto& letter : letters) {
    if (code == letter.first) {
      const char c = shift ? static_cast<char>(letter.second - 'a' + 'A') : letter.second;
      ui.text(static_cast<uint32_t>(c)); return true;
    }
  }
  if (code >= KEY_1 && code <= KEY_0) {
    static constexpr char unshifted[] = "1234567890";
    static constexpr char shifted[] = "!@#$%^&*()";
    const int idx = code == KEY_0 ? 9 : code - KEY_1;
    ui.text(static_cast<uint32_t>((shift ? shifted : unshifted)[idx])); return true;
  }
  if (code == KEY_MINUS) { ui.text(shift ? '_' : '-'); return true; }
  if (code == KEY_EQUAL) { ui.text(shift ? '+' : '='); return true; }
  if (code == KEY_SEMICOLON) { ui.text(shift ? ':' : ';'); return true; }
  if (code == KEY_LEFTBRACE) { ui.text(shift ? '{' : '['); return true; }
  if (code == KEY_RIGHTBRACE) { ui.text(shift ? '}' : ']'); return true; }
  if (code == KEY_BACKSLASH) { ui.text(shift ? '|' : '\\'); return true; }
  if (code == KEY_GRAVE) { ui.text(shift ? '~' : '`'); return true; }
  if (code == KEY_SLASH) { ui.text(shift ? '?' : '/'); return true; }
  if (code == KEY_DOT) { ui.text(shift ? '>' : '.'); return true; }
  if (code == KEY_COMMA) { ui.text(shift ? '<' : ','); return true; }
  if (code == KEY_APOSTROPHE) { ui.text(shift ? '"' : '\''); return true; }
  return false;
}

void EvdevKeyboard::poll(CompanionUi& ui, DisplaySleepControl* display_sleep) {
  if (fd_ < 0) return;
  input_event events[16];
  for (;;) {
    const ssize_t count = ::read(fd_, events, sizeof(events));
    if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
    if (count <= 0) break;
    const size_t n = static_cast<size_t>(count) / sizeof(input_event);
    for (size_t i = 0; i < n; ++i) {
      if (events[i].type != EV_KEY) continue;
      const bool consumed = dispatchKeyEvent(events[i].code, events[i].value,
          shift_ ^ caps_lock_, ui.textEntryFocused(), ui, false, display_sleep);
      if (events[i].code == KEY_LEFTSHIFT || events[i].code == KEY_RIGHTSHIFT) {
        shift_ = events[i].value != 0; continue;
      }
      if (events[i].code == KEY_CAPSLOCK) {
        if (!consumed && events[i].value == 1) caps_lock_ = !caps_lock_;
        continue;
      }
      if (consumed || events[i].code == KEY_FN) continue;
    }
  }
}

bool createSimulatorDisplay() {
  if (simulator_display) return true;
  lv_init();
  std::fill(screenshot_written, screenshot_written + kHeight, 0);
  simulator_display = lv_display_create(kWidth, kHeight);
  if (!simulator_display) return false;
  lv_display_set_default(simulator_display);
  lv_display_set_color_format(simulator_display, LV_COLOR_FORMAT_RGB565);
  lv_display_set_flush_cb(simulator_display, simulatorFlush);
  static uint8_t buffer[kWidth * kHeight * 2];
  lv_display_set_buffers(simulator_display, buffer, nullptr, sizeof(buffer), LV_DISPLAY_RENDER_MODE_FULL);
  return true;
}

bool saveSimulatorScreenshot(const std::string& path) {
  // Force a full repaint: LVGL otherwise flushes only invalidated regions and
  // the simulator's framebuffer can retain stale pixels from the prior view.
  if (simulator_display) lv_obj_invalidate(lv_screen_active());
  lv_timer_handler();
  if (simulator_display) lv_refr_now(simulator_display);
  FILE* file = std::fopen(path.c_str(), "wb");
  if (!file) return false;
  std::fprintf(file, "P6\n%d %d\n255\n", kWidth, kHeight);
  const size_t written = std::fwrite(screenshot_rgb.data(), 1, screenshot_rgb.size(), file);
  std::fclose(file);
  return written == screenshot_rgb.size();
}

void destroySimulatorDisplay() {
  if (simulator_display) lv_display_delete(simulator_display);
  simulator_display = nullptr;
  lv_deinit();
}

} // namespace meshcore_linux
