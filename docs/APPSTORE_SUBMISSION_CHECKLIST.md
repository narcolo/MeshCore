# AppStore submission checklist — v1.19.0-cardputer-zero.6

Do not submit until the following are checked on the exact final `.deb` and stock device.

## Package and listing

- [ ] Build `.deb` from a clean commit; verify its SHA-256 and exact package/About/manifest versions.
- [ ] Run the current Developer Center preliminary checker against that exact file; retain the full output.
- [ ] Confirm package installs its `meshcore-companion@.service` under `/usr/lib/systemd/system`, runs it as the non-root logged-in user, and contains no `/usr/lib/systemd/user` service or prohibited paths.
- [ ] Confirm `app-builder.json` schema, title uniqueness, and `MCZ6` share-code uniqueness in Developer Center. The code is only a proposal until the portal accepts it.
- [ ] Verify icon PNG is square 128–512 px and all three screenshot PNGs are 320×170 and contain only fictional content.
- [ ] Attach source repository and MIT license; verify packaged upstream and third-party notices.
- [ ] Complete the listing in `APPSTORE_LISTING_DRAFT.md` and proofread menu labels against the tested mobile-app version.

## Physical acceptance

- [ ] Fresh install on stock Cardputer Zero: Companion starts and is enabled at boot; MeshCore icon appears in AppLaunch.
- [ ] Reboot: launch GUI, verify green dot and exactly one Companion process.
- [ ] Verify BLE discovery/pairing from the official mobile app and radio parameter setup.
- [ ] With GUI closed, verify one incoming LoRa channel message and one DM are stored and each plays one chime.
- [ ] Upgrade from GitHub `.5` with a verified private backup; preserve identity, radio settings, channels, contacts, and channel/DM history; retain previous autostart preference and exactly one radio owner.
- [ ] Independently test Start, Stop, and Start on boot with stock user permissions; verify each state after reboot where applicable.
- [ ] Report the Android BLE 1,002-contact test separately. It is not a prerequisite to ordinary package installation, but remains pending until performed on a phone.

## Submission

- [ ] Review exact checker output and physical test evidence.
- [ ] Obtain approval of listing and package.
- [ ] Submit the package through Developer Center. For a first app, follow its current review process, including any required real-device demonstration video.
- [ ] Treat GitHub Release publication as a separate step; do not infer it from Store submission.
