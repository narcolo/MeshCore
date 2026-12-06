# AppStore listing draft — review only

**Title:** MeshCore for M5 CardputerZero
**Summary:** MeshCore radio Companion and keyboard-first messaging app for CardputerZero.
**Categories:** Radio & Comms; Hardware & IoT
**License:** MIT
**Share code proposal:** `MCZ6` (must be accepted as unique by Developer Center at submission)
**Source:** https://github.com/narcolo/meshcore-cardputer-zero
**Version:** `1.19.0.cardputer.zero.6` / About: `v1.19.0-cardputer-zero.6`

## Description

Full MeshCore package for M5 CardputerZero running Linux/ARM64 with the CAP LoRa-1262. Installs the Linux Companion as a background system service and the keyboard-driven LVGL app in AppLaunch. The Companion starts during installation and is enabled at boot. The GUI provides channels, contacts, direct messages, persistent local history, repeater tools, and Companion status and service controls. The Companion remains running when the GUI closes and provides BLE access to the official MeshCore mobile app.

**Hardware required:** M5 CardputerZero and CAP LoRa-1262 with a suitable LoRa antenna. Radio parameters must comply with local regulations and match the MeshCore network.

**First radio setup:** Install the CAP with the device powered off and attach its antenna. Pair from the official MeshCore mobile app over Bluetooth. Open the Companion's settings, choose the local network's radio preset under Radio Settings → Choose Preset, or choose Custom and enter the network's parameters, then save. Configure region/flood scope separately only if the network operator requires it. Confirm reception from another node. The Cardputer GUI does not configure LoRa parameters or scope.

**Support:** Report bugs and suggestions at https://github.com/narcolo/meshcore-cardputer-zero/issues. Include the version shown in Setup → About and steps to reproduce.

**License:** MeshCore for M5 CardputerZero is licensed under the MIT License. Bundled third-party components retain their respective licenses; see `license.txt` and the package's third-party notices.

## Setup controls

On the stock Cardputer Zero image tested for this candidate, Setup reports Companion state and offers Start/Stop and Start on boot controls for the fixed `meshcore-companion@<login>.service` unit. Requests use non-interactive `sudo -n` with fixed systemctl verbs/unit; they do not accept arbitrary commands. If device policy denies a request, the GUI reports that operation failure while continuing to show service status. The exact candidate still needs its physical permission check before submission.

## Screenshots

All are native 320×170 simulator captures with fictional channels, contacts, and messages:

- `docs/screenshots/release/channels-320x170.png`
- `docs/screenshots/release/conversation-320x170.png`
- `docs/screenshots/release/setup-320x170.png`
