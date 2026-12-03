#include "ThemeStore.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sys/stat.h>
#include <utility>

namespace meshcore_linux {
namespace {
std::string defaultPath() {
  const char* config = std::getenv("XDG_CONFIG_HOME");
  if (config && config[0] == '/') return std::string(config) + "/meshcore-cardputer/theme";
  const char* home = std::getenv("HOME");
  if (home && home[0] == '/') return std::string(home) + "/.config/meshcore-cardputer/theme";
  return {};
}
}
ThemeStore::ThemeStore(std::string path) : path_(path.empty() ? defaultPath() : std::move(path)) {}
UiTheme ThemeStore::load() const {
  std::ifstream input(path_);
  std::string id;
  if (input >> id) return uiThemeFromId(id);
  return UiTheme::Default;
}
bool ThemeStore::save(UiTheme theme, std::string& error) const {
  if (path_.empty()) { error = "HOME/XDG_CONFIG_HOME is unavailable; theme is session-only"; return false; }
  const std::filesystem::path path(path_);
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec || ::chmod(path.parent_path().c_str(), 0700) != 0) { error = "Cannot create theme settings directory"; return false; }
  const std::string temporary = path_ + ".tmp";
  {
    std::ofstream output(temporary, std::ios::trunc);
    if (!output || !(output << uiThemeId(theme) << '\n') || !output.flush()) {
      error = "Cannot write theme setting"; std::filesystem::remove(temporary, ec); return false;
    }
  }
  if (::chmod(temporary.c_str(), 0600) != 0) { error = "Cannot secure theme setting"; std::filesystem::remove(temporary, ec); return false; }
  std::filesystem::rename(temporary, path_, ec);
  if (ec) { error = "Cannot save theme setting"; std::filesystem::remove(temporary, ec); return false; }
  error.clear(); return true;
}
}  // namespace meshcore_linux
