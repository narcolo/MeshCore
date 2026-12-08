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

ROOT_DIR="$(cd -- "$(dirname -- "$0")/../.." && pwd)"
RELEASE_VERSION="$(cat "$ROOT_DIR/packaging/cardputer-zero-deb/release-version")"
[[ "$RELEASE_VERSION" =~ ^v[0-9]+\.[0-9]+\.[0-9]+-cardputer-zero\.[0-9]+$ ]] || {
  echo "invalid tracked release version: $RELEASE_VERSION" >&2
  exit 1
}
MANIFEST_VERSION="$(sed -n 's/^Release: //p' < <(tar -xOzf "$ARCHIVE" ./RELEASE-MANIFEST.txt))"
[[ "$MANIFEST_VERSION" == "$RELEASE_VERSION" ]] || {
  echo "archive release $MANIFEST_VERSION differs from tracked release $RELEASE_VERSION" >&2
  exit 1
}
APP_VERSION="$(sed -n 's/^App version: //p' < <(tar -xOzf "$ARCHIVE" ./RELEASE-MANIFEST.txt))"
[[ "$APP_VERSION" == "$RELEASE_VERSION" ]] || {
  echo "GUI version $APP_VERSION differs from package release $RELEASE_VERSION" >&2
  exit 1
}
GUI_VERSION="$(cat "$ROOT_DIR/platform/linux/app/gui-version")"
MANIFEST_GUI_VERSION="$(sed -n 's/^GUI version: //p' < <(tar -xOzf "$ARCHIVE" ./RELEASE-MANIFEST.txt))"
[[ "$MANIFEST_GUI_VERSION" == "$GUI_VERSION" ]] || {
  echo "GUI version $MANIFEST_GUI_VERSION differs from tracked GUI version $GUI_VERSION" >&2
  exit 1
}
PACKAGE_VERSION="${RELEASE_VERSION#v}"
PACKAGE_VERSION="${PACKAGE_VERSION//-/.}"

WORK="$(mktemp -d "${TMPDIR:-/tmp}/meshcore-full-deb.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
SRC="$WORK/package-source"
mkdir -p "$SRC"
tar -xzf "$ARCHIVE" -C "$SRC"

COMPANION="$SRC/bin/companion"
GUI="$SRC/bin/meshcore-linux-lvgl-app"
readelf -h "$COMPANION" | grep -Eq 'Machine:[[:space:]]+AArch64' || { echo "Companion is not AArch64" >&2; exit 1; }
readelf -h "$GUI" | grep -Eq 'Machine:[[:space:]]+AArch64' || { echo "GUI is not AArch64" >&2; exit 1; }
grep -aFq -- "$RELEASE_VERSION" "$GUI" || { echo "GUI About screen version is missing from binary" >&2; exit 1; }
grep -aFq -- "$GUI_VERSION" "$GUI" || { echo "GUI version is missing from binary" >&2; exit 1; }

PKG="$WORK/pkg"
mkdir -p "$PKG/DEBIAN" "$PKG/usr/lib/meshcore-companion/packaging/cardputer-zero" \
  "$PKG/usr/lib/meshcore-companion/packaging/systemd/user" \
  "$PKG/usr/lib/systemd/system" "$PKG/usr/share/APPLaunch/applications" \
  "$PKG/usr/share/APPLaunch/bin" "$PKG/usr/share/APPLaunch/share/images" \
  "$PKG/usr/share/doc/meshcore-companion/licenses" "$PKG/var/lib/meshcore-companion"

install -m 0755 "$COMPANION" "$PKG/usr/lib/meshcore-companion/companion"
install -m 0755 "$SRC/bin/meshcore-linux-lvgl-app" \
  "$PKG/usr/share/APPLaunch/bin/meshcore-companion-gui"
install -m 0755 "$ROOT_DIR/packaging/cardputer-zero-deb/companion-user-launch" \
  "$PKG/usr/lib/meshcore-companion/companion-user-launch"
install -m 0755 "$ROOT_DIR/packaging/cardputer-zero/companion-lifecycle.sh" \
  "$PKG/usr/lib/meshcore-companion/packaging/cardputer-zero/companion-lifecycle.sh"
install -m 0644 "$ROOT_DIR/packaging/systemd/user/meshcore-companion.service" \
  "$PKG/usr/lib/meshcore-companion/packaging/systemd/user/meshcore-companion.service"
install -m 0644 "$ROOT_DIR/packaging/systemd/system/meshcore-companion@.service" \
  "$PKG/usr/lib/systemd/system/meshcore-companion@.service"

install -m 0644 "$ROOT_DIR/platform/linux/app/meshcore-native-linux.png" \
  "$PKG/usr/share/APPLaunch/share/images/meshcore-companion.png"
sed \
  -e 's#^Exec=.*#Exec=/usr/share/APPLaunch/bin/meshcore-companion-gui --fbdev /dev/fb0 --input /dev/input/cardputer-zero-internal --host 127.0.0.1 --port 5000#' \
  -e 's#^Icon=.*#Icon=share/images/meshcore-companion.png#' \
  "$ROOT_DIR/platform/linux/app/meshcore.desktop" \
  > "$PKG/usr/share/APPLaunch/applications/meshcore-companion.desktop"
cp -a "$SRC/licenses/." "$PKG/usr/share/doc/meshcore-companion/licenses/"
install -m 0644 "$SRC/README.md" "$PKG/usr/share/doc/meshcore-companion/README"
install -m 0644 "$SRC/RELEASE-MANIFEST.txt" \
  "$PKG/usr/share/doc/meshcore-companion/RELEASE-MANIFEST.txt"

install -m 0755 "$ROOT_DIR/packaging/cardputer-zero-deb/postinst" "$PKG/DEBIAN/postinst"
sed -i "s/@MESHCORE_RELEASE_VERSION@/${RELEASE_VERSION#v}/g" "$PKG/DEBIAN/postinst"
install -m 0755 "$ROOT_DIR/packaging/cardputer-zero-deb/prerm" "$PKG/DEBIAN/prerm"
install -m 0644 "$ROOT_DIR/packaging/cardputer-zero-deb/control" "$PKG/DEBIAN/control"
sed -i "s/^Version: .*/Version: $PACKAGE_VERSION/" "$PKG/DEBIAN/control"

find "$PKG" -type d -exec chmod 0755 {} +
find "$PKG/usr/share/doc/meshcore-companion/licenses" -type f -exec chmod 0644 {} +
chmod 0755 "$PKG/DEBIAN/postinst" "$PKG/DEBIAN/prerm"

mkdir -p "$OUTPUT"
DEB="$OUTPUT/meshcore-companion_${PACKAGE_VERSION}_arm64.deb"
dpkg-deb --root-owner-group --build "$PKG" "$DEB"
sha256sum "$DEB"
