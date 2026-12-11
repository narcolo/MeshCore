# MeshCore for CardputerZero versioning

## Independent version inputs

The upstream Companion and the CardputerZero GUI have separate versions:

- [`packaging/cardputer-zero-deb/upstream-version`](../packaging/cardputer-zero-deb/upstream-version)
  records the official Companion version.
- [`platform/linux/app/gui-version`](../platform/linux/app/gui-version)
  records the GUI MAJOR.MINOR.PATCH version.
- [`packaging/cardputer-zero-deb/package-revision`](../packaging/cardputer-zero-deb/package-revision)
  records an optional Debian-only revision. `0` means no suffix; `1` and
  higher produce Debian revisions `-1`, `-2`, and so on.

`packaging/cardputer-zero-deb/versioning.sh` derives all release identifiers:

| Identifier | Derived format | Current candidate |
|---|---|---|
| Upstream Companion | `MAJOR.MINOR.PATCH` | `1.19.0` |
| GUI | `MAJOR.MINOR.PATCH` | `0.2.1` |
| Git tag / About app version | `v<upstream>-gui<gui>[-pkgN]` | `v1.19.0-gui0.2.1` |
| GitHub release title | `MeshCore <upstream> · GUI <gui>` | `MeshCore 1.19.0 · GUI 0.2.1` |
| Debian / AppBuilder version | `<upstream>.gui<gui>[-revision]` | `1.19.0.gui0.2.1` |
| Full package filename | `meshcore-companion_<Debian version>_arm64.deb` | `meshcore-companion_1.19.0.gui0.2.1_arm64.deb` |

The package ID remains `meshcore-companion`; the AppStore share code remains
`MCZP`. This does not change application identity, install paths, or service
configuration. Historical tags and published versions are immutable.

## Incrementing versions

- Increment GUI **PATCH** for bug fixes and UI polish.
- Increment GUI **MINOR** and reset PATCH when adding a user-facing capability.
- Use GUI **1.0.0** for the first release designated stable. Publishing 0.x is
  allowed.
- An upstream-only Companion update changes `upstream-version`, leaves
  `gui-version` unchanged, and therefore produces a new combined tag.
- A Linux Companion, packaging, or installer-only fix can bump
  `package-revision` without changing the GUI version. Debian/APT sees the
  incremented `-N` package revision. To keep Git tags immutable, a nonzero
  package revision also adds `-pkgN` to the Git tag and names that revision in
  the release title. For example, package revision `1` produces tag
  `v1.19.0-gui0.2.1-pkg1`, title
  `MeshCore 1.19.0 · GUI 0.2.1 · package revision 1`, and Debian version
  `1.19.0.gui0.2.1-1`.
- Bump GUI once per release; it stays independent from Debian and upstream
  versions.

The current candidate is Companion `1.19.0`, GUI `0.2.1`, Debian
`1.19.0.gui0.2.1`, package revision `0`. It supersedes the published Debian
version `1.19.0.cardputer.zero.7` according to `dpkg --compare-versions`.

## Build and update workflow

Build scripts source the tracked values and derive the tag, manifest, Debian
version, filename, and About version. Do not manually type those values into
release build commands. After merging an upstream Companion tag, update
`upstream-version` to that official version. Keep `gui-version` unchanged for
an upstream-only update. Run tests and the release-profile/package checks,
build the Full ARM64 package, and verify an upgrade from the prior Full package
in the disposable harness before hardware review.

App Store update ordering is checked by the Developer Center. The local project
does not contain its server-side validator; confirm that the portal accepts a
version format before submission. Debian/APT compatibility is independently
verified by `dpkg --compare-versions` and the package tests.

The current Developer Center form exposes the title, summary, full description,
categories, author, license, share code, permissions, icon, and screenshots. It
does not expose a dedicated release-notes/changelog field in the current form,
so include a short “What's new” section in the detailed description. Recheck
the portal before future submissions.
