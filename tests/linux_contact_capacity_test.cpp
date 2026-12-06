#include <MyMesh.h>
#include <SimFS.h>
#include <SimRNG.h>
#include <SimRTCClock.h>
#include <helpers/AdvertDataHelpers.h>
#include <helpers/SimpleMeshTables.h>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

extern SimRadio radio_driver;
extern SimRTCClock rtc_clock;

namespace {
class CapturingSerial final : public BaseSerialInterface {
 public:
  std::vector<std::vector<uint8_t>> writes;
  void enable() override {}
  void disable() override {}
  bool isEnabled() const override { return true; }
  bool isConnected() const override { return true; }
  bool isWriteBusy() const override { return false; }
  size_t writeFrame(const uint8_t* data, size_t size) override {
    writes.emplace_back(data, data + size);
    return size;
  }
  size_t checkRecvFrame(uint8_t*) override { return 0; }
};

std::vector<uint8_t> keyFor(uint32_t value) {
  std::vector<uint8_t> key(32);
  for (size_t i = 0; i < key.size(); ++i)
    key[i] = static_cast<uint8_t>((value >> ((i % 4) * 8)) + i * 13 + 1);
  return key;
}

std::vector<uint8_t> contactCommand(const std::vector<uint8_t>& key,
                                   const std::string& name,
                                   uint32_t advertised_at,
                                   uint8_t flags = 0x05) {
  assert(key.size() == 32 && name.size() < 32);
  std::vector<uint8_t> frame(148, 0);
  size_t i = 0;
  frame[i++] = 9; // CMD_ADD_UPDATE_CONTACT
  std::copy(key.begin(), key.end(), frame.begin() + i); i += 32;
  frame[i++] = ADV_TYPE_CHAT;
  frame[i++] = flags;
  frame[i++] = 2;
  frame[i++] = 0x11;
  frame[i++] = 0x22;
  i += 62; // remaining outgoing-path bytes
  std::copy(name.begin(), name.end(), frame.begin() + i); i += 32;
  std::memcpy(&frame[i], &advertised_at, 4); i += 4;
  int32_t lat = -1234567, lon = 7654321;
  std::memcpy(&frame[i], &lat, 4); i += 4;
  std::memcpy(&frame[i], &lon, 4); i += 4;
  uint32_t lastmod = advertised_at + 100;
  std::memcpy(&frame[i], &lastmod, 4);
  return frame;
}

std::vector<uint8_t> readFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

bool saveFilter(const ContactInfo& contact) { return contact.type != ADV_TYPE_NONE; }
} // namespace

class MyMeshContactCapacityTestAccess {
 public:
  static void command(MyMesh& mesh, const std::vector<uint8_t>& frame) {
    assert(frame.size() <= sizeof(mesh.cmd_frame));
    std::memcpy(mesh.cmd_frame, frame.data(), frame.size());
    mesh.handleCmdFrame(frame.size());
  }
  static size_t count(const MyMesh& mesh) { return static_cast<size_t>(mesh.getNumContacts()); }
  static bool addTransient(MyMesh& mesh, const std::vector<uint8_t>& key) {
    ContactInfo contact{};
    contact.id = mesh::Identity(key.data());
    contact.type = ADV_TYPE_NONE;
    return mesh.addContact(contact);
  }
  static void reset(MyMesh& mesh) { mesh.resetContacts(); }
  static bool contact(MyMesh& mesh, size_t index, ContactInfo& out) {
    return mesh.getContactByIdx(static_cast<uint32_t>(index) + MAX_ANON_CONTACTS, out);
  }
  static void setAutoAddOverwrite(MyMesh& mesh) {
    mesh._prefs.manual_add_contacts = 0;
    mesh._prefs.autoadd_config |= 0x01; // AUTO_ADD_OVERWRITE_OLDEST
    mesh._prefs.autoadd_max_hops = 0;
  }
  static void setManualAdd(MyMesh& mesh) {
    mesh._prefs.manual_add_contacts = 1;
    mesh._prefs.autoadd_config = 0;
  }
  static void receiveAdvert(MyMesh& mesh, const std::vector<uint8_t>& key,
                            const std::string& name, uint32_t timestamp) {
    uint8_t app_data[MAX_ADVERT_DATA_SIZE]{};
    const uint8_t app_len = AdvertDataBuilder(ADV_TYPE_CHAT, name.c_str()).encodeTo(app_data);
    mesh::Identity identity(key.data());
    mesh::Packet packet{};
    packet.path_len = 0;
    mesh.onAdvertRecv(&packet, identity, timestamp, app_data, app_len);
  }
  static void reload(MyMesh& mesh, DataStore& store) {
    mesh.resetContacts();
    store.loadContacts(&mesh);
  }
  static void beginContactSync(MyMesh& mesh) {
    mesh.cmd_frame[0] = 4; // CMD_GET_CONTACTS
    mesh.handleCmdFrame(1);
  }
  static void oneRuntimeStep(MyMesh& mesh) { mesh.checkSerialInterface(); }
};

int main() {
  const std::string root = "/tmp/meshcore-linux-contact-capacity-test";
  std::filesystem::remove_all(root);
  SimFS fs(root);
  DataStore store(fs, rtc_clock);
  SimpleMeshTables tables;
  SimRNG rng;
  MyMesh mesh(radio_driver, rng, rtc_clock, tables, store);
  CapturingSerial serial;
  mesh.startInterface(serial);

  // Temporary anonymous request slots remain reserved and excluded from the
  // saved-contact count, then clear independently from the persistent table.
  assert(MyMeshContactCapacityTestAccess::addTransient(mesh, keyFor(0xf001)));
  assert(MyMeshContactCapacityTestAccess::count(mesh) == 0);
  MyMeshContactCapacityTestAccess::reset(mesh);

  // Manual-add mode still reports an Advert without storing it. Switching to
  // automatic mode stores it; enabling overwrite-on-full does not change that.
  MyMeshContactCapacityTestAccess::setManualAdd(mesh);
  serial.writes.clear();
  MyMeshContactCapacityTestAccess::receiveAdvert(mesh, keyFor(0xf002), "Pending", 100);
  assert(MyMeshContactCapacityTestAccess::count(mesh) == 0);
  assert(!serial.writes.empty() && serial.writes.back()[0] == 0x8a);
  MyMeshContactCapacityTestAccess::setAutoAddOverwrite(mesh);

  // CMD_ADD_UPDATE_CONTACT works through and beyond both historic capacity
  // boundaries, and updating an existing full-key contact does not add a row.
  for (uint32_t i = 0; i < 100; ++i)
    MyMeshContactCapacityTestAccess::command(mesh, contactCommand(keyFor(i + 1), "Manual " + std::to_string(i), i + 10));
  assert(MyMeshContactCapacityTestAccess::count(mesh) == 100);
  MyMeshContactCapacityTestAccess::setAutoAddOverwrite(mesh);
  MyMeshContactCapacityTestAccess::receiveAdvert(mesh, keyFor(10001), "Advert 100", 20000);
  assert(MyMeshContactCapacityTestAccess::count(mesh) == 101);

  for (uint32_t i = 100; i < 510; ++i)
    MyMeshContactCapacityTestAccess::command(mesh, contactCommand(keyFor(i + 1), "Manual " + std::to_string(i), i + 10));
  assert(MyMeshContactCapacityTestAccess::count(mesh) == 511);
  MyMeshContactCapacityTestAccess::receiveAdvert(mesh, keyFor(10002), "Advert 510", 20001);
  assert(MyMeshContactCapacityTestAccess::count(mesh) == 512);

  for (uint32_t i = 510; i < 1000; ++i)
    MyMeshContactCapacityTestAccess::command(mesh, contactCommand(keyFor(i + 1), "Manual " + std::to_string(i), i + 10));
  assert(MyMeshContactCapacityTestAccess::count(mesh) == 1002);
  MyMeshContactCapacityTestAccess::command(mesh, contactCommand(keyFor(1), "Updated first", 90000));
  assert(MyMeshContactCapacityTestAccess::count(mesh) == 1002);
  MyMeshContactCapacityTestAccess::receiveAdvert(mesh, keyFor(10001), "Updated advert", 20002);
  assert(MyMeshContactCapacityTestAccess::count(mesh) == 1002);

  ContactInfo first{};
  assert(MyMeshContactCapacityTestAccess::contact(mesh, 0, first));
  const auto first_key = keyFor(1);
  assert(std::equal(first_key.begin(), first_key.end(), first.id.pub_key));
  assert(std::string(first.name) == "Updated first");
  ContactInfo advert{};
  assert(MyMeshContactCapacityTestAccess::contact(mesh, 100, advert));
  assert(std::string(advert.name) == "Updated advert" && advert.last_advert_timestamp == 20002);

  // DeviceInfo's one-byte legacy capacity field saturates instead of wrapping;
  // the actual CMD_GET_CONTACTS response carries the complete uint32 count.
  serial.writes.clear();
  MyMeshContactCapacityTestAccess::command(mesh, {22, 14}); // CMD_DEVICE_QUERY
  assert(!serial.writes.empty() && serial.writes.back()[0] == 13);
  assert(serial.writes.back()[2] == 0xff);

  // contacts3 remains the existing 152-byte fixed record format. Save and
  // reload all contact metadata, including flags/path/GPS and timestamps.
  assert(store.saveContacts(&mesh, saveFilter));
  const auto saved = readFile(root + "/contacts3");
  assert(saved.size() == 1002 * 152);
  assert(saved[0] == keyFor(1)[0] && saved[32] == 'U' && saved[33] == 'p');
  assert(saved[64] == ADV_TYPE_CHAT && saved[65] == 0x05 && saved[71] == 2);
  assert(saved[76] == 0x11 && saved[77] == 0x22);
  assert(saved[144] == 0x79); // low byte of lat -1234567

  MyMeshContactCapacityTestAccess::reload(mesh, store);
  assert(MyMeshContactCapacityTestAccess::count(mesh) == 1002);
  for (size_t index = 0; index < 1002; ++index) {
    ContactInfo restored{};
    assert(MyMeshContactCapacityTestAccess::contact(mesh, index, restored));
    uint32_t key_index;
    std::string expected_name;
    uint32_t expected_advert_time;
    if (index == 0) {
      key_index = 1; expected_name = "Updated first"; expected_advert_time = 90000;
    } else if (index == 100) {
      key_index = 10001; expected_name = "Updated advert"; expected_advert_time = 20002;
    } else if (index == 511) {
      key_index = 10002; expected_name = "Advert 510"; expected_advert_time = 20001;
    } else {
      key_index = index < 100 ? index + 1 : (index < 511 ? index : index - 1);
      const uint32_t manual_index = key_index - 1;
      expected_name = "Manual " + std::to_string(manual_index);
      expected_advert_time = manual_index + 10;
    }
    const auto expected_key = keyFor(key_index);
    assert(std::equal(expected_key.begin(), expected_key.end(), restored.id.pub_key));
    assert(std::string(restored.name) == expected_name);
    assert(restored.type == ADV_TYPE_CHAT);
    if (index == 100 || index == 511) {
      assert(restored.flags == 0 && restored.out_path_len == OUT_PATH_UNKNOWN);
      assert(restored.gps_lat == 0 && restored.gps_lon == 0);
    } else {
      assert(restored.flags == 0x05);
      assert(restored.out_path_len == 2 && restored.out_path[0] == 0x11 && restored.out_path[1] == 0x22);
      assert(restored.gps_lat == -1234567 && restored.gps_lon == 7654321);
    }
    assert(restored.last_advert_timestamp == expected_advert_time);
  }

  // A failed temp-file write leaves the previous contacts3 file byte-for-byte
  // intact. The test causes openWrite to encounter a directory at the temp path.
  assert(fs.mkdir("/contacts3.tmp"));
  assert(!store.saveContacts(&mesh, saveFilter));
  assert(readFile(root + "/contacts3") == saved);
  assert(!fs.exists("/contacts3.tmp"));

  // The actual Companion iterator emits every saved record, one frame per
  // runtime pass, then its end marker. No 8-bit or historic-cap truncation.
  serial.writes.clear();
  MyMeshContactCapacityTestAccess::beginContactSync(mesh);
  assert(serial.writes.size() == 1 && serial.writes[0][0] == 2);
  uint32_t advertised_count = 0;
  std::memcpy(&advertised_count, &serial.writes[0][1], 4);
  assert(advertised_count == 1002);
  for (size_t i = 0; i < 1002 + 1; ++i) {
    const size_t previous_frames = serial.writes.size();
    MyMeshContactCapacityTestAccess::oneRuntimeStep(mesh);
    assert(serial.writes.size() == previous_frames + 1);
  }
  assert(serial.writes.size() == 1004);
  size_t contact_frames = 0;
  for (size_t i = 1; i + 1 < serial.writes.size(); ++i) {
    assert(serial.writes[i][0] == 3);
    ++contact_frames;
  }
  assert(contact_frames == 1002 && serial.writes.back()[0] == 4);

  std::filesystem::remove_all(root);
  return 0;
}
