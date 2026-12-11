# App Store listing draft — v1.19.0-gui0.2.1 review

**Title:** MeshCore for M5 CardputerZero

**Summary:** MeshCore Companion runs in the background, even when the GUI is closed.

**Categories:** Radio & Comms; Hardware & IoT

**License:** MIT

**Permanent share code:** `MCZP`

**Source:** https://github.com/narcolo/meshcore-cardputer-zero

**Candidate versions:** Debian `1.19.0.gui0.2.1`; About `v1.19.0-gui0.2.1`; GUI `0.2.1`; upstream Companion `1.19.0`

**Package status (review note):** This is an uncommitted local review
candidate. Developer Center validation and exact-package hardware acceptance
remain pending. Do not submit this draft until the rebuilt artifact and source
commit have been reviewed.

**Polish summary:** Companion MeshCore działa w tle także po zamknięciu GUI.

## Description

MeshCore Companion runs in the background, even when the GUI is closed. This independent Linux port based on upstream MeshCore Companion installs a systemd system service that runs under the selected non-root account, plus a keyboard-driven LVGL app in AppLaunch. On a fresh install, the package starts Companion immediately and enables it at boot. On an update, the installer preserves whether Companion was running and whether it was enabled at boot. Autostart starts Companion, not the GUI. Open MeshCore from AppLaunch to read and send messages or manage the service.

The Companion keeps the node identity and radio available to the GUI over local TCP and to the official MeshCore mobile app over Bluetooth LE. Setup → Companion contains **Start now/Stop now** and **Start on boot** controls.

In this release, **Setup → Radio setup → Wizard** configures the node name, a matching radio preset or custom frequency/bandwidth/SF/CR, path-hash length, and Flood scope, then shows **Review and apply**. Scope choices are **Discover from repeaters**, **Enter manually**, and **No scope**. **Setup → Radio setup → Manual setup** edits frequency, bandwidth, SF, or CR while keeping the other radio values. **Setup → Radio setup → Network (path, scope)** edits path-hash length and Flood scope separately.

### What's new in GUI 0.2.1

What's new in GUI 0.2.1:

- Fixed an issue that prevented some repeaters from displaying their full Neighbours lists.
- Fixed outdated repeater Status information when login is required.
- Introduced independent GUI and Companion version numbering.
- Corrected Share my position destination labels, including the built-in Public channel.

**Tools → GPS → GNSS Status** shows receiver state, satellites, coordinates, and fix age. **Tools → GPS → Share my position** lets the user choose a channel or Chat contact and confirm one position message. **Tools → Flood Advert** and **Tools → Zero-hop Advert** can include one current GPS fix after explicit confirmation. Coordinates are not added to ordinary messages or Adverts automatically, and a one-time location Advert does not change the saved Advert location policy.

### Hardware required

M5 CardputerZero running Linux/ARM64, an M5Stack CAP LoRa-1262, and a suitable LoRa antenna. Radio settings must match the intended mesh network and comply with local regulations.

### First radio setup

Install the CAP while the Cardputer is powered off and attach its antenna. In MeshCore, the primary first-time path is **Setup → Radio setup → Wizard**. Existing users can open **Setup → Radio setup → Manual setup** to change one radio field while retaining the others. BLE is an alternative: connect with the official mobile app, select the local radio preset or enter its LoRa settings, save, and verify reception. Ask the local network operator whether a Flood scope is required. Full steps and Polish menu labels are in `docs/CARDPUTER_ZERO_FIRST_TIME_SETUP.md`.

### Support and license

Report bugs, questions, or suggestions at https://github.com/narcolo/meshcore-cardputer-zero/issues. For bug reports, include the version shown in Setup → About and steps to reproduce.

MeshCore for CardputerZero is licensed under the MIT License. Bundled third-party components retain their respective licenses; see `license.txt` and the package's third-party notices.

### Polish description draft

MeshCore Companion działa w tle nawet po zamknięciu okna aplikacji. Ten niezależny port Linux oparty na upstream MeshCore Companion instaluje usługę Companion oraz obsługiwaną klawiaturą aplikację LVGL w AppLaunch. Gdy Autostart jest włączony, Companion uruchamia się przy starcie systemu i odbiera wiadomości mesh bez otwierania GUI ani połączenia telefonu. Autostart uruchamia usługę Companion, nie GUI.

What's new in GUI 0.2.1: poprawiono wyświetlanie list sąsiadów i nieaktualnych danych Status repeatera, dodano niezależną numerację GUI i Companion oraz poprawiono nazwy celu udostępniania pozycji. Wcześniejsze funkcje obejmują kreator i ręczną konfigurację radia, wykrywanie zakresów Flood, GNSS Status, jednorazowe udostępnianie pozycji oraz opcjonalne współrzędne w Advert Flood i Zero-hop. Pozycja jest wysyłana wyłącznie po potwierdzeniu przez użytkownika.

Wymagany sprzęt: M5 CardputerZero, CAP LoRa-1262 i antena LoRa. Instrukcja konfiguracji po polsku jest w `docs/CARDPUTER_ZERO_FIRST_TIME_SETUP.md`.

## Setup controls and verification note

Start/Stop and Start on boot were verified on CardputerZero hardware in the
previous release work. The exact GUI `0.2.1` candidate has not yet been
checked by Developer Center or installed on the device. Boot-to-receive with
the GUI never opened remains a separate hardware check unless verified end to
end for this candidate.

## Screenshots

All captures are native 320×170 simulator images using fictional data. Proposed core listing set:

1. `docs/screenshots/release/channels-320x170.png`
2. `docs/screenshots/release/conversation-320x170.png`
3. `docs/screenshots/release/setup-320x170.png` (refreshed for the new Setup menu)

Additional Radio setup review captures show manual radio editing, Companion controls, and GPS in English and Polish under `docs/screenshots/store-v0.7/`. They remain applicable because GUI `0.2.1` does not change those layouts. The About version captures are regenerated for this candidate.
