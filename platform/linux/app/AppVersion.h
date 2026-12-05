#pragma once

#include <string>

namespace meshcore_linux {

// Build metadata is compiled into the GUI so About remains useful when the
// GUI is installed or updated separately from the Full Debian package.
std::string appBuildVersion();

// Prefer release metadata when present, and fall back to the version embedded
// in this executable when the manifest is absent or unreadable.
std::string appVersionFromReleaseManifest(
    const std::string& path = "/usr/share/doc/meshcore-companion/RELEASE-MANIFEST.txt");

}  // namespace meshcore_linux
