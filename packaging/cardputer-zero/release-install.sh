#!/usr/bin/env bash
set -euo pipefail

usage() {
  cat >&2 <<'EOF'
Usage:
  release-install.sh companion-only VERSION
  release-install.sh full VERSION
  release-install.sh add-gui

Run from a Cardputer Zero release bundle. Use companion-lifecycle.sh upgrade
for Companion upgrades; use add-gui to add or replace only the AppLaunch GUI.
EOF
  exit 2
}

[[ $# -ge 1 ]] || usage
ACTION="$1"
SCRIPT_DIR="$(cd -- "$(dirname -- "$0")" && pwd)"
RELEASE_ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
COMPANION="${MESHCORE_RELEASE_COMPANION:-$RELEASE_ROOT/bin/companion}"
GUI="${MESHCORE_RELEASE_GUI:-$RELEASE_ROOT/bin/meshcore-linux-lvgl-app}"
LIFECYCLE="$RELEASE_ROOT/packaging/cardputer-zero/companion-lifecycle.sh"
GUI_BIN_DIR="${MESHCORE_GUI_BIN_DIR:-/usr/local/bin}"
APP_LAUNCH_ROOT="${MESHCORE_APP_LAUNCH_ROOT:-/usr/share/APPLaunch}"
SUDO="${MESHCORE_SUDO-sudo}"
GUI_OWNER="${MESHCORE_GUI_OWNER:-root:root}"

fail() { printf 'meshcore release install: %s\n' "$*" >&2; exit 1; }
run_root() {
  if [[ -z "$SUDO" || "$EUID" -eq 0 ]]; then "$@"; else "$SUDO" -n "$@"; fi
}

install_gui() {
  [[ -f "$GUI" && -x "$GUI" ]] || fail "GUI binary is not present in this bundle: $GUI"
  [[ -f "$RELEASE_ROOT/platform/linux/app/meshcore.desktop" ]] ||
    fail "AppLaunch desktop entry is missing from this bundle"
  [[ -f "$RELEASE_ROOT/platform/linux/app/meshcore-native-linux.png" ]] ||
    fail "AppLaunch icon is missing from this bundle"

  run_root install -d -m 0755 "$GUI_BIN_DIR" \
    "$APP_LAUNCH_ROOT/applications" "$APP_LAUNCH_ROOT/share/images"
  local staged="$GUI_BIN_DIR/.meshcore-linux-lvgl-app.new.$$"
  local owner="${GUI_OWNER%%:*}" group="${GUI_OWNER#*:}"
  run_root install -o "$owner" -g "$group" -m 0755 "$GUI" "$staged"
  run_root mv -f "$staged" "$GUI_BIN_DIR/meshcore-linux-lvgl-app"
  run_root install -o "$owner" -g "$group" -m 0644 \
    "$RELEASE_ROOT/platform/linux/app/meshcore.desktop" \
    "$APP_LAUNCH_ROOT/applications/meshcore.desktop"
  run_root install -o "$owner" -g "$group" -m 0644 \
    "$RELEASE_ROOT/platform/linux/app/meshcore-native-linux.png" \
    "$APP_LAUNCH_ROOT/share/images/meshcore-native-linux.png"
  printf 'AppLaunch GUI installed. The Companion service was not restarted.\n'
}

case "$ACTION" in
  companion-only|full)
    [[ $# == 2 ]] || usage
    [[ -f "$COMPANION" && -x "$COMPANION" ]] || fail "Companion binary is missing: $COMPANION"
    [[ -x "$LIFECYCLE" ]] || fail "Companion lifecycle installer is missing: $LIFECYCLE"
    "$LIFECYCLE" install "$COMPANION" "$2"
    if [[ "$ACTION" == full ]]; then install_gui; fi
    ;;
  add-gui)
    [[ $# == 1 ]] || usage
    [[ -f "$HOME/.config/systemd/user/meshcore-companion.service" ]] ||
      fail "Companion service is not installed; use companion-only or full first"
    install_gui
    ;;
  *) usage ;;
esac
