#include "../platform/linux/app/CompanionTools.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <deque>
#include <functional>
#include <thread>

using namespace meshcore_linux;

class FakeTransport final : public FrameTransport {
 public:
  std::deque<std::vector<uint8_t>> incoming;
  std::vector<std::vector<uint8_t>> outgoing;
  std::function<void(const std::vector<uint8_t>&)> on_send;
  int receive_delay_ms = 0;
  bool send(const uint8_t* data, size_t size) override {
    outgoing.emplace_back(data, data + size);
    if (on_send) on_send(outgoing.back());
    return true;
  }
  bool receive(std::vector<uint8_t>& frame, int) override {
    if (receive_delay_ms > 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(receive_delay_ms));
    if (incoming.empty()) return false;
    frame = std::move(incoming.front()); incoming.pop_front(); return true;
  }
};

static std::vector<uint8_t> sampleContact(uint8_t code = 3) {
  std::vector<uint8_t> frame(148, 0);
  frame[0] = code;
  for (size_t i = 1; i <= 32; ++i) frame[i] = static_cast<uint8_t>(i);
  frame[33] = 1; // Chat
  frame[35] = 2;
  frame[36] = 0xaa; frame[37] = 0xbb;
  const uint32_t sender_advert_time = 0x12345678;
  const uint32_t local_lastmod_time = 0x87654321;
  for (int i = 0; i < 4; ++i) {
    frame[132 + i] = static_cast<uint8_t>(sender_advert_time >> (8 * i));
    frame[144 + i] = static_cast<uint8_t>(local_lastmod_time >> (8 * i));
  }
  const char name[] = "TestContact";
  std::copy(name, name + sizeof(name), frame.begin() + 100);
  return frame;
}

static std::vector<uint8_t> sent(uint32_t ack, uint32_t timeout_ms) {
  std::vector<uint8_t> frame{6, 0};
  for (int i = 0; i < 4; ++i) frame.push_back(static_cast<uint8_t>(ack >> (8 * i)));
  for (int i = 0; i < 4; ++i) frame.push_back(static_cast<uint8_t>(timeout_ms >> (8 * i)));
  return frame;
}

int main() {
  // GNSS screen request is the read-only CLI diagnostic and the Companion
  // reply is decoded as an asynchronous CLI event.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    assert(app.requestGnssStatus(error));
    assert(io.outgoing.size() == 1);
    assert(io.outgoing[0] == std::vector<uint8_t>({66, 'g', 'p', 's', ' ', 'd', 'i', 'a', 'g'}));
    const std::string reply = "req:0 enabled:1 available:1 state:valid sats:8 lat:51.466667 lon:-0.116667 age_ms:1250 error:none";
    io.incoming.emplace_back(std::vector<uint8_t>{29});
    io.incoming.back().insert(io.incoming.back().end(), reply.begin(), reply.end());
    Event event;
    assert(app.nextEvent(event, 0) && event.type == EventType::CliReply);
    GnssStatus status;
    assert(CompanionTools::decodeGnssStatus(event.frame, status, error));
    assert(status.state == GnssFixState::FixValid && status.satellites_used == 8);
    assert(status.latitude && std::abs(*status.latitude - 51.466667) < 0.000001);
    assert(status.longitude && std::abs(*status.longitude + 0.116667) < 0.000001);
    assert(status.fix_age_ms == 1250);
    assert(status.enabled.has_value() && !*status.enabled);
    assert(status.receiver_enabled.has_value() && *status.receiver_enabled);

    assert(app.setGpsEnabled(true, error));
    assert(io.outgoing.back() == std::vector<uint8_t>({66, 'g', 'p', 's', ' ', 'o', 'n'}));
    assert(app.setGpsEnabled(false, error));
    assert(io.outgoing.back() == std::vector<uint8_t>({66, 'g', 'p', 's', ' ', 'o', 'f', 'f'}));
    assert(app.startGpsOneShot(error));
    assert(io.outgoing.back() == std::vector<uint8_t>({66, 'g', 'p', 's', ' ', 'o', 'n', 'c', 'e'}));

    const auto decode = [&](std::string text, GnssFixState expected) {
      std::vector<uint8_t> frame{29};
      frame.insert(frame.end(), text.begin(), text.end());
      GnssStatus decoded;
      std::string decode_error;
      assert(CompanionTools::decodeGnssStatus(frame, decoded, decode_error));
      assert(decoded.state == expected);
    };
    decode("req:0 available:0 state:unavailable sats:0 error:missing",
           GnssFixState::ReceiverUnavailable);
    decode("req:0 enabled:0 available:0 state:off sats:0 error:none",
           GnssFixState::ReceiverOff);
    decode("available:1 state:searching sats:5 error:none", GnssFixState::Searching);
    decode("available:1 state:stale sats:5 lat:51.4 lon:-0.1 age_ms:6000 error:none",
           GnssFixState::FixStale);
    std::vector<uint8_t> malformed{29, 's', 't', 'a', 't', 'e', ':', 'v', 'a', 'l', 'i', 'd'};
    GnssStatus ignored;
    assert(!CompanionTools::decodeGnssStatus(malformed, ignored, error));
  }

  // CMD_SEND_SELF_ADVERT mode byte maps to Flood/zero-hop, and RESP_CODE_OK
  // means the Companion accepted the request. Companion errors stay errors.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    io.incoming.push_back({0});
    assert(app.sendSelfAdvert(true, error));
    assert(io.outgoing.back() == std::vector<uint8_t>({7, 1}));
    io.incoming.push_back({0});
    assert(app.sendSelfAdvert(false, error));
    assert(io.outgoing.back() == std::vector<uint8_t>({7, 0}));
    io.incoming.push_back({1, 6});
    assert(!app.sendSelfAdvert(true, error) && error == "Companion error code 6");
    assert(io.outgoing.size() == 3 && io.outgoing.back() == std::vector<uint8_t>({7, 1}));
    io.incoming.push_back({0});
    assert(app.sendSelfAdvertWithLocation(true, std::nullopt, error));
    assert(io.outgoing.back() == std::vector<uint8_t>({7, 1, 0x4c, 0}));
    io.incoming.push_back({0});
    assert(app.sendSelfAdvertWithLocation(false, std::make_pair(51.123456, -0.123456), error));
    const int32_t lat_e6 = 51123456;
    const int32_t lon_e6 = -123456;
    std::vector<uint8_t> with_location{7, 0, 0x4c, 1};
    for (int i = 0; i < 4; ++i) with_location.push_back(static_cast<uint8_t>(static_cast<uint32_t>(lat_e6) >> (8 * i)));
    for (int i = 0; i < 4; ++i) with_location.push_back(static_cast<uint8_t>(static_cast<uint32_t>(lon_e6) >> (8 * i)));
    assert(io.outgoing.back() == with_location);
    const size_t before_invalid = io.outgoing.size();
    assert(!app.sendSelfAdvertWithLocation(false, std::make_pair(91.0, 0.0), error));
    assert(io.outgoing.size() == before_invalid);
  }

  // Official app-start then device-query negotiation sequence.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    io.incoming.push_back({5, 1, 0, 0});
    io.incoming.push_back(std::vector<uint8_t>(82, 13));
    std::vector<uint8_t> self, device;
    assert(app.initialize(self, device, error));
    assert(self[0] == 5 && device[0] == 13);
    assert(io.outgoing.size() == 2 && io.outgoing[0][0] == 1);
    assert(io.outgoing[0].size() == 23 && io.outgoing[0][8] == 'M');
    assert(io.outgoing[1] == std::vector<uint8_t>({22, 14}));
  }
  {
    std::vector<uint8_t> self_info(36, 0);
    self_info[0] = 5;
    for (size_t i = 0; i < 32; ++i) self_info[4 + i] = static_cast<uint8_t>(i + 1);
    std::vector<uint8_t> key;
    assert(decodeSelfPublicKey(self_info, key) && key.size() == 32 && key[0] == 1 && key[31] == 32);
    self_info[0] = 4;
    assert(!decodeSelfPublicKey(self_info, key) && key.empty());
    self_info.assign(36, 0); self_info[0] = 5;
    assert(!decodeSelfPublicKey(self_info, key) && key.empty());

    std::vector<uint8_t> named_self(58, 0);
    named_self[0] = 5;
    const std::string node_name = "CardputerZero";
    named_self.insert(named_self.end(), node_name.begin(), node_name.end());
    std::string decoded_name;
    assert(decodeSelfNodeName(named_self, decoded_name) && decoded_name == node_name);
    named_self[0] = 4;
    assert(!decodeSelfNodeName(named_self, decoded_name) && decoded_name.empty());
  }

  // Request/response and contact frame decoding use the official contact layout.
  {
    FakeTransport io; CompanionTools app(io);
    io.incoming.push_back({2, 1, 0, 0, 0});
    io.incoming.push_back(sampleContact());
    io.incoming.push_back({4});
    std::vector<Contact> contacts; std::string error;
    assert(app.getContacts(contacts, error));
    assert(io.outgoing.size() == 1 && io.outgoing[0] == std::vector<uint8_t>{4});
    assert(contacts.size() == 1 && contacts[0].name == "TestContact");
    assert(contacts[0].type == 1 && contacts[0].path == std::vector<uint8_t>({0xaa, 0xbb}));
    assert(contacts[0].last_advert_timestamp == 0x12345678);
    assert(contacts[0].lastmod_timestamp == 0x87654321);
  }

  // Full uint32 contact enumeration is accepted and completed at 1000 rows;
  // progress frames keep extending the inactivity deadline rather than
  // imposing a fixed total transfer duration.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    constexpr uint32_t count = 1000;
    io.receive_delay_ms = 1; // total transfer outlasts the per-frame timeout
    io.on_send = [&](const std::vector<uint8_t>& command) {
      assert(command == std::vector<uint8_t>{4});
      io.incoming.push_back({2, static_cast<uint8_t>(count),
                             static_cast<uint8_t>(count >> 8),
                             static_cast<uint8_t>(count >> 16),
                             static_cast<uint8_t>(count >> 24)});
      for (uint32_t i = 0; i < count; ++i) {
        if (i == count / 2) io.incoming.push_back({0x83}); // interleaved PUSH_CODE_MSG_WAITING
        auto item = sampleContact();
        for (size_t byte = 0; byte < 32; ++byte)
          item[1 + byte] = static_cast<uint8_t>(i + byte * 17 + 1);
        const std::string name = "Peer " + std::to_string(i);
        std::fill(item.begin() + 100, item.begin() + 132, 0);
        std::copy(name.begin(), name.end(), item.begin() + 100);
        io.incoming.push_back(std::move(item));
      }
      io.incoming.push_back({4, 0, 0, 0, 0});
    };
    std::vector<Contact> contacts;
    assert(app.getContacts(contacts, error, 20));
    assert(contacts.size() == count);
    assert(contacts.front().name == "Peer 0" && contacts.back().name == "Peer 999");
    assert(contacts.front().public_key != contacts.back().public_key);
    Event event;
    assert(app.nextEvent(event, 0) && event.type == EventType::MessageWaiting);
  }

  // Event decode, pending contact lifetime, and official manual-add command.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    io.incoming.push_back(sampleContact(0x8a));
    Event event;
    assert(app.nextEvent(event, 10) && event.type == EventType::NewAdvert);
    auto pending = app.pendingContacts();
    assert(pending.size() == 1 && pending[0].name == "TestContact");
    io.incoming.push_back({0});
    assert(app.acceptDiscovered(pending[0].public_key, error));
    assert(io.outgoing.size() == 1 && io.outgoing[0][0] == 9);
    assert(app.pendingContacts().empty());
  }

  // Ping response is correlated by the full target's public-key prefix.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    std::vector<uint8_t> key(32, 0x42), response;
    io.incoming.push_back(sent(0xabc, 100));
    io.incoming.push_back({0x87, 0, 0x42, 0x42, 0x42, 0x42, 0x42, 0x42, 0xde, 0xad});
    assert(app.ping(key, response, error));
    assert(response.size() == 10 && response[0] == 0x87);
    assert(io.outgoing[0].size() == 33 && io.outgoing[0][0] == 27);
    Event event;
    assert(app.nextEvent(event, 0) && event.type == EventType::StatusResponse);
  }

  // Radio setup uses only the official local Companion setters and readbacks.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    RadioSetupSettings live;
    live.node_name = "OldNode";
    live.frequency_khz = 915000;
    live.bandwidth_hz = 125000;
    live.spreading_factor = 7;
    live.coding_rate = 5;
    live.path_hash_mode = 1;
    live.flood_scope_name = "#Old";
    live.flood_scope_key.assign(16, 0x33);
    auto u32 = [](std::vector<uint8_t>& out, uint32_t value) {
      for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
    };
    io.on_send = [&](const std::vector<uint8_t>& command) {
      if (command[0] == 1) {
        std::vector<uint8_t> self(58 + live.node_name.size(), 0);
        self[0] = 5;
        for (int i = 0; i < 4; ++i) self[48 + i] = static_cast<uint8_t>(live.frequency_khz >> (8 * i));
        for (int i = 0; i < 4; ++i) self[52 + i] = static_cast<uint8_t>(live.bandwidth_hz >> (8 * i));
        self[56] = live.spreading_factor; self[57] = live.coding_rate;
        std::copy(live.node_name.begin(), live.node_name.end(), self.begin() + 58);
        io.incoming.push_back(std::move(self));
      } else if (command == std::vector<uint8_t>({22, 14})) {
        std::vector<uint8_t> device(82, 0); device[0] = 13; device[81] = live.path_hash_mode;
        io.incoming.push_back(std::move(device));
      } else if (command == std::vector<uint8_t>({64})) {
        std::vector<uint8_t> scope(48, 0); scope[0] = 28;
        std::copy(live.flood_scope_name.begin(), live.flood_scope_name.end(), scope.begin() + 1);
        std::copy(live.flood_scope_key.begin(), live.flood_scope_key.end(), scope.begin() + 32);
        io.incoming.push_back(std::move(scope));
      } else if (command[0] == 8) {
        live.node_name.assign(command.begin() + 1, command.end()); io.incoming.push_back({0});
      } else if (command[0] == 11) {
        live.frequency_khz = static_cast<uint32_t>(command[1]) |
            (static_cast<uint32_t>(command[2]) << 8) | (static_cast<uint32_t>(command[3]) << 16) |
            (static_cast<uint32_t>(command[4]) << 24);
        live.bandwidth_hz = static_cast<uint32_t>(command[5]) |
            (static_cast<uint32_t>(command[6]) << 8) | (static_cast<uint32_t>(command[7]) << 16) |
            (static_cast<uint32_t>(command[8]) << 24);
        live.spreading_factor = command[9]; live.coding_rate = command[10]; io.incoming.push_back({0});
      } else if (command[0] == 61) {
        live.path_hash_mode = command[2]; io.incoming.push_back({0});
      } else if (command[0] == 63) {
        live.flood_scope_name.clear(); live.flood_scope_key.clear(); io.incoming.push_back({0});
      } else assert(false && "unexpected radio-setup Companion command");
    };
    RadioSetupSettings decoded;
    assert(app.readRadioSetup(decoded, error));
    assert(decoded.node_name == "OldNode" && decoded.frequency_khz == 915000 &&
        decoded.bandwidth_hz == 125000 && decoded.spreading_factor == 7 &&
        decoded.coding_rate == 5 && decoded.path_hash_mode == 1 &&
        decoded.flood_scope_name == "#Old" && decoded.flood_scope_key == std::vector<uint8_t>(16, 0x33));
    assert(io.outgoing.size() == 3 && io.outgoing[1] == std::vector<uint8_t>({22, 14}) &&
           io.outgoing[2] == std::vector<uint8_t>({64}));
    assert(app.setAdvertName("NewNode", error));
    assert(io.outgoing.back() == std::vector<uint8_t>({8, 'N','e','w','N','o','d','e'}));
    assert(app.setRadioParams(916575, 62500, 7, 7, error));
    std::vector<uint8_t> expected_radio{11}; u32(expected_radio, 916575); u32(expected_radio, 62500);
    expected_radio.insert(expected_radio.end(), {7, 7});
    assert(io.outgoing.back() == expected_radio);
    assert(app.setPathHashMode(2, error) && io.outgoing.back() == std::vector<uint8_t>({61, 0, 2}));
    std::vector<uint8_t> scope_key(16, 0xa5);
    assert(app.setDefaultFloodScope("#Mesh", scope_key, error));
    std::vector<uint8_t> expected_scope(48, 0); expected_scope[0] = 63;
    const std::string scope_name = "#Mesh";
    std::copy(scope_name.begin(), scope_name.end(), expected_scope.begin() + 1);
    std::copy(scope_key.begin(), scope_key.end(), expected_scope.begin() + 32);
    assert(io.outgoing.back() == expected_scope);
    assert(app.setDefaultFloodScope("", {}, error) && io.outgoing.back() == std::vector<uint8_t>({63}));
    const size_t sent_count = io.outgoing.size();
    assert(!app.setPathHashMode(3, error) && io.outgoing.size() == sent_count);
  }

  // Official zero-hop repeater discovery command and CONTROL_DATA event.
  {
    FakeTransport io;
    CompanionTools app(io);
    std::string error;
    io.incoming.push_back({0});
    uint32_t tag = 0;
    assert(app.sendRepeaterDiscoveryRequest(tag, error));
    assert(tag != 0 && io.outgoing.size() == 1);
    const auto& command = io.outgoing.front();
    assert(command.size() == 7 && command[0] == 55 && command[1] == 0x81 && command[2] == 0x04);
    uint32_t command_tag = static_cast<uint32_t>(command[3]) |
        (static_cast<uint32_t>(command[4]) << 8) |
        (static_cast<uint32_t>(command[5]) << 16) |
        (static_cast<uint32_t>(command[6]) << 24);
    assert(command_tag == tag);

    std::vector<uint8_t> pushed{0x8e, static_cast<uint8_t>(-5), static_cast<uint8_t>(-70), 2,
                                0x92, static_cast<uint8_t>(-9)};
    for (int i = 0; i < 4; ++i) pushed.push_back(static_cast<uint8_t>(tag >> (8 * i)));
    pushed.insert(pushed.end(), {1,2,3,4,5,6,7,8});
    io.incoming.push_back(pushed);
    Event event;
    assert(app.nextEvent(event, 10) && event.type == EventType::ControlData);
    RepeaterDiscoveryReply reply;
    assert(!CompanionTools::decodeRepeaterDiscoveryReply(event.frame, tag + 1, reply));
    assert(CompanionTools::decodeRepeaterDiscoveryReply(event.frame, tag, reply));
    assert(reply.contact_type == 2 && reply.responder_snr_quarters == -9 &&
           reply.received_snr_quarters == -5 && reply.rssi_dbm == -70 &&
           reply.path_len == 2 && reply.public_key_prefix == std::vector<uint8_t>({1,2,3,4,5,6,7,8}));
    pushed.resize(17);
    assert(!CompanionTools::decodeRepeaterDiscoveryReply(pushed, tag, reply));

    io.incoming.push_back({0});
    uint32_t full_tag = 0;
    assert(app.sendRepeaterDiscoveryRequest(full_tag, error, 2500, true));
    assert(io.outgoing.back().size() == 7 && io.outgoing.back()[0] == 55 &&
           io.outgoing.back()[1] == 0x80 && io.outgoing.back()[2] == 0x04);
    std::vector<uint8_t> full_push{0x8e, 0, static_cast<uint8_t>(-71), 0,
                                   0x92, static_cast<uint8_t>(-8)};
    for (int i = 0; i < 4; ++i) full_push.push_back(static_cast<uint8_t>(full_tag >> (i * 8)));
    const std::vector<uint8_t> full_key(32, 0x73);
    full_push.insert(full_push.end(), full_key.begin(), full_key.end());
    assert(CompanionTools::decodeRepeaterDiscoveryReply(full_push, full_tag, reply));
    assert(reply.public_key == full_key && reply.public_key_prefix ==
           std::vector<uint8_t>(full_key.begin(), full_key.begin() + 8));
  }

  // Repeater Status uses the existing CMD_SEND_STATUS_REQ command and the
  // Companion-provided timeout; its push wrapper is not decoded as stats.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    std::vector<uint8_t> key(32, 0x5a);
    io.incoming.push_back({6, 0, 1, 2, 3, 4, 0x88, 0x13, 0, 0}); // 5000 ms
    uint32_t timeout = 0;
    assert(app.beginStatusRequest(key, timeout, error));
    assert(timeout == 5000 && io.outgoing.size() == 1 && io.outgoing[0].size() == 33);
    assert(io.outgoing[0][0] == 27 &&
           std::equal(io.outgoing[0].begin() + 1, io.outgoing[0].end(), key.begin()));

    FakeTransport failed_io; CompanionTools failed(failed_io);
    failed_io.incoming.push_back({1, 3});
    assert(!failed.beginStatusRequest(key, timeout, error));
    assert(error == "Companion error code 3");
  }

  // Decode the pinned RepeaterStats wire layout, signed radio values, scaled
  // SNR, valid zeroes, and optional RX airtime/error fields.
  {
    std::vector<uint8_t> frame(64, 0);
    frame[0] = 0x87; frame[1] = 0;
    auto put16 = [&](size_t offset, uint16_t value) {
      frame[offset] = static_cast<uint8_t>(value);
      frame[offset + 1] = static_cast<uint8_t>(value >> 8);
    };
    auto put32 = [&](size_t offset, uint32_t value) {
      for (int i = 0; i < 4; ++i) frame[offset + i] = static_cast<uint8_t>(value >> (8 * i));
    };
    const size_t p = 8; // 0x87 + reserved + public-key prefix
    put16(p + 0, 0); put16(p + 2, 0); put16(p + 4, static_cast<uint16_t>(-117));
    put16(p + 6, static_cast<uint16_t>(-84));
    put32(p + 8, 0); put32(p + 12, 1234); put32(p + 16, 90061); put32(p + 20, 86400);
    put32(p + 24, 12); put32(p + 28, 3); put32(p + 32, 456); put32(p + 36, 78);
    put16(p + 40, 0); put16(p + 42, static_cast<uint16_t>(-7));
    put16(p + 44, 5); put16(p + 46, 6); put32(p + 48, 7200); put32(p + 52, 9);
    RepeaterStatus status; std::string error;
    assert(CompanionTools::decodeRepeaterStatus(frame, status, error));
    assert(status.battery_mv && *status.battery_mv == 0);
    assert(status.tx_queue_length && *status.tx_queue_length == 0);
    assert(status.noise_floor_dbm && *status.noise_floor_dbm == -117);
    assert(status.last_rssi_dbm && *status.last_rssi_dbm == -84);
    assert(status.last_snr_quarters && *status.last_snr_quarters == -7);
    assert(status.packets_received && *status.packets_received == 0);
    assert(status.packets_sent && *status.packets_sent == 1234);
    assert(status.tx_airtime_secs && *status.tx_airtime_secs == 90061);
    assert(status.uptime_secs && *status.uptime_secs == 86400);
    assert(status.rx_airtime_secs && *status.rx_airtime_secs == 7200);
    assert(status.receive_errors && *status.receive_errors == 9);
    assert(formatRepeaterDuration(0) == "00:00:00");
    assert(formatRepeaterDuration(3661) == "01:01:01");
    assert(formatRepeaterDuration(90061) == "1d 01:01:01");

    frame.resize(56); // legacy RepeaterStats ends after duplicate counters
    assert(CompanionTools::decodeRepeaterStatus(frame, status, error));
    assert(!status.rx_airtime_secs && !status.receive_errors);
    frame.resize(55);
    assert(!CompanionTools::decodeRepeaterStatus(frame, status, error));
  }

  // Out-of-order ACK events update only their matching outgoing message.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    std::vector<uint8_t> key(32, 0x33);
    MessageDiagnostic first, second;
    io.incoming.push_back(sent(0x11111111, 1000));
    io.incoming.push_back(sent(0x22222222, 1000));
    assert(app.submitDirectMessage(key, "first", 100, first, error));
    assert(app.submitDirectMessage(key, "second", 101, second, error));
    io.incoming.push_back({0x82, 0x22, 0x22, 0x22, 0x22, 37, 0, 0, 0});
    MessageDiagnostic result;
    assert(app.waitForMessage(second.id, result, error));
    assert(result.state == DeliveryState::Delivered && result.rtt_ms == 37);
    assert(app.messages().at(first.id).state == DeliveryState::AwaitingAck);
    io.incoming.push_back({0x82, 0x11, 0x11, 0x11, 0x11, 81, 0, 0, 0});
    assert(app.waitForMessage(first.id, result, error));
    assert(result.state == DeliveryState::Delivered && result.rtt_ms == 81);
  }

  // A late ACK upgrades a timed-out/unconfirmed message when its correlation
  // is still retained; it never changes another message's status.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    std::vector<uint8_t> key(32, 0x19); MessageDiagnostic submitted, result;
    io.incoming.push_back(sent(0x90909090, 0));
    assert(app.submitDirectMessage(key, "late", 103, submitted, error));
    assert(!app.waitForMessage(submitted.id, result, error));
    assert(result.state == DeliveryState::Unconfirmed);
    io.incoming.push_back({0x82, 0x90, 0x90, 0x90, 0x90, 15, 0, 0, 0});
    Event event;
    assert(app.nextEvent(event, 0) && event.type == EventType::SendConfirmed);
    assert(app.messages().at(submitted.id).state == DeliveryState::Delivered);
  }

  // An accepted send with no ACK is classified as unconfirmed, never delivered.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    std::vector<uint8_t> key(32, 0x24); MessageDiagnostic sent_result, final_result;
    io.incoming.push_back(sent(0x55555555, 0));
    assert(app.submitDirectMessage(key, "baseline", 102, sent_result, error));
    assert(!app.waitForMessage(sent_result.id, final_result, error));
    assert(final_result.state == DeliveryState::Unconfirmed);
    assert(error.find("unconfirmed") != std::string::npos);
  }

  // Route lookup uses CMD_GET_ADVERT_PATH and returns the official response.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    std::vector<uint8_t> key(32, 0x55), response;
    io.incoming.push_back({22, 1, 0, 0, 0, 2, 0xaa, 0xbb});
    assert(app.getAdvertPath(key, response, error));
    assert(io.outgoing[0].size() == 34 && io.outgoing[0][0] == 42);
    assert(response[0] == 22 && response[5] == 2);
  }

  // Decode the actual RESP_CODE_ADVERT_PATH layout without truncating
  // 1-, 2-, or 3-byte hop identifiers. This command is a read-only lookup.
  {
    for (uint8_t width = 1; width <= 3; ++width) {
      FakeTransport io; CompanionTools app(io); std::string error;
      std::vector<uint8_t> key(32, static_cast<uint8_t>(0x30 + width));
      std::vector<uint8_t> frame{22, 0x78, 0x56, 0x34, 0x12,
          static_cast<uint8_t>((width - 1) << 6 | 2)};
      for (uint8_t i = 0; i < 2 * width; ++i) frame.push_back(static_cast<uint8_t>(0xa0 + i));
      io.incoming.push_back(frame);
      SavedAdvertPath path;
      assert(app.getSavedAdvertPath(key, path, error) == AdvertPathLookup::Found);
      assert(io.outgoing.size() == 1 && io.outgoing[0].size() == 34 && io.outgoing[0][0] == 42);
      assert(path.received_timestamp == 0x12345678 && path.hop_id_width == width);
      assert(path.hop_ids.size() == 2 && path.hop_ids[0].size() == width);
      assert(path.hop_ids[0][0] == 0xa0 && path.hop_ids[1][width - 1] == 0xa0 + 2 * width - 1);
    }
  }

  // Repeater login uses the official CMD_SEND_LOGIN request/accepted response
  // and emits login success/failure pushes as asynchronous events.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    std::vector<uint8_t> key(32, 0x6b);
    io.incoming.push_back({6, 1, 0x78, 0x56, 0x34, 0x12, 0x20, 0x03, 0, 0});
    LoginRequestResult result;
    assert(app.sendLogin(key, "hello", result, error));
    assert(result.flooded && result.timeout_ms == 800 && result.runtime_tag == 0x12345678);
    assert(io.outgoing.size() == 1 && io.outgoing[0].size() == 39 && io.outgoing[0][0] == 26);
    assert(std::equal(key.begin(), key.end(), io.outgoing[0].begin() + 1));
    assert(std::string(io.outgoing[0].begin() + 33, io.outgoing[0].end() - 1) == "hello");
    assert(io.outgoing[0].back() == 0);
    io.incoming.push_back({0x85, 1, 0x6b, 0x6b, 0x6b, 0x6b, 0x6b, 0x6b});
    Event event;
    assert(app.nextEvent(event, 0) && event.type == EventType::LoginSuccess && event.frame.size() == 8);
    io.incoming.push_back({0});
    assert(app.resetContactPath(key, error));
    assert(io.outgoing.back().size() == 33 && io.outgoing.back()[0] == 13);
    io.incoming.push_back({1, 3});
    assert(!app.sendLogin(key, "wrong", result, error) && error == "Companion error code 3");
    io.incoming.push_back({0x86, 0, 0x6b, 0x6b, 0x6b, 0x6b, 0x6b, 0x6b});
    assert(app.nextEvent(event, 0) && event.type == EventType::LoginFail);
  }
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    std::vector<uint8_t> key(32, 0x41); SavedAdvertPath path;
    io.incoming.push_back({22, 1, 0, 0, 0, 0});
    assert(app.getSavedAdvertPath(key, path, error) == AdvertPathLookup::Found);
    assert(path.hop_ids.empty() && path.hop_id_width == 1);
    io.incoming.push_back({1, 2});
    assert(app.getSavedAdvertPath(key, path, error) == AdvertPathLookup::NotFound);
    assert(error.empty());
    io.incoming.push_back({1, 6});
    assert(app.getSavedAdvertPath(key, path, error) == AdvertPathLookup::Error);
    assert(error.find("error code 6") != std::string::npos);
    assert(!io.outgoing.empty());
    io.incoming.push_back({22, 0, 0, 0, 0, 0xC1}); // reserved width / invalid payload
    assert(app.getSavedAdvertPath(key, path, error) == AdvertPathLookup::Error);
    assert(error.find("encoding") != std::string::npos);
  }

  // Request timeout is reported as a response timeout and leaves the client
  // usable for a later request on the same session.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    std::vector<uint8_t> key(32, 0x66), response;
    assert(!app.getAdvertPath(key, response, error, 1));
    assert(error.find("timed out") != std::string::npos);
    io.incoming.push_back({22, 2, 0, 0, 0, 0});
    error.clear();
    assert(app.getAdvertPath(key, response, error));
  }

  // Trace request and response correlate using the official request tag.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    Contact contact;
    contact.path_len = 2; contact.path = {0xaa, 0xbb};
    io.on_send = [&](const std::vector<uint8_t>& command) {
      uint32_t tag = static_cast<uint32_t>(command[1]) |
                     (static_cast<uint32_t>(command[2]) << 8) |
                     (static_cast<uint32_t>(command[3]) << 16) |
                     (static_cast<uint32_t>(command[4]) << 24);
      io.incoming.push_back(sent(tag, 100));
      io.incoming.push_back({0x89, 0, 2, 0, command[1], command[2], command[3], command[4], 0, 0, 0, 0});
    };
    std::vector<uint8_t> trace;
    // The fake can know the generated monotonic tag only after the command
    // is emitted, so use a transport that substitutes that tag on send below.
    assert(app.tracePath(contact, trace, error));
    assert(trace[0] == 0x89);
    assert(io.outgoing.size() == 1 && io.outgoing[0][0] == 36 && io.outgoing[0][9] == 0);
    assert(io.outgoing[0][10] == 0xaa && io.outgoing[0][11] == 0xbb);
  }

  // Official channel enumeration sends CMD_GET_CHANNEL for each advertised
  // slot and skips only the protocol's NOT_FOUND error for empty slots.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    std::vector<uint8_t> info(50, 0); info[0] = 18; info[1] = 0;
    std::copy_n("Public", 7, info.begin() + 2);
    io.incoming.push_back(info);
    std::vector<uint8_t> unused(50, 0); unused[0] = 18; unused[1] = 1;
    io.incoming.push_back(unused); // empty name + all-zero key is an unused slot
    std::vector<uint8_t> configured(50, 0); configured[0] = 18; configured[1] = 2;
    std::copy_n("Quiet", 6, configured.begin() + 2);
    std::fill(configured.begin() + 34, configured.begin() + 50, 0x55);
    io.incoming.push_back(configured);
    io.incoming.push_back({1, 2});
    std::vector<Channel> channels;
    assert(app.getChannels(4, channels, error));
    assert(channels.size() == 2 && channels[0].name == "Public" && channels[0].index == 0);
    assert(channels[1].name == "Quiet" && channels[1].index == 2 && channels[1].secret[0] == 0x55);
    assert(io.outgoing == std::vector<std::vector<uint8_t>>({{31, 0}, {31, 1}, {31, 2}, {31, 3}}));
  }

  // CMD_SET_CHANNEL (0x20) uses the pinned v1.18 50-byte form: index, a
  // NUL-padded 32-byte name and a 16-byte secret. Clearing uses the same form.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    std::vector<uint8_t> secret(16);
    for (size_t i = 0; i < secret.size(); ++i) secret[i] = static_cast<uint8_t>(i + 1);
    io.incoming.push_back({0});
    assert(app.setChannel(3, "#test", secret, error));
    assert(io.outgoing.size() == 1 && io.outgoing[0].size() == 50);
    assert(io.outgoing[0][0] == 32 && io.outgoing[0][1] == 3);
    assert(std::string(io.outgoing[0].begin() + 2, io.outgoing[0].begin() + 7) == "#test");
    assert(std::all_of(io.outgoing[0].begin() + 7, io.outgoing[0].begin() + 34,
                       [](uint8_t byte) { return byte == 0; }));
    assert(std::equal(secret.begin(), secret.end(), io.outgoing[0].begin() + 34));
    std::vector<uint8_t> empty_secret(16, 0);
    io.incoming.push_back({0});
    assert(app.setChannel(3, "", empty_secret, error));
    assert(io.outgoing.size() == 2 && io.outgoing[1][0] == 32 && io.outgoing[1][1] == 3);
    assert(std::all_of(io.outgoing[1].begin() + 2, io.outgoing[1].end(),
                       [](uint8_t byte) { return byte == 0; }));
    error.clear();
    assert(!app.setChannel(1, std::string(32, 'n'), secret, error));
    assert(io.outgoing.size() == 2);
  }

  // Channel send uses [3, plain, index, timestamp_le, text] and only reports
  // Companion acceptance after RESP_CODE_OK. Rejections remain errors.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    io.incoming.push_back({0});
    assert(app.sendChannelMessage(3, "hello", 0x12345678, error));
    assert(io.outgoing.size() == 1);
    assert(io.outgoing[0] == std::vector<uint8_t>({3, 0, 3, 0x78, 0x56, 0x34, 0x12, 'h', 'e', 'l', 'l', 'o'}));
    io.incoming.push_back({1, 2}); error.clear();
    assert(!app.sendChannelMessage(3, "hello", 1, error));
    assert(error.find("error code 2") != std::string::npos);
  }

  // PUSH_CODE_MSG_WAITING is decoded as a queue tickle. The v3 channel queue
  // response carries SNR, channel index, path, text type, timestamp and text.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    io.incoming.push_back({0x83});
    Event event;
    assert(app.nextEvent(event, 10) && event.type == EventType::MessageWaiting);
    std::vector<uint8_t> frame{17, 4, 0, 0, 2, 0xff, 0, 0x78, 0x56, 0x34, 0x12, 'o', 'k'};
    io.incoming.push_back(frame);
    IncomingMessage message; bool available = false;
    assert(app.syncNextMessage(message, available, error));
    assert(available && message.channel && message.channel_index == 2);
    assert(message.snr_quarters == 4 && message.timestamp == 0x12345678 && message.text == "ok");
    assert(io.outgoing.back() == std::vector<uint8_t>({10}));
    io.incoming.push_back({10});
    assert(app.syncNextMessage(message, available, error) && !available);
  }

  // Legacy Companion message frames remain parseable. A waiting queue timeout
  // is surfaced rather than silently fabricated as an empty queue.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    io.incoming.push_back({8, 1, 0xff, 0, 1, 0, 0, 0, 'x'});
    IncomingMessage message; bool available = false;
    assert(app.syncNextMessage(message, available, error));
    assert(available && message.channel && message.channel_index == 1 && message.text == "x");
    error.clear();
    assert(!app.syncNextMessage(message, available, error, 1));
    assert(error.find("timed out") != std::string::npos);
  }

  // Direct v3 queue records preserve the sender prefix and are distinguished
  // from channel records without treating the prefix as a full identity.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    std::vector<uint8_t> frame{16, 0xfc, 0, 0, 1, 2, 3, 4, 5, 6, 0xff, 0,
                               0x10, 0x20, 0x30, 0x40, 'd', 'm'};
    io.incoming.push_back(frame);
    IncomingMessage message; bool available = false;
    assert(app.syncNextMessage(message, available, error));
    assert(available && !message.channel && message.sender_prefix == std::vector<uint8_t>({1,2,3,4,5,6}));
    assert(message.timestamp == 0x40302010 && message.text == "dm");
  }

  // Neighbour list requests use official CMD_SEND_BINARY_REQ with
  // REQ_TYPE_GET_NEIGHBOURS v0, a six-byte key prefix, newest-first order,
  // and the runtime's returned request tag/timeout.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    std::vector<uint8_t> key(32, 0x5a);
    io.incoming.push_back({6, 1, 0x78, 0x56, 0x34, 0x12, 0x88, 0x13, 0, 0});
    NeighboursRequestResult sent_result;
    assert(app.beginNeighboursRequest(key, 0x1234, sent_result, error));
    assert(sent_result.flooded && sent_result.tag == 0x12345678 && sent_result.timeout_ms == 5000);
    const auto& command = io.outgoing.back();
    assert(command.size() == 44 && command[0] == 50);
    assert(std::equal(key.begin(), key.end(), command.begin() + 1));
    assert(command[33] == 0x06 && command[34] == 0 && command[35] == 0xff);
    assert(command[36] == 0x34 && command[37] == 0x12);
    assert(command[38] == 0 && command[39] == 6);

    std::vector<uint8_t> response{0x8c, 0, 0x78, 0x56, 0x34, 0x12, 2, 0, 2, 0};
    response.insert(response.end(), {1, 2, 3, 4, 5, 6, 0, 0, 0, 0, 0xfb});
    response.insert(response.end(), {0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x2c, 1, 0, 0, 7});
    io.incoming.push_back(response);
    Event event;
    assert(app.nextEvent(event, 10) && event.type == EventType::BinaryResponse);
    RepeaterNeighboursPage page;
    assert(CompanionTools::decodeRepeaterNeighbours(event.frame, page, error));
    assert(page.request_tag == 0x12345678 && page.total_count == 2 && page.entries.size() == 2);
    assert(page.entries[0].identifier == std::vector<uint8_t>({1,2,3,4,5,6}));
    assert(page.entries[0].seconds_since_heard == 0 && page.entries[0].snr_quarters == -5);
    assert(page.entries[1].seconds_since_heard == 300 && page.entries[1].snr_quarters == 7);

    // The repeater's AES plaintext is tag(4) + totals(4) + 11-byte records.
    // Nine records leave five zero alignment bytes after the Companion's 0x8c
    // wrapper; eight records end exactly on the AES block boundary.
    auto make_neighbours_response = [](uint16_t count, size_t padding) {
      std::vector<uint8_t> frame{0x8c, 0, 0x34, 0x12, 0, 0,
                                 static_cast<uint8_t>(count), 0,
                                 static_cast<uint8_t>(count), 0};
      for (uint16_t i = 0; i < count; ++i) {
        frame.insert(frame.end(), {static_cast<uint8_t>(i), 0, 0x20, 0, 0, 0});
        const uint32_t heard = i == 0 ? 0 : static_cast<uint32_t>(i * 256);
        for (int byte = 0; byte < 4; ++byte)
          frame.push_back(static_cast<uint8_t>(heard >> (byte * 8)));
        frame.push_back(static_cast<uint8_t>(i == 0 ? 0 : -5));
      }
      frame.insert(frame.end(), padding, 0);
      return frame;
    };
    auto nine_entries = make_neighbours_response(9, 5);
    assert(CompanionTools::decodeRepeaterNeighbours(nine_entries, page, error));
    assert(page.entries.size() == 9 && page.total_count == 9);
    assert(page.entries[0].identifier == std::vector<uint8_t>({0, 0, 0x20, 0, 0, 0}));
    assert(page.entries[0].seconds_since_heard == 0 && page.entries[0].snr_quarters == 0);
    assert(page.entries[8].seconds_since_heard == 2048 && page.entries[8].snr_quarters == -5);

    auto eight_entries = make_neighbours_response(8, 0);
    assert(CompanionTools::decodeRepeaterNeighbours(eight_entries, page, error));
    assert(page.entries.size() == 8 && page.total_count == 8);

    auto reject_neighbours_response = [&](std::vector<uint8_t> malformed) {
      assert(!CompanionTools::decodeRepeaterNeighbours(malformed, page, error));
    };
    reject_neighbours_response(make_neighbours_response(9, 4)); // truncated alignment
    reject_neighbours_response(make_neighbours_response(9, 6)); // excessive alignment
    auto nonzero_padding = make_neighbours_response(9, 5);
    nonzero_padding.back() = 1;
    reject_neighbours_response(std::move(nonzero_padding));
    auto truncated_record = make_neighbours_response(9, 0);
    truncated_record.pop_back();
    reject_neighbours_response(std::move(truncated_record));

    std::vector<uint8_t> empty{0x8c, 0, 1, 0, 0, 0, 0, 0, 0, 0};
    assert(CompanionTools::decodeRepeaterNeighbours(empty, page, error));
    assert(page.total_count == 0 && page.entries.empty());
    empty.push_back(0);
    assert(!CompanionTools::decodeRepeaterNeighbours(empty, page, error));

    FakeTransport failed_io; CompanionTools failed(failed_io);
    failed_io.incoming.push_back({1, 3});
    assert(!failed.beginNeighboursRequest(key, 0, sent_result, error));
    assert(error == "Companion error code 3");
  }

  // Radio setup queries allowed Flood regions with the official anonymous
  // request command and a complete 32-byte repeater key.
  {
    FakeTransport io; CompanionTools app(io); std::string error;
    const std::vector<uint8_t> key(32, 0x6d);
    constexpr uint32_t tag = 0x1234abcd;
    io.on_send = [&](const std::vector<uint8_t>& command) {
      assert(command.size() == 35 && command[0] == 57);
      assert(std::equal(key.begin(), key.end(), command.begin() + 1));
      assert(command[33] == 0x01 && command[34] == 0x00);
      io.incoming.push_back(sent(tag, 7000));
    };
    uint32_t actual_tag = 0, timeout_ms = 0;
    assert(app.sendAnonymousRegionsRequest(key, actual_tag, timeout_ms, error));
    assert(actual_tag == tag && timeout_ms == 7000);
    assert(io.outgoing.size() == 1);

    AnonymousRegionsReply regions;
    std::vector<uint8_t> response{0x8c, 0};
    for (int i = 0; i < 4; ++i) response.push_back(static_cast<uint8_t>(tag >> (8 * i)));
    response.insert(response.end(), {0xe8, 0x03, 0, 0}); // responder time
    const std::string names = "Region One, #Region Two ";
    response.insert(response.end(), names.begin(), names.end());
    assert(CompanionTools::decodeAnonymousRegionsReply(response, tag, regions, error));
    assert(regions.responder_time == 1000);
    assert(regions.names == std::vector<std::string>({"Region One", "#Region Two"}));

    std::vector<uint8_t> short_reply{0x8c, 0};
    for (int i = 0; i < 4; ++i) short_reply.push_back(static_cast<uint8_t>(tag >> (8 * i)));
    short_reply.insert(short_reply.end(), {0xe8, 0x03, 0}); // matching tag, one byte short of header
    assert(!CompanionTools::decodeAnonymousRegionsReply(short_reply, tag, regions, error));
    assert(error == "anonymous_regions_reject frame_length=9 reason=short_header");

    // Captured matching 0x8c response from Cardputer Zero. The final three
    // zero bytes are AES block padding exposed by Companion's decrypt path.
    const std::vector<uint8_t> captured_padded_reply{
        0x8c, 0x00, 0x96, 0x19, 0x19, 0x6b, 0xff, 0x0d, 0x1c, 0x6b,
        0x70, 0x6c, 0x2c, 0x70, 0x6c, 0x2d, 0x70, 0x6f, 0x64, 0x6c,
        0x61, 0x73, 0x69, 0x65, 0x2c, 0x70, 0x6c, 0x2d, 0x62, 0x69,
        0x61, 0x00, 0x00, 0x00};
    assert(CompanionTools::decodeAnonymousRegionsReply(captured_padded_reply,
                                                       0x6b191996, regions, error));
    assert(regions.responder_time == 0x6b1c0dff);
    assert(regions.names == std::vector<std::string>({"pl", "pl-podlasie", "pl-bia"}));

    std::vector<uint8_t> trailing_nul = response;
    trailing_nul.push_back(0);
    assert(CompanionTools::decodeAnonymousRegionsReply(trailing_nul, tag, regions, error));
    assert(regions.names == std::vector<std::string>({"Region One", "#Region Two"}));

    std::vector<uint8_t> embedded_nul{0x8c, 0};
    for (int i = 0; i < 4; ++i) embedded_nul.push_back(static_cast<uint8_t>(tag >> (8 * i)));
    embedded_nul.insert(embedded_nul.end(), {0xe8, 0x03, 0, 0});
    const std::string bad_name("Scope\0Hidden", 12);
    embedded_nul.insert(embedded_nul.end(), bad_name.begin(), bad_name.end());
    assert(!CompanionTools::decodeAnonymousRegionsReply(embedded_nul, tag, regions, error));
    assert(error == "anonymous_regions_reject frame_length=" +
        std::to_string(embedded_nul.size()) + " reason=embedded_nul nul_offset=15");

    std::vector<uint8_t> empty_reply{0x8c, 0};
    for (int i = 0; i < 4; ++i) empty_reply.push_back(static_cast<uint8_t>(tag >> (8 * i)));
    empty_reply.insert(empty_reply.end(), {0, 0, 0, 0});
    assert(CompanionTools::decodeAnonymousRegionsReply(empty_reply, tag, regions, error));
    assert(regions.names.empty());
    assert(!CompanionTools::decodeAnonymousRegionsReply(response, tag + 1, regions, error));
    assert(error == "anonymous_regions_reject frame_length=" +
        std::to_string(response.size()) + " reason=request_tag_mismatch");
    assert(!app.sendAnonymousRegionsRequest(std::vector<uint8_t>(31, 0), actual_tag,
                                            timeout_ms, error));
    assert(io.outgoing.size() == 1);
  }
  return 0;
}
