#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace meshcore_linux {

// Display-only transformation: regional-indicator pairs are mapped to a
// Twemoji flag glyph. Persisted and transmitted UTF-8 remains untouched.
std::string emojiDisplayText(std::string_view text);

}  // namespace meshcore_linux
