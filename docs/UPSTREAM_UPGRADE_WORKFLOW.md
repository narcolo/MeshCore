# Preparing an upstream Companion upgrade

This workflow keeps the public `cardputer-zero` release line separate from
private development history. It verifies an explicit official Companion tag,
creates a dedicated worktree, merges the upstream tag, and builds/tests the
result before producing a Full ARM64 Debian package.

## Requirements

- A clean clone with the `cardputer-zero` branch checked out.
- An `upstream` remote pointing to `https://github.com/meshcore-dev/MeshCore.git`.
- Git, Bash, CMake, Ninja or Make, a C/C++ toolchain, `pkg-config`, `gio-unix-2.0`
  development files, `dpkg-deb`, `readelf`, and the repository's pinned LVGL
  submodule checkout.
- Zig 0.17.1 and the Debian 13 ARM64 Cardputer Zero sysroot used by the
  repository cross-compilation toolchain.

Set the toolchain paths for the current shell, then run the helper with the
exact upstream Companion tag (the tag is required; the script has no implicit
latest-version default):

```sh
export ZIG_EXECUTABLE=/path/to/zig-0.17.1/zig
export CARDPUTER_SYSROOT=/path/to/cardputer-zero-debian13-arm64-sysroot
tools/upgrade-upstream.sh companion-v1.19.0
```

The script checks that the tag exists on the official remote and that the
fetched tag resolves to the same commit, then creates branch
`upgrade/companion-v1.19.0` in a sibling worktree. It merges the tag, runs the
native tests and packaging profile/lifecycle tests, cross-builds the ARM64
Companion and GUI, packages the Full release, runs disposable package tests,
and writes a `.sha256` file. Build/cache files go under `/tmp`; release assets
go to a sibling `release-assets-1.19.0/` directory. Override paths with
`MESHCORE_BUILD_ROOT`, `MESHCORE_OUTPUT_DIR`, and `--worktree PATH` when needed.
To exercise an in-place transition from a previous Full package, set
`MESHCORE_PREVIOUS_RELEASE_ARCHIVE` to its Full release `.tar.gz`; the package
test then installs that version into a disposable test home before upgrading
to the candidate.

The release tag is derived as `v<upstream>-gui<gui>`, for example
`v1.20.0-gui0.2.1`. After a successful merge, the script commits the selected
upstream version into `packaging/cardputer-zero-deb/upstream-version` and resets
`package-revision` to `0`; the GUI version remains unchanged. The Debian version
and package filename are derived from those files.

## Resuming a conflicted merge

The helper does not discard or reset a conflicted worktree. It prints the
worktree and branch and exits with Git's merge state intact. Resolve and stage
the files in that worktree, complete the merge, and resume the checks/build:

```sh
cd /path/printed/by/the/script
git status
# Resolve files and stage the resolutions.
git merge --continue
/path/to/cardputer-zero/tools/upgrade-upstream.sh \
  companion-v1.19.0 --resume "$PWD"
```

The `--resume` form verifies the branch and that the requested tag is an
ancestor of the merge result. It refuses to build while a merge is still in
progress or while the worktree is dirty. Keep the resulting upgrade branch for
review; do not merge it back, tag it, install it on a device, or publish it
until the review and hardware acceptance checks are complete.

## Data-preservation checks

`tests/test_cardputer_zero_deb_package.sh` installs and upgrades packages in a
disposable test home, checking that the simulated Companion data directory and
GUI message-history snapshot hashes remain unchanged. This test does not touch
device data. Pass the previous release archive to specifically verify a
1.18-to-1.19 package transition. Any real in-place upgrade still needs separate
Cardputer Zero acceptance testing before release.
