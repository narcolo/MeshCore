#pragma once

#include <chrono>
#include <cstdint>
#include <string>

namespace meshcore_linux {

// App-owned idle timer for external Cardputer Zero apps. AppLaunch suspends
// its DarkTime lock while an external process is active, so this is the only
// active display timer until the GUI exits.
class DisplaySleepControl {
 public:
  using Clock = std::chrono::steady_clock;
  static constexpr uint32_t kDefaultTimeoutSeconds = 30;

  explicit DisplaySleepControl(
      std::string brightness_path = "/sys/class/backlight/backlight/brightness",
      std::string settings_path = {});
  ~DisplaySleepControl();
  DisplaySleepControl(const DisplaySleepControl&) = delete;
  DisplaySleepControl& operator=(const DisplaySleepControl&) = delete;

  bool initialize(std::string& error);
  uint32_t timeoutSeconds() const { return timeout_seconds_; }
  bool setTimeoutSeconds(uint32_t seconds, std::string& error);
  bool sleeping() const { return sleeping_; }
  bool poll(Clock::time_point now = Clock::now());
  bool activity(Clock::time_point now = Clock::now());
  bool wake(Clock::time_point now = Clock::now());
  bool restoreForExit();
  const std::string& lastError() const { return last_error_; }

 private:
  bool readBrightness(uint32_t& value) const;
  bool writeBrightness(uint32_t value);
  bool sleepDisplay();
  void loadSettings();
  bool saveSettings(std::string& error) const;

  std::string brightness_path_;
  std::string settings_path_;
  uint32_t timeout_seconds_ = kDefaultTimeoutSeconds;
  uint32_t saved_brightness_ = 0;
  uint32_t last_nonzero_brightness_ = 0;
  bool sleeping_ = false;
  bool initialized_ = false;
  Clock::time_point last_activity_ = Clock::now();
  std::string last_error_;
};

}  // namespace meshcore_linux
