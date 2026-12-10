# CardputerZero GUI changelog

## 0.2.1 — fixes in progress

- Corrected **Share my position** destination labels: the built-in Public
  channel displays as `Public`, hashtag channels retain their stored `#`, and
  ordinary/private channel names are not given a hashtag prefix. This applies
  to the destination, confirmation, waiting, and result screens.
- Fixed Neighbours decoding for valid AES-aligned responses by reading the
  declared number of 11-byte records and accepting the expected zero padding.
  Malformed lengths and nonzero padding remain rejected; the nine-entry
  response is covered in tests and was verified on Cardputer Zero.
- Gated Repeater Status and Neighbours requests behind a confirmed login to
  the selected repeater. Before login, the screens say “Please login first” and
  send no request.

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

This is a release-candidate changelog. The `.7` package and its App Store
submission checks remain pending.
