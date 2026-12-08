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
  std::string cardputer_release;
};

// Split the package's canonical vX.Y.Z-cardputer-zero.N version into its
// upstream Companion version and Cardputer Zero release number.
AppReleaseInfo appReleaseInfo(std::string_view release_version);

// Prefer release metadata when present, and fall back to the version embedded
// in this executable when the manifest is absent or unreadable.
std::string appVersionFromReleaseManifest(
    const std::string& path = "/usr/share/doc/meshcore-companion/RELEASE-MANIFEST.txt");

}  // namespace meshcore_linux
