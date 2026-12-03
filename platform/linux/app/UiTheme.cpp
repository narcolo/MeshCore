#include "UiTheme.h"

namespace meshcore_linux {
namespace {
// Default deliberately matches the installed dark-green GUI and compact header.
constexpr UiPalette kDefault{
  0x0b1119, 0x121d29, 0x172535, 0x1d3542, 0x50dfb1, 0xeff5f5, 0xa2b1bb, 0x2b3b49,
  0x163a3c, 0x0b1119, 0x263442, 0xff8d82, 0xffbd68,
  0x121d29, 0xeff5f5, 0xa2b1bb,
  0x121d29, 0xeff5f5, 0x1d6253, 0xeff5f5,
  0x50dfb1, 0xffbd68, 0xff8d82, 0xa2b1bb, 0x121d29, 0xfff2a8,
  0x39d98a, 0xf06464
};
constexpr UiPalette kDusk{
  0x11161d, 0x1a222c, 0x202b37, 0x2a394a, 0x91abc5, 0xe7edf2, 0xb2bfcc, 0x364452,
  0x293744, 0x101820, 0x303b47, 0xff9a8f, 0xe8bd7b,
  0x1a222c, 0xe7edf2, 0xc0cad4,
  0x1a222c, 0xe7edf2, 0x35495b, 0xf0f4f7,
  0x91abc5, 0xe8bd7b, 0xff9a8f, 0xb2bfcc, 0x17202a, 0xffedb0,
  0x39d98a, 0xf06464
};
constexpr UiPalette kPaper{
  0xf3efe6, 0xe7e1d5, 0xf8f5ee, 0xdce8f4, 0x3977b7, 0x242a31, 0x4b5661, 0xc8c1b5,
  // Match the unread channel badge: light lettering on the blue mention chip.
  0xd9e8f2, 0xf3efe6, 0xd7d2c8, 0xb53b32, 0x9a6418,
  0xf5f1e8, 0x242a31, 0x46515c,
  0xe7e1d5, 0x242a31, 0xc9dced, 0x183a55,
  0x39864c, 0xd29a2e, 0xb53b32, 0x66717c, 0xf8f5ee, 0xffd65c,
  0x278247, 0xc43b35
};
}

const UiPalette& uiPalette(UiTheme theme) {
  switch (theme) {
    case UiTheme::Dusk: return kDusk;
    case UiTheme::Paper: return kPaper;
    default: return kDefault;
  }
}

std::string_view uiThemeId(UiTheme theme) {
  switch (theme) {
    case UiTheme::Dusk: return "dusk";
    case UiTheme::Paper: return "paper";
    default: return "default";
  }
}

UiTheme uiThemeFromId(std::string_view id) {
  if (id == "dusk") return UiTheme::Dusk;
  if (id == "paper") return UiTheme::Paper;
  return UiTheme::Default;
}

std::string_view uiThemeLabelKey(UiTheme theme) {
  switch (theme) {
    case UiTheme::Dusk: return "setup.theme_dusk";
    case UiTheme::Paper: return "setup.theme_paper";
    default: return "setup.theme_default";
  }
}
}  // namespace meshcore_linux
