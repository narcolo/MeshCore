# MeshCore for M5 CardputerZero

MeshCore for M5 CardputerZero runs on Debian Linux/ARM64 with the M5Stack CAP
LoRa-1262. It brings the MeshCore Companion radio service and a keyboard-first
LVGL app to the M5 CardputerZero's 320×170 display.

This checkout prepares the `1.19.0-gui0.2.1` App Store candidate. Its package and listing
are not published yet; the links below are the release destinations to use
after approval and publication.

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

The existing review captures include the reorganized Setup menu and manual radio
editor in English and Polish: [`docs/screenshots/store-v0.7/`](docs/screenshots/store-v0.7/). They remain applicable to the new version candidate.

## Release

The **`v1.19.0-gui0.2.1`** AppStore candidate is based on official MeshCore
Companion **v1.19.0**, upstream tag
[`companion-v1.19.0`](https://github.com/meshcore-dev/MeshCore/tree/companion-v1.19.0),
commit [`a2921870ce519bc05db29e1a8aa6d717ba19624c`](https://github.com/meshcore-dev/MeshCore/commit/a2921870ce519bc05db29e1a8aa6d717ba19624c).
The public release line consists of this upstream base plus Cardputer Zero
integration commits; it does not carry the private development history. The
Full package is prepared for the Cardputer Zero App Store and the GitHub
release; neither publication is complete yet.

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
  indicators; configurable display timeout; an incoming-message chime played
  by Companion even when the GUI is closed; and Setup controls for service
  status, Start/Stop, and start-on-boot.

Channel send acceptance means that the local Companion accepted the command;
it does not prove radio delivery. A direct message is marked Delivered only
when its matching protocol acknowledgement is received.

### What's new in GUI 0.2.1

- Share my position now labels the built-in Public channel correctly, preserves `#` for hashtag channels, and shows the destination in one concise line.
- Fixed an issue that prevented some repeaters from displaying their full Neighbours lists.
- Fixed outdated repeater Status values when login is required; the GUI now asks for login and ignores late replies for a different repeater.
- Introduced independent GUI and Companion version numbering; About shows Companion `1.19.0` and GUI `0.2.1` separately.

See [`docs/RELEASE_NOTES_v1.19.0-gui0.2.1.md`](docs/RELEASE_NOTES_v1.19.0-gui0.2.1.md) for the review-candidate release notes.


- **Setup → Radio setup** opens **Wizard**, **Manual setup**, or **Network
  (path, scope)**. The wizard reviews all proposed values before Apply. Manual
  setup edits the current frequency, bandwidth, spreading factor (SF), or
  coding rate (CR) without starting the wizard. Network edits path-hash length
  and Flood scope separately.
- The wizard can discover Flood scopes from reachable repeaters or accept a
  scope entered manually. Discovered repeaters are not added to Contacts.
- **Tools → GPS** groups **Share my position** and **GNSS Status**. Flood and
  Zero-hop Advert actions can each include a one-time current GPS fix after
  explicit confirmation. Position sharing is opt-in and does not change the
  saved Advert location policy.
- Setup groups service controls under **Companion**. The first row toggles
  **Start now** / **Stop now**; the second controls **Start on boot**.
- About reports Companion `1.19.0` and GUI `0.2.1`
  separately. GUI versioning rules are documented in
  [`docs/GUI_VERSIONING.md`](docs/GUI_VERSIONING.md); the feature list is in
  [`docs/CHANGELOG_GUI.md`](docs/CHANGELOG_GUI.md).

## License

MeshCore for M5 CardputerZero is licensed under the MIT License. Bundled
third-party components retain their respective licenses. See license.txt and
the third-party notices for details.

The Cardputer Zero contribution notice is in `NOTICE-CARDPUTER-ZERO.txt`.

## Feedback

This Linux port of MeshCore was developed with substantial AI assistance and
tested on physical M5 CardputerZero hardware. If you find a bug, have a question,
or want to suggest an improvement, please [open a GitHub issue](https://github.com/narcolo/meshcore-cardputer-zero/issues). For bug reports, include the version shown in Setup → About and the steps to reproduce the problem.

## Install and update

### Cardputer Zero App Store — recommended

Open **App Store**, find **MeshCore for M5 CardputerZero**, and choose
**Install** on a fresh device or **Update** on an existing installation. The
Full package installs the GUI and Companion together. On a fresh install, it
starts Companion immediately and enables it at boot. On an update, the
installer preserves whether Companion was running and whether it was enabled
at boot. It also preserves the existing node identity, radio settings,
channels, contacts, and saved GUI history. In either case, open **MeshCore**
from **AppLaunch** to use the GUI; enabling Companion at boot does not launch
the GUI.

### Manual .deb installation

After the release is published, download the Full ARM64 package from the
[`v1.19.0-gui0.2.1` GitHub release](https://github.com/narcolo/meshcore-cardputer-zero/releases/tag/v1.19.0-gui0.2.1):

`meshcore-companion_1.19.0.gui0.2.1_arm64.deb`

Save it in `~/Downloads` and install it on the Cardputer Zero:

```sh
sudo apt install "$HOME/Downloads/meshcore-companion_1.19.0.gui0.2.1_arm64.deb"
```

After installation, open **MeshCore** from **AppLaunch**. The release includes
a `.sha256` checksum file beside the package.

The package installs `meshcore-companion@<login>.service` as a
systemd system service, running Companion under the selected non-root desktop
account. On a fresh install it starts the service immediately and enables it
at boot. On upgrade it preserves the previous running and boot-enabled state.
The GUI is a separate AppLaunch application and is not started automatically.

## First-time radio setup

Power the M5 CardputerZero off before fitting the CAP LoRa-1262; it is not
hot-swappable. Secure the module and attach its LoRa antenna before powering
the device. On a fresh install, the Full package starts Companion immediately
and enables it at boot. Its BLE and TCP interfaces share the same Companion
identity and radio.

The recommended first-time path is the on-device **Setup → Radio setup →
Wizard**. It configures the radio without requiring a phone:

1. Open **Setup → Radio setup → Wizard**. Enter the node name shown to other
   mesh users.
2. Select the preset used by the local network. If none matches, choose
   **Customize** and enter its frequency, bandwidth, SF, and CR. All nodes
   that should communicate must use compatible radio settings and comply with
   local radio rules.
3. Choose the path-hash length. The wizard uses a preset's suggested value
   when provided.
4. Choose **Discover from repeaters** to ask reachable repeaters for Flood scopes,
   **Enter manually** if the network operator gave you a scope, or **No scope**
   when the network does not use one.
5. Review the node name, radio settings, path hash, and Flood scope. Settings
   are saved only after you select **Apply**.

For an existing installation, open **Setup → Radio setup → Manual setup** to
change one current radio value without running the wizard. Select **Frequency**,
**Bandwidth**, **SF**, or **CR** with F/X or the arrow keys. Enter edits the
frequency or opens the supported-value picker. Tab completes the draft; choose
**Apply** on the confirmation screen. Other radio values are retained and the
Companion read-back verifies the applied settings. Choose **Setup → Radio
setup → Network (path, scope)** to change path-hash length or Flood scope alone.

Preset and Flood scope are separate settings. Ask the local network operator
which parameters and scope to use. BLE setup is an alternative: connect to
Cardputer Zero with the official MeshCore mobile app, select the local
network's radio preset or enter its LoRa settings, save them, and verify
reception. Mobile-app menu labels vary by version. A channel can also have its
own scope, separate from the Companion's default Flood scope.

For the complete English and Polish menu paths, see the
[first-time setup guide](docs/CARDPUTER_ZERO_FIRST_TIME_SETUP.md).

## GPS and one-time location sharing

The saved receiver preference is under **Setup → GPS receiver** (Polish:
**Ustawienia → Odbiornik GPS**). Open **Tools → GPS → GNSS Status** to inspect
receiver state, satellites, coordinates, and fix age. **Tools → GPS → Share my
position** selects a channel or Chat contact and sends one position message
only after confirmation. Flood and Zero-hop Advert entries separately offer
**Without coordinates** or **With coordinates**. If GPS was Off, temporary
acquisition is stopped when the operation ends without changing the saved
preference. Opening these screens does not send coordinates.

The package does not install or change Linux kernel drivers, BlueZ, or device
permissions. Companion runs as a systemd **system service** named
`meshcore-companion@<login>.service`, under the selected non-root desktop
account. That account must have access to the image's SPI, I2C and GPIO device
nodes. The Bluetooth service and adapter must be available for BLE connections.

The TCP listener defaults to loopback at `127.0.0.1:5000`. TCP has no
network-layer authentication. LAN access is an explicit opt-in: configure
`MESHCORE_TCP_BIND` for the Companion service and restart it. For example,
`0.0.0.0` listens on all IPv4 interfaces; use it only on a trusted LAN and do
not forward port 5000 to the Internet.

## Upgrading

Download the newer Full ARM64 `.deb` and run the matching `sudo apt install`
command above. This updates both Companion and the GUI. Before
upgrading it makes a checksum-verified backup and preserves the existing node
identity, radio settings, channels, contacts, and saved GUI channel and
direct-message history. The installer preserves whether Companion was running
and whether it was enabled at boot. Existing user-service installations are
stopped and retired after the system service is confirmed running. Open
**MeshCore** from **AppLaunch** after the package upgrade; the service's boot
setting does not launch the GUI.

On a fresh install, there is no existing identity or history to preserve: the
Companion initializes its node data on first start and provides the built-in
Public channel. Configure the radio with the on-device wizard above and add or
join the channels used by your local network. BLE setup is an alternative.

### Companion-only installation

The repository can also produce a Companion-only archive for development,
but it is not part of this Full AppStore candidate and has not been validated
with the AppStore system-service packaging. It is not a supported install
option for this candidate.

## Build from a clean checkout

The source checkout vendors LVGL and the Linux hardware/radio dependencies.
The reproducible ARM64 build uses CMake 3.16 or newer, Make or Ninja, a host
C/C++ toolchain, `pkg-config`, `readelf` (from `binutils`), `tar`, `gzip`, and
`dpkg-deb`. BLE requires `gio-unix-2.0` development files. The cross-build uses
**Zig 0.17.1** and a Debian 13 ARM64 sysroot matching the Cardputer image
(AArch64, glibc 2.41). These are host build prerequisites; the sysroot and Zig
binary are supplied by the builder and are not bundled in this repository.

Clone the project repository and check out the combined upstream/GUI release tag:

```sh
git clone https://github.com/narcolo/meshcore-cardputer-zero.git meshcore-cardputer-zero
cd meshcore-cardputer-zero
git checkout v1.19.0-gui0.2.1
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
  -DMESHCORE_LINUX_LVGL=ON
cmake --build build-release-arm64 -j4 \
  --target meshcore-native-linux-companion-real-radio meshcore-linux-lvgl-app
```

The binaries are written under `build-release-arm64/`. Package both in the
Full archive and build the Debian package with:

```sh
mkdir -p release-assets
packaging/cardputer-zero/package-release.sh \
  build-release-arm64/meshcore-native-linux-companion-real-radio \
  build-release-arm64/meshcore-linux-lvgl-app release-assets
packaging/cardputer-zero-deb/build-full-deb.sh \
  release-assets/meshcore-v1.19.0-gui0.2.1-full-linux-aarch64.tar.gz \
  release-assets
```

The `.deb` and source archive are written to `release-assets/`. The package
builder checks that both executables are AArch64. Generate the release
checksum with:

```sh
sha256sum release-assets/meshcore-companion_1.19.0.gui0.2.1_arm64.deb \
  > release-assets/meshcore-companion_1.19.0.gui0.2.1_arm64.deb.sha256
```

Run the disposable Full-package fresh-install and upgrade checks with:

```sh
bash tests/test_cardputer_zero_deb_package.sh \
  release-assets/meshcore-v1.19.0-gui0.2.1-full-linux-aarch64.tar.gz
```

The archive and Debian package are generated from the checked-out source and
the two ARM64 binaries. For a published release, attach the `.deb` and its
`.sha256` file to the matching GitHub Release. Release assets are not
committed to Git.

The upstream Companion version, independent GUI version, and optional Debian
package revision are tracked separately in `packaging/cardputer-zero-deb/`
and `platform/linux/app/gui-version`. CMake and the packaging scripts derive
the tag and package version from those inputs. About shows Companion `1.19.0`
and GUI `0.2.1`. See [`docs/GUI_VERSIONING.md`](docs/GUI_VERSIONING.md).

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
`v<upstream-version>-gui<gui-version>` for the validated release tag.
See [the upgrade workflow](docs/UPSTREAM_UPGRADE_WORKFLOW.md) for all script
inputs, outputs and resume details. Do not tag or publish before the hardware
acceptance checks pass.

## Release verification

The release source tracks the Companion service unit, installer scripts,
AppLaunch entry, and build/package commands so the ARM64 `.deb` can be
reproduced from a clean checkout. The App Store package and the GitHub `.deb`
are built from the same release source and carry the same Companion and GUI
versions.

## Licenses and upstream

This project adapts the official [MeshCore Companion](https://github.com/meshcore-dev/MeshCore)
under its upstream license. The Debian package includes notices for MeshCore,
RadioLib, LVGL, Twemoji, fonts, the Linux hardware layer and the incoming
chime. See `license.txt`, `third_party/RadioLib/LICENSE.txt`,
`third_party/lvgl/LICENCE.txt`, the LVGL font attribution files, and the
Linux hardware, audio, and Arduino-compatible dependency notices for the
exact license and attribution details.
