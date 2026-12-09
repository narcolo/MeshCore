# CardputerZero GUI changelog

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
