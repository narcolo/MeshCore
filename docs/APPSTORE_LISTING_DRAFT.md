# CardputerZero AppStore listing draft

Status: prepared for review; not submitted. A Store share code still needs to be
assigned. The Full package also needs a Store-compatible service unit before
submission.

- **App name:** MeshCore for Cardputer Zero
- **Package:** `meshcore-companion`
- **Candidate version:** `1.19.0.cardputer.zero.2`
- **Summary:** Keyboard-first MeshCore messaging for Cardputer Zero.
- **Description:** A native Linux MeshCore Companion and compact keyboard-driven
  LVGL app for M5Stack Cardputer Zero with the CAP LoRa-1262. Browse channels
  and contacts, send channel messages and direct messages, inspect repeater
  status and neighbours, and use English or Polish. The background Companion
  continues receiving messages when the GUI is closed. Configure LoRa settings
  from the official MeshCore mobile app over Bluetooth before use.
- **Categories:** Radio & Comms; Hardware & IoT
- **License:** MIT
- **Author:** Aleksei Rads (`narcolo`)
- **Icon:** `platform/linux/app/meshcore-native-linux.png` (128×128 PNG)
- **Screenshots:**
  - `docs/screenshots/release/channels-320x170.png`
  - `docs/screenshots/release/conversation-320x170.png`
  - `docs/screenshots/release/setup-320x170.png`
- **Permission declarations:** network: yes; additional hardware: yes (CAP
  LoRa-1262 and radio-related device interfaces); background service: yes;
  camera, microphone, IMU, external display: no.
- **Share code:** pending availability check and assignment.

## Preliminary package-policy review

The current Full `.deb` uses a systemd **user** unit in
`/usr/lib/systemd/user/meshcore-companion.service`. The published Developer
Center/AppBuilder guidance describes service packages using
`/usr/lib/systemd/system/<package>.service` and requires an explicit non-root
`User=` (or supported equivalent). The current user unit has no `User=` because
systemd user services already run as the logged-in user. Its location and
service declaration therefore do not match the documented Store checks. Do
not submit this package until the Store validator confirms a supported pattern
or a Store-compatible service packaging design is reviewed.
