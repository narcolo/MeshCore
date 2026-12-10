#include "CompanionTools.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <poll.h>
#include <random>
#include <sys/socket.h>
#include <syslog.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <string_view>

namespace meshcore_linux {
namespace {
constexpr uint8_t kCmdSendText = 2, kCmdGetContacts = 4, kCmdAddContact = 9, kCmdResetPath = 13;
constexpr uint8_t kCmdStatus = 27, kCmdTrace = 36, kCmdAdvertPath = 42;
constexpr uint8_t kCmdSendLogin = 26;
constexpr uint8_t kCmdAppStart = 1, kCmdDeviceQuery = 22;
constexpr uint8_t kCmdSyncNextMessage = 10, kCmdSendChannelText = 3,
                  kCmdGetChannel = 31, kCmdSetChannel = 32;
constexpr uint8_t kCmdSendSelfAdvert = 7;
constexpr uint8_t kSelfAdvertLocationExtension = 0x4c;
constexpr uint8_t kCmdRunCliCommand = 66;
constexpr uint8_t kRespError = 1, kRespContactsStart = 2, kRespContact = 3;
constexpr uint8_t kRespContactsEnd = 4, kRespSent = 6, kRespAdvertPath = 22;
constexpr uint8_t kRespSelfInfo = 5, kRespDeviceInfo = 13;
constexpr uint8_t kRespCliReply = 29;
constexpr uint8_t kRespDefaultFloodScope = 28;
constexpr uint8_t kCmdSendBinaryReq = 50;
constexpr uint8_t kCmdSendControlData = 55;
constexpr uint8_t kCmdSendAnonReq = 57;
constexpr uint8_t kPushBinaryResponse = 0x8c;
constexpr uint8_t kPushAdvert = 0x80, kPushPathUpdated = 0x81, kPushAck = 0x82, kPushStatus = 0x87;
constexpr uint8_t kPushMessageWaiting = 0x83, kPushTrace = 0x89, kPushNewAdvert = 0x8a;
constexpr uint8_t kPushContactDeleted = 0x8f, kPushContactsFull = 0x90;
constexpr uint8_t kPushLoginSuccess = 0x85, kPushLoginFail = 0x86;
constexpr uint8_t kPushControlData = 0x8e;

uint32_t readU32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
uint16_t readU16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}
int16_t readI16(const uint8_t* p) {
  const int32_t value = readU16(p);
  return static_cast<int16_t>(value >= 0x8000 ? value - 0x10000 : value);
}
void appendU32(std::vector<uint8_t>& out, uint32_t value) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(value >> (i * 8)));
}

bool waitFd(int fd, short events, int timeout_ms) {
  pollfd pfd{fd, events, 0};
  for (;;) {
    int result = poll(&pfd, 1, timeout_ms);
    if (result > 0) return (pfd.revents & (events | POLLERR | POLLHUP | POLLNVAL)) != 0;
    if (result == 0) return false;
    if (errno != EINTR) return false;
  }
}
bool readExact(int fd, uint8_t* data, size_t size, int timeout_ms) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  size_t done = 0;
  while (done < size) {
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
    if (left <= 0 || !waitFd(fd, POLLIN, static_cast<int>(left))) return false;
    ssize_t n = recv(fd, data + done, size - done, 0);
    if (n > 0) { done += static_cast<size_t>(n); continue; }
    if (n < 0 && errno == EINTR) continue;
    return false;
  }
  return true;
}

bool rejectAnonymousRegionsReply(size_t frame_length, const char* reason,
                                 std::string& error, size_t nul_offset = SIZE_MAX) {
  char diagnostic[160];
  if (nul_offset == SIZE_MAX) {
    std::snprintf(diagnostic, sizeof(diagnostic),
        "anonymous_regions_reject frame_length=%zu reason=%s", frame_length, reason);
  } else {
    std::snprintf(diagnostic, sizeof(diagnostic),
        "anonymous_regions_reject frame_length=%zu reason=%s nul_offset=%zu",
        frame_length, reason, nul_offset);
  }
  error = diagnostic;
  syslog(LOG_WARNING, "%s", diagnostic);
  return false;
}
} // namespace

uint64_t CompanionTools::monotonicMillis() {
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
}

std::string hex(const uint8_t* data, size_t size) {
  static constexpr char digits[] = "0123456789abcdef";
  std::string out; out.reserve(size * 2);
  for (size_t i = 0; i < size; ++i) { out.push_back(digits[data[i] >> 4]); out.push_back(digits[data[i] & 15]); }
  return out;
}

std::string formatRepeaterDuration(uint32_t seconds) {
  const uint32_t days = seconds / 86400;
  const uint32_t hours = (seconds / 3600) % 24;
  const uint32_t minutes = (seconds / 60) % 60;
  const uint32_t remainder = seconds % 60;
  char text[32];
  if (days)
    std::snprintf(text, sizeof(text), "%ud %02u:%02u:%02u", days, hours, minutes, remainder);
  else
    std::snprintf(text, sizeof(text), "%02u:%02u:%02u", hours, minutes, remainder);
  return text;
}

bool parseHex(const std::string& text, std::vector<uint8_t>& bytes) {
  bytes.clear();
  int high = -1;
  for (unsigned char c : text) {
    if (std::isspace(c) || c == ':' || c == '-') continue;
    int v = c >= '0' && c <= '9' ? c - '0' :
            c >= 'a' && c <= 'f' ? c - 'a' + 10 :
            c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    if (v < 0) return false;
    if (high < 0) high = v;
    else { bytes.push_back(static_cast<uint8_t>((high << 4) | v)); high = -1; }
  }
  return high < 0 && !bytes.empty();
}

bool decodeContact(const std::vector<uint8_t>& frame, Contact& contact) {
  if (frame.size() < 148 || (frame[0] != kRespContact && frame[0] != kPushNewAdvert)) return false;
  contact.frame = frame;
  contact.public_key = hex(&frame[1], 32);
  contact.type = frame[33];
  contact.path_len = frame[35];
  const size_t hash_count = contact.path_len & 63;
  const size_t hash_size = (contact.path_len >> 6) + 1;
  const size_t n = std::min<size_t>(hash_count * hash_size, 64);
  contact.path.assign(frame.begin() + 36, frame.begin() + 36 + n);
  const char* name = reinterpret_cast<const char*>(&frame[100]);
  size_t length = strnlen(name, 32);
  contact.name.assign(name, length);
  contact.last_advert_timestamp = readU32(&frame[132]);
  contact.lastmod_timestamp = readU32(&frame[144]);
  return true;
}

bool decodeSelfPublicKey(const std::vector<uint8_t>& self_info,
                         std::vector<uint8_t>& public_key) {
  public_key.clear();
  if (self_info.size() < 36 || self_info[0] != kRespSelfInfo) return false;
  public_key.assign(self_info.begin() + 4, self_info.begin() + 36);
  if (std::any_of(public_key.begin(), public_key.end(), [](uint8_t byte) { return byte != 0; })) return true;
  public_key.clear();
  return false;
}

bool decodeSelfNodeName(const std::vector<uint8_t>& self_info, std::string& node_name) {
  constexpr size_t kNodeNameOffset = 58; // RESP_CODE_SELF_INFO fixed fields through CR.
  node_name.clear();
  if (self_info.size() < kNodeNameOffset || self_info[0] != kRespSelfInfo) return false;
  const auto end = std::find(self_info.begin() + kNodeNameOffset, self_info.end(), 0);
  node_name.assign(self_info.begin() + kNodeNameOffset, end);
  return true;
}

bool CompanionTools::requestGnssStatus(std::string& error) {
  static constexpr char command[] = "gps diag";
  std::vector<uint8_t> frame{kCmdRunCliCommand};
  frame.insert(frame.end(), command, command + sizeof(command) - 1);
  return sendCommand(frame, error);
}

bool CompanionTools::setGpsEnabled(bool enabled, std::string& error) {
  const char* command = enabled ? "gps on" : "gps off";
  std::vector<uint8_t> frame{kCmdRunCliCommand};
  frame.insert(frame.end(), command, command + std::strlen(command));
  return sendCommand(frame, error);
}

bool CompanionTools::startGpsOneShot(std::string& error) {
  static constexpr char command[] = "gps once";
  std::vector<uint8_t> frame{kCmdRunCliCommand};
  frame.insert(frame.end(), command, command + sizeof(command) - 1);
  return sendCommand(frame, error);
}

bool CompanionTools::decodeGnssStatus(const std::vector<uint8_t>& frame,
                                      GnssStatus& status, std::string& error) {
  if (frame.size() < 2 || frame[0] != kRespCliReply) {
    error = "malformed GNSS status reply";
    return false;
  }
  std::string_view text(reinterpret_cast<const char*>(frame.data() + 1), frame.size() - 1);
  bool have_state = false;
  GnssStatus decoded;
  size_t offset = 0;
  while (offset < text.size()) {
    while (offset < text.size() && text[offset] == ' ') ++offset;
    const size_t end = text.find(' ', offset);
    const std::string_view token = text.substr(offset,
        end == std::string_view::npos ? text.size() - offset : end - offset);
    offset = end == std::string_view::npos ? text.size() : end + 1;
    const size_t colon = token.find(':');
    if (colon == std::string_view::npos) continue;  // Ignore CommonCLI's req: prefix/additional diagnostics.
    const std::string_view key = token.substr(0, colon);
    const std::string_view value = token.substr(colon + 1);
    if (key == "state") {
      if (value == "off") decoded.state = GnssFixState::ReceiverOff;
      else if (value == "unavailable") decoded.state = GnssFixState::ReceiverUnavailable;
      else if (value == "searching") decoded.state = GnssFixState::Searching;
      else if (value == "valid") decoded.state = GnssFixState::FixValid;
      else if (value == "stale") decoded.state = GnssFixState::FixStale;
      else { error = "unknown GNSS receiver state"; return false; }
      have_state = true;
    } else if (key == "req") {
      if (value == "0") decoded.enabled = false;
      else if (value == "1") decoded.enabled = true;
      else { error = "invalid GNSS enabled state"; return false; }
    } else if (key == "enabled") {
      if (value == "0") decoded.receiver_enabled = false;
      else if (value == "1") decoded.receiver_enabled = true;
      else { error = "invalid GNSS receiver state"; return false; }
    } else if (key == "sats") {
      int satellites = 0;
      const auto parsed = std::from_chars(value.data(), value.data() + value.size(), satellites);
      if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() ||
          satellites < 0 || satellites > 99) {
        error = "invalid GNSS satellite count";
        return false;
      }
      decoded.satellites_used = satellites;
    } else if (key == "lat" || key == "lon") {
      std::string number(value);
      char* last = nullptr;
      const double coordinate = std::strtod(number.c_str(), &last);
      if (value.empty() || last != number.c_str() + number.size() || !std::isfinite(coordinate) ||
          coordinate < (key == "lat" ? -90.0 : -180.0) ||
          coordinate > (key == "lat" ? 90.0 : 180.0)) {
        error = "invalid GNSS coordinate";
        return false;
      }
      if (key == "lat") decoded.latitude = coordinate;
      else decoded.longitude = coordinate;
    } else if (key == "age_ms") {
      uint64_t age = 0;
      const auto parsed = std::from_chars(value.data(), value.data() + value.size(), age);
      if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) {
        error = "invalid GNSS fix age";
        return false;
      }
      decoded.fix_age_ms = age;
    } else if (key == "error" && value != "none") {
      decoded.error.assign(value);
    }
  }
  if (!have_state) { error = "GNSS status reply has no state"; return false; }
  if (decoded.state == GnssFixState::FixValid || decoded.state == GnssFixState::FixStale) {
    if (!decoded.latitude || !decoded.longitude || !decoded.fix_age_ms) {
      error = "GNSS position reply is incomplete";
      return false;
    }
  }
  status = std::move(decoded);
  error.clear();
  return true;
}

EventType CompanionTools::eventType(uint8_t code) {
  switch (code) {
    case kPushNewAdvert: return EventType::NewAdvert;
    case kPushAdvert: return EventType::AdvertUpdated;
    case kPushPathUpdated: return EventType::PathUpdated;
    case kPushAck: return EventType::SendConfirmed;
    case kPushMessageWaiting: return EventType::MessageWaiting;
    case kPushStatus: return EventType::StatusResponse;
    case kPushLoginSuccess: return EventType::LoginSuccess;
    case kPushLoginFail: return EventType::LoginFail;
    case kPushBinaryResponse: return EventType::BinaryResponse;
    case kPushControlData: return EventType::ControlData;
    case kPushTrace: return EventType::TraceData;
    case kPushContactDeleted: return EventType::ContactDeleted;
    case kPushContactsFull: return EventType::ContactsFull;
    case kRespCliReply: return EventType::CliReply;
    default: return EventType::Other;
  }
}

void CompanionTools::observe(const std::vector<uint8_t>& frame) {
  if (frame.empty()) return;
  if (frame[0] == kPushNewAdvert) {
    Contact contact;
    if (decodeContact(frame, contact)) discovered_contacts_[contact.public_key] = frame;
  } else if (frame[0] == kPushAck && frame.size() >= 9) {
    uint32_t ack = readU32(&frame[1]);
    uint32_t rtt = readU32(&frame[5]);
    auto found = ack_to_message_.find(ack);
    if (found == ack_to_message_.end()) {
      if (capture_early_acks_) {
        early_acks_.push_back(ack);
        if (early_acks_.size() > 16) early_acks_.erase(early_acks_.begin());
      }
    } else {
      auto message = messages_.find(found->second);
      if (message != messages_.end()) { message->second.state = DeliveryState::Delivered; message->second.rtt_ms = rtt; }
      ack_to_message_.erase(found);
    }
  }
  // Companion command responses are consumed by their request handler, not
  // surfaced as asynchronous app events. Preserve push/event codes only.
  EventType type = eventType(frame[0]);
  if (type != EventType::Other) {
    if (events_.size() == 128) events_.pop_front();
    events_.push_back({type, frame, ++event_sequence_});
  }
}

bool CompanionTools::sendCommand(const std::vector<uint8_t>& command, std::string& error) {
  if (command.empty() || command.size() > kMaxFrame) { error = "invalid Companion command size"; return false; }
  if (!transport_.send(command.data(), command.size())) { error = "Companion transport write failed"; return false; }
  return true;
}

bool CompanionTools::initialize(std::vector<uint8_t>& self_info, std::vector<uint8_t>& device_info,
                                std::string& error, int timeout_ms) {
  // Official sequence: app identity, then negotiated Companion protocol
  // target version. The seven reserved bytes remain zero as specified.
  const std::string app_name = "MeshCore Linux";
  std::vector<uint8_t> start{kCmdAppStart, 0, 0, 0, 0, 0, 0, 0};
  start.insert(start.end(), app_name.begin(), app_name.end());
  start.push_back(0);
  if (!sendCommand(start, error) || !waitResponse(kRespSelfInfo, self_info, timeout_ms, error)) return false;
  if (!sendCommand({kCmdDeviceQuery, 14}, error) ||
      !waitResponse(kRespDeviceInfo, device_info, timeout_ms, error)) return false;
  return true;
}

bool CompanionTools::readRadioSetup(RadioSetupSettings& settings, std::string& error,
                                    int timeout_ms) {
  std::vector<uint8_t> self_info;
  std::vector<uint8_t> start{kCmdAppStart, 0, 0, 0, 0, 0, 0, 0};
  const std::string app_name = "MeshCore Linux Radio Setup";
  start.insert(start.end(), app_name.begin(), app_name.end());
  start.push_back(0);
  if (!sendCommand(start, error) || !waitResponse(kRespSelfInfo, self_info, timeout_ms, error))
    return false;
  constexpr size_t kRadioOffset = 48;
  constexpr size_t kNameOffset = 58;
  if (self_info.size() < kNameOffset) {
    error = "short Companion self-info while reading radio setup";
    return false;
  }
  RadioSetupSettings decoded;
  decoded.frequency_khz = readU32(self_info.data() + kRadioOffset);
  decoded.bandwidth_hz = readU32(self_info.data() + kRadioOffset + 4);
  decoded.spreading_factor = self_info[kRadioOffset + 8];
  decoded.coding_rate = self_info[kRadioOffset + 9];
  decoded.node_name.assign(reinterpret_cast<const char*>(self_info.data() + kNameOffset),
                           self_info.size() - kNameOffset);
  if (decoded.node_name.size() > 31) decoded.node_name.resize(31);

  std::vector<uint8_t> device_info;
  if (!sendCommand({kCmdDeviceQuery, 14}, error) ||
      !waitResponse(kRespDeviceInfo, device_info, timeout_ms, error)) return false;
  if (device_info.size() < 82) {
    error = "Companion does not expose path-hash settings";
    return false;
  }
  decoded.path_hash_mode = device_info[81];
  if (decoded.path_hash_mode > 2) {
    error = "Companion returned an invalid path-hash mode";
    return false;
  }
  if (!sendCommand({64}, error)) return false;
  std::vector<uint8_t> scope;
  if (!waitResponse(kRespDefaultFloodScope, scope, timeout_ms, error)) return false;
  if (scope.size() != 1 && scope.size() != 48) {
    error = "malformed default flood-scope response";
    return false;
  }
  if (scope.size() == 48) {
    const char* name = reinterpret_cast<const char*>(scope.data() + 1);
    decoded.flood_scope_name.assign(name, strnlen(name, 31));
    decoded.flood_scope_key.assign(scope.begin() + 32, scope.begin() + 48);
  }
  settings = std::move(decoded);
  error.clear();
  return true;
}

bool CompanionTools::setAdvertName(const std::string& name, std::string& error,
                                   int timeout_ms) {
  if (name.empty() || name.size() > 31 || name.find('\0') != std::string::npos) {
    error = "node name must contain 1..31 UTF-8 bytes";
    return false;
  }
  std::vector<uint8_t> command{8};
  command.insert(command.end(), name.begin(), name.end());
  if (!sendCommand(command, error)) return false;
  std::vector<uint8_t> response;
  return waitResponse(0, response, timeout_ms, error);
}

bool CompanionTools::setRadioParams(uint32_t frequency_khz, uint32_t bandwidth_hz,
                                    uint8_t spreading_factor, uint8_t coding_rate,
                                    std::string& error, int timeout_ms) {
  std::vector<uint8_t> command{11};
  appendU32(command, frequency_khz);
  appendU32(command, bandwidth_hz);
  command.push_back(spreading_factor);
  command.push_back(coding_rate);
  if (!sendCommand(command, error)) return false;
  std::vector<uint8_t> response;
  return waitResponse(0, response, timeout_ms, error);
}

bool CompanionTools::setPathHashMode(uint8_t mode, std::string& error, int timeout_ms) {
  if (mode > 2) { error = "path-hash size must be 1, 2, or 3 bytes"; return false; }
  if (!sendCommand({61, 0, mode}, error)) return false;
  std::vector<uint8_t> response;
  return waitResponse(0, response, timeout_ms, error);
}

bool CompanionTools::setDefaultFloodScope(const std::string& name,
                                          const std::vector<uint8_t>& key,
                                          std::string& error, int timeout_ms) {
  if (name.empty()) {
    if (!key.empty()) { error = "empty flood scope must not have a key"; return false; }
    if (!sendCommand({63}, error)) return false;
  } else {
    if (name.size() > 30 || name.find('\0') != std::string::npos || key.size() != 16) {
      error = "flood scope requires a name of at most 30 bytes and a 16-byte key";
      return false;
    }
    std::vector<uint8_t> command(48, 0);
    command[0] = 63;
    std::copy(name.begin(), name.end(), command.begin() + 1);
    std::copy(key.begin(), key.end(), command.begin() + 32);
    if (!sendCommand(command, error)) return false;
  }
  std::vector<uint8_t> response;
  return waitResponse(0, response, timeout_ms, error);
}

bool CompanionTools::sendRepeaterCliCommand(const std::vector<uint8_t>& key,
                                             const std::string& command_text,
                                             std::string& error, int timeout_ms) {
  if (key.size() != 32 || command_text.empty() || command_text.size() > 160 ||
      command_text.find('\0') != std::string::npos) {
    error = "invalid repeater CLI request";
    return false;
  }
  // TXT_TYPE_CLI_COMMAND is routed through the saved contact's path. Only
  // callers that resolved a full saved public key may use this helper.
  std::vector<uint8_t> command{2, 3, 0};
  appendU32(command, static_cast<uint32_t>(std::time(nullptr)));
  command.insert(command.end(), key.begin(), key.begin() + 6);
  command.insert(command.end(), command_text.begin(), command_text.end());
  if (!sendCommand(command, error)) return false;
  std::vector<uint8_t> response;
  return waitResponse(kRespSent, response, timeout_ms, error);
}

bool CompanionTools::waitFrame(std::vector<uint8_t>& frame, int timeout_ms, std::string& error) {
  if (transport_.receive(frame, timeout_ms)) {
    observe(frame);
    return true;
  }
  error = "timed out waiting for Companion frame";
  return false;
}

bool CompanionTools::waitResponse(uint8_t code, std::vector<uint8_t>& response, int timeout_ms,
                                  std::string& error, uint8_t* companion_error) {
  const uint64_t deadline = monotonicMillis() + timeout_ms;
  for (;;) {
    int left = static_cast<int>(deadline > monotonicMillis() ? deadline - monotonicMillis() : 0);
    if (left <= 0) { error = "timed out waiting for response 0x" + hex(&code, 1); return false; }
    std::vector<uint8_t> frame;
    if (!waitFrame(frame, left, error)) return false;
    if (frame.empty()) continue;
    if (frame[0] == code) { response = std::move(frame); return true; }
    if (frame[0] == kRespError) {
      if (companion_error && frame.size() > 1) *companion_error = frame[1];
      error = frame.size() > 1 ? "Companion error code " + std::to_string(frame[1]) : "malformed Companion error";
      return false;
    }
    // Other ordinary responses may belong to the preceding command. Pushes
    // are retained by observe() and are never mistaken for this response.
  }
}

bool CompanionTools::getContacts(std::vector<Contact>& contacts, std::string& error, int timeout_ms) {
  contacts.clear();
  if (!sendCommand({kCmdGetContacts}, error)) return false;
  std::vector<uint8_t> frame;
  if (!waitResponse(kRespContactsStart, frame, timeout_ms, error) || frame.size() < 5) {
    if (error.empty()) error = "malformed contact-list start";
    return false;
  }
  const uint32_t count = readU32(&frame[1]);
  if (static_cast<uint64_t>(count) > contacts.max_size()) {
    error = "contact count cannot be represented on this platform";
    return false;
  }
  const uint64_t timeout_interval = static_cast<uint64_t>(std::max(1, timeout_ms));
  uint64_t deadline = monotonicMillis() + timeout_interval;
  while (contacts.size() < count) {
    int left = static_cast<int>(deadline > monotonicMillis() ? deadline - monotonicMillis() : 0);
    if (!left || !waitFrame(frame, left, error)) return false;
    // BLE/TCP push events share the stream with the contact response. observe()
    // has already retained them; do not mistake an interleaved event for a
    // contact record or let it extend the response's inactivity deadline.
    if (!frame.empty() &&
        (frame[0] == kPushMessageWaiting || eventType(frame[0]) != EventType::Other))
      continue;
    if (!frame.empty() && frame[0] == kRespContactsEnd) {
      error = "Companion ended contact enumeration before the advertised count";
      return false;
    }
    Contact contact;
    if (decodeContact(frame, contact)) contacts.push_back(std::move(contact));
    else {
      error = !frame.empty() && frame[0] == kRespError
          ? "Companion rejected contact enumeration" : "malformed contact response";
      return false;
    }
    deadline = monotonicMillis() + timeout_interval; // each contact extends the sync deadline
  }
  int left = static_cast<int>(deadline > monotonicMillis() ? deadline - monotonicMillis() : 0);
  if (!left || !waitResponse(kRespContactsEnd, frame, left, error)) return false;
  return true;
}

bool CompanionTools::getChannels(uint8_t channel_slots, std::vector<Channel>& channels,
                                 std::string& error, int timeout_ms) {
  channels.clear();
  if (channel_slots > 40) { error = "invalid channel slot count"; return false; }
  const uint64_t deadline = monotonicMillis() + timeout_ms;
  for (uint8_t index = 0; index < channel_slots; ++index) {
    if (!sendCommand({kCmdGetChannel, index}, error)) return false;
    std::vector<uint8_t> frame;
    int left = static_cast<int>(deadline > monotonicMillis() ? deadline - monotonicMillis() : 0);
    if (left <= 0) { error = "timed out enumerating channels"; return false; }
    if (!waitResponse(18, frame, left, error)) {
      // Unconfigured channel slots are reported using the official NOT_FOUND
      // error. They are holes in the indexed channel table, not a failed list.
      if (error == "Companion error code 2") { error.clear(); continue; }
      return false;
    }
    if (frame.size() < 50 || frame[1] != index) {
      error = "malformed channel-info response";
      return false;
    }
    Channel channel;
    channel.index = index;
    const char* name = reinterpret_cast<const char*>(&frame[2]);
    channel.name.assign(name, strnlen(name, 32));
    channel.secret.assign(frame.begin() + 34, frame.begin() + 50);
    const bool empty_secret = std::all_of(channel.secret.begin(), channel.secret.end(),
        [](uint8_t byte) { return byte == 0; });
    // GET_CHANNEL returns valid slot records even for unused entries on some
    // Companion builds. Keep real channels regardless of message history, but
    // hide only the protocol's empty-name, all-zero-key slot marker.
    if (channel.name.empty() && empty_secret) continue;
    channels.push_back(std::move(channel));
  }
  return true;
}

bool CompanionTools::setChannel(uint8_t channel_index, const std::string& name,
                                const std::vector<uint8_t>& secret,
                                std::string& error, int timeout_ms) {
  // CMD_SET_CHANNEL (0x20) in Companion v1.18 carries a 32-byte NUL-padded
  // name and exactly one 16-byte secret. Reserve one byte for terminator.
  if (name.size() > 31 || secret.size() != 16 || name.find('\0') != std::string::npos) {
    error = "invalid channel name or key";
    return false;
  }
  std::vector<uint8_t> command(2 + 32 + 16, 0);
  command[0] = kCmdSetChannel;
  command[1] = channel_index;
  std::copy(name.begin(), name.end(), command.begin() + 2);
  std::copy(secret.begin(), secret.end(), command.begin() + 34);
  if (!sendCommand(command, error)) return false;
  std::vector<uint8_t> response;
  return waitResponse(0, response, timeout_ms, error);
}

bool CompanionTools::sendChannelMessage(uint8_t channel_index, const std::string& text,
                                        uint32_t timestamp, std::string& error,
                                        int timeout_ms) {
  if (text.empty() || text.size() > kMaxFrame - 7) {
    error = "channel message must contain 1..505 bytes";
    return false;
  }
  std::vector<uint8_t> command{kCmdSendChannelText, 0, channel_index};
  appendU32(command, timestamp);
  command.insert(command.end(), text.begin(), text.end());
  if (!sendCommand(command, error)) return false;
  std::vector<uint8_t> response;
  return waitResponse(0, response, timeout_ms, error);
}

bool CompanionTools::sendSelfAdvert(bool flood, std::string& error, int timeout_ms) {
  // MeshCore Companion v1.18.0 interprets argument 1 as Scoped Flood using
  // the configured default scope; argument 0 uses sendZeroHop(). RESP_CODE_OK
  // confirms command acceptance, not over-the-air delivery.
  if (!sendCommand({kCmdSendSelfAdvert, static_cast<uint8_t>(flood ? 1 : 0)}, error))
    return false;
  std::vector<uint8_t> response;
  return waitResponse(0, response, timeout_ms, error);
}

bool CompanionTools::sendSelfAdvertWithLocation(
    bool flood, const std::optional<std::pair<double, double>>& location,
    std::string& error, int timeout_ms) {
  std::vector<uint8_t> command{kCmdSendSelfAdvert,
      static_cast<uint8_t>(flood ? 1 : 0), kSelfAdvertLocationExtension,
      static_cast<uint8_t>(location.has_value() ? 1 : 0)};
  if (location) {
    const auto [latitude, longitude] = *location;
    if (!std::isfinite(latitude) || !std::isfinite(longitude) ||
        latitude < -90.0 || latitude > 90.0 ||
        longitude < -180.0 || longitude > 180.0) {
      error = "invalid Advert coordinates";
      return false;
    }
    const int32_t lat = static_cast<int32_t>(latitude * 1000000.0);
    const int32_t lon = static_cast<int32_t>(longitude * 1000000.0);
    appendU32(command, static_cast<uint32_t>(lat));
    appendU32(command, static_cast<uint32_t>(lon));
  }
  if (!sendCommand(command, error)) return false;
  std::vector<uint8_t> response;
  return waitResponse(0, response, timeout_ms, error);
}

bool CompanionTools::syncNextMessage(IncomingMessage& message, bool& available,
                                     std::string& error, int timeout_ms) {
  available = false;
  if (!sendCommand({kCmdSyncNextMessage}, error)) return false;
  const uint64_t deadline = monotonicMillis() + timeout_ms;
  std::vector<uint8_t> frame;
  for (;;) {
    int left = static_cast<int>(deadline > monotonicMillis() ? deadline - monotonicMillis() : 0);
    if (left <= 0 || !waitFrame(frame, left, error)) {
      if (error.empty()) error = "timed out waiting for queued message";
      return false;
    }
    if (frame.empty()) continue;
    if (frame[0] == 0) { error = "unexpected OK response while reading message queue"; return false; }
    if (frame[0] == 1) {
      error = frame.size() > 1 ? "Companion error code " + std::to_string(frame[1]) : "malformed Companion error";
      return false;
    }
    // Push events can be interleaved with a queue response. observe() has
    // already retained them; keep reading for this command's response.
    if (frame[0] == kPushMessageWaiting || eventType(frame[0]) != EventType::Other) continue;
    break;
  }
  message = {};
  message.frame = frame;
  const uint8_t code = frame[0];
  size_t text_offset = 0;
  if (code == 10) return true;
  if (code == 17 || code == 8) {
    message.channel = true;
    if (code == 17) {
      if (frame.size() < 11) { error = "malformed v3 channel message"; return false; }
      message.snr_quarters = static_cast<int8_t>(frame[1]);
      message.channel_index = frame[4];
      message.path_len = frame[5];
      message.text_type = frame[6];
      message.timestamp = readU32(&frame[7]);
      text_offset = 11;
    } else {
      if (frame.size() < 8) { error = "malformed channel message"; return false; }
      message.channel_index = frame[1];
      message.path_len = frame[2];
      message.text_type = frame[3];
      message.timestamp = readU32(&frame[4]);
      text_offset = 8;
    }
  } else if (code == 16 || code == 7) {
    if (code == 16) {
      if (frame.size() < 16) { error = "malformed v3 direct message"; return false; }
      message.snr_quarters = static_cast<int8_t>(frame[1]);
      message.sender_prefix.assign(frame.begin() + 4, frame.begin() + 10);
      message.path_len = frame[10];
      message.text_type = frame[11];
      message.timestamp = readU32(&frame[12]);
      text_offset = 16;
    } else {
      if (frame.size() < 13) { error = "malformed direct message"; return false; }
      message.sender_prefix.assign(frame.begin() + 1, frame.begin() + 7);
      message.path_len = frame[7];
      message.text_type = frame[8];
      message.timestamp = readU32(&frame[9]);
      text_offset = 13;
    }
  } else {
    error = "unexpected Companion message-queue response code " + std::to_string(code);
    return false;
  }
  if (text_offset > frame.size()) { error = "malformed queued message length"; return false; }
  message.text.assign(reinterpret_cast<const char*>(&frame[text_offset]), frame.size() - text_offset);
  available = true;
  return true;
}

bool CompanionTools::ping(const std::vector<uint8_t>& key, std::vector<uint8_t>& response,
                          std::string& error, int timeout_ms) {
  if (key.size() != 32) { error = "ping requires a 32-byte public key"; return false; }
  std::vector<uint8_t> command{kCmdStatus}; command.insert(command.end(), key.begin(), key.end());
  if (!sendCommand(command, error)) return false;
  std::vector<uint8_t> sent;
  if (!waitResponse(kRespSent, sent, timeout_ms, error) || sent.size() < 10) {
    if (error.empty()) error = "malformed status-request response";
    return false;
  }
  uint32_t estimated = readU32(&sent[6]);
  uint64_t deadline = monotonicMillis() + std::max<uint32_t>(estimated, 1000);
  for (;;) {
    uint64_t now = monotonicMillis();
    if (now >= deadline) { error = "status request timed out; no response received"; return false; }
    std::vector<uint8_t> frame;
    if (!waitFrame(frame, static_cast<int>(deadline - now), error)) {
      error = "status request timed out; no response received"; return false;
    }
    if (frame.size() >= 8 && frame[0] == kPushStatus && std::equal(key.begin(), key.begin() + 6, frame.begin() + 2)) {
      response = std::move(frame); return true;
    }
  }
}

bool CompanionTools::beginStatusRequest(const std::vector<uint8_t>& key,
                                        uint32_t& estimated_timeout_ms,
                                        std::string& error, int timeout_ms) {
  estimated_timeout_ms = 0;
  if (key.size() != 32) { error = "status request requires a 32-byte public key"; return false; }
  std::vector<uint8_t> command{kCmdStatus};
  command.insert(command.end(), key.begin(), key.end());
  if (!sendCommand(command, error)) return false;
  std::vector<uint8_t> sent;
  if (!waitResponse(kRespSent, sent, timeout_ms, error) || sent.size() < 10) {
    if (error.empty()) error = "malformed status-request response";
    return false;
  }
  estimated_timeout_ms = readU32(&sent[6]);
  return true;
}

bool CompanionTools::decodeRepeaterStatus(const std::vector<uint8_t>& frame,
                                          RepeaterStatus& status,
                                          std::string& error) {
  constexpr size_t header_size = 8; // 0x87, reserved, six-byte public-key prefix
  constexpr size_t base_size = 48;  // RepeaterStats through flood duplicate count
  if (frame.size() < header_size || frame[0] != kPushStatus) {
    error = "invalid status response header";
    return false;
  }
  const size_t size = frame.size() - header_size;
  if (size < base_size) {
    error = "short repeater status payload";
    return false;
  }
  const uint8_t* p = frame.data() + header_size;
  status = {};
  status.battery_mv = readU16(p + 0);
  status.tx_queue_length = readU16(p + 2);
  status.noise_floor_dbm = readI16(p + 4);
  status.last_rssi_dbm = readI16(p + 6);
  status.packets_received = readU32(p + 8);
  status.packets_sent = readU32(p + 12);
  status.tx_airtime_secs = readU32(p + 16);
  status.uptime_secs = readU32(p + 20);
  status.flood_sent = readU32(p + 24);
  status.direct_sent = readU32(p + 28);
  status.flood_received = readU32(p + 32);
  status.direct_received = readU32(p + 36);
  status.error_flags = readU16(p + 40);
  status.last_snr_quarters = readI16(p + 42);
  status.direct_duplicates = readU16(p + 44);
  status.flood_duplicates = readU16(p + 46);
  if (size >= 52) status.rx_airtime_secs = readU32(p + 48);
  if (size >= 56) status.receive_errors = readU32(p + 52);
  error.clear();
  return true;
}

bool CompanionTools::beginNeighboursRequest(const std::vector<uint8_t>& key, uint16_t offset,
                                            NeighboursRequestResult& result,
                                            std::string& error, int timeout_ms) {
  result = {};
  if (key.size() != 32) {
    error = "neighbours request requires a 32-byte public key";
    return false;
  }

  // REQ_TYPE_GET_NEIGHBOURS v0. Request newest first with six-byte public-key
  // identifiers. The repeater's 130-byte results buffer limits each reply to
  // eleven entries (11 * (6 key bytes + 4 seconds + 1 SNR byte)).
  std::vector<uint8_t> request{kCmdSendBinaryReq};
  request.insert(request.end(), key.begin(), key.end());
  request.insert(request.end(), {0x06, 0x00, 0xff,
      static_cast<uint8_t>(offset), static_cast<uint8_t>(offset >> 8),
      0x00, 0x06});
  std::random_device random;
  for (int i = 0; i < 4; ++i) request.push_back(static_cast<uint8_t>(random()));
  if (!sendCommand(request, error)) return false;

  std::vector<uint8_t> sent;
  if (!waitResponse(kRespSent, sent, timeout_ms, error) || sent.size() < 10) {
    if (error.empty()) error = "malformed neighbours-request response";
    return false;
  }
  result.flooded = sent[1] != 0;
  result.tag = readU32(&sent[2]);
  result.timeout_ms = readU32(&sent[6]);
  return true;
}

bool CompanionTools::sendRepeaterDiscoveryRequest(uint32_t& tag, std::string& error,
                                                  int timeout_ms,
                                                  bool include_full_public_key) {
  // Official Companion v8+ zero-hop control-data command. The control payload
  // is NODE_DISCOVER_REQ, repeater type filter, and correlation tag. Bit zero
  // requests prefix-only responses; the Radio setup wizard needs the full key.
  std::random_device random;
  tag = 0;
  while (tag == 0) {
    for (int i = 0; i < 4; ++i) tag |= static_cast<uint32_t>(random() & 0xff) << (i * 8);
  }
  std::vector<uint8_t> command{kCmdSendControlData,
                               static_cast<uint8_t>(include_full_public_key ? 0x80 : 0x81),
                               0x04}; // repeater type bit (ADV_TYPE_REPEATER=2)
  appendU32(command, tag);
  if (!sendCommand(command, error)) return false;
  std::vector<uint8_t> response;
  return waitResponse(0, response, timeout_ms, error);
}

bool CompanionTools::sendAnonymousRegionsRequest(const std::vector<uint8_t>& public_key,
                                                  uint32_t& tag,
                                                  uint32_t& estimated_timeout_ms,
                                                  std::string& error, int timeout_ms) {
  if (public_key.size() != 32) {
    error = "anonymous regions request requires a 32-byte public key";
    return false;
  }
  // Official CMD_SEND_ANON_REQ: full destination public key followed by
  // ANON_REQ_TYPE_REGIONS (0x01) and an empty received path for direct reply.
  std::vector<uint8_t> command{kCmdSendAnonReq};
  command.insert(command.end(), public_key.begin(), public_key.end());
  command.push_back(0x01);
  command.push_back(0x00);
  if (!sendCommand(command, error)) return false;
  std::vector<uint8_t> response;
  if (!waitResponse(kRespSent, response, timeout_ms, error) || response.size() < 10) {
    if (error.empty()) error = "malformed anonymous regions send response";
    return false;
  }
  tag = readU32(&response[2]);
  estimated_timeout_ms = readU32(&response[6]);
  error.clear();
  return true;
}

bool CompanionTools::decodeAnonymousRegionsReply(const std::vector<uint8_t>& frame,
                                                  uint32_t expected_tag,
                                                  AnonymousRegionsReply& reply,
                                                  std::string& error) {
  // PUSH_CODE_BINARY_RESPONSE: code, reserved, request tag, responder time,
  // then comma-separated region names. MeshCore's AES block encryption zero
  // pads the plaintext, and the decrypted length retains that padding, so
  // strip terminal NUL padding before parsing the region list.
  constexpr size_t header_size = 10;
  if (frame.size() < header_size)
    return rejectAnonymousRegionsReply(frame.size(), "short_header", error);
  if (frame[0] != kPushBinaryResponse)
    return rejectAnonymousRegionsReply(frame.size(), "unexpected_code", error);
  if (readU32(&frame[2]) != expected_tag)
    return rejectAnonymousRegionsReply(frame.size(), "request_tag_mismatch", error);
  AnonymousRegionsReply decoded;
  decoded.responder_time = readU32(&frame[6]);
  std::string_view names(reinterpret_cast<const char*>(frame.data() + header_size),
                         frame.size() - header_size);
  while (!names.empty() && names.back() == '\0') names.remove_suffix(1);
  size_t offset = 0;
  while (offset < names.size()) {
    const size_t end = names.find(',', offset);
    const std::string_view raw_name = names.substr(offset, end == std::string_view::npos
        ? names.size() - offset : end - offset);
    const size_t nul_in_name = raw_name.find('\0');
    if (nul_in_name != std::string_view::npos) {
      const size_t nul_offset = header_size + offset + nul_in_name;
      return rejectAnonymousRegionsReply(frame.size(), "embedded_nul", error, nul_offset);
    }
    std::string name(raw_name);
    while (!name.empty() && std::isspace(static_cast<unsigned char>(name.front()))) name.erase(name.begin());
    while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back()))) name.pop_back();
    if (!name.empty()) decoded.names.push_back(std::move(name));
    if (end == std::string_view::npos) break;
    offset = end + 1;
  }
  reply = std::move(decoded);
  error.clear();
  return true;
}

bool CompanionTools::decodeRepeaterDiscoveryReply(const std::vector<uint8_t>& frame,
                                                  uint32_t expected_tag,
                                                  RepeaterDiscoveryReply& reply) {
  // PUSH_CODE_CONTROL_DATA: code, received-SNR(qdB), RSSI(dBm), path length,
  // then the NODE_DISCOVER_RESP control payload.
  constexpr size_t transport_header_size = 4;
  constexpr size_t reply_header_size = 14;
  if (frame.size() < transport_header_size + reply_header_size ||
      frame[0] != kPushControlData) return false;
  const uint8_t* payload = frame.data() + transport_header_size;
  if ((payload[0] & 0xf0) != 0x90 || (payload[0] & 0x0f) != 2) return false;
  if (readU32(payload + 2) != expected_tag) return false;
  RepeaterDiscoveryReply decoded;
  decoded.contact_type = payload[0] & 0x0f;
  decoded.responder_snr_quarters = static_cast<int8_t>(payload[1]);
  decoded.received_snr_quarters = static_cast<int8_t>(frame[1]);
  decoded.rssi_dbm = static_cast<int8_t>(frame[2]);
  decoded.path_len = frame[3];
  decoded.public_key_prefix.assign(payload + 6, payload + 14);
  if (frame.size() >= transport_header_size + 6 + 32)
    decoded.public_key.assign(payload + 6, payload + 6 + 32);
  reply = std::move(decoded);
  return true;
}

bool CompanionTools::decodeRepeaterNeighbours(const std::vector<uint8_t>& frame,
                                              RepeaterNeighboursPage& page,
                                              std::string& error) {
  constexpr size_t header_size = 10; // 0x8c, reserved, request tag, total, returned
  constexpr size_t identifier_size = 6;
  constexpr size_t entry_size = identifier_size + 4 + 1;
  if (frame.size() < header_size) {
    error = "malformed neighbours response header: got " + std::to_string(frame.size()) +
        " bytes, expected at least " + std::to_string(header_size);
    return false;
  }
  if (frame[0] != kPushBinaryResponse) {
    error = "unexpected neighbours response code";
    return false;
  }
  const uint16_t total = readU16(frame.data() + 6);
  const uint16_t count = readU16(frame.data() + 8);
  const size_t actual_payload_size = frame.size() - header_size;
  const size_t expected_payload_size = static_cast<size_t>(count) * entry_size;
  // The repeater plaintext includes a 4-byte response tag followed by the
  // 4-byte total/count fields and the neighbour records. AES decrypt returns
  // that plaintext rounded to a 16-byte boundary; the Companion's 0x8c wrapper
  // removes the inner tag, leaving only zero alignment bytes after the records.
  const size_t plaintext_size = 8 + expected_payload_size;
  const size_t aes_padding_size = (16 - (plaintext_size % 16)) % 16;
  const bool exact_records = actual_payload_size == expected_payload_size;
  const bool aligned_records = aes_padding_size > 0 &&
      actual_payload_size == expected_payload_size + aes_padding_size;
  const bool zero_padding = aligned_records &&
      std::all_of(frame.begin() + header_size + expected_payload_size, frame.end(),
                  [](uint8_t byte) { return byte == 0; });
  if (!exact_records && !zero_padding) {
    error = "malformed neighbours response length: got " +
        std::to_string(actual_payload_size) + " payload bytes, expected " +
        std::to_string(expected_payload_size) + " record bytes" +
        (aes_padding_size ? " or " + std::to_string(expected_payload_size + aes_padding_size) +
                                " bytes including AES alignment" : std::string()) +
        " for " + std::to_string(count) + " entries";
    return false;
  }
  RepeaterNeighboursPage decoded;
  decoded.request_tag = readU32(frame.data() + 2);
  decoded.total_count = total;
  size_t offset = header_size;
  decoded.entries.reserve(count);
  for (uint16_t i = 0; i < count; ++i) {
    RepeaterNeighbour entry;
    entry.identifier.assign(frame.begin() + offset, frame.begin() + offset + identifier_size);
    offset += identifier_size;
    entry.seconds_since_heard = readU32(frame.data() + offset);
    offset += 4;
    const uint8_t encoded_snr = frame[offset++];
    entry.snr_quarters = static_cast<int8_t>(encoded_snr < 0x80
        ? encoded_snr : static_cast<int16_t>(encoded_snr) - 0x100);
    decoded.entries.push_back(std::move(entry));
  }
  page = std::move(decoded);
  error.clear();
  return true;
}

bool CompanionTools::getAdvertPath(const std::vector<uint8_t>& key, std::vector<uint8_t>& response,
                                   std::string& error, int timeout_ms) {
  if (key.size() != 32) { error = "route lookup requires a 32-byte public key"; return false; }
  std::vector<uint8_t> command{kCmdAdvertPath, 0}; command.insert(command.end(), key.begin(), key.end());
  if (!sendCommand(command, error)) return false;
  return waitResponse(kRespAdvertPath, response, timeout_ms, error);
}

AdvertPathLookup CompanionTools::getSavedAdvertPath(const std::vector<uint8_t>& key,
                                                     SavedAdvertPath& path,
                                                     std::string& error,
                                                     int timeout_ms) {
  path = {};
  if (key.size() != 32) {
    error = "route lookup requires a 32-byte public key";
    return AdvertPathLookup::Error;
  }
  std::vector<uint8_t> command{kCmdAdvertPath, 0};
  command.insert(command.end(), key.begin(), key.end());
  if (!sendCommand(command, error)) return AdvertPathLookup::Error;

  std::vector<uint8_t> frame;
  uint8_t companion_error = 0;
  if (!waitResponse(kRespAdvertPath, frame, timeout_ms, error, &companion_error)) {
    if (companion_error == 2) {  // official ERR_CODE_NOT_FOUND
      error.clear();
      return AdvertPathLookup::NotFound;
    }
    return AdvertPathLookup::Error;
  }
  if (frame.size() < 6 || frame[0] != kRespAdvertPath) {
    error = "malformed saved Advert route response";
    return AdvertPathLookup::Error;
  }

  const uint8_t encoded_len = frame[5];
  const size_t hop_count = encoded_len & 0x3f;
  const size_t hop_width = (encoded_len >> 6) + 1;
  const size_t path_bytes = hop_count * hop_width;
  if (hop_width > 3 || path_bytes > 64 || frame.size() != 6 + path_bytes) {
    error = "invalid saved Advert route path encoding";
    return AdvertPathLookup::Error;
  }
  path.received_timestamp = readU32(frame.data() + 1);
  path.encoded_path_len = encoded_len;
  path.hop_id_width = static_cast<uint8_t>(hop_width);
  path.hop_ids.reserve(hop_count);
  size_t offset = 6;
  for (size_t i = 0; i < hop_count; ++i) {
    path.hop_ids.emplace_back(frame.begin() + offset, frame.begin() + offset + hop_width);
    offset += hop_width;
  }
  return AdvertPathLookup::Found;
}

bool CompanionTools::sendLogin(const std::vector<uint8_t>& key, const std::string& password,
                               LoginRequestResult& result, std::string& error, int timeout_ms) {
  result = {};
  if (key.size() != 32 || password.size() > 15 || password.find('\0') != std::string::npos) {
    error = "login requires a 32-byte key and a password of at most 15 bytes";
    return false;
  }
  std::vector<uint8_t> command{kCmdSendLogin};
  command.insert(command.end(), key.begin(), key.end());
  command.insert(command.end(), password.begin(), password.end());
  command.push_back(0);
  if (!sendCommand(command, error)) return false;
  std::vector<uint8_t> frame;
  if (!waitResponse(kRespSent, frame, timeout_ms, error) || frame.size() < 10) {
    if (error.empty()) error = "malformed login command response";
    return false;
  }
  result.flooded = frame[1] != 0;
  result.runtime_tag = readU32(frame.data() + 2);
  result.timeout_ms = readU32(frame.data() + 6);
  return true;
}

bool CompanionTools::resetContactPath(const std::vector<uint8_t>& key, std::string& error,
                                      int timeout_ms) {
  if (key.size() != 32) { error = "path reset requires a 32-byte public key"; return false; }
  std::vector<uint8_t> command{kCmdResetPath};
  command.insert(command.end(), key.begin(), key.end());
  if (!sendCommand(command, error)) return false;
  std::vector<uint8_t> frame;
  return waitResponse(0, frame, timeout_ms, error);
}

bool CompanionTools::tracePath(const Contact& contact, std::vector<uint8_t>& response,
                               std::string& error, int timeout_ms) {
  if (contact.path.empty()) { error = "contact has no usable saved route; use read-only route lookup instead"; return false; }
  uint32_t tag = static_cast<uint32_t>(monotonicMillis());
  std::vector<uint8_t> command{kCmdTrace}; appendU32(command, tag); appendU32(command, 0);
  command.push_back(static_cast<uint8_t>(contact.path_len >> 6));
  command.insert(command.end(), contact.path.begin(), contact.path.end());
  if (!sendCommand(command, error)) return false;
  std::vector<uint8_t> sent;
  if (!waitResponse(kRespSent, sent, timeout_ms, error) || sent.size() < 10) return false;
  uint32_t wait_ms = std::max<uint32_t>(readU32(&sent[6]), 1000);
  uint64_t deadline = monotonicMillis() + wait_ms;
  while (monotonicMillis() < deadline) {
    std::vector<uint8_t> frame;
    int left = static_cast<int>(deadline - monotonicMillis());
    if (!waitFrame(frame, left, error)) break;
    if (frame.size() >= 12 && frame[0] == kPushTrace && readU32(&frame[4]) == tag) {
      response = std::move(frame); return true;
    }
  }
  error = "route trace timed out; route was not confirmed";
  return false;
}

bool CompanionTools::submitDirectMessage(const std::vector<uint8_t>& key, const std::string& text,
                                         uint32_t timestamp, MessageDiagnostic& diagnostic,
                                         std::string& error, int timeout_ms) {
  if (key.size() != 32 || text.empty() || text.size() > kMaxFrame - 14) {
    error = "message requires a 32-byte public key and 1..498 bytes of text"; return false;
  }
  std::vector<uint8_t> command{kCmdSendText, 0, 0}; appendU32(command, timestamp);
  command.insert(command.end(), key.begin(), key.begin() + 6);
  command.insert(command.end(), text.begin(), text.end());
  if (!sendCommand(command, error)) return false;
  std::vector<uint8_t> sent;
  capture_early_acks_ = true;
  bool got_response = waitResponse(kRespSent, sent, timeout_ms, error);
  capture_early_acks_ = false;
  if (!got_response || sent.size() < 10) {
    if (error.empty()) error = "malformed direct-message response";
    return false;
  }
  diagnostic = {};
  diagnostic.id = next_message_id_++;
  diagnostic.ack_code = readU32(&sent[2]);
  diagnostic.timeout_ms = readU32(&sent[6]);
  diagnostic.deadline_ms = monotonicMillis() + diagnostic.timeout_ms;
  diagnostic.state = diagnostic.ack_code ? DeliveryState::AwaitingAck : DeliveryState::Unconfirmed;
  messages_[diagnostic.id] = diagnostic;
  while (messages_.size() > 128) {
    auto oldest = messages_.begin();
    if (oldest->second.ack_code) ack_to_message_.erase(oldest->second.ack_code);
    messages_.erase(oldest);
  }
  if (diagnostic.ack_code) {
    ack_to_message_[diagnostic.ack_code] = diagnostic.id;
    auto early = std::find(early_acks_.begin(), early_acks_.end(), diagnostic.ack_code);
    if (early != early_acks_.end()) {
      messages_[diagnostic.id].state = DeliveryState::Delivered;
      early_acks_.erase(early);
      ack_to_message_.erase(diagnostic.ack_code);
    }
  }
  diagnostic = messages_[diagnostic.id];
  return true; // command was accepted; waitForMessage resolves delivery confirmation
}

bool CompanionTools::waitForMessage(uint64_t message_id, MessageDiagnostic& diagnostic, std::string& error) {
  auto found = messages_.find(message_id);
  if (found == messages_.end()) { error = "unknown outgoing message id"; return false; }
  uint64_t deadline = found->second.deadline_ms;
  while (found->second.state == DeliveryState::AwaitingAck && monotonicMillis() < deadline) {
    std::vector<uint8_t> frame;
    int left = static_cast<int>(deadline - monotonicMillis());
    if (!waitFrame(frame, left, error)) {
      found->second.state = DeliveryState::Unconfirmed;
      ack_to_message_.erase(found->second.ack_code);
      error = "ACK timeout; delivery remains unconfirmed";
      break;
    }
  }
  expireMessages(monotonicMillis());
  diagnostic = found->second;
  if (diagnostic.state == DeliveryState::Unconfirmed && error.empty())
    error = "ACK timeout; delivery remains unconfirmed";
  return diagnostic.state == DeliveryState::Delivered;
}

bool CompanionTools::nextEvent(Event& event, int timeout_ms) {
  if (!events_.empty()) { event = std::move(events_.front()); events_.pop_front(); return true; }
  std::vector<uint8_t> frame; std::string error;
  if (!waitFrame(frame, timeout_ms, error)) return false;
  if (events_.empty()) return false;
  event = std::move(events_.front()); events_.pop_front(); return true;
}

bool CompanionTools::acceptDiscovered(const std::string& key_hex, std::string& error, int timeout_ms) {
  auto found = discovered_contacts_.find(key_hex);
  if (found == discovered_contacts_.end()) { error = "contact is not pending in this app session"; return false; }
  std::vector<uint8_t> command = found->second;
  command[0] = kCmdAddContact;
  if (!sendCommand(command, error)) return false;
  std::vector<uint8_t> response;
  if (!waitResponse(0, response, timeout_ms, error)) return false;
  discovered_contacts_.erase(found);
  return true;
}

std::vector<Contact> CompanionTools::pendingContacts() const {
  std::vector<Contact> result;
  for (const auto& item : discovered_contacts_) {
    Contact contact;
    if (decodeContact(item.second, contact)) result.push_back(std::move(contact));
  }
  return result;
}

void CompanionTools::resetSession() {
  events_.clear();
  messages_.clear();
  ack_to_message_.clear();
  early_acks_.clear();
  discovered_contacts_.clear();
  capture_early_acks_ = false;
}

void CompanionTools::expireMessages(uint64_t now_ms) {
  for (auto& entry : messages_) {
    auto& message = entry.second;
    if (message.state == DeliveryState::AwaitingAck && now_ms >= message.deadline_ms) {
      message.state = DeliveryState::Unconfirmed;
      // Retain the correlation briefly: a late but valid ACK must still
      // upgrade this message from unconfirmed to delivered when observed.
    }
  }
}

TcpFrameTransport::TcpFrameTransport() = default;
TcpFrameTransport::~TcpFrameTransport() { close(); }
void TcpFrameTransport::close() { if (fd_ >= 0) ::close(fd_); fd_ = -1; }

bool TcpFrameTransport::checkConnection() {
  if (fd_ < 0) return false;
  uint8_t byte;
  const ssize_t result = recv(fd_, &byte, 1, MSG_PEEK | MSG_DONTWAIT);
  if (result == 0 || (result < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
    close();
    return false;
  }
  return true;
}

bool TcpFrameTransport::connect(const std::string& host, uint16_t port, std::string& error) {
  close();
  addrinfo hints{}; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
  addrinfo* result = nullptr;
  const std::string service = std::to_string(port);
  int rc = getaddrinfo(host.c_str(), service.c_str(), &hints, &result);
  if (rc != 0) { error = gai_strerror(rc); return false; }
  for (addrinfo* ai = result; ai; ai = ai->ai_next) {
    int candidate = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (candidate < 0) continue;
    if (::connect(candidate, ai->ai_addr, ai->ai_addrlen) == 0) { fd_ = candidate; break; }
    ::close(candidate);
  }
  freeaddrinfo(result);
  if (fd_ < 0) { error = std::string("TCP connection failed: ") + strerror(errno); return false; }
  return true;
}

bool TcpFrameTransport::send(const uint8_t* data, size_t size) {
  if (fd_ < 0 || !data || size == 0 || size > kMaxFrame) return false;
  std::vector<uint8_t> wire{ '<', static_cast<uint8_t>(size), static_cast<uint8_t>(size >> 8) };
  wire.insert(wire.end(), data, data + size);
  size_t sent = 0;
  while (sent < wire.size()) {
    ssize_t n = ::send(fd_, wire.data() + sent, wire.size() - sent, MSG_NOSIGNAL);
    if (n > 0) { sent += static_cast<size_t>(n); continue; }
    if (n < 0 && errno == EINTR) continue;
    return false;
  }
  return true;
}

bool TcpFrameTransport::receive(std::vector<uint8_t>& frame, int timeout_ms) {
  frame.clear();
  uint8_t header[3];
  if (fd_ < 0 || !readExact(fd_, header, sizeof(header), timeout_ms) || header[0] != '>') return false;
  size_t size = static_cast<size_t>(header[1]) | (static_cast<size_t>(header[2]) << 8);
  if (!size || size > kMaxFrame) return false;
  frame.resize(size);
  return readExact(fd_, frame.data(), size, timeout_ms);
}

} // namespace meshcore_linux
