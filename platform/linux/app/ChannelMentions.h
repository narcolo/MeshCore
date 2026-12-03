#pragma once

#include <string>
#include <vector>

namespace meshcore_linux {

struct ChannelTextPart {
  std::string text;
  bool mention = false;
};

// Recognizes only complete, non-empty @[Name] forms. Invalid or incomplete
// forms remain ordinary text, preserving the exact wire/storage string.
inline std::vector<ChannelTextPart> parseChannelMentions(const std::string& text) {
  std::vector<ChannelTextPart> parts;
  size_t cursor = 0;
  size_t plain_start = 0;
  while (cursor + 2 < text.size()) {
    if (text[cursor] != '@' || text[cursor + 1] != '[') { ++cursor; continue; }
    const size_t close = text.find(']', cursor + 2);
    if (close == std::string::npos || close == cursor + 2) { ++cursor; continue; }
    const std::string name = text.substr(cursor + 2, close - cursor - 2);
    if (name.find_first_of("[\r\n") != std::string::npos) {
      cursor = close + 1;
      continue;
    }
    if (cursor > plain_start) parts.push_back({text.substr(plain_start, cursor - plain_start), false});
    parts.push_back({name, true});
    cursor = close + 1;
    plain_start = cursor;
  }
  if (plain_start < text.size()) parts.push_back({text.substr(plain_start), false});
  if (parts.empty() && !text.empty()) parts.push_back({text, false});
  return parts;
}

} // namespace meshcore_linux
