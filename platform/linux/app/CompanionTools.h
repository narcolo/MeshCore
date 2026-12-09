#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace meshcore_linux {

constexpr size_t kMaxFrame = 512;
// Pinned Companion v1.18.0 BaseChatMesh::MAX_TEXT_LEN (10 * 16-byte cipher block).
constexpr size_t kCompanionTextPayloadLimit = 160;

class FrameTransport {
 public:
  virtual ~FrameTransport() = default;
  virtual bool send(const uint8_t* data, size_t size) = 0;
  // timeout_ms == 0 is a poll. `frame` is the unframed Companion payload.
  virtual bool receive(std::vector<uint8_t>& frame, int timeout_ms) = 0;
};

enum class EventType { NewAdvert, AdvertUpdated, PathUpdated, SendConfirmed, MessageWaiting, StatusResponse,
                       LoginSuccess, LoginFail, BinaryResponse, ControlData, TraceData, CliReply,
                       ContactDeleted, ContactsFull, Other };

struct Event {
  EventType type = EventType::Other;
  std::vector<uint8_t> frame;
  uint64_t sequence = 0;
};

struct Contact {
  std::vector<uint8_t> frame; // complete official contact response frame, code included
  std::string name;
  std::string public_key;
  uint8_t type = 0;
  uint8_t path_len = 0;
  std::vector<uint8_t> path;
  uint32_t last_advert_timestamp = 0; // sender's clock, as serialized by Companion
  uint32_t lastmod_timestamp = 0;     // Companion's local contact last-modified time
};

struct Channel {
  uint8_t index = 0;
  std::string name;
  // Companion's 128-bit group secret. Kept in memory only; the GUI history
  // store fingerprints it and never writes the secret to disk.
  std::vector<uint8_t> secret;
};

struct IncomingMessage {
  bool channel = false;
  uint8_t channel_index = 0;
  uint8_t text_type = 0;
  uint8_t path_len = 0;
  int8_t snr_quarters = 0;
  std::vector<uint8_t> sender_prefix;
  uint32_t timestamp = 0;
  std::string text;
  std::vector<uint8_t> frame;
};

enum class DeliveryState { AwaitingAck, Delivered, Unconfirmed };
struct MessageDiagnostic {
  uint64_t id = 0;
  uint32_t ack_code = 0;
  uint32_t timeout_ms = 0;
  uint32_t rtt_ms = 0;
  uint64_t deadline_ms = 0;
  DeliveryState state = DeliveryState::AwaitingAck;
};

struct SavedAdvertPath {
  uint32_t received_timestamp = 0;
  uint8_t encoded_path_len = 0;
  uint8_t hop_id_width = 0;
  std::vector<std::vector<uint8_t>> hop_ids;
};

enum class AdvertPathLookup { Found, NotFound, Error };
struct LoginRequestResult {
  bool flooded = false;
  uint32_t timeout_ms = 0;
  uint32_t runtime_tag = 0;
};

// Stats payload carried by PUSH_CODE_STATUS_RESPONSE after its reserved byte
// and six-byte sender key prefix. Fields added by newer repeater firmware are
// optional so older payloads retain their valid zero values.
struct RepeaterStatus {
  std::optional<uint16_t> battery_mv;
  std::optional<uint16_t> tx_queue_length;
  std::optional<int16_t> noise_floor_dbm;
  std::optional<int16_t> last_rssi_dbm;
  std::optional<uint32_t> packets_received;
  std::optional<uint32_t> packets_sent;
  std::optional<uint32_t> tx_airtime_secs;
  std::optional<uint32_t> uptime_secs;
  std::optional<uint32_t> flood_sent;
  std::optional<uint32_t> direct_sent;
  std::optional<uint32_t> flood_received;
  std::optional<uint32_t> direct_received;
  std::optional<uint16_t> error_flags;
  std::optional<int16_t> last_snr_quarters;
  std::optional<uint16_t> direct_duplicates;
  std::optional<uint16_t> flood_duplicates;
  std::optional<uint32_t> rx_airtime_secs;
  std::optional<uint32_t> receive_errors;
};
std::string formatRepeaterDuration(uint32_t seconds);

struct RepeaterNeighbour {
  std::vector<uint8_t> identifier;
  uint32_t seconds_since_heard = 0;
  int8_t snr_quarters = 0;
};

struct RepeaterNeighboursPage {
  uint32_t request_tag = 0;
  uint16_t total_count = 0;
  std::vector<RepeaterNeighbour> entries;
};

struct RepeaterDiscoveryReply {
  uint8_t contact_type = 0;
  int8_t responder_snr_quarters = 0;
  int8_t received_snr_quarters = 0;
  int8_t rssi_dbm = 0;
  uint8_t path_len = 0;
  std::vector<uint8_t> public_key_prefix;
  std::vector<uint8_t> public_key;
};

struct AnonymousRegionsReply {
  uint32_t responder_time = 0;
  std::vector<std::string> names;
};

struct NeighboursRequestResult {
  bool flooded = false;
  uint32_t timeout_ms = 0;
  uint32_t tag = 0;
};

enum class GnssFixState { ReceiverOff, ReceiverUnavailable, Searching, FixValid, FixStale };
struct GnssStatus {
  GnssFixState state = GnssFixState::ReceiverUnavailable;
  std::optional<bool> enabled;
  std::optional<bool> receiver_enabled;
  int satellites_used = 0;
  std::optional<double> latitude;
  std::optional<double> longitude;
  std::optional<uint64_t> fix_age_ms;
  std::string error;
};

struct RadioSetupSettings {
  std::string node_name;
  uint32_t frequency_khz = 0;
  uint32_t bandwidth_hz = 0;
  uint8_t spreading_factor = 0;
  uint8_t coding_rate = 0;
  uint8_t path_hash_mode = 0; // 0/1/2 mean 1/2/3-byte hashes
  std::string flood_scope_name;
  std::vector<uint8_t> flood_scope_key;
};

// Shared Linux app/runtime boundary. It speaks the official Companion
// command frames; protocol behavior remains in the running firmware.
class CompanionTools {
 public:
  explicit CompanionTools(FrameTransport& transport) : transport_(transport) {}

  bool initialize(std::vector<uint8_t>& self_info, std::vector<uint8_t>& device_info,
                  std::string& error, int timeout_ms = 5000);
  bool readRadioSetup(RadioSetupSettings& settings, std::string& error,
                      int timeout_ms = 2500);
  bool setAdvertName(const std::string& name, std::string& error,
                     int timeout_ms = 2500);
  bool setRadioParams(uint32_t frequency_khz, uint32_t bandwidth_hz,
                      uint8_t spreading_factor, uint8_t coding_rate,
                      std::string& error, int timeout_ms = 2500);
  bool setPathHashMode(uint8_t mode, std::string& error, int timeout_ms = 2500);
  bool setDefaultFloodScope(const std::string& name, const std::vector<uint8_t>& key,
                            std::string& error, int timeout_ms = 2500);
  bool sendRepeaterCliCommand(const std::vector<uint8_t>& public_key,
                              const std::string& command, std::string& error,
                              int timeout_ms = 2500);
  bool getContacts(std::vector<Contact>& contacts, std::string& error,
                   int timeout_ms = 5000);
  bool getChannels(uint8_t channel_slots, std::vector<Channel>& channels,
                   std::string& error, int timeout_ms = 5000);
  bool setChannel(uint8_t channel_index, const std::string& name,
                  const std::vector<uint8_t>& secret, std::string& error,
                  int timeout_ms = 5000);
  bool sendChannelMessage(uint8_t channel_index, const std::string& text,
                          uint32_t timestamp, std::string& error,
                          int timeout_ms = 5000);
  // Official CMD_SEND_SELF_ADVERT. The optional mode byte selects zero-hop
  // (0) or Flood (1); success means Companion accepted the request.
  bool sendSelfAdvert(bool flood, std::string& error, int timeout_ms = 2500);
  // Backwards-compatible request extension for a one-off location policy.
  // nullopt explicitly omits location; a pair is encoded as signed
  // microdegrees in the standard Advert latitude/longitude fields.
  bool sendSelfAdvertWithLocation(bool flood,
      const std::optional<std::pair<double, double>>& location,
      std::string& error, int timeout_ms = 2500);
  // Read-only GNSS snapshot via the official v14 CMD_RUN_CLI_COMMAND and
  // RESP_CODE_CLI_REPLY path. It reads only `gps diag`; it does not request
  // telemetry, send an Advert, or alter location-sharing preferences.
  bool requestGnssStatus(std::string& error);
  bool setGpsEnabled(bool enabled, std::string& error);
  // Start one acquisition without changing the saved GPS preference.
  bool startGpsOneShot(std::string& error);
  static bool decodeGnssStatus(const std::vector<uint8_t>& frame, GnssStatus& status,
                               std::string& error);
  // Pulls one item from the official shared Companion offline queue. `available`
  // is false on RESP_CODE_NO_MORE_MESSAGES. This consumes that queue item.
  bool syncNextMessage(IncomingMessage& message, bool& available,
                       std::string& error, int timeout_ms = 5000);
  bool ping(const std::vector<uint8_t>& public_key, std::vector<uint8_t>& response,
            std::string& error, int timeout_ms = 5000);
  bool beginStatusRequest(const std::vector<uint8_t>& public_key,
                         uint32_t& estimated_timeout_ms, std::string& error,
                         int timeout_ms = 2500);
  static bool decodeRepeaterStatus(const std::vector<uint8_t>& frame,
                                   RepeaterStatus& status, std::string& error);
  bool beginNeighboursRequest(const std::vector<uint8_t>& public_key, uint16_t offset,
                              NeighboursRequestResult& result, std::string& error,
                              int timeout_ms = 2500);
  bool sendRepeaterDiscoveryRequest(uint32_t& tag, std::string& error,
                                    int timeout_ms = 2500,
                                    bool include_full_public_key = false);
  static bool decodeRepeaterDiscoveryReply(const std::vector<uint8_t>& frame,
                                           uint32_t expected_tag,
                                           RepeaterDiscoveryReply& reply);
  static bool decodeRepeaterNeighbours(const std::vector<uint8_t>& frame,
                                       RepeaterNeighboursPage& page, std::string& error);
  bool sendAnonymousRegionsRequest(const std::vector<uint8_t>& public_key,
                                   uint32_t& tag, uint32_t& estimated_timeout_ms,
                                   std::string& error, int timeout_ms = 2500);
  static bool decodeAnonymousRegionsReply(const std::vector<uint8_t>& frame,
                                          uint32_t expected_tag,
                                          AnonymousRegionsReply& reply,
                                          std::string& error);
  bool getAdvertPath(const std::vector<uint8_t>& public_key, std::vector<uint8_t>& response,
                     std::string& error, int timeout_ms = 5000);
  // Read-only CMD_GET_ADVERT_PATH lookup. The reply is the latest in-memory
  // received Advert path: timestamp, encoded path_len, then packed hop IDs.
  AdvertPathLookup getSavedAdvertPath(const std::vector<uint8_t>& public_key,
                                      SavedAdvertPath& path, std::string& error,
                                      int timeout_ms = 2500);
  bool sendLogin(const std::vector<uint8_t>& public_key, const std::string& password,
                 LoginRequestResult& result, std::string& error, int timeout_ms = 2500);
  bool resetContactPath(const std::vector<uint8_t>& public_key, std::string& error,
                        int timeout_ms = 2500);
  bool tracePath(const Contact& contact, std::vector<uint8_t>& response,
                 std::string& error, int timeout_ms = 15000);
  bool submitDirectMessage(const std::vector<uint8_t>& public_key, const std::string& text,
                           uint32_t timestamp, MessageDiagnostic& diagnostic,
                           std::string& error, int timeout_ms = 5000);
  bool waitForMessage(uint64_t message_id, MessageDiagnostic& diagnostic, std::string& error);

  // Wait for a companion event while continuing to process ACKs and expiry.
  bool nextEvent(Event& event, int timeout_ms);
  uint64_t latestEventSequence() const { return event_sequence_; }
  bool acceptDiscovered(const std::string& public_key_hex, std::string& error,
                        int timeout_ms = 5000);
  void expireMessages(uint64_t now_ms);
  void expirePendingMessages() { expireMessages(monotonicMillis()); }
  const std::map<uint64_t, MessageDiagnostic>& messages() const { return messages_; }
  std::vector<Contact> pendingContacts() const;
  void resetSession();

 private:
  bool sendCommand(const std::vector<uint8_t>& command, std::string& error);
  bool waitFrame(std::vector<uint8_t>& frame, int timeout_ms, std::string& error);
  bool waitResponse(uint8_t code, std::vector<uint8_t>& frame, int timeout_ms,
                    std::string& error, uint8_t* companion_error = nullptr);
  void observe(const std::vector<uint8_t>& frame);
  static EventType eventType(uint8_t code);
  static uint64_t monotonicMillis();

  FrameTransport& transport_;
  std::deque<Event> events_;
  uint64_t event_sequence_ = 0;
  std::map<uint64_t, MessageDiagnostic> messages_;
  std::map<uint32_t, uint64_t> ack_to_message_;
  std::vector<uint32_t> early_acks_;
  std::map<std::string, std::vector<uint8_t>> discovered_contacts_;
  uint64_t next_message_id_ = 1;
  bool capture_early_acks_ = false;
};

class TcpFrameTransport final : public FrameTransport {
 public:
  TcpFrameTransport();
  ~TcpFrameTransport() override;
  bool connect(const std::string& host, uint16_t port, std::string& error);
  void close();
  bool connected() const { return fd_ >= 0; }
  bool checkConnection();
  bool send(const uint8_t* data, size_t size) override;
  bool receive(std::vector<uint8_t>& frame, int timeout_ms) override;

 private:
  int fd_ = -1;
};

std::string hex(const uint8_t* data, size_t size);
bool parseHex(const std::string& text, std::vector<uint8_t>& bytes);
bool decodeContact(const std::vector<uint8_t>& frame, Contact& contact);
bool decodeSelfPublicKey(const std::vector<uint8_t>& self_info,
                         std::vector<uint8_t>& public_key);
bool decodeSelfNodeName(const std::vector<uint8_t>& self_info, std::string& node_name);

} // namespace meshcore_linux
