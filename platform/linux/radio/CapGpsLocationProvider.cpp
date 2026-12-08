#include "CapGpsLocationProvider.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string_view>
#include <termios.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <vector>

namespace platform_linux::radio {
namespace {

// Some glibc sysroots expose the POSIX numeric B115200 value, while the
// runtime cfset*speed implementation still expects the Linux termios baud
// encoding. Prefer glibc's encoded value when available; passing the public
// numeric value can fail and silently leave the inherited tty speed intact.
#if defined(__B115200)
constexpr speed_t kNmeaBaud = __B115200;
#else
constexpr speed_t kNmeaBaud = B115200;
#endif

std::vector<std::string_view> fields(std::string_view sentence) {
  std::vector<std::string_view> result;
  size_t start = 0;
  for (;;) {
    const size_t comma = sentence.find(',', start);
    result.push_back(sentence.substr(start, comma == std::string_view::npos
                                                ? comma : comma - start));
    if (comma == std::string_view::npos) break;
    start = comma + 1;
  }
  return result;
}

bool parseUnsigned(std::string_view text, int& value) {
  if (text.empty()) return false;
  int parsed = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
    if (parsed > 1000000) return false;
    parsed = parsed * 10 + (c - '0');
  }
  value = parsed;
  return true;
}

bool parseCoordinate(std::string_view value, std::string_view hemisphere,
                     bool latitude, long& result_e6) {
  if (value.empty() || hemisphere.size() != 1) return false;
  std::string text(value);
  char* end = nullptr;
  const double nmea = std::strtod(text.c_str(), &end);
  if (end == text.c_str() || *end != '\0' || !std::isfinite(nmea) || nmea < 0) return false;
  const int degrees = static_cast<int>(nmea / 100.0);
  const double minutes = nmea - (degrees * 100.0);
  const double max_degrees = latitude ? 90.0 : 180.0;
  if (minutes >= 60.0 || degrees > max_degrees ||
      (degrees == max_degrees && minutes != 0.0)) return false;
  double decimal = degrees + minutes / 60.0;
  const char dir = hemisphere[0];
  if ((latitude && dir != 'N' && dir != 'S') ||
      (!latitude && dir != 'E' && dir != 'W')) return false;
  if (dir == 'S' || dir == 'W') decimal = -decimal;
  result_e6 = std::lround(decimal * 1000000.0);
  return true;
}

bool verifyChecksum(std::string_view line, std::string_view& payload) {
  if (line.size() < 7 || line.front() != '$') return false;
  const size_t star = line.rfind('*');
  if (star == std::string_view::npos || star + 3 != line.size()) return false;
  unsigned int expected = 0;
  for (size_t i = star + 1; i < line.size(); ++i) {
    const char c = line[i];
    const int digit = c >= '0' && c <= '9' ? c - '0' :
                      c >= 'A' && c <= 'F' ? c - 'A' + 10 :
                      c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    if (digit < 0) return false;
    expected = (expected << 4) | static_cast<unsigned int>(digit);
  }
  unsigned char actual = 0;
  for (size_t i = 1; i < star; ++i) actual ^= static_cast<unsigned char>(line[i]);
  if (actual != expected) return false;
  payload = line.substr(1, star - 1);
  return true;
}

bool parseUtc(std::string_view time_field, std::string_view date_field, long& epoch) {
  if (time_field.size() < 6 || date_field.size() != 6) return false;
  int hour = 0, minute = 0, day = 0, month = 0, year = 0;
  if (!parseUnsigned(time_field.substr(0, 2), hour) ||
      !parseUnsigned(time_field.substr(2, 2), minute) ||
      !parseUnsigned(date_field.substr(0, 2), day) ||
      !parseUnsigned(date_field.substr(2, 2), month) ||
      !parseUnsigned(date_field.substr(4, 2), year)) return false;
  int second = 0;
  if (!parseUnsigned(time_field.substr(4, 2), second) ||
      hour > 23 || minute > 59 || second > 60 || day < 1 || day > 31 ||
      month < 1 || month > 12) return false;
  std::tm utc{};
  utc.tm_hour = hour;
  utc.tm_min = minute;
  utc.tm_sec = second;
  utc.tm_mday = day;
  utc.tm_mon = month - 1;
  utc.tm_year = (year >= 80 ? 1900 + year : 2000 + year) - 1900;
  epoch = static_cast<long>(timegm(&utc));
  return true;
}

}  // namespace

CapGpsLocationProvider::CapGpsLocationProvider(std::string device_path)
    : device_path_(std::move(device_path)) {}

CapGpsLocationProvider::~CapGpsLocationProvider() { setGpsOn(false); }

uint64_t CapGpsLocationProvider::monotonicMillis() {
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
}

void CapGpsLocationProvider::begin() {
  if (!_gpsOn || fd_ >= 0) return;
  openPort();
}

bool CapGpsLocationProvider::openPort() {
  if (fd_ >= 0) return true;
  fd_ = ::open(device_path_.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  if (fd_ < 0) {
    setUnavailable(errno == EBUSY ? "busy" : errno == EACCES ? "permission" :
                   errno == ENOENT ? "missing" : "open");
    return false;
  }

  // Hold the TTY exclusively after opening it so a second reader cannot split
  // the NMEA stream. This only affects ttyS0; CAP power, SPI and LoRa pins are
  // deliberately outside this provider.
  if (::ioctl(fd_, TIOCEXCL) < 0) {
    const int error = errno;
    ::close(fd_);
    fd_ = -1;
    setUnavailable(error == EBUSY ? "busy" : "exclusive");
    return false;
  }

  termios settings{};
  if (::tcgetattr(fd_, &settings) < 0) {
    ::close(fd_);
    fd_ = -1;
    setUnavailable("termios");
    return false;
  }
  ::cfmakeraw(&settings);
  if (::cfsetispeed(&settings, kNmeaBaud) < 0 ||
      ::cfsetospeed(&settings, kNmeaBaud) < 0) {
    ::close(fd_);
    fd_ = -1;
    setUnavailable("baud");
    return false;
  }
  settings.c_cflag &= ~(PARENB | CSTOPB | CSIZE);
#ifdef CRTSCTS
  settings.c_cflag &= ~CRTSCTS;
#endif
  settings.c_cflag |= CS8 | CLOCAL | CREAD;
  settings.c_cc[VMIN] = 0;
  settings.c_cc[VTIME] = 0;
  if (::tcsetattr(fd_, TCSANOW, &settings) < 0) {
    ::close(fd_);
    fd_ = -1;
    setUnavailable("termios");
    return false;
  }
  available_ = true;
  open_error_.clear();
  return true;
}

bool CapGpsLocationProvider::writeReceiverCommand(const char* command) {
  if (fd_ < 0 || !command) return false;
  const size_t size = std::strlen(command);
  size_t written = 0;
  while (written < size) {
    const ssize_t count = ::write(fd_, command + written, size - written);
    if (count > 0) {
      written += static_cast<size_t>(count);
      continue;
    }
    if (count < 0 && errno == EINTR) continue;
    open_error_ = "write";
    return false;
  }
  // The command is only 16 bytes at 115200 8N1. Drain that small UART write
  // before closing, without waiting for any receiver response.
  if (::tcdrain(fd_) < 0) {
    open_error_ = "write";
    return false;
  }
  return true;
}

bool CapGpsLocationProvider::sendStandby() {
  const uint64_t now = monotonicMillis();
  if (!openPort()) {
    next_standby_refresh_ms_ = now + kOpenRetryMs;
    return false;
  }
  const bool sent = writeReceiverCommand("$PCAS12,65535*1E\r\n");
  if (sent) {
    standby_command_sent_ = true;
    next_standby_refresh_ms_ = now + kStandbyRefreshMs;
    available_ = false;
    open_error_.clear();
  } else {
    // A failed command must not reopen the UART on every Companion loop.
    // Retry at the normal device-open interval instead.
    standby_command_sent_ = false;
    next_standby_refresh_ms_ = now + kOpenRetryMs;
  }
  // Standby is a one-shot control write. Never retain the GNSS UART while
  // the preference is off, including after a failed command or an On→Off
  // transition.
  closePort();
  return sent;
}

void CapGpsLocationProvider::closePort() {
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
  available_ = false;
}

void CapGpsLocationProvider::setGpsOn(bool on) {
  const bool was_on = _gpsOn;
  // An explicit user toggle supersedes any temporary one-shot acquisition.
  one_shot_active_ = false;
  one_shot_deadline_ms_ = 0;
  _gpsOn = on;
  if (on) {
    begin();
    if (!was_on && fd_ >= 0) {
      // CASIC PCAS10,0 is the receiver's hot-start command. A standby receiver
      // accepts UART commands as its wake signal; on a receiver which ignored
      // PCAS12, this simply starts/resumes GNSS without touching LoRa.
      writeReceiverCommand("$PCAS10,0*1C\r\n");
      reset();
    }
    return;
  }

  // The CAP exposes the GNSS UART but no independent GNSS enable pin. Put the
  // AT6668 into its documented timed standby mode, then close the UART. Never
  // toggle the shared CAP 5 V rail, SPI, expander, or LoRa reset here.
  if (was_on || !standby_command_sent_) sendStandby();
  closePort();
}

bool CapGpsLocationProvider::startOnce() {
  if (_gpsOn) return true; // Already on: leave the persisted On choice running.
  setGpsOn(true);
  one_shot_active_ = true;
  one_shot_deadline_ms_ = monotonicMillis() + kOneShotTimeoutMs;
  return true;
}

void CapGpsLocationProvider::setUnavailable(const std::string& reason) {
  available_ = false;
  open_error_ = reason;
  next_open_retry_ms_ = monotonicMillis() + kOpenRetryMs;
}

void CapGpsLocationProvider::stop() {
  closePort();
}

void CapGpsLocationProvider::reset() {
  line_size_ = 0;
  collecting_ = false;
  latest_fix_valid_ = false;
  has_coordinates_ = false;
  satellites_used_ = 0;
  latitude_e6_ = longitude_e6_ = altitude_mm_ = 0;
  timestamp_ = 0;
  last_fix_ms_ = 0;
  has_fix_time_ = false;
}

void CapGpsLocationProvider::loop() {
  if (one_shot_active_ && monotonicMillis() >= one_shot_deadline_ms_) {
    setGpsOn(false);
    return;
  }
  if (!_gpsOn) {
    const uint64_t now = monotonicMillis();
    if (now >= next_standby_refresh_ms_) sendStandby();
    return;
  }
  if (fd_ < 0) {
    if (monotonicMillis() < next_open_retry_ms_) return;
    begin();
    if (fd_ < 0) return;
  }
  char bytes[128];
  size_t budget = kReadBudgetPerLoop;
  while (budget > 0) {
    const size_t request = std::min(sizeof(bytes), budget);
    const ssize_t count = ::read(fd_, bytes, request);
    if (count > 0) {
      consume(bytes, static_cast<size_t>(count), monotonicMillis());
      budget -= static_cast<size_t>(count);
      continue;
    }
    if (count < 0 && errno == EINTR) continue;
    if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
    if (count == 0) break;
    const int error = errno;
    ::close(fd_);
    fd_ = -1;
    setUnavailable(error == EIO ? "io" : "read");
    break;
  }
  // Companion owns this bounded one-shot. The first fresh fix ends the
  // temporary acquisition; a two-minute lease also releases ttyS0 if the
  // GUI disappears before it can cancel. No saved GPS preference is changed.
  if (one_shot_active_) {
    const uint64_t now = monotonicMillis();
    const CapGnssSnapshot current = snapshotAt(now);
    if (current.state == CapGnssState::FixValid || now >= one_shot_deadline_ms_)
      setGpsOn(false);
  }
}

void CapGpsLocationProvider::consume(const char* bytes, size_t size, uint64_t now_ms) {
  if (!bytes) return;
  bytes_received_ += size;
  available_ = true;
  open_error_.clear();
  for (size_t i = 0; i < size; ++i) consumeByte(bytes[i], now_ms);
}

void CapGpsLocationProvider::consumeByte(char byte, uint64_t now_ms) {
  if (byte == '$') ++dollar_bytes_;
  if (byte == '\n') ++newline_bytes_;
  if ((static_cast<unsigned char>(byte) < 0x20 && byte != '\r' && byte != '\n') ||
      static_cast<unsigned char>(byte) > 0x7e) ++non_text_bytes_;
  if (byte == '$') {
    collecting_ = true;
    line_size_ = 0;
    line_[line_size_++] = byte;
    return;
  }
  if (!collecting_) return;
  if (byte == '\r') return;
  if (byte == '\n') {
    ++complete_sentences_;
    line_[line_size_] = '\0';
    parseSentence(now_ms);
    collecting_ = false;
    line_size_ = 0;
    return;
  }
  if (line_size_ + 1 >= sizeof(line_)) {
    ++line_overflows_;
    collecting_ = false;
    line_size_ = 0;
    return;
  }
  line_[line_size_++] = byte;
}

void CapGpsLocationProvider::parseSentence(uint64_t now_ms) {
  std::string_view payload;
  const std::string_view line(line_, line_size_);
  if (!verifyChecksum(line, payload)) {
    ++checksum_errors_;
    return;
  }
  ++checksum_valid_sentences_;
  const auto parts = fields(payload);
  if (parts.empty() || parts[0].size() < 3) return;
  const auto type = parts[0].substr(parts[0].size() - 3);
  if (type == "GGA") {
    ++gga_sentences_;
    if (parseGga(line, now_ms) && latest_fix_valid_) ++gga_fix_sentences_;
  } else if (type == "RMC") {
    ++rmc_sentences_;
    if (parseRmc(line, now_ms) && latest_fix_valid_) ++rmc_active_sentences_;
  }
}

bool CapGpsLocationProvider::parseGga(std::string_view sentence, uint64_t now_ms) {
  std::string_view payload;
  if (!verifyChecksum(sentence, payload)) return false;
  const auto part = fields(payload);
  if (part.size() < 10) return false;
  int quality = 0;
  if (!parseUnsigned(part[6], quality)) return false;
  int satellites = 0;
  if (!part[7].empty() && !parseUnsigned(part[7], satellites)) return false;
  satellites_used_ = std::max(0, std::min(satellites, 99));
  if (quality == 0) {
    latest_fix_valid_ = false;
    return true;
  }
  long latitude = 0, longitude = 0;
  if (!parseCoordinate(part[2], part[3], true, latitude) ||
      !parseCoordinate(part[4], part[5], false, longitude)) return false;
  char* end = nullptr;
  const std::string altitude_text(part[9]);
  const double altitude = std::strtod(altitude_text.c_str(), &end);
  if (!altitude_text.empty() && end && end != altitude_text.c_str() &&
      *end == '\0' && std::isfinite(altitude))
    altitude_mm_ = std::lround(altitude * 1000.0);
  latitude_e6_ = latitude;
  longitude_e6_ = longitude;
  has_coordinates_ = true;
  latest_fix_valid_ = true;
  last_fix_ms_ = now_ms;
  has_fix_time_ = true;
  return true;
}

bool CapGpsLocationProvider::parseRmc(std::string_view sentence, uint64_t now_ms) {
  std::string_view payload;
  if (!verifyChecksum(sentence, payload)) return false;
  const auto part = fields(payload);
  if (part.size() < 10 || part[2].size() != 1) return false;
  if (part[2][0] != 'A') {
    latest_fix_valid_ = false;
    return part[2][0] == 'V';
  }
  long latitude = 0, longitude = 0;
  if (!parseCoordinate(part[3], part[4], true, latitude) ||
      !parseCoordinate(part[5], part[6], false, longitude)) return false;
  latitude_e6_ = latitude;
  longitude_e6_ = longitude;
  has_coordinates_ = true;
  latest_fix_valid_ = true;
  last_fix_ms_ = now_ms;
  has_fix_time_ = true;
  long epoch = 0;
  if (parseUtc(part[1], part[9], epoch)) timestamp_ = epoch;
  return true;
}

CapGnssSnapshot CapGpsLocationProvider::snapshot() const {
  return snapshotAt(monotonicMillis());
}

CapGnssSnapshot CapGpsLocationProvider::snapshotAt(uint64_t now_ms) const {
  CapGnssSnapshot result;
  result.state = !_gpsOn ? CapGnssState::Off :
      !available_ ? CapGnssState::Unavailable : CapGnssState::Searching;
  result.error = open_error_;
  result.satellites_used = satellites_used_;
  result.has_coordinates = has_coordinates_;
  result.latitude_e6 = latitude_e6_;
  result.longitude_e6 = longitude_e6_;
  result.altitude_mm = altitude_mm_;
  result.timestamp = timestamp_;
  result.bytes_received = bytes_received_;
  result.complete_sentences = complete_sentences_;
  result.checksum_valid_sentences = checksum_valid_sentences_;
  result.checksum_errors = checksum_errors_;
  result.gga_sentences = gga_sentences_;
  result.gga_fix_sentences = gga_fix_sentences_;
  result.rmc_sentences = rmc_sentences_;
  result.rmc_active_sentences = rmc_active_sentences_;
  result.dollar_bytes = dollar_bytes_;
  result.newline_bytes = newline_bytes_;
  result.non_text_bytes = non_text_bytes_;
  result.line_overflows = line_overflows_;
  if (has_fix_time_) {
    result.has_fix_age = true;
    result.fix_age_ms = now_ms >= last_fix_ms_ ? now_ms - last_fix_ms_ : 0;
  }
  if (!available_ || !_gpsOn) return result;
  if (has_fix_time_) {
    if (result.fix_age_ms > kStaleAfterMs) result.state = CapGnssState::FixStale;
    else if (latest_fix_valid_) result.state = CapGnssState::FixValid;
  }
  return result;
}

long CapGpsLocationProvider::getLatitude() { return latitude_e6_; }
long CapGpsLocationProvider::getLongitude() { return longitude_e6_; }
long CapGpsLocationProvider::getAltitude() { return altitude_mm_; }
long CapGpsLocationProvider::satellitesCount() { return satellites_used_; }
bool CapGpsLocationProvider::isValid() { return snapshot().state == CapGnssState::FixValid; }
long CapGpsLocationProvider::getTimestamp() { return timestamp_; }
bool CapGpsLocationProvider::isActive() { return fd_ >= 0; }

void CapGpsLocationProvider::formatDiagnostics(char* out, size_t out_size) {
  if (!out_size) return;
  const CapGnssSnapshot status = snapshot();
  const char* state = status.state == CapGnssState::Off ? "off" :
                      status.state == CapGnssState::Unavailable ? "unavailable" :
                      status.state == CapGnssState::FixValid ? "valid" :
                      status.state == CapGnssState::FixStale ? "stale" : "searching";
  // Keep the actionable status fields at the beginning of CommonCLI's
  // 160-byte reply. Long-lived diagnostic counters may grow large enough to
  // consume the reply buffer, so append those only after enabled/state and
  // the user-visible fix values.
  int used = std::snprintf(out, out_size, "enabled:%u available:%u state:%s sats:%d",
      _gpsOn ? 1U : 0U, status.state == CapGnssState::Unavailable ? 0U : 1U,
      state, status.satellites_used);
  if (used < 0 || static_cast<size_t>(used) >= out_size) return;
  size_t offset = static_cast<size_t>(used);
  const char* error = status.error.empty() ? "none" : status.error.c_str();
  int added = 0;
  if (status.has_coordinates && status.has_fix_age) {
    added = std::snprintf(out + offset, out_size - offset,
        " lat:%.6f lon:%.6f age_ms:%llu error:%s",
        status.latitude_e6 / 1000000.0, status.longitude_e6 / 1000000.0,
        static_cast<unsigned long long>(status.fix_age_ms), error);
  } else {
    added = std::snprintf(out + offset, out_size - offset, " error:%s", error);
  }
  if (added < 0 || static_cast<size_t>(added) >= out_size - offset) return;
  offset += static_cast<size_t>(added);
  std::snprintf(out + offset, out_size - offset,
      " rx=%llu $=%u lf=%u bin=%u ov=%u n=%u c=%u/%u g=%u/%u r=%u/%u",
      static_cast<unsigned long long>(status.bytes_received),
      status.dollar_bytes, status.newline_bytes, status.non_text_bytes,
      status.line_overflows,
      status.complete_sentences, status.checksum_valid_sentences,
      status.checksum_errors, status.gga_sentences, status.gga_fix_sentences,
      status.rmc_sentences, status.rmc_active_sentences);
}

}  // namespace platform_linux::radio
