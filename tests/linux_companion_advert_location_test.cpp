#include <MyMesh.h>
#include <SimFS.h>
#include <SimRNG.h>
#include <SimRTCClock.h>
#include <helpers/AdvertDataHelpers.h>
#include <helpers/SimpleMeshTables.h>
#include <helpers/TransportKeyStore.h>
#include <target.h>

#include <cassert>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <chrono>
#include <vector>

extern SimRadio radio_driver;
extern SimRTCClock rtc_clock;

class MyMeshAdvertLocationTestAccess {
 public:
  static void command(MyMesh& mesh, const std::vector<uint8_t>& frame) {
    assert(!frame.empty() && frame.size() <= sizeof(mesh.cmd_frame));
    std::memcpy(mesh.cmd_frame, frame.data(), frame.size());
    mesh.handleCmdFrame(frame.size());
  }
  static NodePrefs& prefs(MyMesh& mesh) { return *mesh.getNodePrefs(); }
};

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

mesh::Packet send(MyMesh& mesh, CapturingSerial& serial,
                  const std::vector<uint8_t>& command) {
  const size_t responses_before = serial.writes.size();
  MyMeshAdvertLocationTestAccess::command(mesh, command);
  assert(serial.writes.size() == responses_before + 1 && serial.writes.back() ==
         std::vector<uint8_t>({0})); // Companion accepted this one Advert command.
  // The actual command handler builds the normal advert packet and schedules
  // it in the runtime dispatcher. SimRadio receives it; this is not RF.
  uint8_t raw[MAX_TRANS_UNIT]{};
  int length = 0;
  for (int i = 0; i < 500 && length == 0; ++i) {
    mesh.loop();
    length = radio_driver.pollTx(raw, sizeof(raw));
    if (length == 0) std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  assert(length > 0);
  mesh::Packet packet;
  assert(packet.readFrom(raw, static_cast<uint8_t>(length)));
  assert(packet.getPayloadType() == PAYLOAD_TYPE_ADVERT);
  return packet;
}

AdvertDataParser advertData(const mesh::Packet& packet) {
  constexpr size_t offset = PUB_KEY_SIZE + 4 + SIGNATURE_SIZE;
  assert(packet.payload_len >= offset);
  return AdvertDataParser(packet.payload + offset,
      static_cast<uint8_t>(packet.payload_len - offset));
}
} // namespace

int main() {
  const std::string root = "/tmp/meshcore-linux-advert-location-test";
  std::filesystem::remove_all(root);
  SimFS fs(root);
  DataStore store(fs, rtc_clock);
  SimpleMeshTables tables;
  SimRNG rng;
  rng.begin();
  MyMesh mesh(radio_driver, rng, rtc_clock, tables, store);
  mesh.begin();
  CapturingSerial serial;
  mesh.startInterface(serial);

  NodePrefs& prefs = MyMeshAdvertLocationTestAccess::prefs(mesh);
  std::strcpy(prefs.node_name, "Fictional node");
  prefs.advert_loc_policy = ADVERT_LOC_SHARE;
  prefs.node_lat = 12.345678;
  prefs.node_lon = -45.678901;
  sensors.node_lat = prefs.node_lat;
  sensors.node_lon = prefs.node_lon;
  for (size_t i = 0; i < sizeof(prefs.default_scope_key); ++i)
    prefs.default_scope_key[i] = static_cast<uint8_t>(0x31 + i);
  TransportKey configured_scope;
  std::memcpy(&configured_scope.key, prefs.default_scope_key, sizeof(configured_scope.key));

  // The override uses the standard AdvertDataBuilder payload and carries the
  // requested fix in integer microdegrees. Flood keeps the configured scope.
  const auto flood = send(mesh, serial, {7, 1, 0x4c, 1,
      0x00, 0x15, 0x0c, 0x03, 0xc0, 0x1d, 0xfe, 0xff}); // 51.123456, -0.123456
  assert(flood.getRouteType() == ROUTE_TYPE_TRANSPORT_FLOOD);
  assert(flood.hasTransportCodes() && flood.transport_codes[0] != 0 && flood.transport_codes[1] == 0);
  assert(flood.transport_codes[0] == configured_scope.calcTransportCode(&flood));
  const auto flood_data = advertData(flood);
  assert(flood_data.isValid() && flood_data.hasLatLon());
  assert(flood_data.getIntLat() == 51123456 && flood_data.getIntLon() == -123456);
  assert(std::string(flood_data.getName()) == "Fictional node");

  const auto zero_hop = send(mesh, serial, {7, 0, 0x4c, 1,
      0x76, 0xe0, 0xfb, 0x02, 0x44, 0x35, 0x30, 0x01}); // 50.061430, 19.936580
  assert(zero_hop.getRouteType() == ROUTE_TYPE_DIRECT);
  assert(zero_hop.path_len == 0 && !zero_hop.hasTransportCodes());
  const auto zero_data = advertData(zero_hop);
  assert(zero_data.isValid() && zero_data.hasLatLon());
  assert(zero_data.getIntLat() == 50061430 && zero_data.getIntLon() == 19936580);

  // Explicit Without coordinates omits ADV_LATLON_MASK for this packet only.
  const auto no_location = send(mesh, serial, {7, 1, 0x4c, 0});
  const auto no_location_data = advertData(no_location);
  assert(no_location.isRouteFlood() && no_location.hasTransportCodes());
  assert(no_location_data.isValid() && !no_location_data.hasLatLon());
  assert(prefs.advert_loc_policy == ADVERT_LOC_SHARE);
  assert(prefs.node_lat == 12.345678 && prefs.node_lon == -45.678901);

  // Malformed extension fields are rejected locally and do not enqueue RF.
  serial.writes.clear();
  MyMeshAdvertLocationTestAccess::command(mesh, {7, 2, 0x4c, 0});
  assert(!serial.writes.empty() && serial.writes.back() == std::vector<uint8_t>({1, 6}));
  for (int i = 0; i < 10; ++i) mesh.loop();
  uint8_t ignored_raw[MAX_TRANS_UNIT]{};
  assert(radio_driver.pollTx(ignored_raw, sizeof(ignored_raw)) == 0);

  // Existing Companion clients still use the two-byte request and inherit
  // the saved location policy exactly as before.
  const auto legacy = send(mesh, serial, {7, 0});
  const auto legacy_data = advertData(legacy);
  assert(legacy_data.isValid() && legacy_data.hasLatLon());
  assert(legacy_data.getIntLat() == 12345678 && legacy_data.getIntLon() == -45678901);

  std::filesystem::remove_all(root);
  return 0;
}
