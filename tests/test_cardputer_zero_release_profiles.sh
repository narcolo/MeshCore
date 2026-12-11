#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "$0")/.." && pwd)"
source "$ROOT/packaging/cardputer-zero-deb/versioning.sh"
meshcore_load_versions "$ROOT"
RELEASE_TAG="$MESHCORE_RELEASE_TAG"
RELEASE_VERSION="$MESHCORE_INSTALL_VERSION"
GUI_VERSION="$MESHCORE_GUI_VERSION"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/meshcore-release-profile-test.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
grep -Fq 'tcp_interface.begin(tcp_bind ? tcp_bind : "127.0.0.1"' \
  "$ROOT/examples/companion_radio/main.cpp"
grep -Fq 'begin(const char* bind_address = "127.0.0.1", uint16_t port = 5000)' \
  "$ROOT/platform/linux/transport/LinuxTcpSerialInterface.h"
BIN_COMPANION="$TMP/companion-fixture"
BIN_GUI="$TMP/gui-fixture"
printf '#!/bin/sh\nexit 0\n' > "$BIN_COMPANION"
printf '#!/bin/sh\n# embedded release version: %s\n# embedded GUI version: %s\nexit 0\n' \
  "$RELEASE_TAG" "$GUI_VERSION" > "$BIN_GUI"
chmod 0755 "$BIN_COMPANION" "$BIN_GUI"

MESHCORE_SKIP_ARCH_CHECK=1 "$ROOT/packaging/cardputer-zero/package-release.sh" \
  "$BIN_COMPANION" "$BIN_GUI" "$TMP/assets" \
  >/dev/null
COMPANION_ONLY="$TMP/companion-only"
FULL="$TMP/full"
mkdir "$COMPANION_ONLY" "$FULL"
tar -xzf "$TMP/assets/meshcore-${RELEASE_TAG}-companion-only-linux-aarch64.tar.gz" -C "$COMPANION_ONLY"
tar -xzf "$TMP/assets/meshcore-${RELEASE_TAG}-full-linux-aarch64.tar.gz" -C "$FULL"
[[ ! -e "$COMPANION_ONLY/bin/meshcore-linux-lvgl-app" ]]
[[ -x "$FULL/bin/meshcore-linux-lvgl-app" ]]
[[ "$(sed -n 's/^GUI version: //p' "$FULL/RELEASE-MANIFEST.txt")" == "$GUI_VERSION" ]]
[[ "$(sed -n 's/^Upstream Companion: //p' "$FULL/RELEASE-MANIFEST.txt")" == "$MESHCORE_UPSTREAM_VERSION" ]]
[[ "$(sed -n 's/^Debian version: //p' "$FULL/RELEASE-MANIFEST.txt")" == "$MESHCORE_DEBIAN_VERSION" ]]
[[ "$(sed -n 's/^Package revision: //p' "$FULL/RELEASE-MANIFEST.txt")" == "$MESHCORE_PACKAGE_REVISION" ]]
[[ "$(sed -n 's/^Release title: //p' "$FULL/RELEASE-MANIFEST.txt")" == "$MESHCORE_RELEASE_TITLE" ]]
companion_only_sha="$(sha256sum "$COMPANION_ONLY/bin/companion" | cut -d' ' -f1)"
full_sha="$(sha256sum "$FULL/bin/companion" | cut -d' ' -f1)"
[[ "$companion_only_sha" == "$full_sha" ]]
cmp "$COMPANION_ONLY/packaging/systemd/user/meshcore-companion.service" \
    "$FULL/packaging/systemd/user/meshcore-companion.service"
cmp "$COMPANION_ONLY/packaging/cardputer-zero/companion-lifecycle.sh" \
    "$FULL/packaging/cardputer-zero/companion-lifecycle.sh"
grep -Fq 'WorkingDirectory=%h/meshcore-native-linux-test/real-radio-ble-rxdiag' \
  "$COMPANION_ONLY/packaging/systemd/user/meshcore-companion.service"
grep -Fq 'ExecStart=%h/.local/lib/meshcore-companion/releases/current/companion' \
  "$COMPANION_ONLY/packaging/systemd/user/meshcore-companion.service"
grep -Fq 'Environment=MESHCORE_TCP_BIND=127.0.0.1' \
  "$COMPANION_ONLY/packaging/systemd/user/meshcore-companion.service"
[[ "$(sed -n 's/^Service unit SHA-256: //p' "$COMPANION_ONLY/RELEASE-MANIFEST.txt")" == \
   "$(sed -n 's/^Service unit SHA-256: //p' "$FULL/RELEASE-MANIFEST.txt")" ]]

make_service_fakes() {
  local test_root="$1"
  local runtime="$test_root/home/meshcore-native-linux-test/real-radio-ble-rxdiag"
  mkdir -p "$test_root/home" "$runtime/sim_data/identity" \
           "$runtime/sim_data/config" "$runtime/sim_data/contacts"
  printf 'identity-sentinel\n' > "$runtime/sim_data/identity/local"
  printf 'channel-sentinel\n' > "$runtime/sim_data/config/channels"
  printf 'prefs-sentinel\n' > "$runtime/sim_data/config/preferences"
  printf 'contacts-sentinel\n' > "$runtime/sim_data/contacts/list"
  printf 'inactive\ndisabled\n' > "$test_root/state"
  : > "$test_root/systemctl-calls"
  cat > "$test_root/systemctl" <<EOF
#!/usr/bin/env bash
printf '%s\\n' "\$*" >> "$test_root/systemctl-calls"
[[ "\$1" == --user ]] || exit 90
shift
while [[ "\${1:-}" == --no-pager || "\${1:-}" == --full ]]; do shift; done
cmd="\$1"; shift || true
case "\$cmd" in
  is-active) sed -n '1p' "$test_root/state" ;;
  is-enabled) sed -n '2p' "$test_root/state" ;;
  daemon-reload|status) exit 0 ;;
  enable) sed -i '2s/.*/enabled/' "$test_root/state"; [[ "\${1:-}" != --now ]] || sed -i '1s/.*/active/' "$test_root/state" ;;
  disable) sed -i '2s/.*/disabled/' "$test_root/state" ;;
  start|restart) sed -i '1s/.*/active/' "$test_root/state" ;;
  stop) sed -i '1s/.*/inactive/' "$test_root/state" ;;
  *) exit 91 ;;
esac
EOF
  chmod 0755 "$test_root/systemctl"
  cat > "$test_root/pgrep" <<'EOF'
#!/bin/sh
exit 1
EOF
  chmod 0755 "$test_root/pgrep"
}

run_profile_env() {
  local test_root="$1"
  export HOME="$test_root/home"
  export MESHCORE_INSTALL_HOME="$HOME"
  export MESHCORE_RELEASES_DIR="$HOME/releases"
  export MESHCORE_UNIT_FILE="$HOME/.config/systemd/user/meshcore-companion.service"
  export MESHCORE_SYSTEMCTL="$test_root/systemctl"
  export MESHCORE_PGREP="$test_root/pgrep"
  export MESHCORE_GUI_BIN_DIR="$HOME/usr/local/bin"
  export MESHCORE_APP_LAUNCH_ROOT="$HOME/usr/share/APPLaunch"
  export MESHCORE_SUDO=""
  export MESHCORE_GUI_OWNER="$(id -un):$(id -gn)"
}

# Companion-only install starts the same user service, leaves AppLaunch GUI
# files absent, and retains its persistent data tree.
make_service_fakes "$TMP/later-gui"
run_profile_env "$TMP/later-gui"
RUNTIME="$HOME/meshcore-native-linux-test/real-radio-ble-rxdiag"
before="$(find "$RUNTIME/sim_data" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)"
"$COMPANION_ONLY/packaging/cardputer-zero/release-install.sh" \
  companion-only "$RELEASE_VERSION" >/dev/null
[[ "$(sed -n '1p' "$TMP/later-gui/state")" == active ]]
[[ "$(sed -n '2p' "$TMP/later-gui/state")" == enabled ]]
[[ ! -e "$MESHCORE_GUI_BIN_DIR/meshcore-linux-lvgl-app" ]]
calls_before_gui="$(wc -l < "$TMP/later-gui/systemctl-calls")"
"$FULL/packaging/cardputer-zero/release-install.sh" add-gui >/dev/null
after="$(find "$RUNTIME/sim_data" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)"
[[ "$before" == "$after" ]]
[[ "$(wc -l < "$TMP/later-gui/systemctl-calls")" == "$calls_before_gui" ]]
[[ -x "$MESHCORE_GUI_BIN_DIR/meshcore-linux-lvgl-app" ]]
[[ -f "$MESHCORE_APP_LAUNCH_ROOT/applications/meshcore.desktop" ]]
[[ -f "$MESHCORE_APP_LAUNCH_ROOT/share/images/meshcore-native-linux.png" ]]

# Full install composes the exact same service install and GUI registration.
make_service_fakes "$TMP/full"
run_profile_env "$TMP/full"
RUNTIME="$HOME/meshcore-native-linux-test/real-radio-ble-rxdiag"
"$FULL/packaging/cardputer-zero/release-install.sh" \
  full "$RELEASE_VERSION" >/dev/null
[[ "$(sha256sum "$MESHCORE_RELEASES_DIR/current/companion" | cut -d' ' -f1)" == "$full_sha" ]]
[[ -x "$MESHCORE_GUI_BIN_DIR/meshcore-linux-lvgl-app" ]]
[[ "$(sed -n '1p' "$TMP/full/state")" == active ]]

echo "Companion-only, full, and add-GUI-later profile checks passed; sim_data stayed unchanged and GUI-only addition did not call systemd."
