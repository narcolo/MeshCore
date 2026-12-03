#include "DisplaySleepControl.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace meshcore_linux {
namespace {
bool supportedTimeout(uint32_t seconds) {
  return seconds == 0 || seconds == 10 || seconds == 30 ||
         seconds == 60 || seconds == 300;
}

std::string defaultSettingsPath() {
  const char* config_home = std::getenv("XDG_CONFIG_HOME");
  std::string root;
  if (config_home && *config_home) root = config_home;
  else {
    const char* home = std::getenv("HOME");
    if (!home || !*home) return {};
    root = std::string(home) + "/.config";
  }
  return root + "/meshcore-cardputer/display-sleep-seconds";
}
}  // namespace

DisplaySleepControl::DisplaySleepControl(std::string brightness_path,
                                         std::string settings_path)
    : brightness_path_(std::move(brightness_path)),
      settings_path_(settings_path.empty() ? defaultSettingsPath() : std::move(settings_path)) {}

DisplaySleepControl::~DisplaySleepControl() { restoreForExit(); }

bool DisplaySleepControl::readBrightness(uint32_t& value) const {
  std::ifstream input(brightness_path_);
  unsigned long parsed = 0;
  if (!(input >> parsed) || parsed > UINT32_MAX) return false;
  value = static_cast<uint32_t>(parsed);
  return true;
}

bool DisplaySleepControl::writeBrightness(uint32_t value) {
  const int fd = ::open(brightness_path_.c_str(), O_WRONLY | O_CLOEXEC);
  if (fd < 0) {
    last_error_ = "Backlight open failed: " + std::string(std::strerror(errno));
    return false;
  }
  const std::string text = std::to_string(value) + "\n";
  const ssize_t written = ::write(fd, text.data(), text.size());
  const int saved_errno = errno;
  ::close(fd);
  if (written != static_cast<ssize_t>(text.size())) {
    last_error_ = "Backlight write failed: " +
        std::string(std::strerror(written < 0 ? saved_errno : EIO));
    return false;
  }
  last_error_.clear();
  return true;
}

void DisplaySleepControl::loadSettings() {
  if (settings_path_.empty()) return;
  std::ifstream input(settings_path_);
  unsigned long parsed = 0;
  if (input >> parsed && parsed <= UINT32_MAX && supportedTimeout(static_cast<uint32_t>(parsed)))
    timeout_seconds_ = static_cast<uint32_t>(parsed);
}

bool DisplaySleepControl::saveSettings(std::string& error) const {
  if (settings_path_.empty()) {
    error = "HOME/XDG_CONFIG_HOME is unavailable; display setting is session-only";
    return false;
  }
  const std::filesystem::path path(settings_path_);
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec) {
    error = "Cannot create display settings directory: " + ec.message();
    return false;
  }
  ::chmod(path.parent_path().c_str(), 0700);
  const std::string temp = settings_path_ + ".tmp";
  {
    std::ofstream output(temp, std::ios::trunc);
    if (!output || !(output << timeout_seconds_ << '\n') || !output.flush()) {
      error = "Cannot write display timeout setting";
      return false;
    }
  }
  ::chmod(temp.c_str(), 0600);
  std::filesystem::rename(temp, settings_path_, ec);
  if (ec) {
    error = "Cannot save display timeout setting: " + ec.message();
    return false;
  }
  return true;
}

bool DisplaySleepControl::initialize(std::string& error) {
  uint32_t initial = 0;
  if (!readBrightness(initial)) {
    error = "Cannot read " + brightness_path_;
    last_error_ = error;
    return false;
  }
  if (initial != 0) last_nonzero_brightness_ = initial;
  loadSettings();
  last_activity_ = Clock::now();
  initialized_ = true;
  return true;
}

bool DisplaySleepControl::setTimeoutSeconds(uint32_t seconds, std::string& error) {
  if (!supportedTimeout(seconds)) {
    error = "Unsupported display timeout";
    return false;
  }
  const uint32_t previous = timeout_seconds_;
  timeout_seconds_ = seconds;
  if (!saveSettings(error)) {
    timeout_seconds_ = previous;
    return false;
  }
  activity();
  return true;
}

bool DisplaySleepControl::sleepDisplay() {
  uint32_t current = 0;
  if (!readBrightness(current)) {
    last_error_ = "Cannot read current backlight brightness";
    return false;
  }
  if (current != 0) last_nonzero_brightness_ = current;
  saved_brightness_ = current != 0 ? current : last_nonzero_brightness_;
  if (saved_brightness_ == 0) {
    last_error_ = "No nonzero backlight level available to restore";
    return false;
  }
  if (!writeBrightness(0)) return false;
  sleeping_ = true;
  return true;
}

bool DisplaySleepControl::wake(Clock::time_point now) {
  last_activity_ = now;
  if (!sleeping_) return true;
  if (!writeBrightness(saved_brightness_)) return false;
  sleeping_ = false;
  return true;
}

bool DisplaySleepControl::activity(Clock::time_point now) { return wake(now); }

bool DisplaySleepControl::poll(Clock::time_point now) {
  if (!initialized_ || sleeping_ || timeout_seconds_ == 0) return false;
  if (now - last_activity_ < std::chrono::seconds(timeout_seconds_)) return false;
  return sleepDisplay();
}

bool DisplaySleepControl::restoreForExit() {
  if (!sleeping_) return true;
  return wake(Clock::now());
}

}  // namespace meshcore_linux
