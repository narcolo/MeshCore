# CardputerZero GUI versioning

The LVGL GUI has an independent `MAJOR.MINOR.PATCH` version. It is separate
from both the Debian package version and the upstream MeshCore Companion
version.

For GUI releases:

- Increment **PATCH** for fixes and UI polish only.
- Increment **MINOR** and reset PATCH when adding a user-facing capability.
- Use **1.0.0** for the first GUI release that is formally designated stable.
  Publishing a `0.x` build through the App Store is acceptable.
- Bump once per release. An upstream MeshCore upgrade alone does not change the
  GUI version.

The GUI version has one source setting: [`platform/linux/app/gui-version`](../platform/linux/app/gui-version).
CMake reads that file and embeds the value in the GUI. About displays the
embedded value; packaging checks that the binary and release manifest agree
with the same file. Do not copy the GUI version into the Debian package version
or the upstream Companion version.

For the `.7` review candidate:

| Component | Version |
|---|---|
| CardputerZero GUI | `0.2.0` |
| Debian package | `1.19.0.cardputer.zero.7` |
| Upstream MeshCore Companion | `1.19.0` |

The `.7` GUI version adds user-facing radio configuration and location tools
since `.6`, so it advances from `0.1.0` to `0.2.0`.

The follow-up `gui-v0.2.1` development branch contains GUI fixes only. It does
not change the `.7` package metadata or redefine the version recorded for the
`.7` release candidate. Any package release containing these fixes must use
GUI `0.2.1` consistently in its GUI build and About screen.
