#!/usr/bin/env bash
set -euo pipefail
umask 022

usage() {
  echo "Usage: $0 FULL_RELEASE_TAR_GZ OUTPUT_DIR" >&2
  exit 2
}
[[ $# == 2 ]] || usage
ARCHIVE="$(realpath "$1")"
OUTPUT="$(realpath -m "$2")"
command -v dpkg-deb >/dev/null || { echo "dpkg-deb is required" >&2; exit 1; }
command -v readelf >/dev/null || { echo "readelf is required" >&2; exit 1; }

WORK="$(mktemp -d "${TMPDIR:-/tmp}/meshcore-full-deb.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
tar -xzf "$ARCHIVE" -C "$WORK"
ROOT="$WORK/package"
mkdir -p "$ROOT/DEBIAN" "$ROOT/usr/lib/meshcore-companion/packaging/cardputer-zero" \
  "$ROOT/usr/lib/meshcore-companion/packaging/systemd/user" \
  "$ROOT/usr/lib/systemd/user" "$ROOT/usr/share/APPLaunch/applications" \
  "$ROOT/usr/share/APPLaunch/bin" "$ROOT/usr/share/APPLaunch/share/images" \
  "$ROOT/usr/share/doc/meshcore-companion/licenses" "$ROOT/var/lib/meshcore-companion"

VERSION="$(sed -n 's/^Release: //p' "$WORK/RELEASE-MANIFEST.txt")"
[[ "$VERSION" =~ ^v[0-9]+\.[0-9]+\.[0-9]+-cardputer-zero\.[0-9]+$ ]] || {
  echo "unexpected release: $VERSION" >&2
  exit 1
}
RELEASE_VERSION="${VERSION#v}"
PACKAGE_VERSION="${RELEASE_VERSION//-/.}"
COMPANION="$WORK/bin/companion"
GUI="$WORK/bin/meshcore-linux-lvgl-app"
readelf -h "$COMPANION" | grep -Eq 'Machine:[[:space:]]+AArch64' || { echo "Companion is not AArch64" >&2; exit 1; }
readelf -h "$GUI" | grep -Eq 'Machine:[[:space:]]+AArch64' || { echo "GUI is not AArch64" >&2; exit 1; }
if ! grep -aFq -- "$VERSION" "$GUI"; then
  echo "GUI does not embed release version $VERSION; rebuild with -DMESHCORE_APP_VERSION=$VERSION" >&2
  exit 1
fi

install -m 0755 "$COMPANION" "$ROOT/usr/lib/meshcore-companion/companion"
install -m 0755 "$WORK/bin/meshcore-linux-lvgl-app" \
  "$ROOT/usr/share/APPLaunch/bin/meshcore-companion-gui"
install -m 0755 "$WORK/packaging/cardputer-zero/companion-lifecycle.sh" \
  "$ROOT/usr/lib/meshcore-companion/packaging/cardputer-zero/companion-lifecycle.sh"
install -m 0644 "$WORK/packaging/systemd/user/meshcore-companion.service" \
  "$ROOT/usr/lib/meshcore-companion/packaging/systemd/user/meshcore-companion.service"
install -m 0644 "$WORK/packaging/systemd/user/meshcore-companion.service" \
  "$ROOT/usr/lib/systemd/user/meshcore-companion.service"
install -m 0644 "$WORK/platform/linux/app/meshcore-native-linux.png" \
  "$ROOT/usr/share/APPLaunch/share/images/meshcore-companion.png"
sed \
  -e 's#^Exec=.*#Exec=/usr/share/APPLaunch/bin/meshcore-companion-gui --fbdev /dev/fb0 --input /dev/input/cardputer-zero-internal --host 127.0.0.1 --port 5000#' \
  -e 's#^Icon=.*#Icon=share/images/meshcore-companion.png#' \
  "$WORK/platform/linux/app/meshcore.desktop" \
  > "$ROOT/usr/share/APPLaunch/applications/meshcore-companion.desktop"
cp -a "$WORK/licenses/." "$ROOT/usr/share/doc/meshcore-companion/licenses/"
find "$ROOT" -type d -exec chmod 0755 {} +
find "$ROOT/usr/share/doc/meshcore-companion/licenses" -type f -exec chmod 0644 {} +
install -m 0644 "$WORK/README.md" "$ROOT/usr/share/doc/meshcore-companion/README"
install -m 0644 "$WORK/RELEASE-MANIFEST.txt" \
  "$ROOT/usr/share/doc/meshcore-companion/RELEASE-MANIFEST.txt"
install -m 0755 "$(dirname "$0")/postinst" "$ROOT/DEBIAN/postinst"
sed -i "s/@MESHCORE_RELEASE_VERSION@/$RELEASE_VERSION/" "$ROOT/DEBIAN/postinst"
install -m 0755 "$(dirname "$0")/prerm" "$ROOT/DEBIAN/prerm"
install -m 0644 "$(dirname "$0")/control" "$ROOT/DEBIAN/control"

sed -i "s/^Version: .*/Version: $PACKAGE_VERSION/" "$ROOT/DEBIAN/control"
mkdir -p "$OUTPUT"
dpkg-deb --root-owner-group --build "$ROOT" \
  "$OUTPUT/meshcore-companion_${PACKAGE_VERSION}_arm64.deb"
sha256sum "$OUTPUT/meshcore-companion_${PACKAGE_VERSION}_arm64.deb"
