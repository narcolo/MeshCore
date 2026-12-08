#pragma once

#include <helpers/sensors/LocationProvider.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace platform_linux::radio {

enum class CapGnssState { Off, Unavailable, Searching, FixValid, FixStale };

struct CapGnssSnapshot {
  CapGnssState state = CapGnssState::Unavailable;
  int satellites_used = 0;
  bool has_coordinates = false;
  long latitude_e6 = 0;
  long longitude_e6 = 0;
  long altitude_mm = 0;
  uint64_t fix_age_ms = 0;
  bool has_fix_age = false;
  long timestamp = 0;
  uint64_t bytes_received = 0;
  uint32_t complete_sentences = 0;
  uint32_t checksum_valid_sentences = 0;
  uint32_t checksum_errors = 0;
  uint32_t gga_sentences = 0;
  uint32_t gga_fix_sentences = 0;
  uint32_t rmc_sentences = 0;
  uint32_t rmc_active_sentences = 0;
  uint32_t dollar_bytes = 0;
  uint32_t newline_bytes = 0;
  uint32_t non_text_bytes = 0;
  uint32_t line_overflows = 0;
  std::string error;
};

class CapGpsLocationProvider final : public LocationProvider {
 public:
  static constexpr uint32_t kStaleAfterMs = 5000;
  static constexpr uint32_t kOpenRetryMs = 2000;
  static constexpr uint32_t kStandbySeconds = 65535;
  static constexpr uint64_t kStandbyRefreshMs = 12ULL * 60 * 60 * 1000;
  static constexpr uint64_t kOneShotTimeoutMs = 120000;
  static constexpr size_t kReadBudgetPerLoop = 512;

  explicit CapGpsLocationProvider(std::string device_path = "/dev/ttyS0");
  ~CapGpsLocationProvider() override;
  CapGpsLocationProvider(const CapGpsLocationProvider&) = delete;
  CapGpsLocationProvider& operator=(const CapGpsLocationProvider&) = delete;

  long getLatitude() override;
  long getLongitude() override;
  long getAltitude() override;
  long satellitesCount() override;
  bool isValid() override;
  long getTimestamp() override;
  void reset() override;
  void begin() override;
  void stop() override;
  void loop() override;
  bool isActive() override;
  bool startOnce() override;
  // The CAP stream is read locally regardless of location-sharing preferences.
  void setGpsOn(bool on) override;
  void formatDiagnostics(char* out, size_t out_size) override;

  CapGnssSnapshot snapshot() const;
  CapGnssSnapshot snapshotAt(uint64_t monotonic_ms) const;

  // Feeds serial bytes through the same parser used by loop(); the timestamp
  // is monotonic milliseconds and makes recorded-NMEA tests deterministic.
  void consume(const char* bytes, size_t size, uint64_t monotonic_ms);

 private:
  void consumeByte(char byte, uint64_t monotonic_ms);
  void parseSentence(uint64_t monotonic_ms);
  bool parseGga(std::string_view sentence, uint64_t monotonic_ms);
  bool parseRmc(std::string_view sentence, uint64_t monotonic_ms);
  void setUnavailable(const std::string& reason);
  bool openPort();
  bool writeReceiverCommand(const char* command);
  bool sendStandby();
  void closePort();
  static uint64_t monotonicMillis();

  std::string device_path_;
  int fd_ = -1;
  std::string open_error_;
  char line_[128]{};
  size_t line_size_ = 0;
  bool collecting_ = false;
  bool available_ = false;
  bool latest_fix_valid_ = false;
  bool has_coordinates_ = false;
  int satellites_used_ = 0;
  long latitude_e6_ = 0;
  long longitude_e6_ = 0;
  long altitude_mm_ = 0;
  long timestamp_ = 0;
  uint64_t last_fix_ms_ = 0;
  bool has_fix_time_ = false;
  bool one_shot_active_ = false;
  uint64_t one_shot_deadline_ms_ = 0;
  uint64_t bytes_received_ = 0;
  uint32_t complete_sentences_ = 0;
  uint32_t checksum_valid_sentences_ = 0;
  uint32_t checksum_errors_ = 0;
  uint32_t gga_sentences_ = 0;
  uint32_t gga_fix_sentences_ = 0;
  uint32_t rmc_sentences_ = 0;
  uint32_t rmc_active_sentences_ = 0;
  uint32_t dollar_bytes_ = 0;
  uint32_t newline_bytes_ = 0;
  uint32_t non_text_bytes_ = 0;
  uint32_t line_overflows_ = 0;
  uint64_t next_open_retry_ms_ = 0;
  uint64_t next_standby_refresh_ms_ = 0;
  bool standby_command_sent_ = false;
};

}  // namespace platform_linux::radio
