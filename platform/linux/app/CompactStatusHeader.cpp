#include "CompactStatusHeader.h"

#include "AppLaunchBatteryBackground.inc"
#include "AppLaunchTimeBackground.inc"
#include "EmojiDisplayText.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <string>

namespace meshcore_linux {
namespace {

const UiPalette& palette() { return uiPalette(UiTheme::Default); }

const lv_image_dsc_t kBatteryBackground = [] {
  lv_image_dsc_t image{};
  image.header.magic = LV_IMAGE_HEADER_MAGIC;
  image.header.cf = LV_COLOR_FORMAT_ARGB8888;
  image.header.flags = 0;
  image.header.w = 36;
  image.header.h = 16;
  image.header.stride = 36 * 4;
  image.data_size = sizeof(cp0_status_battery_background_map);
  image.data = cp0_status_battery_background_map;
  return image;
}();

const lv_image_dsc_t kTimeBackground = [] {
  lv_image_dsc_t image{};
  image.header.magic = LV_IMAGE_HEADER_MAGIC;
  image.header.cf = LV_COLOR_FORMAT_ARGB8888;
  image.header.flags = 0;
  image.header.w = 40;
  image.header.h = 16;
  image.header.stride = 40 * 4;
  image.data_size = sizeof(cp0_status_time_background_map);
  image.data = cp0_status_time_background_map;
  return image;
}();

std::string trim(std::string value) {
  while (!value.empty() && (value.back() == '\n' || value.back() == '\r' ||
                             value.back() == ' ' || value.back() == '\t'))
    value.pop_back();
  size_t first = 0;
  while (first < value.size() && (value[first] == ' ' || value[first] == '\t')) ++first;
  return value.substr(first);
}

bool readLine(const std::string& path, std::string& value) {
  std::ifstream input(path);
  if (!input || !std::getline(input, value)) return false;
  value = trim(std::move(value));
  return true;
}

lv_obj_t* line(lv_obj_t* parent, int x, int y, const lv_point_precise_t* points,
               uint32_t count, lv_color_t color, int width) {
  lv_obj_t* object = lv_line_create(parent);
  lv_obj_remove_style_all(object);
  lv_line_set_points(object, points, count);
  lv_obj_set_pos(object, x, y);
  lv_obj_set_style_line_color(object, color, 0);
  lv_obj_set_style_line_width(object, width, 0);
  return object;
}

}  // namespace

CompactStatusHeader::CompactStatusHeader(lv_obj_t* parent) {
  header_ = lv_obj_create(parent);
  lv_obj_remove_style_all(header_);
  lv_obj_set_pos(header_, 0, 0);
  lv_obj_set_size(header_, 320, 27);
  lv_obj_set_style_bg_color(header_, lv_color_hex(palette().header_bg), 0);
  lv_obj_set_style_bg_opa(header_, LV_OPA_COVER, 0);
  lv_obj_set_style_border_side(header_, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_color(header_, lv_color_hex(palette().line), 0);
  lv_obj_set_style_border_width(header_, 1, 0);

  static constexpr lv_point_precise_t left_points[]{{5, 0}, {1, 5}, {5, 10}};
  left_chevron_ = line(header_, 7, 8, left_points, 3, lv_color_hex(palette().accent), 2);

  title_ = lv_label_create(header_);
  lv_obj_set_pos(title_, 18, 4);
  lv_obj_set_size(title_, 184, 19);
  lv_obj_set_style_text_font(title_, &lv_font_montserrat_14, 0);
  lv_obj_set_style_text_color(title_, lv_color_hex(palette().header_text), 0);
  lv_obj_set_style_pad_all(title_, 0, 0);
  lv_label_set_long_mode(title_, LV_LABEL_LONG_DOT);

  time_ = lv_image_create(header_);
  lv_obj_set_pos(time_, 214, 5);
  lv_obj_set_size(time_, 40, 16);
  lv_image_set_src(time_, &kTimeBackground);
  lv_obj_set_style_image_recolor(time_, lv_color_hex(palette().clock_bg), LV_PART_MAIN);
  lv_obj_set_style_image_recolor_opa(time_, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(time_, LV_OPA_TRANSP, 0);
  lv_obj_clear_flag(time_, static_cast<lv_obj_flag_t>(
      LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
  clock_text_ = lv_label_create(time_);
  lv_obj_center(clock_text_);
  lv_obj_set_style_text_font(clock_text_, &lv_font_montserrat_14, 0);
  lv_obj_set_style_text_color(clock_text_, lv_color_hex(palette().clock_text), 0);
  lv_obj_set_style_text_align(clock_text_, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_pad_all(clock_text_, 0, 0);
  lv_label_set_text(clock_text_, "--:--");

  // Match AppLaunch's 36x16 status battery panel, with a centered percentage.
  battery_container_ = lv_image_create(header_);
  lv_obj_set_pos(battery_container_, 258, 5);
  lv_obj_set_size(battery_container_, 36, 16);
  lv_image_set_src(battery_container_, &kBatteryBackground);
  lv_obj_set_style_image_recolor(battery_container_, lv_color_hex(palette().battery_healthy), LV_PART_MAIN);
  lv_obj_set_style_image_recolor_opa(battery_container_, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(battery_container_, LV_OPA_TRANSP, 0);
  lv_obj_clear_flag(battery_container_, static_cast<lv_obj_flag_t>(
      LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));

  charging_wave_ = lv_obj_create(battery_container_);
  lv_obj_remove_style_all(charging_wave_);
  lv_obj_set_pos(charging_wave_, -8, 1);
  lv_obj_set_size(charging_wave_, 8, 14);
  lv_obj_set_style_radius(charging_wave_, 1, 0);
  lv_obj_set_style_bg_color(charging_wave_, lv_color_hex(palette().battery_charge_wave), 0);
  lv_obj_set_style_bg_opa(charging_wave_, 190, 0);
  lv_obj_clear_flag(charging_wave_, static_cast<lv_obj_flag_t>(
      LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
  lv_obj_add_flag(charging_wave_, LV_OBJ_FLAG_HIDDEN);

  battery_percent_ = lv_label_create(battery_container_);
  lv_obj_set_pos(battery_percent_, 0, 0);
  lv_obj_set_size(battery_percent_, 36, 16);
  lv_obj_set_style_text_font(battery_percent_, &lv_font_montserrat_14, 0);
  lv_obj_set_style_text_color(battery_percent_, lv_color_hex(palette().battery_text), 0);
  lv_obj_set_style_text_align(battery_percent_, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_pad_all(battery_percent_, 0, 0);
  lv_label_set_text(battery_percent_, "—");
  lv_obj_move_foreground(battery_percent_);

  companion_dot_ = lv_obj_create(header_);
  lv_obj_remove_style_all(companion_dot_);
  lv_obj_set_pos(companion_dot_, 304, 10);
  lv_obj_set_size(companion_dot_, 7, 7);
  lv_obj_set_style_radius(companion_dot_, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(companion_dot_, lv_color_hex(palette().companion_disconnected), 0);
  lv_obj_set_style_bg_opa(companion_dot_, LV_OPA_COVER, 0);
  lv_obj_clear_flag(companion_dot_, static_cast<lv_obj_flag_t>(
      LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
}

CompactStatusHeader::~CompactStatusHeader() {
  if (charging_wave_) lv_anim_del(charging_wave_, nullptr);
  if (battery_container_) lv_anim_del(battery_container_, setBatteryOpacity);
}

void CompactStatusHeader::moveChargingWave(void* object, int32_t x) {
  lv_obj_set_x(static_cast<lv_obj_t*>(object), x);
}

void CompactStatusHeader::setBatteryOpacity(void* object, int32_t opacity) {
  lv_obj_set_style_opa(static_cast<lv_obj_t*>(object), static_cast<lv_opa_t>(opacity),
                       LV_PART_MAIN);
}

void CompactStatusHeader::createChevron(bool right, int x) {
  if (right_chevron_) {
    lv_obj_delete(right_chevron_);
    right_chevron_ = nullptr;
  }
  if (!right) return;
  static constexpr lv_point_precise_t right_points[]{{0, 0}, {4, 5}, {0, 10}};
  right_chevron_ = line(header_, x, 8, right_points, 3,
                        lv_color_hex(uiPalette(theme_).accent), 2);
}

void CompactStatusHeader::setPageTitle(const std::string& title, bool top_level) {
  const std::string display = emojiDisplayText(title);
  if (title_text_ == display && top_level_ == top_level) return;
  lv_label_set_text(title_, display.c_str());
  lv_obj_set_width(title_, top_level ? 180 : 190);
  top_level_ = top_level;
  title_text_ = display;
  if (top_level) {
    const int text_width = static_cast<int>(lv_text_get_width(
        display.c_str(), display.size(), &lv_font_montserrat_14, 0));
    createChevron(true, std::min(201, 18 + text_width + 3));
  } else {
    createChevron(false, 0);
  }
}

void CompactStatusHeader::updateClock(const std::string& value) {
  if (clock_value_ == value) return;
  clock_value_ = value;
  lv_label_set_text(clock_text_, value.c_str());
}

void CompactStatusHeader::setTheme(UiTheme theme) {
  if (theme_ == theme && header_) return;
  theme_ = theme;
  const auto& p = uiPalette(theme_);
  if (!header_) return;
  lv_obj_set_style_bg_color(header_, lv_color_hex(p.header_bg), 0);
  lv_obj_set_style_border_color(header_, lv_color_hex(p.line), 0);
  lv_obj_set_style_text_color(title_, lv_color_hex(p.header_text), 0);
  lv_obj_set_style_image_recolor(time_, lv_color_hex(p.clock_bg), LV_PART_MAIN);
  lv_obj_set_style_text_color(clock_text_, lv_color_hex(p.clock_text), 0);
  lv_obj_set_style_bg_color(charging_wave_, lv_color_hex(p.battery_charge_wave), 0);
  lv_obj_set_style_text_color(battery_percent_, lv_color_hex(p.battery_text), 0);
  if (left_chevron_) lv_obj_set_style_line_color(left_chevron_, lv_color_hex(p.accent), 0);
  if (right_chevron_) lv_obj_set_style_line_color(right_chevron_, lv_color_hex(p.accent), 0);
  lv_obj_set_style_bg_color(companion_dot_, lv_color_hex(
      companion_ready_ ? p.companion_connected : p.companion_disconnected), 0);
  updateBattery(battery_percent_value_ == -2 ? -1 : battery_percent_value_, charging_);
  setPageTitle(title_text_, top_level_);
}

void CompactStatusHeader::updateBattery(int percent, bool charging) {
  percent = percent < 0 || percent > 100 ? -1 : percent;
  const auto& p = uiPalette(theme_);
  const lv_color_t battery_color = lv_color_hex(percent < 0 ? p.battery_unknown
      : charging ? p.battery_warning
      : percent < 20 ? p.battery_low
      : percent < 50 ? p.battery_warning
      : p.battery_healthy);
  lv_obj_set_style_image_recolor(battery_container_, battery_color, LV_PART_MAIN);
  if (battery_percent_value_ != percent) {
    battery_percent_value_ = percent;
    if (percent < 0) {
      lv_label_set_text(battery_percent_, "—");
    } else {
      char text[8];
      std::snprintf(text, sizeof(text), "%d%%", percent);
      lv_label_set_text(battery_percent_, text);
    }
  }
  setCharging(charging);
  setLowBatteryBlink(percent >= 0 && percent < 3);
}

void CompactStatusHeader::setCharging(bool charging) {
  if (!battery_container_ || !charging_wave_ || !battery_percent_) return;
  lv_obj_set_style_text_color(battery_percent_,
      lv_color_hex(uiPalette(theme_).battery_text), 0);
  if (charging_ == charging) return;
  charging_ = charging;
  lv_anim_del(charging_wave_, nullptr);
  if (!charging) {
    lv_obj_set_x(charging_wave_, -8);
    lv_obj_add_flag(charging_wave_, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  lv_obj_set_x(charging_wave_, -8);
  lv_obj_clear_flag(charging_wave_, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(battery_percent_);
  lv_anim_t animation;
  lv_anim_init(&animation);
  lv_anim_set_var(&animation, charging_wave_);
  lv_anim_set_values(&animation, -8, 36);
  lv_anim_set_time(&animation, 850);
  lv_anim_set_repeat_count(&animation, LV_ANIM_REPEAT_INFINITE);
  lv_anim_set_path_cb(&animation, lv_anim_path_linear);
  lv_anim_set_exec_cb(&animation, moveChargingWave);
  lv_anim_start(&animation);
}

void CompactStatusHeader::setLowBatteryBlink(bool enabled) {
  if (!battery_container_ || low_battery_blink_ == enabled) return;
  low_battery_blink_ = enabled;
  lv_anim_del(battery_container_, setBatteryOpacity);
  if (!enabled) {
    lv_obj_set_style_opa(battery_container_, LV_OPA_COVER, LV_PART_MAIN);
    return;
  }
  lv_obj_set_style_opa(battery_container_, LV_OPA_COVER, LV_PART_MAIN);
  lv_anim_t animation;
  lv_anim_init(&animation);
  lv_anim_set_var(&animation, battery_container_);
  lv_anim_set_values(&animation, LV_OPA_COVER, LV_OPA_20);
  lv_anim_set_time(&animation, 450);
  lv_anim_set_playback_time(&animation, 450);
  lv_anim_set_repeat_count(&animation, LV_ANIM_REPEAT_INFINITE);
  lv_anim_set_path_cb(&animation, lv_anim_path_linear);
  lv_anim_set_exec_cb(&animation, setBatteryOpacity);
  lv_anim_start(&animation);
}

void CompactStatusHeader::updateCompanionReady(bool ready) {
  if (companion_ready_ == ready) return;
  companion_ready_ = ready;
  const auto& p = uiPalette(theme_);
  lv_obj_set_style_bg_color(companion_dot_,
      lv_color_hex(ready ? p.companion_connected : p.companion_disconnected), 0);
}

std::string CompactStatusHeader::formatLocalTime(std::time_t timestamp) {
  std::tm local{};
  if (!localtime_r(&timestamp, &local)) return "--:--";
  char text[6];
  if (std::strftime(text, sizeof(text), "%H:%M", &local) == 0) return "--:--";
  return text;
}

CompactStatusSnapshot CompactStatusHeader::readSnapshot(
    const std::string& battery_directory, bool companion_ready) {
  CompactStatusSnapshot snapshot;
  snapshot.local_time = formatLocalTime(std::time(nullptr));
  snapshot.companion_ready = companion_ready;

  std::string capacity;
  std::string status;
  if (readLine(battery_directory + "/capacity", capacity)) {
    char* end = nullptr;
    const long parsed = std::strtol(capacity.c_str(), &end, 10);
    if (end != capacity.c_str() && *end == '\0' && parsed >= 0 && parsed <= 100)
      snapshot.battery_percent = static_cast<int>(parsed);
  }
  snapshot.charging = readLine(battery_directory + "/status", status) && status == "Charging";
  return snapshot;
}

void CompactStatusHeader::setSnapshotForTest(const CompactStatusSnapshot& snapshot) {
  updateClock(snapshot.local_time);
  updateBattery(snapshot.battery_percent, snapshot.charging);
  updateCompanionReady(snapshot.companion_ready);
}

void CompactStatusHeader::pollDeviceStatus(bool companion_ready) {
  updateCompanionReady(companion_ready);
  const auto now = std::chrono::steady_clock::now();
  if (next_clock_check_ == std::chrono::steady_clock::time_point{} || now >= next_clock_check_) {
    next_clock_check_ = now + std::chrono::seconds(1);
    updateClock(formatLocalTime(std::time(nullptr)));
  }
  if (next_battery_read_ != std::chrono::steady_clock::time_point{} &&
      now < next_battery_read_) return;
  next_battery_read_ = now + std::chrono::seconds(5);
  const auto snapshot = readSnapshot("/sys/class/power_supply/bq27220-0", companion_ready);
  updateBattery(snapshot.battery_percent, snapshot.charging);
}

}  // namespace meshcore_linux
