# Third-party notice: RadioLib

This directory is a vendored copy of [jgromes/RadioLib](https://github.com/jgromes/RadioLib)'s
`src/` tree and its own `LICENSE.txt` (MIT, Copyright (c) 2018 Jan Gromeš —
see `LICENSE.txt` in this directory for the full text).

**Provenance**: copied verbatim from the exact snapshot previously vendored
by `upstream/CardMesh/third_party/RadioLib` (CardMesh is MIT-licensed,
Copyright (c) 2026 Max Hayim; RadioLib is CardMesh's own third-party
dependency, not CardMesh's own authored code — CardMesh's license does not
apply to it). This project no longer depends on the CardMesh submodule for
anything, including this copy; it is copied here, byte-for-byte, rather
than re-fetched from RadioLib's own upstream tags, because this exact
snapshot (version string `7.7.1.0`, reports as such via
`RADIOLIB_VERSION_*` in `src/BuildOpt.h`, though not byte-identical to
RadioLib's own `7.7.1` git tag — it appears to be a slightly newer
untagged snapshot) is the one this project has already built and native-
tested against (see `PHASE1B_IMPLEMENTATION_REPORT.md` and
`PHASE1B_RUNTIME_INTEGRATION_REPORT.md`). Switching to a different RadioLib
snapshot was deliberately avoided here to not introduce an unverified
behavior change alongside this otherwise purely organizational migration.

Not modified in any way from the copied snapshot. If this project ever
needs a newer RadioLib release, that should be a deliberate, separately
tested update — e.g. replacing this directory's contents with a tagged
release from RadioLib's own repository, with its own build+test pass
before being trusted.
