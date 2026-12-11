# CardputerZero GUI changelog

## 0.2.1 — `v1.19.0-gui0.2.1` review candidate

- Corrected **Share my position** destination labels: the built-in Public
  channel displays as `Public`, hashtag channels retain their stored `#`, and
  ordinary/private channel names are not given a hashtag prefix. This applies
  to the destination, confirmation, waiting, and result screens.
- Fixed an issue that prevented some repeaters from displaying their full
  Neighbours lists. The decoder reads the declared number of 11-byte records
  and accepts the expected AES zero padding while still rejecting malformed
  lengths and nonzero padding. The nine-entry case is tested and was verified
  on Cardputer Zero.
- Fixed outdated Repeater Status information when login is required. Status
  and Neighbours now ask for login before sending requests, clear old Status
  values, and ignore late replies for a different repeater.
- Introduced independent GUI and Companion version numbering. About shows
  Companion `1.19.0` and GUI `0.2.1` separately.

This GUI version is paired with Companion 1.19.0. The package and Store
validation for this review candidate are pending.

## 0.2.0 — `v1.19.0-cardputer-zero.7` review candidate

Since GUI 0.1.0 / the published `.6` release:

- Added **Setup → Radio setup** with a guided first-time wizard, manual editing
  of frequency, bandwidth, SF, and CR, and a separate path-hash/Flood-scope
  screen. Wizard changes are reviewed before applying.
- Added Flood-scope discovery from repeaters, with manual entry and no-scope
  choices when discovery does not return a usable list.
- Grouped **Share my position** and **GNSS Status** under **Tools → GPS**.
- Added one-time GPS coordinates to Flood and Zero-hop Adverts after explicit
  confirmation; the stored Advert location policy remains unchanged.
- Split Companion service controls into **Setup → Companion** and clarified
  the separate Start now/Stop now and Start on boot actions.
- About now displays the upstream Companion version, CardputerZero release,
  and independent GUI version.

This changelog describes GUI changes. GUI `0.2.1` is currently a local review
candidate; exact-package Store validation and device acceptance remain pending.
