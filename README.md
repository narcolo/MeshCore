# MeshCore for M5 CardputerZero

MeshCore for M5 CardputerZero runs on Debian Linux/ARM64 with the M5Stack CAP
LoRa-1262. It brings the MeshCore Companion radio service and a keyboard-first
LVGL app to the M5 CardputerZero's 320×170 display.

This is a native Linux adaptation of the official Companion, not a separate
mesh implementation. The Companion owns one `MyMesh` instance, identity,
contacts, channels and SX1262 radio. The LVGL app connects to that running
Companion over the official Companion TCP protocol. It does not initialize a
second radio or Companion instance.

## Screenshots

The images below are 320×170 LVGL simulator captures. Their channels, contacts
and message text are fictional fixtures; they contain no device identity,
callsign, private key, IP address or real conversation.

| Channels | Conversation | Setup |
|---|---|---|
| ![Channels screen](docs/screenshots/release/channels-320x170.png) | ![Conversation screen](docs/screenshots/release/conversation-320x170.png) | ![Setup screen](docs/screenshots/release/setup-320x170.png) |

## Release

This release is **`v1.19.0-cardputer-zero.2`**. Its source is based
on official MeshCore Companion **v1.19.0**, upstream tag
[`companion-v1.19.0`](https://github.com/meshcore-dev/MeshCore/tree/companion-v1.19.0),
commit [`a2921870ce519bc05db29e1a8aa6d717ba19624c`](https://github.com/meshcore-dev/MeshCore/commit/a2921870ce519bc05db29e1a8aa6d717ba19624c).
The release line consists of this upstream base plus one Cardputer Zero
integration commit; it does not carry the private development history.

### Included features

- One Linux Companion process with the SX1262 radio and the official MeshCore
  Companion protocol over BlueZ BLE and TCP. BLE is available to the official
  mobile app; the GUI uses TCP on `127.0.0.1:5000` by default.
- AppLaunch GUI for channels and contacts, channel creation/removal, channel
  and direct conversations, message replies, delivery acknowledgements,
  persistent local history, drafts during an app session, and unread counts.
- Keyboard-first navigation and multiline editing, English and Polish
  interface dictionaries, English/Polish keyboard layouts, Polish and
  Cyrillic glyphs, and emoji rendering for supported glyphs/sequences.
- Repeater contact tools: login, status, neighbours, and last received Advert
  path; Tools also provides repeater discovery and Flood/Zero-hop self-Adverts.
- Default, Dusk and Paper themes; clock, battery/charging and Companion
  indicators; configurable display timeout; and an incoming-message chime
  played by Companion even when the GUI is closed.

Channel send acceptance means that the local Companion accepted the command;
it does not prove radio delivery. A direct message is marked Delivered only
when its matching protocol acknowledgement is received.

## License

MeshCore for M5 CardputerZero is licensed under the MIT License. Bundled
third-party components retain their respective licenses. See license.txt and
the third-party notices for details.

The Cardputer Zero contribution notice is in `NOTICE-CARDPUTER-ZERO.txt`.

## Feedback

This Linux port of MeshCore was developed with substantial AI assistance and
tested on physical M5 CardputerZero hardware. If you find a bug, have a question,
or want to suggest an improvement, please [open a GitHub issue](https://github.com/narcolo/meshcore-cardputer-zero/issues). For bug reports, include the version shown in Setup → About and the steps to reproduce the problem.

## Install from GitHub Releases

Download the **Full ARM64** package from the
[MeshCore for M5 CardputerZero v1.19.0-cardputer-zero.2 release](https://github.com/narcolo/meshcore-cardputer-zero/releases/tag/v1.19.0-cardputer-zero.2):

`meshcore-companion_1.19.0.cardputer.zero.2_arm64.deb`

Save it in `~/Downloads`. On M5 CardputerZero, run this command in Terminal:

```sh
sudo apt install "$HOME/Downloads/meshcore-companion_1.19.0.cardputer.zero.2_arm64.deb"
```

The Full package installs the ARM64 Companion, configures and starts its user
systemd service, and installs the LVGL app and MeshCore icon in AppLaunch.
After the installer finishes, open **MeshCore** from **AppLaunch**. A SHA-256
checksum file is attached to the GitHub release beside the `.deb`.

## First-time radio setup

Power the M5 CardputerZero off before fitting the CAP LoRa-1262; it is not
hot-swappable. Secure the module and attach its LoRa antenna before powering
the device. The Full package starts the Companion service automatically. Its
BLE and TCP interfaces share the same Companion identity and radio.

Use the official MeshCore mobile app over Bluetooth to set the radio's LoRa
parameters:

1. Enable Bluetooth on the phone and open the MeshCore app.
2. Tap **Connect** in the top-right corner and select the device named
   `MeshCore-<node name>`.
3. After it connects and syncs, tap the settings gear. In **Settings**, scroll
   to **Radio Settings** and tap **Choose Preset**.
4. Select the preset used by your local MeshCore network. If the network uses
   custom parameters, choose **Custom** and enter its frequency, bandwidth,
   spreading factor, and coding rate. Choose parameters that comply with local
   radio rules. All nodes that need to communicate must use matching radio
   parameters.
5. Tap the checkmark in the top-right corner to save. In the app, open
   **Channels**, add or join the channel(s) used by your local network if
   needed, select one, and verify reception of a message from another node.

The menu labels above follow the [official MeshCore Quick Start Guide](https://files.liamcottle.net/MeshCore/Documentation/MeshCore_Quick_Start_Guide.pdf). The
exact mobile-app build used during earlier Cardputer hardware checks was not
recorded, so these labels need a final check against the app version used for
the release test.

Radio preset and region/flood scope are separate settings. Only set a scope if
the local network uses one; ask its operator which scope applies. In official
MeshCore mobile app versions that include the setting (added in app v1.43.0),
the companion default scope is under **Settings → Experimental Settings**;
see the [official default-scope note](https://blog.meshcore.io/2026/04/17/default-scope).
A channel can also have its own scope, separate from the companion default.
Configure a per-channel scope only when the network operator specifies it.
The M5 CardputerZero GUI does not configure LoRa radio parameters or
region/flood scopes.

The package does not install or change Linux kernel drivers, BlueZ, or device
permissions. The Companion user must be allowed to access the image's SPI,
I2C and GPIO device nodes, and the Bluetooth service and adapter must be
available for BLE connections.

The TCP listener defaults to loopback at `127.0.0.1:5000`. TCP has no
network-layer authentication. LAN access is an explicit opt-in: configure
`MESHCORE_TCP_BIND` for the Companion service and restart it. For example,
`0.0.0.0` listens on all IPv4 interfaces; use it only on a trusted LAN and do
not forward port 5000 to the Internet.

## Upgrading

Download the newer Full ARM64 `.deb` and run the same `sudo apt install`
command shown above with its filename. The package updates both Companion and
the GUI software. It makes a checksum-verified backup before upgrading and
preserves the existing node identity, radio settings, channels, contacts, and
saved GUI channel and direct-message history. The user systemd service keeps
its previous running and boot-start state. Open **MeshCore** from AppLaunch
after the package upgrade.

On a fresh install, there is no existing identity or history to preserve: the
Companion initializes its node data on first start and provides the built-in
Public channel. Configure the radio with the mobile-app steps above and add or
join the channels used by your local network.

### Companion-only installation

A Companion-only archive is prepared for installations that need the radio
service without the GUI. It uses the same Companion binary and service setup;
it omits the GUI and AppLaunch entry. The isolated packaging test verified
Companion-only installation, service-state setup, data preservation, and
adding the GUI later without restarting the service. The service and radio
have been exercised on M5 CardputerZero as part of the Full installation, but a
fresh physical Companion-only installation with no GUI has not been separately
validated for this release candidate. Companion-only artifacts are not yet
published.

## Build from a clean checkout

The source checkout vendors LVGL and the Linux hardware/radio dependencies.
The reproducible ARM64 build uses CMake 3.16 or newer, Make or Ninja, a host
C/C++ toolchain, `pkg-config`, `readelf` (from `binutils`), `tar`, `gzip`, and
`dpkg-deb`. BLE requires `gio-unix-2.0` development files. The cross-build uses
**Zig 0.17.1** and a Debian 13 ARM64 sysroot matching the Cardputer image
(AArch64, glibc 2.41). These are host build prerequisites; the sysroot and Zig
binary are supplied by the builder and are not bundled in this repository.

Clone the project repository and check out the release source:

```sh
git clone https://github.com/narcolo/meshcore-cardputer-zero.git meshcore-cardputer-zero
cd meshcore-cardputer-zero
git checkout v1.19.0-cardputer-zero.2
```

Run the host SimRadio and LVGL tests:

```sh
cmake -S . -B build-release-test -DCMAKE_BUILD_TYPE=Debug \
  -DMESHCORE_LINUX_TCP_TESTS=ON \
  -DMESHCORE_LINUX_SIM_RADIO_FD_BRIDGE=ON \
  -DMESHCORE_LINUX_LVGL=ON
cmake --build build-release-test -j4
ctest --test-dir build-release-test --output-on-failure
```

Set `ZIG` and `CARDPUTER_SYSROOT` to the local paths for Zig 0.17.1 and the
device-matched sysroot, then build the real-radio Companion and GUI:

```sh
ZIG=/path/to/zig-0.17.1/zig
CARDPUTER_SYSROOT=/path/to/cardputer-zero-debian13-sysroot
cmake -S . -B build-release-arm64 \
  -DCMAKE_TOOLCHAIN_FILE=cmake/cardputer-zero-cross.cmake \
  -DZIG_EXECUTABLE="$ZIG" \
  -DCARDPUTER_SYSROOT="$CARDPUTER_SYSROOT" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_FLAGS_RELEASE='-O3 -DNDEBUG -g0' \
  -DCMAKE_CXX_FLAGS_RELEASE='-O3 -DNDEBUG -g0' \
  -DCMAKE_EXE_LINKER_FLAGS_RELEASE='-Wl,-s' \
  -DMESHCORE_NATIVE_LINUX_REAL_RADIO=ON \
  -DMESHCORE_LINUX_BLE=ON \
  -DMESHCORE_LINUX_TCP=ON \
  -DMESHCORE_LINUX_MESSAGE_CHIME=ON \
  -DMESHCORE_LINUX_LVGL=ON \
  -DMESHCORE_APP_VERSION=v1.19.0-cardputer-zero.2
cmake --build build-release-arm64 -j4 \
  --target meshcore-native-linux-companion-real-radio meshcore-linux-lvgl-app
```

The binaries are written under `build-release-arm64/`. Package both in the
Full archive and build the Debian package with:

```sh
mkdir -p release-assets
packaging/cardputer-zero/package-release.sh \
  v1.19.0-cardputer-zero.2 \
  build-release-arm64/meshcore-native-linux-companion-real-radio \
  build-release-arm64/meshcore-linux-lvgl-app release-assets
packaging/cardputer-zero-deb/build-full-deb.sh \
  release-assets/meshcore-v1.19.0-cardputer-zero.2-full-linux-aarch64.tar.gz \
  release-assets
```

The `.deb` and source archive are written to `release-assets/`. The package
builder checks that both executables are AArch64. Generate the release
checksum with:

```sh
sha256sum release-assets/meshcore-companion_1.19.0.cardputer.zero.2_arm64.deb \
  > release-assets/meshcore-companion_1.19.0.cardputer.zero.2_arm64.deb.sha256
```

Run the disposable Full-package fresh-install and upgrade checks with:

```sh
bash tests/test_cardputer_zero_deb_package.sh \
  release-assets/meshcore-v1.19.0-cardputer-zero.2-full-linux-aarch64.tar.gz
```

The archive and Debian package are generated from the checked-out source and
the two ARM64 binaries. For a published release, attach the `.deb` and its
`.sha256` file to the matching GitHub Release. Release assets are not
committed to Git.

## Updating to a newer upstream release

The `cardputer-zero` branch is based on an official MeshCore release tag.
Use the upgrade helper to verify and fetch the selected official Companion tag,
create an isolated upgrade worktree, merge it, run the tests, build both ARM64
binaries, and produce the Full `.deb`:

```sh
export ZIG_EXECUTABLE=/path/to/zig-0.17.1/zig
export CARDPUTER_SYSROOT=/path/to/cardputer-zero-debian13-arm64-sysroot
tools/upgrade-upstream.sh companion-v1.19.0
```

If the merge conflicts, the script leaves the upgrade branch and worktree in
place and prints their exact paths. Resolve and stage the conflicts, finish the
merge, and resume the build with:

```sh
cd /path/printed/by/the/script
git merge --continue
/path/to/cardputer-zero/tools/upgrade-upstream.sh companion-v1.19.0 --resume "$PWD"
```

Review Companion protocol, transport, radio, persistence and dependency changes
in the resulting merge. Verify the Full package on M5 CardputerZero before merging
the upgrade branch back into `cardputer-zero`. Use
`v<upstream-version>-cardputer-zero.<revision>` for the validated release tag.
See [the upgrade workflow](docs/UPSTREAM_UPGRADE_WORKFLOW.md) for all script
inputs, outputs and resume details. Do not tag or publish before the hardware
acceptance checks pass.

## Release verification status

- The native SimRadio/LVGL and package tests cover Companion protocol flow,
  GUI behavior, and fresh/upgrade installer state in disposable test homes.
- The v1.18 Full package was previously upgraded on the development Cardputer
  Zero and its AppLaunch, BLE, channel and private-channel messaging checks passed.
- The v1.19 Full package passed the disposable fresh-install and upgrade tests,
  preserving fixture identity/configuration, channels, contacts and GUI history.
- The Full ARM64 package was built from commit
  `78fc58b15e296eae6c0c974f76c26264aa1864ae` and installed over
  `1.19.0.cardputer.zero.1` on M5 CardputerZero. AppLaunch opens MeshCore and
  Setup → About shows `v1.19.0-cardputer-zero.2`.
- The upgrade kept the Companion service enabled and running with exactly one
  process. The node identity, radio settings, channels, contacts and saved GUI
  history match the immediate pre-upgrade backup.
- BLE discovery and public/private channel messaging were verified on this
  device with the preceding 1.19 package. They were not repeated after the
  `.2` upgrade. A clean-image install and terminal-free installation are not
  verified; the Full `.deb` currently uses the documented Terminal command.
- After the upgrade, AppLaunch once displayed inverted colors following a
  MeshCore session. A device reboot restored normal colors. The display-state
  transition has not yet been reproduced or fully diagnosed.

## Licenses and upstream

This project adapts the official [MeshCore Companion](https://github.com/meshcore-dev/MeshCore)
under its upstream license. The Debian package includes notices for MeshCore,
RadioLib, LVGL, Twemoji, fonts, the Linux hardware layer and the incoming
chime. See `license.txt`, `third_party/RadioLib/LICENSE.txt`,
`third_party/lvgl/LICENCE.txt`, the LVGL font attribution files, and the
Linux hardware, audio, and Arduino-compatible dependency notices for the
exact license and attribution details.
