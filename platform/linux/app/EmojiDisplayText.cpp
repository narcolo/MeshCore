#include "EmojiDisplayText.h"

extern "C" bool lv_font_emoji_has_codepoint(uint32_t codepoint);

namespace meshcore_linux {
namespace {
constexpr uint32_t kRegionalIndicatorA = 0x1F1E6;
constexpr uint32_t kFlagBase = 0xF0000;

int regionalIndicator(const unsigned char* p, size_t remaining)
{
  if (remaining < 4 || p[0] != 0xF0 || p[1] != 0x9F || p[2] != 0x87 ||
      p[3] < 0xA6 || p[3] > 0xBF) return -1;
  return p[3] - 0xA6;
}

void appendUtf8(std::string& out, uint32_t cp)
{
  out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
  out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
  out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
  out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
}
}  // namespace

std::string emojiDisplayText(std::string_view text)
{
  std::string out;
  out.reserve(text.size());
  size_t i = 0;
  while (i < text.size()) {
    const auto* p = reinterpret_cast<const unsigned char*>(text.data() + i);
    const size_t remaining = text.size() - i;
    const int first = regionalIndicator(p, remaining);
    const int second = first >= 0 && remaining >= 8 ? regionalIndicator(p + 4, remaining - 4) : -1;
    if (second >= 0) {
      const uint32_t flag = kFlagBase + static_cast<uint32_t>(first * 26 + second);
      if (lv_font_emoji_has_codepoint(flag)) appendUtf8(out, flag);
      else out.append(text.substr(i, 8));
      i += 8;
    } else {
      out.push_back(text[i++]);
    }
  }
  return out;
}

}  // namespace meshcore_linux
