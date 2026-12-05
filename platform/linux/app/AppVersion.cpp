#include "AppVersion.h"

#include <fstream>
#include <string_view>

#ifndef MESHCORE_APP_VERSION
#define MESHCORE_APP_VERSION "development"
#endif

namespace meshcore_linux {
namespace {
constexpr std::string_view kReleasePrefix = "Release: ";
}

std::string appBuildVersion() { return MESHCORE_APP_VERSION; }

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
