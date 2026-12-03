#include "LanguageStore.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sys/stat.h>
#include <utility>

namespace meshcore_linux {
namespace {
std::string defaultPath()
{
  const char* config = std::getenv("XDG_CONFIG_HOME");
  if (config && config[0] == '/') return std::string(config) + "/meshcore-cardputer/language";
  const char* home = std::getenv("HOME");
  if (home && home[0] == '/') return std::string(home) + "/.config/meshcore-cardputer/language";
  return {};
}
}

LanguageStore::LanguageStore(std::string path)
    : path_(path.empty() ? defaultPath() : std::move(path)) {}

UiLanguage LanguageStore::load() const
{
  std::ifstream input(path_);
  std::string value;
  if (input >> value) {
    for (const auto& language : uiLanguages())
      if (language.id == value) return language.id;
  }
  return kEnglishLanguage;
}

bool LanguageStore::save(UiLanguage language, std::string& error) const
{
  if (path_.empty()) {
    error = "HOME/XDG_CONFIG_HOME is unavailable; language is session-only";
    return false;
  }
  const std::filesystem::path path(path_);
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec || ::chmod(path.parent_path().c_str(), 0700) != 0) {
    error = "Cannot create language settings directory";
    return false;
  }
  const std::string temporary = path_ + ".tmp";
  {
    std::ofstream output(temporary, std::ios::trunc);
    const bool registered = std::any_of(uiLanguages().begin(), uiLanguages().end(),
        [&](const UiLanguageEntry& entry) { return entry.id == language; });
    if (!registered || !output || !(output << language << '\n') || !output.flush()) {
      error = "Cannot write language setting";
      std::filesystem::remove(temporary, ec);
      return false;
    }
  }
  if (::chmod(temporary.c_str(), 0600) != 0) {
    error = "Cannot secure language setting";
    std::filesystem::remove(temporary, ec);
    return false;
  }
  std::filesystem::rename(temporary, path_, ec);
  if (ec) {
    error = "Cannot save language setting";
    std::filesystem::remove(temporary, ec);
    return false;
  }
  error.clear();
  return true;
}

}  // namespace meshcore_linux
