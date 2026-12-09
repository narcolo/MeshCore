# MeshCore for M5 CardputerZero — v1.19.0-cardputer-zero.7

This release keeps the upstream MeshCore Companion base at **1.19.0** and
updates the independent CardputerZero GUI to **0.2.0**. The Debian package
version is **1.19.0.cardputer.zero.7**.

## New in .7

- **On-device radio wizard:** **Setup → Radio setup → Wizard** configures the
  node name, a matching preset or customized radio profile, path-hash length,
  and Flood scope. **Review and apply** shows the proposed values before
  saving. Flood scope can be found with **Discover from repeaters**, entered
  with **Enter manually**, or disabled with **No scope**.
- **Manual radio editor:** **Setup → Radio setup → Manual setup** changes
  frequency, bandwidth, SF, or CR without running the wizard. Other radio
  fields are preserved and applied values are read back from Companion.
- **Network settings:** **Setup → Radio setup → Network (path, scope)** changes
  path-hash length or Flood scope without changing the node name or radio
  profile.
- **GPS tools:** **Tools → GPS → GNSS Status** shows receiver state and fix
  details. **Tools → GPS → Share my position** lets the user choose a channel
  or Chat contact and confirm one position message.
- **Advert coordinates:** **Tools → Flood Advert** and **Tools → Zero-hop
  Advert** can include one current GPS fix after explicit confirmation. This
  does not change the saved Advert location policy.
- **Clearer menus and versions:** Companion controls are grouped under
  **Setup → Companion**; About shows the Companion, CardputerZero, and GUI
  versions separately.

Coordinates are not added to normal messages or Adverts automatically. If GPS
was Off before a one-time location action, the saved Off preference is
restored when that action completes.

The Full package is available through the Cardputer Zero App Store and as an
ARM64 `.deb` in the GitHub release. The App Store update and GitHub asset use
the same release version and package build.

## Carried forward from .6

The Full package installs Companion as a system service running under the
selected non-root account and registers MeshCore in AppLaunch. On fresh install
it starts Companion immediately and enables it at boot. On upgrade the
installer preserves whether Companion was running and enabled at boot, along
with existing node data and GUI message history. Open **MeshCore** from
**AppLaunch** to use the GUI; the service does not launch the GUI.
