#!/usr/bin/env bash
set -euo pipefail

usage() {
  echo "Usage: $0 v<upstream>-cardputer-zero.N ARM64_COMPANION ARM64_GUI OUTPUT_DIR" >&2
  exit 2
}
[[ $# == 4 ]] || usage
VERSION="$1"
ROOT="$(cd -- "$(dirname -- "$0")/../.." && pwd)"
PINNED_VERSION="$(cat "$ROOT/packaging/cardputer-zero-deb/release-version")"
GUI_VERSION="$(cat "$ROOT/platform/linux/app/gui-version")"
COMPANION="$(realpath "$2")"
GUI="$(realpath "$3")"
OUTPUT="$(realpath -m "$4")"
[[ "$VERSION" =~ ^v[0-9]+\.[0-9]+\.[0-9]+-cardputer-zero\.[0-9]+$ ]] || usage
[[ "$VERSION" == "$PINNED_VERSION" ]] || {
  echo "Requested release $VERSION differs from tracked release-version $PINNED_VERSION" >&2
  exit 1
}
[[ -x "$COMPANION" && -f "$COMPANION" ]] || { echo "Companion binary missing or not executable" >&2; exit 1; }
[[ -x "$GUI" && -f "$GUI" ]] || { echo "GUI binary missing or not executable" >&2; exit 1; }
if [[ "${MESHCORE_SKIP_ARCH_CHECK:-0}" != 1 ]]; then
  command -v readelf >/dev/null || { echo "Install binutils for readelf architecture validation" >&2; exit 1; }
  readelf -h "$COMPANION" | grep -Eq 'Machine:[[:space:]]+AArch64' || { echo "Companion is not AArch64" >&2; exit 1; }
  readelf -h "$GUI" | grep -Eq 'Machine:[[:space:]]+AArch64' || { echo "GUI is not AArch64" >&2; exit 1; }
fi
if ! grep -aFq -- "$VERSION" "$GUI"; then
  echo "GUI does not embed release version $VERSION; rebuild with -DMESHCORE_APP_VERSION=$VERSION" >&2
  exit 1
fi
if ! grep -aFq -- "$GUI_VERSION" "$GUI"; then
  echo "GUI does not embed independent GUI version $GUI_VERSION; rebuild with -DMESHCORE_GUI_VERSION=$GUI_VERSION" >&2
  exit 1
fi

SOURCE_COMMIT="${MESHCORE_SOURCE_COMMIT:-$(git -C "$ROOT" rev-parse --short=12 HEAD 2>/dev/null || echo unknown)}"
SOURCE_STATE="${MESHCORE_SOURCE_STATE:-unspecified}"
STAGE="$(mktemp -d "${TMPDIR:-/tmp}/meshcore-release.XXXXXX")"
trap 'rm -rf "$STAGE"' EXIT
COMMON="$STAGE/common"
mkdir -p "$COMMON/bin" "$COMMON/packaging/cardputer-zero" \
  "$COMMON/packaging/systemd/user" "$COMMON/licenses"
cp "$COMPANION" "$COMMON/bin/companion"
cp "$ROOT/packaging/cardputer-zero/companion-lifecycle.sh" \
   "$ROOT/packaging/cardputer-zero/release-install.sh" \
   "$COMMON/packaging/cardputer-zero/"
cp "$ROOT/packaging/systemd/user/meshcore-companion.service" \
   "$COMMON/packaging/systemd/user/"
cp "$ROOT/README.md" "$COMMON/README.md"

# Binary distributions must carry notices for the code and assets statically
# linked into the Linux Companion and GUI.
cp "$ROOT/license.txt" "$COMMON/licenses/MeshCore-MIT.txt"
cp "$ROOT/NOTICE-CARDPUTER-ZERO.txt" \
   "$COMMON/licenses/NOTICE-CARDPUTER-ZERO.txt"
cp "$ROOT/platform/linux/hardware/LICENSE-CardMesh.txt" \
   "$COMMON/licenses/CardMesh-LinuxHardware-MIT.txt"
cp "$ROOT/platform/linux/hardware/NOTICE.md" "$COMMON/licenses/CardMesh-LinuxHardware-NOTICE.md"
cp "$ROOT/platform/linux/audio/NOTICE.md" "$COMMON/licenses/Chisper-Audio-NOTICE.md"
cp "$ROOT/third_party/RadioLib/LICENSE.txt" "$COMMON/licenses/RadioLib-LICENSE.txt"
cp "$ROOT/third_party/RadioLib/NOTICE.md" "$COMMON/licenses/RadioLib-NOTICE.md"
cp "$ROOT/third_party/lvgl/LICENCE.txt" "$COMMON/licenses/LVGL-LICENCE.txt"
cp "$ROOT/third_party/lvgl/NOTICE.md" "$COMMON/licenses/LVGL-NOTICE.md"
cp "$ROOT/third_party/lvgl/src/font/Twemoji-CC-BY-4.0.txt" \
   "$COMMON/licenses/Twemoji-CC-BY-4.0.txt"
cp "$ROOT/third_party/lvgl/src/font/Montserrat-OFL.txt" \
   "$COMMON/licenses/Montserrat-OFL.txt"
cp "$ROOT/lib/ed25519/license.txt" "$COMMON/licenses/ed25519-license.txt"
cp "$ROOT/platform/linux/thirdparty/ArduinoJson-MIT.txt" \
   "$COMMON/licenses/ArduinoJson-MIT.txt"
cp "$ROOT/platform/linux/thirdparty/CayenneLPP-MIT.txt" \
   "$COMMON/licenses/CayenneLPP-MIT.txt"
cp "$ROOT/platform/linux/thirdparty/Crypto-MIT.txt" \
   "$COMMON/licenses/Crypto-MIT.txt"

companion_sha="$(sha256sum "$COMMON/bin/companion" | cut -d' ' -f1)"
service_sha="$(sha256sum "$COMMON/packaging/systemd/user/meshcore-companion.service" | cut -d' ' -f1)"
make_asset() {
  local profile="$1" include_gui="$2"
  local stage_dir="$STAGE/$profile"
  mkdir -p "$stage_dir"
  cp -a "$COMMON/." "$stage_dir/"
  if [[ "$include_gui" == yes ]]; then
    mkdir -p "$stage_dir/platform/linux/app"
    cp "$GUI" "$stage_dir/bin/meshcore-linux-lvgl-app"
    cp "$ROOT/platform/linux/app/meshcore.desktop" \
       "$ROOT/platform/linux/app/meshcore-native-linux.png" \
       "$stage_dir/platform/linux/app/"
  fi
  {
    printf 'Release: %s\nApp version: %s\nGUI version: %s\nProfile: %s\nArchitecture: aarch64\n' \
      "$VERSION" "$VERSION" "$GUI_VERSION" "$profile"
    printf 'Source commit: %s\nSource state: %s\n' "$SOURCE_COMMIT" "$SOURCE_STATE"
    printf 'Companion SHA-256: %s\n' "$companion_sha"
    printf 'Service unit SHA-256: %s\n' "$service_sha"
    if [[ "$include_gui" == yes ]]; then
      printf 'GUI SHA-256: %s\n' "$(sha256sum "$stage_dir/bin/meshcore-linux-lvgl-app" | cut -d' ' -f1)"
    fi
  } > "$stage_dir/RELEASE-MANIFEST.txt"

  mkdir -p "$OUTPUT"
  local name="meshcore-${VERSION}-${profile}-linux-aarch64.tar"
  tar --sort=name --mtime='@0' --owner=0 --group=0 --numeric-owner \
      -cf "$STAGE/$name" -C "$stage_dir" .
  gzip -n -9 "$STAGE/$name"
  mv "$STAGE/$name.gz" "$OUTPUT/"
}

make_asset companion-only no
make_asset full yes
printf 'Created same-tag profiles under %s\nCompanion SHA-256: %s\n' "$OUTPUT" "$companion_sha"
