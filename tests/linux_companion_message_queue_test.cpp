#include <MyMesh.h>
#include <SimFS.h>
#include <SimRNG.h>
#include <SimRTCClock.h>
#include <helpers/SimpleMeshTables.h>
#include <helpers/TxtDataHelpers.h>

#include <cassert>
#include <cstring>
#include <string>
#include <vector>

extern SimRadio radio_driver;
extern SimRTCClock rtc_clock;

class MyMeshIncomingQueueTestAccess {
public:
  static bool add(MyMesh& mesh, const uint8_t* frame, int len) {
    return mesh.addToOfflineQueue(frame, len);
  }
  static int take(MyMesh& mesh, uint8_t* frame) { return mesh.getFromOfflineQueue(frame); }
  static int size(const MyMesh& mesh) { return mesh.offline_queue_len; }
  static void clear(MyMesh& mesh) { mesh.offline_queue_len = 0; }
  static void queueDirect(MyMesh& mesh, const ContactInfo& from, uint8_t type,
                          mesh::Packet* packet, uint32_t timestamp, const char* text) {
    mesh.queueMessage(from, type, packet, timestamp, nullptr, 0, text);
  }
  static void queueChannel(MyMesh& mesh, const mesh::GroupChannel& channel,
                           mesh::Packet* packet, uint32_t timestamp, const char* text) {
    mesh.onChannelMessageRecv(channel, packet, timestamp, text);
  }
};

namespace {
struct HookRecord {
  std::vector<MyMesh::IncomingQueueKind> kinds;
  std::vector<uint8_t> types;
};
void recordQueueEvent(void* context, MyMesh::IncomingQueueKind kind, uint8_t type) {
  auto& record = *static_cast<HookRecord*>(context);
  record.kinds.push_back(kind);
  record.types.push_back(type);
}

class DisconnectedSerial final : public BaseSerialInterface {
public:
  void enable() override {}
  void disable() override {}
  bool isEnabled() const override { return true; }
  bool isConnected() const override { return false; }
  bool isWriteBusy() const override { return false; }
  size_t writeFrame(const uint8_t*, size_t) override { return 0; }
  size_t checkRecvFrame(uint8_t*) override { return 0; }
};

std::vector<uint8_t> frame(uint8_t response_code, uint8_t marker) {
  return {response_code, marker};
}
} // namespace

int main() {
  SimFS fs("/tmp/meshcore-message-queue-test");
  DataStore store(fs, rtc_clock);
  SimpleMeshTables tables;
  SimRNG rng;
  MyMesh mesh(radio_driver, rng, rtc_clock, tables, store);
  DisconnectedSerial serial;
  mesh.startInterface(serial);
  HookRecord events;
  mesh.setIncomingQueueCallback(&events, recordQueueEvent);
  ContactInfo contact{};
  mesh::Packet packet{};

  // A new plain DM is retained and causes exactly one direct-message event.
  MyMeshIncomingQueueTestAccess::queueDirect(mesh, contact, TXT_TYPE_PLAIN, &packet, 1, "plain");
  assert(MyMeshIncomingQueueTestAccess::size(mesh) == 1);
  assert(events.kinds.size() == 1 && events.kinds.back() == MyMesh::IncomingQueueKind::Direct);
  assert(events.types.back() == TXT_TYPE_PLAIN);

  // Reading/removing an already queued response is silent.
  uint8_t read_frame[MAX_FRAME_SIZE]{};
  assert(MyMeshIncomingQueueTestAccess::take(mesh, read_frame) > 0);
  assert(MyMeshIncomingQueueTestAccess::size(mesh) == 0);
  assert(events.kinds.size() == 1);

  MyMeshIncomingQueueTestAccess::queueDirect(mesh, contact, TXT_TYPE_SIGNED_PLAIN,
                                              &packet, 2, "signed plain");
  assert(MyMeshIncomingQueueTestAccess::size(mesh) == 1);
  assert(events.kinds.size() == 2 && events.kinds.back() == MyMesh::IncomingQueueKind::Direct);
  assert(events.types.back() == TXT_TYPE_SIGNED_PLAIN);
  assert(MyMeshIncomingQueueTestAccess::take(mesh, read_frame) > 0);
  assert(events.kinds.size() == 2); // signed-DM queue reads remain silent

  // A retained channel message replaces the oldest channel item at capacity,
  // preserves the existing queue length/eviction policy, and emits one event.
  MyMeshIncomingQueueTestAccess::clear(mesh);
  auto old_channel = frame(8, 0x11);
  auto direct = frame(7, 0x22);
  assert(MyMeshIncomingQueueTestAccess::add(mesh, old_channel.data(), old_channel.size()));
  for (int i = 1; i < OFFLINE_QUEUE_SIZE; ++i)
    assert(MyMeshIncomingQueueTestAccess::add(mesh, direct.data(), direct.size()));
  mesh::GroupChannel channel{};
  channel.hash[0] = 0x37; // avoid matching an unconfigured all-zero slot
  mesh::Packet channel_packet{};
  MyMeshIncomingQueueTestAccess::queueChannel(mesh, channel, &channel_packet, 3, "channel");
  assert(MyMeshIncomingQueueTestAccess::size(mesh) == OFFLINE_QUEUE_SIZE);
  assert(events.kinds.size() == 3 && events.kinds.back() == MyMesh::IncomingQueueKind::Channel);

  // The first old channel frame was evicted; replacement is retained at the tail.
  int first_len = MyMeshIncomingQueueTestAccess::take(mesh, read_frame);
  assert(first_len == 2 && read_frame[0] == 7);
  for (int i = 1; i < OFFLINE_QUEUE_SIZE - 1; ++i)
    assert(MyMeshIncomingQueueTestAccess::take(mesh, read_frame) == 2);
  const int last_len = MyMeshIncomingQueueTestAccess::take(mesh, read_frame);
  assert(last_len > 2 && read_frame[0] == 8);
  assert(events.kinds.size() == 3); // all later queue reads stay silent

  // A full queue containing no channel message drops the new frame and emits
  // no chime event; existing queue contents remain untouched.
  MyMeshIncomingQueueTestAccess::clear(mesh);
  for (int i = 0; i < OFFLINE_QUEUE_SIZE; ++i)
    assert(MyMeshIncomingQueueTestAccess::add(mesh, direct.data(), direct.size()));
  MyMeshIncomingQueueTestAccess::queueChannel(mesh, channel, &channel_packet, 4, "dropped");
  assert(MyMeshIncomingQueueTestAccess::size(mesh) == OFFLINE_QUEUE_SIZE);
  assert(events.kinds.size() == 3);

  // CLI traffic can be retained for Companion clients, but does not produce
  // the user-message callback used for the chime.
  MyMeshIncomingQueueTestAccess::clear(mesh);
  MyMeshIncomingQueueTestAccess::queueDirect(mesh, contact, TXT_TYPE_CLI_DATA, &packet, 5, "cli reply");
  assert(MyMeshIncomingQueueTestAccess::size(mesh) == 1);
  assert(events.kinds.size() == 3);
  return 0;
}
