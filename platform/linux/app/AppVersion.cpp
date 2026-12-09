#include "AppVersion.h"

#include <fstream>
#include <string_view>

#ifndef MESHCORE_APP_VERSION
#define MESHCORE_APP_VERSION "development"
#endif
#ifndef MESHCORE_GUI_VERSION
#define MESHCORE_GUI_VERSION "development"
#endif

namespace meshcore_linux {
namespace {
constexpr std::string_view kReleasePrefix = "Release: ";

#if defined(__has_attribute)
#if __has_attribute(retain)
__attribute__((used, retain))
#elif defined(__GNUC__)
__attribute__((used))
#endif
#elif defined(__GNUC__)
__attribute__((used))
#endif
const char kGuiVersion[] = MESHCORE_GUI_VERSION;
}

std::string appBuildVersion() { return MESHCORE_APP_VERSION; }
std::string appGuiVersion() { return kGuiVersion; }

AppReleaseInfo appReleaseInfo(std::string_view release_version) {
  constexpr std::string_view prefix = "v";
  constexpr std::string_view suffix = "-cardputer-zero.";
  const size_t marker = release_version.find(suffix);
  if (release_version.size() > prefix.size() && release_version.front() == 'v' &&
      marker != std::string_view::npos && marker > prefix.size() &&
      marker + suffix.size() < release_version.size()) {
    return {std::string(release_version.substr(prefix.size(), marker - prefix.size())),
            "." + std::string(release_version.substr(marker + suffix.size()))};
  }
  return {std::string(release_version), "unknown"};
}

std::string appVersionFromReleaseManifest(const std::string& path) {
  std::ifstream input(path);
  std::string line;
  while (std::getline(input, line)) {
    if (line.compare(0, kReleasePrefix.size(), kReleasePrefix) == 0) {
      std::string version = line.substr(kReleasePrefix.size());
      if (!version.empty() && version.back() == '\r') version.pop_back();
      if (version.size() > 1 && version.front() == 'v') return version;
    }
  }
  return appBuildVersion();
}

}  // namespace meshcore_linux
