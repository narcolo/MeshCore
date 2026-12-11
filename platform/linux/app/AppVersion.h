#pragma once

#include <string>
#include <string_view>

namespace meshcore_linux {

// Build metadata is compiled into the GUI so About remains useful when the
// GUI is installed or updated separately from the Full Debian package.
std::string appBuildVersion();
std::string appGuiVersion();

struct AppReleaseInfo {
  std::string companion_version;
};

// Extract the upstream Companion version from v<upstream>-gui<gui>.
AppReleaseInfo appReleaseInfo(std::string_view release_version);

// Prefer release metadata when present, and fall back to the version embedded
// in this executable when the manifest is absent or unreadable.
std::string appVersionFromReleaseManifest(
    const std::string& path = "/usr/share/doc/meshcore-companion/RELEASE-MANIFEST.txt");

}  // namespace meshcore_linux
