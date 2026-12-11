#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "$0")/.." && pwd)"
source "$ROOT/packaging/cardputer-zero-deb/versioning.sh"
meshcore_load_versions "$ROOT"
[[ "$MESHCORE_UPSTREAM_VERSION" == 1.19.0 ]]
[[ "$MESHCORE_GUI_VERSION" == 0.2.1 ]]
[[ "$MESHCORE_RELEASE_TAG" == v1.19.0-gui0.2.1 ]]
[[ "$MESHCORE_RELEASE_TITLE" == 'MeshCore 1.19.0 · GUI 0.2.1' ]]
[[ "$MESHCORE_DEBIAN_VERSION" == 1.19.0.gui0.2.1 ]]
[[ "$MESHCORE_PACKAGE_REVISION" == 0 ]]
meshcore_check_app_builder_version "$ROOT"

must_upgrade() {
  local old="$1" next="$2"
  dpkg --validate-version "$old"
  dpkg --validate-version "$next"
  dpkg --compare-versions "$next" gt "$old" || {
    echo "Expected $next to upgrade $old" >&2
    exit 1
  }
}

must_upgrade 1.19.0.cardputer.zero.7 1.19.0.gui0.2.1
must_upgrade 1.19.0.gui0.2.1 1.19.0.gui0.2.2
must_upgrade 1.19.0.gui0.2.9 1.19.0.gui0.2.10
must_upgrade 1.19.0.gui0.2.1 1.19.0.gui0.3.0
must_upgrade 1.19.0.gui0.3.0 1.20.0.gui0.3.0
must_upgrade 1.19.0.gui0.2.1 1.19.0.gui0.2.1-1

TMP="$(mktemp -d "${TMPDIR:-/tmp}/meshcore-version-test.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/packaging/cardputer-zero-deb" "$TMP/platform/linux/app"
cp "$ROOT/packaging/cardputer-zero-deb/upstream-version" \
  "$ROOT/packaging/cardputer-zero-deb/package-revision" \
  "$TMP/packaging/cardputer-zero-deb/"
cp "$ROOT/platform/linux/app/gui-version" "$TMP/platform/linux/app/"
cp "$ROOT/app-builder.json" "$TMP/app-builder.json"
printf '1\n' > "$TMP/packaging/cardputer-zero-deb/package-revision"
meshcore_load_versions "$TMP"
[[ "$MESHCORE_DEBIAN_VERSION" == 1.19.0.gui0.2.1-1 ]]
[[ "$MESHCORE_RELEASE_TAG" == v1.19.0-gui0.2.1-pkg1 ]]
[[ "$MESHCORE_RELEASE_TITLE" == 'MeshCore 1.19.0 · GUI 0.2.1 · package revision 1' ]]
[[ "$MESHCORE_INSTALL_VERSION" == 1.19.0-gui0.2.1-pkg1 ]]
meshcore_set_app_builder_version "$TMP"
meshcore_check_app_builder_version "$TMP"
[[ "$(sed -n 's/^[[:space:]]*"version":[[:space:]]*"\([^"]*\)".*/\1/p' "$TMP/app-builder.json")" == 1.19.0.gui0.2.1-1 ]]

echo "Independent version derivation and Debian upgrade ordering passed."
