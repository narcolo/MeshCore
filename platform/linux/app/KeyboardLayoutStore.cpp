#include "KeyboardLayoutStore.h"

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sys/stat.h>
#include <utility>

namespace meshcore_linux {
namespace {
std::string defaultPath()
{
  const char *config = std::getenv("XDG_CONFIG_HOME");
  if (config && config[0] == '/') return std::string(config) + "/meshcore-cardputer/keyboard-layout";
  const char *home = std::getenv("HOME");
  if (home && home[0] == '/') return std::string(home) + "/.config/meshcore-cardputer/keyboard-layout";
  return {};
}
}

KeyboardLayoutStore::KeyboardLayoutStore(std::string path)
    : path_(path.empty() ? defaultPath() : std::move(path)) {}

KeyboardLayout KeyboardLayoutStore::load() const
{
  std::ifstream input(path_);
  std::string value;
  if (input >> value && value == "pl-programisty") return KeyboardLayout::PolishProgrammer;
  return KeyboardLayout::US;
}

bool KeyboardLayoutStore::save(KeyboardLayout layout, std::string& error) const
{
  if (path_.empty()) {
    error = "HOME/XDG_CONFIG_HOME is unavailable; keyboard layout is session-only";
    return false;
  }
  const std::filesystem::path path(path_);
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec || ::chmod(path.parent_path().c_str(), 0700) != 0) {
    error = "Cannot create keyboard settings directory";
    return false;
  }
  const std::string temporary = path_ + ".tmp";
  {
    std::ofstream output(temporary, std::ios::trunc);
    const char *value = layout == KeyboardLayout::PolishProgrammer ? "pl-programisty\n" : "us\n";
    if (!output || !(output << value) || !output.flush()) {
      error = "Cannot write keyboard layout setting";
      return false;
    }
  }
  if (::chmod(temporary.c_str(), 0600) != 0) {
    error = "Cannot secure keyboard layout setting";
    std::filesystem::remove(temporary, ec);
    return false;
  }
  std::filesystem::rename(temporary, path_, ec);
  if (ec) {
    error = "Cannot save keyboard layout setting";
    std::filesystem::remove(temporary, ec);
    return false;
  }
  error.clear();
  return true;
}

}  // namespace meshcore_linux
