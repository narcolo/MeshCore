#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "$0")/.." && pwd)"
ARCHIVE="${1:-${MESHCORE_TEST_RELEASE_ARCHIVE:-}}"
[[ -n "$ARCHIVE" ]] || { echo "Usage: $0 FULL_RELEASE_TAR_GZ" >&2; exit 2; }
source "$ROOT/packaging/cardputer-zero-deb/versioning.sh"
meshcore_load_versions "$ROOT"
RELEASE_TAG="$MESHCORE_RELEASE_TAG"
RELEASE_VERSION="$MESHCORE_INSTALL_VERSION"
PACKAGE_VERSION="$MESHCORE_DEBIAN_VERSION"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/meshcore-deb-test.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

"$ROOT/packaging/cardputer-zero-deb/build-full-deb.sh" "$ARCHIVE" "$TMP/out" >/dev/null
DEB="$TMP/out/meshcore-companion_${PACKAGE_VERSION}_arm64.deb"
dpkg-deb --field "$DEB" Package Architecture Version | diff -u - <(printf 'Package: meshcore-companion\nArchitecture: arm64\nVersion: %s\n' "$PACKAGE_VERSION")
contents="$(dpkg-deb --contents "$DEB")"
grep -q 'usr/share/APPLaunch/applications/meshcore-companion.desktop' <<<"$contents"
grep -q 'usr/share/APPLaunch/share/images/meshcore-companion.png' <<<"$contents"
grep -q 'usr/lib/systemd/system/meshcore-companion@.service' <<<"$contents"
grep -q 'usr/lib/meshcore-companion/companion-user-launch' <<<"$contents"
grep -q 'usr/share/doc/meshcore-companion/RELEASE-MANIFEST.txt' <<<"$contents"
grep -q 'usr/share/doc/meshcore-companion/licenses/MeshCore-MIT.txt' <<<"$contents"
grep -q 'usr/share/doc/meshcore-companion/licenses/NOTICE-CARDPUTER-ZERO.txt' <<<"$contents"
grep -q 'usr/share/doc/meshcore-companion/licenses/RadioLib-NOTICE.md' <<<"$contents"
! grep -q 'usr/lib/systemd/user/meshcore-companion.service' <<<"$contents"

STAGE="$TMP/stage"
HOME_TEST="$TMP/home"
mkdir -p "$STAGE" "$HOME_TEST/meshcore-native-linux-test/real-radio-ble-rxdiag/sim_data" \
  "$HOME_TEST/.local/state/meshcore-cardputer" \
  "$HOME_TEST/.local/lib/meshcore-companion/releases" \
  "$HOME_TEST/.config/systemd/user"
dpkg-deb --extract "$DEB" "$STAGE"
dpkg-deb --control "$DEB" "$STAGE/DEBIAN"
manifest="$STAGE/usr/share/doc/meshcore-companion/RELEASE-MANIFEST.txt"
[[ "$(sed -n 's/^Release: //p' "$manifest")" == "$RELEASE_TAG" ]]
[[ "$(sed -n 's/^App version: //p' "$manifest")" == "$RELEASE_TAG" ]]
[[ "$(sed -n 's/^Debian version: //p' "$manifest")" == "$PACKAGE_VERSION" ]]
grep -aFq -- "$RELEASE_TAG" "$STAGE/usr/share/APPLaunch/bin/meshcore-companion-gui"
grep -q '^User=%i$' "$STAGE/usr/lib/systemd/system/meshcore-companion@.service"
grep -q '^WorkingDirectory=/home/%i/meshcore-native-linux-test/real-radio-ble-rxdiag$' "$STAGE/usr/lib/systemd/system/meshcore-companion@.service"

# Simulate a .5 user with pre-existing identity/history and an already-enabled,
# running system template service. Installation must back up then preserve data.
printf 'existing identity fixture\n' > "$HOME_TEST/meshcore-native-linux-test/real-radio-ble-rxdiag/sim_data/identity"
printf 'configured radio fixture\n' > "$HOME_TEST/meshcore-native-linux-test/real-radio-ble-rxdiag/sim_data/radio.json"
printf 'channel history fixture\n' > "$HOME_TEST/.local/state/meshcore-cardputer/channel-history-v2-test.bin"
printf 'dm history fixture\n' > "$HOME_TEST/.local/state/meshcore-cardputer/direct-history-v1-test.bin"
printf 'contact table fixture\n' > "$HOME_TEST/meshcore-native-linux-test/real-radio-ble-rxdiag/sim_data/contacts3"
install -d "$HOME_TEST/.local/lib/meshcore-companion/releases/1.19.0.cardputer.zero.6"
printf 'old executable fixture\n' > "$HOME_TEST/.local/lib/meshcore-companion/releases/1.19.0.cardputer.zero.6/companion"
chmod +x "$HOME_TEST/.local/lib/meshcore-companion/releases/1.19.0.cardputer.zero.6/companion"
ln -s "$HOME_TEST/.local/lib/meshcore-companion/releases/1.19.0.cardputer.zero.6" \
  "$HOME_TEST/.local/lib/meshcore-companion/releases/current"
identity_before="$(find "$HOME_TEST/meshcore-native-linux-test/real-radio-ble-rxdiag/sim_data" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)"
history_before="$(find "$HOME_TEST/.local/state/meshcore-cardputer" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)"

cat > "$TMP/systemctl" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
state="$MESHCORE_TEST_SYSTEMD_STATE"
read -r active enabled < "$state"
args=" $* "
action=""
for arg in "$@"; do case "$arg" in show|is-active|is-enabled|stop|start|restart|enable|disable|daemon-reload|status) action="$arg";; esac; done
case "$action" in
  show)
    if [[ "$args" == *' --user '* ]]; then printf '%s\n%s\n' "$active" "$enabled";
    else printf 'loaded\n%s\n%s\n' "$active" "$enabled"; fi ;;
  is-active) [[ "$active" == active ]] ;;
  is-enabled) [[ "$enabled" == enabled ]] ;;
  stop) active=inactive ;;
  start|restart)
    if [[ "$action" == start && "$args" == *' meshcore-companion@'* &&
          -n "${MESHCORE_TEST_FAIL_START_ONCE:-}" && -e "$MESHCORE_TEST_FAIL_START_ONCE" ]]; then
      rm -f "$MESHCORE_TEST_FAIL_START_ONCE"
      exit 1
    fi
    active=active ;;
  enable) enabled=enabled ;;
  disable) enabled=disabled ;;
  daemon-reload|status) ;;
  *) echo "unexpected systemctl args: $*" >&2; exit 2 ;;
esac
printf '%s %s\n' "$active" "$enabled" > "$state"
SH
cat > "$TMP/pgrep" <<'SH'
#!/usr/bin/env bash
exit 1
SH
chmod +x "$TMP/systemctl" "$TMP/pgrep"

export SUDO_USER="$(id -un)" MESHCORE_TEST_USER="$(id -un)"
export MESHCORE_PACKAGE_ROOT="$STAGE" MESHCORE_PACKAGE_TEST_HOME="$HOME_TEST"
export MESHCORE_SYSTEMCTL="$TMP/systemctl" MESHCORE_PGREP="$TMP/pgrep"
export MESHCORE_APP_LAUNCH_ROOT="$TMP/APPLaunch"
export MESHCORE_TEST_SYSTEMD_STATE="$TMP/systemd-state"
# Fresh-install path: no data, no prior installed-user marker; service should
# start and be enabled at boot and leave an AppLaunch entry in place.
FRESH_STAGE="$TMP/fresh-stage"
FRESH_HOME="$TMP/fresh-home"
FRESH_APP="$TMP/fresh-APPLaunch"
mkdir -p "$FRESH_STAGE" "$FRESH_HOME" "$FRESH_APP/applications"
dpkg-deb --extract "$DEB" "$FRESH_STAGE"
dpkg-deb --control "$DEB" "$FRESH_STAGE/DEBIAN"
export MESHCORE_PACKAGE_ROOT="$FRESH_STAGE" MESHCORE_PACKAGE_TEST_HOME="$FRESH_HOME"
export MESHCORE_APP_LAUNCH_ROOT="$FRESH_APP"
printf 'inactive disabled\n' > "$MESHCORE_TEST_SYSTEMD_STATE"
"$FRESH_STAGE/DEBIAN/postinst" configure
[[ "$(cat "$MESHCORE_TEST_SYSTEMD_STATE")" == 'active enabled' ]]
[[ "$(cat "$FRESH_STAGE/var/lib/meshcore-companion/installed-user")" == "$(id -un)" ]]
[[ -f "$FRESH_HOME/.local/state/meshcore-cardputer/radio-setup-pending" ]]
[[ -d "$FRESH_HOME/meshcore-native-linux-test/real-radio-ble-rxdiag" ]]
[[ "$(stat -c '%U' "$FRESH_HOME/meshcore-native-linux-test/real-radio-ble-rxdiag")" == "$(id -un)" ]]

export MESHCORE_PACKAGE_ROOT="$STAGE" MESHCORE_PACKAGE_TEST_HOME="$HOME_TEST"
export MESHCORE_APP_LAUNCH_ROOT="$TMP/APPLaunch"
mkdir -p "$MESHCORE_APP_LAUNCH_ROOT/applications"
# Model an upgrade from the prior Full package, which recorded the installing
# user. Existing data alone must never trigger the first-install wizard.
install -d "$STAGE/var/lib/meshcore-companion"
printf '%s\n' "$(id -un)" > "$STAGE/var/lib/meshcore-companion/installed-user"
printf 'active enabled\n' > "$MESHCORE_TEST_SYSTEMD_STATE"
printf '[Desktop Entry]\nName=MeshCore\nExec=/old/meshcore-linux-lvgl-app\n' > "$MESHCORE_APP_LAUNCH_ROOT/applications/meshcore.desktop"
install -d "$HOME_TEST/.local/backups/meshcore-companion"
"$STAGE/DEBIAN/postinst" configure
[[ "$(readlink -f "$HOME_TEST/.local/lib/meshcore-companion/releases/current")" == \
   "$HOME_TEST/.local/lib/meshcore-companion/releases/$RELEASE_VERSION-$(sha256sum "$STAGE/usr/lib/meshcore-companion/companion" | cut -d' ' -f1)" ]]
[[ "$(cat "$MESHCORE_TEST_SYSTEMD_STATE")" == 'active enabled' ]]
[[ "$(cat "$STAGE/var/lib/meshcore-companion/installed-user")" == "$(id -un)" ]]
[[ ! -e "$HOME_TEST/.local/state/meshcore-cardputer/radio-setup-pending" ]]
[[ ! -e "$MESHCORE_APP_LAUNCH_ROOT/applications/meshcore.desktop" ]]
identity_after="$(find "$HOME_TEST/meshcore-native-linux-test/real-radio-ble-rxdiag/sim_data" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)"
history_after="$(find "$HOME_TEST/.local/state/meshcore-cardputer" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)"
[[ "$identity_before" == "$identity_after" ]]
[[ "$history_before" == "$history_after" ]]
find "$HOME_TEST/.local/backups/meshcore-companion" -name sim_data.tar -print -quit | grep -q .
find "$HOME_TEST/.local/backups/meshcore-companion" -name gui-message-history.tar -print -quit | grep -q .

# A separate .6-to-current-candidate upgrade with an intentionally stopped, disabled
# service must preserve those choices instead of auto-starting on upgrade.
printf 'inactive disabled\n' > "$MESHCORE_TEST_SYSTEMD_STATE"
rm -rf "$HOME_TEST/.local/lib/meshcore-companion/releases/$RELEASE_VERSION"
install -d "$HOME_TEST/.local/lib/meshcore-companion/releases/1.19.0.cardputer.zero.6"
printf 'previous executable fixture\n' > "$HOME_TEST/.local/lib/meshcore-companion/releases/1.19.0.cardputer.zero.6/companion"
chmod +x "$HOME_TEST/.local/lib/meshcore-companion/releases/1.19.0.cardputer.zero.6/companion"
ln -sfn "$HOME_TEST/.local/lib/meshcore-companion/releases/1.19.0.cardputer.zero.6" \
  "$HOME_TEST/.local/lib/meshcore-companion/releases/current"
"$STAGE/DEBIAN/postinst" configure
[[ "$(readlink -f "$HOME_TEST/.local/lib/meshcore-companion/releases/current")" == \
   "$HOME_TEST/.local/lib/meshcore-companion/releases/$RELEASE_VERSION-$(sha256sum "$STAGE/usr/lib/meshcore-companion/companion" | cut -d' ' -f1)" ]]
[[ "$(cat "$MESHCORE_TEST_SYSTEMD_STATE")" == 'inactive disabled' ]]

RELEASES_TEST="$HOME_TEST/.local/lib/meshcore-companion/releases"
NEW_BUILD="$RELEASE_VERSION-$(sha256sum "$STAGE/usr/lib/meshcore-companion/companion" | cut -d' ' -f1)"
OLD_BUILD="$RELEASE_VERSION-development-build"
install -d "$RELEASES_TEST/$OLD_BUILD"
printf 'previous same-version development binary\n' > "$RELEASES_TEST/$OLD_BUILD/companion"
chmod +x "$RELEASES_TEST/$OLD_BUILD/companion"
ln -sfn "$RELEASES_TEST/$OLD_BUILD" "$RELEASES_TEST/current"
printf 'active enabled\n' > "$MESHCORE_TEST_SYSTEMD_STATE"

# Same-version replacement must keep the previous binary and activate the
# package's different, checksum-addressed build without touching user data.
"$STAGE/DEBIAN/postinst" configure
[[ "$(readlink -f "$RELEASES_TEST/current")" == "$RELEASES_TEST/$NEW_BUILD" ]]
[[ -x "$RELEASES_TEST/$OLD_BUILD/companion" ]]
[[ "$(cat "$MESHCORE_TEST_SYSTEMD_STATE")" == 'active enabled' ]]
[[ "$identity_before" == "$(find "$HOME_TEST/meshcore-native-linux-test/real-radio-ble-rxdiag/sim_data" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)" ]]
[[ "$history_before" == "$(find "$HOME_TEST/.local/state/meshcore-cardputer" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)" ]]

# Reinstalling the exact same artifact reuses its verified release directory.
release_dir_count_before="$(find "$RELEASES_TEST" -mindepth 1 -maxdepth 1 -type d ! -name '.staging-*' | wc -l)"
"$STAGE/DEBIAN/postinst" configure
[[ "$(readlink -f "$RELEASES_TEST/current")" == "$RELEASES_TEST/$NEW_BUILD" ]]
release_dir_count_after="$(find "$RELEASES_TEST" -mindepth 1 -maxdepth 1 -type d ! -name '.staging-*' | wc -l)"
[[ "$release_dir_count_before" == "$release_dir_count_after" ]]

# Model a dpkg interruption after current was switched but before service
# activation. The durable transaction must preserve the original rollback
# path and service states across a later configure invocation.
cat > "$STAGE/var/lib/meshcore-companion/activation-transaction" <<EOF
previous_release=$RELEASES_TEST/$OLD_BUILD
was_user_active=0
was_user_enabled=0
was_system_active=1
was_system_enabled=1
installed_previously=1
fresh_radio_setup=0
had_user_unit=0
EOF
ln -sfn "$RELEASES_TEST/$NEW_BUILD" "$RELEASES_TEST/current"
printf 'inactive disabled\n' > "$MESHCORE_TEST_SYSTEMD_STATE"
"$STAGE/DEBIAN/postinst" configure
[[ "$(readlink -f "$RELEASES_TEST/current")" == "$RELEASES_TEST/$NEW_BUILD" ]]
[[ "$(cat "$MESHCORE_TEST_SYSTEMD_STATE")" == 'active enabled' ]]
[[ ! -e "$STAGE/var/lib/meshcore-companion/activation-transaction" ]]

# A candidate start failure rolls the executable link back and restores the
# pre-install run/autostart choices. A subsequent dpkg configure then succeeds.
ln -sfn "$RELEASES_TEST/$OLD_BUILD" "$RELEASES_TEST/current"
printf 'active enabled\n' > "$MESHCORE_TEST_SYSTEMD_STATE"
touch "$TMP/fail-start-once"
export MESHCORE_TEST_FAIL_START_ONCE="$TMP/fail-start-once"
if "$STAGE/DEBIAN/postinst" configure >/dev/null 2>&1; then
  echo 'expected injected Companion activation failure' >&2
  exit 1
fi
unset MESHCORE_TEST_FAIL_START_ONCE
[[ "$(readlink -f "$RELEASES_TEST/current")" == "$RELEASES_TEST/$OLD_BUILD" ]]
[[ "$(cat "$MESHCORE_TEST_SYSTEMD_STATE")" == 'active enabled' ]]
[[ ! -e "$STAGE/var/lib/meshcore-companion/activation-transaction" ]]
"$STAGE/DEBIAN/postinst" configure
[[ "$(readlink -f "$RELEASES_TEST/current")" == "$RELEASES_TEST/$NEW_BUILD" ]]
[[ "$(cat "$MESHCORE_TEST_SYSTEMD_STATE")" == 'active enabled' ]]
[[ "$identity_before" == "$(find "$HOME_TEST/meshcore-native-linux-test/real-radio-ble-rxdiag/sim_data" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)" ]]
[[ "$history_before" == "$(find "$HOME_TEST/.local/state/meshcore-cardputer" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)" ]]

echo "Full .deb metadata, .6-to-current-candidate upgrade, same-version replacement, interrupted-configure retry, same-artifact reinstall, activation rollback, active/stopped service preservation, backups, and identity/history fixtures passed."
