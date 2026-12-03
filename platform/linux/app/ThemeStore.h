#pragma once

#include "UiTheme.h"
#include <string>

namespace meshcore_linux {
class ThemeStore {
 public:
  explicit ThemeStore(std::string path = {});
  UiTheme load() const;
  bool save(UiTheme theme, std::string& error) const;
  const std::string& path() const { return path_; }
 private:
  std::string path_;
};
}  // namespace meshcore_linux
