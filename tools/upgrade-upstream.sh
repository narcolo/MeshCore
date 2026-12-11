#!/usr/bin/env bash
set -euo pipefail

usage() {
  cat >&2 <<'EOF'
Usage:
  tools/upgrade-upstream.sh companion-vX.Y.Z [--worktree PATH]
  tools/upgrade-upstream.sh companion-vX.Y.Z --resume PATH

The normal form must be run from a clean checkout of the cardputer-zero branch.
It fetches/verifies the official Companion tag, creates an upgrade branch in a
separate worktree, merges the tag, then runs tests, ARM64 builds and packaging.
After a conflict, resolve files in the reported worktree, run
`git merge --continue`, then rerun this script with the same tag and
`--resume PATH`.
EOF
  exit 2
}

[[ $# -ge 1 ]] || usage
UPSTREAM_TAG="$1"
[[ "$UPSTREAM_TAG" =~ ^companion-v[0-9]+\.[0-9]+\.[0-9]+$ ]] || usage
VERSION="${UPSTREAM_TAG#companion-v}"
BASE_BRANCH="${MESHCORE_BASE_BRANCH:-cardputer-zero}"
UPSTREAM_REMOTE="${MESHCORE_UPSTREAM_REMOTE:-upstream}"
MODE=prepare
WORKTREE=""

if [[ "${2:-}" == --resume ]]; then
  [[ $# == 3 ]] || usage
  MODE=resume
  WORKTREE="$(realpath "$3")"
elif [[ "${2:-}" == --worktree ]]; then
  [[ $# == 3 ]] || usage
  WORKTREE="$(realpath -m "$3")"
elif [[ $# -ne 1 ]]; then
  usage
fi

REPO="$(git rev-parse --show-toplevel)"
UPSTREAM_URL="$(git -C "$REPO" remote get-url "$UPSTREAM_REMOTE")"
case "$UPSTREAM_URL" in
  *github.com/meshcore-dev/MeshCore.git|git@github.com:meshcore-dev/MeshCore.git) ;;
  *) echo "Refusing non-official upstream remote: $UPSTREAM_URL" >&2; exit 1 ;;
esac

remote_refs="$(git -C "$REPO" ls-remote --tags "$UPSTREAM_REMOTE" \
  "refs/tags/$UPSTREAM_TAG" "refs/tags/$UPSTREAM_TAG^{}")"
remote_tag_sha="$(awk -v ref="refs/tags/$UPSTREAM_TAG" '$2 == ref { print $1 }' <<<"$remote_refs")"
remote_commit_sha="$(awk -v ref="refs/tags/$UPSTREAM_TAG^{}" '$2 == ref { print $1 }' <<<"$remote_refs")"
[[ -n "$remote_tag_sha" ]] || { echo "Official tag not found: $UPSTREAM_TAG" >&2; exit 1; }
[[ -n "$remote_commit_sha" ]] || remote_commit_sha="$remote_tag_sha"

git -C "$REPO" fetch "$UPSTREAM_REMOTE" "refs/tags/$UPSTREAM_TAG:refs/tags/$UPSTREAM_TAG"
local_commit_sha="$(git -C "$REPO" rev-parse "$UPSTREAM_TAG^{commit}")"
[[ "$local_commit_sha" == "$remote_commit_sha" ]] || {
  echo "Fetched tag mismatch: remote=$remote_commit_sha local=$local_commit_sha" >&2
  exit 1
}
echo "Verified $UPSTREAM_TAG at $local_commit_sha"

BRANCH="upgrade/$UPSTREAM_TAG"
if [[ "$MODE" == prepare ]]; then
  [[ "$(git -C "$REPO" branch --show-current)" == "$BASE_BRANCH" ]] || {
    echo "Run from branch $BASE_BRANCH (currently $(git -C "$REPO" branch --show-current))." >&2
    exit 1
  }
  [[ -z "$(git -C "$REPO" status --porcelain)" ]] || {
    echo "Source checkout has local changes; commit or stash them before preparing an upgrade." >&2
    exit 1
  }
  WORKTREE="${WORKTREE:-$(dirname "$REPO")/meshcore-cardputer-zero-upgrade-v$VERSION}"
  [[ ! -e "$WORKTREE" ]] || { echo "Worktree path already exists: $WORKTREE" >&2; exit 1; }
  if git -C "$REPO" show-ref --verify --quiet "refs/heads/$BRANCH"; then
    echo "Upgrade branch already exists: $BRANCH" >&2
    exit 1
  fi
  git -C "$REPO" worktree add -b "$BRANCH" "$WORKTREE" "$BASE_BRANCH"
  if ! git -C "$WORKTREE" merge --no-ff "$UPSTREAM_TAG"; then
    cat >&2 <<EOF
Merge conflict while applying $UPSTREAM_TAG.
Worktree: $WORKTREE
Branch:   $BRANCH

Resolve the conflicts there, stage the resolutions, and run:
  cd "$WORKTREE"
  git merge --continue
  "$REPO/tools/upgrade-upstream.sh" "$UPSTREAM_TAG" --resume "$WORKTREE"
EOF
    exit 1
  fi
else
  [[ -d "$WORKTREE" ]] || { echo "Upgrade worktree not found: $WORKTREE" >&2; exit 1; }
  [[ "$(git -C "$WORKTREE" branch --show-current)" == "$BRANCH" ]] || {
    echo "Expected branch $BRANCH in $WORKTREE." >&2
    exit 1
  }
  if git -C "$WORKTREE" rev-parse -q --verify MERGE_HEAD >/dev/null; then
    echo "The merge is still in progress. Resolve files, stage them, and run git merge --continue first." >&2
    exit 1
  fi
  git -C "$WORKTREE" merge-base --is-ancestor "$UPSTREAM_TAG" HEAD || {
    echo "$UPSTREAM_TAG is not merged into $WORKTREE; rerun without --resume to prepare the merge." >&2
    exit 1
  }
fi

[[ -z "$(git -C "$WORKTREE" status --porcelain)" ]] || {
  echo "Upgrade worktree is not clean after merge. Commit all conflict resolutions before building." >&2
  exit 1
}

TRACKED_UPSTREAM="$(cat "$WORKTREE/packaging/cardputer-zero-deb/upstream-version")"
if [[ "$TRACKED_UPSTREAM" != "$VERSION" ]]; then
  printf '%s\n' "$VERSION" > "$WORKTREE/packaging/cardputer-zero-deb/upstream-version"
  printf '0\n' > "$WORKTREE/packaging/cardputer-zero-deb/package-revision"
fi
source "$WORKTREE/packaging/cardputer-zero-deb/versioning.sh"
meshcore_load_versions "$WORKTREE"
meshcore_set_app_builder_version "$WORKTREE"
git -C "$WORKTREE" add packaging/cardputer-zero-deb/upstream-version \
  packaging/cardputer-zero-deb/package-revision app-builder.json
if ! git -C "$WORKTREE" diff --cached --quiet; then
  git -C "$WORKTREE" commit -m "build: set Companion version $VERSION"
fi
meshcore_check_app_builder_version "$WORKTREE"
RELEASE_TAG="$MESHCORE_RELEASE_TAG"
BUILD_ROOT="${MESHCORE_BUILD_ROOT:-${TMPDIR:-/tmp}/meshcore-upstream-builds/$VERSION}"
OUTPUT_DIR="${MESHCORE_OUTPUT_DIR:-$(dirname "$WORKTREE")/release-assets-$VERSION}"
TEST_BUILD="$BUILD_ROOT/native"
ARM64_BUILD="$BUILD_ROOT/arm64"
JOBS="${MESHCORE_BUILD_JOBS:-4}"
mkdir -p "$BUILD_ROOT" "$OUTPUT_DIR"

echo "Running native SimRadio/LVGL build and tests for $(git -C "$WORKTREE" rev-parse --short HEAD)"
cmake -S "$WORKTREE" -B "$TEST_BUILD" \
  -DCMAKE_BUILD_TYPE=Debug \
  -DMESHCORE_LINUX_TCP_TESTS=ON \
  -DMESHCORE_LINUX_SIM_RADIO_FD_BRIDGE=ON \
  -DMESHCORE_LINUX_LVGL=ON
cmake --build "$TEST_BUILD" -j"$JOBS"
ctest --test-dir "$TEST_BUILD" --output-on-failure
bash "$WORKTREE/tests/test_cardputer_zero_release_profiles.sh"
bash "$WORKTREE/tests/test_companion_lifecycle.sh"

[[ -n "${ZIG_EXECUTABLE:-}" && -x "$ZIG_EXECUTABLE" ]] || {
  echo "Set ZIG_EXECUTABLE to the verified Zig 0.17.1 executable." >&2
  exit 1
}
[[ -n "${CARDPUTER_SYSROOT:-}" && -d "$CARDPUTER_SYSROOT" ]] || {
  echo "Set CARDPUTER_SYSROOT to the Debian 13 ARM64 Cardputer sysroot." >&2
  exit 1
}
pkg-config --exists gio-unix-2.0 || { echo "gio-unix-2.0 development files are required for BLE." >&2; exit 1; }
export ZIG_GLOBAL_CACHE_DIR="${ZIG_GLOBAL_CACHE_DIR:-$BUILD_ROOT/zig-global-cache}"
export ZIG_LOCAL_CACHE_DIR="${ZIG_LOCAL_CACHE_DIR:-$BUILD_ROOT/zig-local-cache}"
cmake -S "$WORKTREE" -B "$ARM64_BUILD" \
  -DCMAKE_TOOLCHAIN_FILE="$WORKTREE/cmake/cardputer-zero-cross.cmake" \
  -DZIG_EXECUTABLE="$ZIG_EXECUTABLE" \
  -DCARDPUTER_SYSROOT="$CARDPUTER_SYSROOT" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_FLAGS_RELEASE='-O3 -DNDEBUG -g0' \
  -DCMAKE_CXX_FLAGS_RELEASE='-O3 -DNDEBUG -g0' \
  -DCMAKE_EXE_LINKER_FLAGS_RELEASE='-Wl,-s' \
  -DMESHCORE_NATIVE_LINUX_REAL_RADIO=ON \
  -DMESHCORE_LINUX_BLE=ON \
  -DMESHCORE_LINUX_TCP=ON \
  -DMESHCORE_LINUX_MESSAGE_CHIME=ON \
  -DMESHCORE_LINUX_LVGL=ON
cmake --build "$ARM64_BUILD" -j"$JOBS" \
  --target meshcore-native-linux-companion-real-radio meshcore-linux-lvgl-app

source_commit="$(git -C "$WORKTREE" rev-parse HEAD)"
MESHCORE_SOURCE_COMMIT="$source_commit" MESHCORE_SOURCE_STATE=clean-committed-source \
  "$WORKTREE/packaging/cardputer-zero/package-release.sh" \
  "$ARM64_BUILD/meshcore-native-linux-companion-real-radio" \
  "$ARM64_BUILD/meshcore-linux-lvgl-app" "$OUTPUT_DIR"
archive="$OUTPUT_DIR/meshcore-${RELEASE_TAG}-full-linux-aarch64.tar.gz"
"$WORKTREE/packaging/cardputer-zero-deb/build-full-deb.sh" "$archive" "$OUTPUT_DIR"
package_test_args=("$archive")
if [[ -n "${MESHCORE_PREVIOUS_RELEASE_ARCHIVE:-}" ]]; then
  package_test_args+=("$MESHCORE_PREVIOUS_RELEASE_ARCHIVE")
fi
bash "$WORKTREE/tests/test_cardputer_zero_deb_package.sh" "${package_test_args[@]}"
deb="$OUTPUT_DIR/meshcore-companion_${MESHCORE_DEBIAN_VERSION}_arm64.deb"
sha256sum "$deb" > "$deb.sha256"

echo "Upgrade validation complete."
echo "Branch:        $BRANCH"
echo "Commit:        $source_commit"
echo "Release tag:   $RELEASE_TAG"
echo "Worktree:      $WORKTREE"
echo "Full package:  $deb"
cat "$deb.sha256"
