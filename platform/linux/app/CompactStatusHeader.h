#pragma once

#include <lvgl.h>

#include <chrono>
#include <ctime>
#include <string>
#include "UiTheme.h"

namespace meshcore_linux {

struct CompactStatusSnapshot {
  std::string local_time = "--:--";
  int battery_percent = -1;
  bool charging = false;
  bool companion_ready = false;
};

// A small persistent LVGL header. Its title is refreshed on screen changes;
// clock and battery values are polled without rebuilding the rest of the UI.
class CompactStatusHeader {
 public:
  explicit CompactStatusHeader(lv_obj_t* parent);
  ~CompactStatusHeader();

  void setPageTitle(const std::string& title, bool top_level);
  void setTheme(UiTheme theme);
  void updateCompanionReady(bool ready);
  bool companionReady() const { return companion_ready_; }
  void pollDeviceStatus(bool companion_ready);
  void setSnapshotForTest(const CompactStatusSnapshot& snapshot);
  const std::string& pageTitleForTest() const { return title_text_; }

  static CompactStatusSnapshot readSnapshot(const std::string& battery_directory,
                                            bool companion_ready);
  static std::string formatLocalTime(std::time_t timestamp);

 private:
  void updateBattery(int percent, bool charging);
  void setCharging(bool charging);
  void setLowBatteryBlink(bool enabled);
  void updateClock(const std::string& value);
  void createChevron(bool right, int x);
  static void moveChargingWave(void* object, int32_t x);
  static void setBatteryOpacity(void* object, int32_t opacity);

  lv_obj_t* header_ = nullptr;
  lv_obj_t* left_chevron_ = nullptr;
  lv_obj_t* title_ = nullptr;
  lv_obj_t* right_chevron_ = nullptr;
  lv_obj_t* time_ = nullptr;
  lv_obj_t* clock_text_ = nullptr;
  lv_obj_t* battery_container_ = nullptr;
  lv_obj_t* battery_percent_ = nullptr;
  lv_obj_t* charging_wave_ = nullptr;
  lv_obj_t* companion_dot_ = nullptr;
  int battery_percent_value_ = -2;
  bool charging_ = false;
  bool low_battery_blink_ = false;
  bool companion_ready_ = false;
  bool top_level_ = false;
  UiTheme theme_ = UiTheme::Default;
  std::string title_text_;
  std::string clock_value_;
  std::chrono::steady_clock::time_point next_clock_check_{};
  std::chrono::steady_clock::time_point next_battery_read_{};
};

}  // namespace meshcore_linux
