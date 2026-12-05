#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "$0")/.." && pwd)"
ARCHIVE="${1:-${MESHCORE_TEST_RELEASE_ARCHIVE:-}}"
if [[ -z "$ARCHIVE" ]]; then
  echo "Usage: $0 FULL_RELEASE_TAR_GZ" >&2
  exit 2
fi
TEST_USER="${MESHCORE_TEST_USER:-$(id -un)}"
RELEASE_TAG="$(sed -n 's/^Release: //p' < <(tar -xOzf "$ARCHIVE" ./RELEASE-MANIFEST.txt))"
RELEASE_VERSION="${RELEASE_TAG#v}"
PACKAGE_VERSION="${RELEASE_VERSION//-/.}"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/meshcore-deb-test.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

"$ROOT/packaging/cardputer-zero-deb/build-full-deb.sh" "$ARCHIVE" "$TMP/out" >/dev/null
DEB="$TMP/out/meshcore-companion_${PACKAGE_VERSION}_arm64.deb"
dpkg-deb --field "$DEB" Package Architecture Version | diff -u - <(printf 'Package: meshcore-companion\nArchitecture: arm64\nVersion: %s\n' "$PACKAGE_VERSION")
contents="$(dpkg-deb --contents "$DEB")"
grep -q 'usr/share/APPLaunch/applications/meshcore-companion.desktop' <<<"$contents"
grep -q 'usr/share/APPLaunch/share/images/meshcore-companion.png' <<<"$contents"
grep -q 'usr/lib/systemd/user/meshcore-companion.service' <<<"$contents"

cat > "$TMP/systemctl" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
state="$MESHCORE_TEST_SYSTEMD_STATE"
read -r active enabled < "$state"
action=""
for arg in "$@"; do
  case "$arg" in
    is-active|is-enabled|stop|start|restart|enable|disable|daemon-reload|status) action="$arg" ;;
  esac
done
case "$action" in
  is-active) [[ "$active" == active ]] ;;
  is-enabled) [[ "$enabled" == enabled ]] ;;
  stop) active=inactive ;;
  start|restart) active=active ;;
  enable) enabled=enabled; [[ " $* " != *" --now "* ]] || active=active ;;
  disable) enabled=disabled; [[ " $* " != *" --now "* ]] || active=inactive ;;
  daemon-reload|status) ;;
  *) echo "unexpected systemctl args: $*" >&2; exit 2 ;;
esac
printf '%s %s\n' "$active" "$enabled" > "$state"
EOF
cat > "$TMP/loginctl" <<'EOF'
#!/usr/bin/env bash
[[ "$*" == "enable-linger ${MESHCORE_TEST_USER:?}" ]]
EOF
cat > "$TMP/pgrep" <<'EOF'
#!/usr/bin/env bash
exit 1
EOF
chmod +x "$TMP/systemctl" "$TMP/loginctl" "$TMP/pgrep"

STAGE="$TMP/stage"
HOME_TEST="$TMP/home"
mkdir -p "$STAGE" "$HOME_TEST/meshcore-native-linux-test/real-radio-ble-rxdiag/sim_data" \
  "$HOME_TEST/.local/state/meshcore-cardputer"
dpkg-deb --extract "$DEB" "$STAGE"
dpkg-deb --control "$DEB" "$STAGE/DEBIAN"
printf 'identity fixture\n' > "$HOME_TEST/meshcore-native-linux-test/real-radio-ble-rxdiag/sim_data/identity"
printf 'channel history fixture\n' > "$HOME_TEST/.local/state/meshcore-cardputer/channel-history-v2-test.bin"
printf 'dm history fixture\n' > "$HOME_TEST/.local/state/meshcore-cardputer/direct-history-v1-test.bin"
data_hash_before="$(find "$HOME_TEST/meshcore-native-linux-test/real-radio-ble-rxdiag/sim_data" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)"
history_hash_before="$(find "$HOME_TEST/.local/state/meshcore-cardputer" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)"

export SUDO_USER="$TEST_USER" MESHCORE_TEST_USER="$TEST_USER"
export MESHCORE_PACKAGE_ROOT="$STAGE" MESHCORE_PACKAGE_TEST_HOME="$HOME_TEST"
export MESHCORE_SYSTEMCTL="$TMP/systemctl" MESHCORE_LOGINCTL="$TMP/loginctl" MESHCORE_PGREP="$TMP/pgrep"
export MESHCORE_APP_LAUNCH_ROOT="$TMP/APPLaunch"
export MESHCORE_TEST_SYSTEMD_STATE="$TMP/systemd-state"
mkdir -p "$MESHCORE_APP_LAUNCH_ROOT/applications"
cat > "$MESHCORE_APP_LAUNCH_ROOT/applications/meshcore.desktop" <<'EOF'
[Desktop Entry]
Name=MeshCore
Exec=/usr/local/bin/meshcore-linux-lvgl-app
EOF
printf 'inactive disabled\n' > "$MESHCORE_TEST_SYSTEMD_STATE"
"$STAGE/DEBIAN/postinst" configure
[[ -L "$HOME_TEST/.local/lib/meshcore-companion/releases/current" ]]
[[ "$(cat "$MESHCORE_TEST_SYSTEMD_STATE")" == 'active enabled' ]]
[[ -s "$STAGE/var/lib/meshcore-companion/installed-user" ]]
[[ ! -e "$MESHCORE_APP_LAUNCH_ROOT/applications/meshcore.desktop" ]]
[[ "$(find "$HOME_TEST/.local/backups/meshcore-companion" -name 'sim_data.tar' | wc -l)" -eq 2 ]]
[[ "$(find "$HOME_TEST/.local/backups/meshcore-companion" -name 'gui-message-history.tar' | wc -l)" -eq 1 ]]

export MESHCORE_DEB_VERSION="${RELEASE_VERSION%.*}.2"
"$STAGE/DEBIAN/postinst" configure
[[ "$(readlink -f "$HOME_TEST/.local/lib/meshcore-companion/releases/current")" == \
   "$HOME_TEST/.local/lib/meshcore-companion/releases/${MESHCORE_DEB_VERSION}" ]]
[[ "$(cat "$MESHCORE_TEST_SYSTEMD_STATE")" == 'active enabled' ]]
data_hash_after="$(find "$HOME_TEST/meshcore-native-linux-test/real-radio-ble-rxdiag/sim_data" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)"
history_hash_after="$(find "$HOME_TEST/.local/state/meshcore-cardputer" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)"
[[ "$data_hash_before" == "$data_hash_after" ]]
[[ "$history_hash_before" == "$history_hash_after" ]]
[[ "$(find "$HOME_TEST/.local/backups/meshcore-companion" -name 'sim_data.tar' | wc -l)" -eq 3 ]]
[[ "$(find "$HOME_TEST/.local/backups/meshcore-companion" -name 'gui-message-history.tar' | wc -l)" -eq 2 ]]

echo "Full .deb package metadata, fresh setup, upgrade, backups, single-user service state, and preserved data/history checks passed."
