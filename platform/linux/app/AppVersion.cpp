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
  constexpr std::string_view gui_marker = "-gui";
  const size_t marker = release_version.find(gui_marker);
  if (release_version.size() > 1 && release_version.front() == 'v' &&
      marker != std::string_view::npos && marker > 1 &&
      marker + gui_marker.size() < release_version.size()) {
    return {std::string(release_version.substr(1, marker - 1))};
  }
  // Keep the new About screen useful when the manifest belongs to an older
  // installed package during a staged update.
  constexpr std::string_view old_marker = "-cardputer-zero.";
  const size_t old = release_version.find(old_marker);
  if (release_version.size() > 1 && release_version.front() == 'v' &&
      old != std::string_view::npos && old > 1 && old + old_marker.size() < release_version.size())
    return {std::string(release_version.substr(1, old - 1))};
  return {std::string(release_version)};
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
