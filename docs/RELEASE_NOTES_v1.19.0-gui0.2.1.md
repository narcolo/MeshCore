# MeshCore for CardputerZero — Companion 1.19.0 / GUI 0.2.1

Release tag: `v1.19.0-gui0.2.1`
Debian version: `1.19.0.gui0.2.1`
Package: `meshcore-companion_1.19.0.gui0.2.1_arm64.deb`

## Changes since the published .7 package

- Share my position displays its destination and action in one concise heading
  (for example, “Send position to: waska”); Polish uses the localized wording.
- Public is displayed without a `#`; hashtag channel names retain their
  prefix, while ordinary and private channel names are shown as stored.
- Fixed an issue that prevented some repeaters from displaying their full
  Neighbours lists. Valid AES-padded responses are decoded using their declared
  record count; malformed lengths and nonzero padding are still rejected.
- Fixed outdated Repeater Status information when login is required. Status
  and Neighbours now ask for login before sending requests, clear old Status
  values, and ignore late replies for a different repeater.
- Corrected Share my position destination labels, including the built-in
  Public channel name.
- Introduced independent GUI and Companion version numbering. About shows
  Companion `1.19.0` and GUI `0.2.1` separately.

## Carried forward from the .7 release

- On-device **Setup → Radio setup → Wizard**, **Manual setup**, and
  **Network (path, scope)** configuration.
- **Tools → GPS** with GNSS Status and one-time Share my position.
- Flood and Zero-hop Adverts with optional coordinates after explicit
  confirmation.
- Separate Companion service controls, themes, localization, and the compact
  status header.

The Full package installs the GUI and Companion system service. On a fresh
install it starts Companion immediately and enables it at boot. On upgrade it
preserves the prior service running and boot-enabled states, node data, radio
settings, contacts, channels, and saved GUI history. Autostart starts
Companion, not the GUI; open MeshCore from AppLaunch to use the interface.
