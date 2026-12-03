#pragma once

#include <array>
#include <string_view>

namespace meshcore_linux {

enum class UiTheme { Default, Dusk, Paper };

struct UiPalette {
  unsigned bg, panel, row, focus, accent, text, muted, line;
  unsigned mention_row, mention_text, badge_muted, error, warning;
  unsigned editor_bg, editor_text, footer_text;
  unsigned header_bg, header_text, clock_bg, clock_text;
  unsigned battery_healthy, battery_warning, battery_low, battery_unknown;
  unsigned battery_text, battery_charge_wave;
  unsigned companion_connected, companion_disconnected;
};

inline constexpr std::array<UiTheme, 3> kUiThemes{
    UiTheme::Default, UiTheme::Dusk, UiTheme::Paper};

const UiPalette& uiPalette(UiTheme theme);
std::string_view uiThemeId(UiTheme theme);
UiTheme uiThemeFromId(std::string_view id);
std::string_view uiThemeLabelKey(UiTheme theme);

}  // namespace meshcore_linux
