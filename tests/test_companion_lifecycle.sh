#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd -- "$(dirname -- "$0")/.." && pwd)"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/meshcore-lifecycle-test.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
HOME_TEST="$TMP/home"
RUNTIME="$TMP/runtime"
mkdir -p "$HOME_TEST" "$RUNTIME/sim_data/identity"
printf 'fixture-state\n' > "$RUNTIME/sim_data/identity/placeholder"
printf '#!/bin/sh\nexit 0\n' > "$RUNTIME/companion"
chmod 0755 "$RUNTIME/companion"
printf '#!/bin/sh\nexit 0\n' > "$TMP/binary-v1"
printf '#!/bin/sh\nexit 0\n' > "$TMP/binary-v2"
printf '#!/bin/sh\nexit 0\n' > "$TMP/binary-v3"
chmod 0755 "$TMP"/binary-v*
printf 'inactive\ndisabled\n' > "$TMP/state"
cat > "$TMP/systemctl" <<EOF
#!/bin/sh
[ "\$1" = --user ] || exit 90
shift
while [ "\${1:-}" = --no-pager ] || [ "\${1:-}" = --full ]; do shift; done
cmd=\$1; shift || true
case "\$cmd" in
  is-active) sed -n '1p' "$TMP/state" ;;
  is-enabled) sed -n '2p' "$TMP/state" ;;
  daemon-reload|status) exit 0 ;;
  enable) sed -i '2s/.*/enabled/' "$TMP/state"; if [ "\${1:-}" = --now ]; then sed -i '1s/.*/active/' "$TMP/state"; fi ;;
  disable) sed -i '2s/.*/disabled/' "$TMP/state" ;;
  start|restart) sed -i '1s/.*/active/' "$TMP/state" ;;
  stop) sed -i '1s/.*/inactive/' "$TMP/state" ;;
  *) exit 91 ;;
esac
EOF
chmod 0755 "$TMP/systemctl"
cat > "$TMP/pgrep" <<'EOF'
#!/bin/sh
exit 1
EOF
chmod 0755 "$TMP/pgrep"
export MESHCORE_INSTALL_HOME="$HOME_TEST"
export MESHCORE_RUNTIME_DIR="$RUNTIME"
export MESHCORE_RELEASES_DIR="$HOME_TEST/releases"
export MESHCORE_UNIT_FILE="$HOME_TEST/systemd/meshcore-companion.service"
export MESHCORE_SYSTEMCTL="$TMP/systemctl"
export MESHCORE_PGREP="$TMP/pgrep"

"$ROOT/packaging/cardputer-zero/companion-lifecycle.sh" install "$TMP/binary-v1" v1
[[ -L "$MESHCORE_RELEASES_DIR/current" ]]
[[ "$(sed -n '1p' "$TMP/state")" == active ]]
[[ "$(sed -n '2p' "$TMP/state")" == enabled ]]
[[ -x "$MESHCORE_RELEASES_DIR/pre-service/companion" ]]
v1_release="$(readlink -f "$MESHCORE_RELEASES_DIR/current")"
[[ "$(basename "$v1_release")" == "v1-$(sha256sum "$TMP/binary-v1" | cut -d' ' -f1)" ]]
backup="$(find "$HOME_TEST/.local/backups/meshcore-companion" -name sim_data.tar -print -quit)"
[[ -n "$backup" ]]
(cd "$(dirname "$backup")" && sha256sum -c "$(basename "$backup").sha256") >/dev/null

# A stopped service remains stopped after code upgrade; autostart is unchanged.
"$TMP/systemctl" --user stop meshcore-companion.service
"$ROOT/packaging/cardputer-zero/companion-lifecycle.sh" upgrade "$TMP/binary-v2" v2
[[ "$(sed -n '1p' "$TMP/state")" == inactive ]]
[[ "$(sed -n '2p' "$TMP/state")" == enabled ]]
v2_release="$(readlink -f "$MESHCORE_RELEASES_DIR/current")"
[[ "$(basename "$v2_release")" == "v2-$(sha256sum "$TMP/binary-v2" | cut -d' ' -f1)" ]]

# An active service is restarted after upgrade; rollback preserves that state.
"$TMP/systemctl" --user start meshcore-companion.service
"$ROOT/packaging/cardputer-zero/companion-lifecycle.sh" upgrade "$TMP/binary-v3" v3
[[ "$(sed -n '1p' "$TMP/state")" == active ]]
v3_release="$(readlink -f "$MESHCORE_RELEASES_DIR/current")"
[[ "$(basename "$v3_release")" == "v3-$(sha256sum "$TMP/binary-v3" | cut -d' ' -f1)" ]]
"$ROOT/packaging/cardputer-zero/companion-lifecycle.sh" rollback v1
[[ "$(readlink -f "$MESHCORE_RELEASES_DIR/current")" == "$v1_release" ]]
[[ "$(sed -n '1p' "$TMP/state")" == active ]]

# Rollback while stopped must not start the unit.
"$TMP/systemctl" --user stop meshcore-companion.service
"$ROOT/packaging/cardputer-zero/companion-lifecycle.sh" rollback v2
[[ "$(sed -n '1p' "$TMP/state")" == inactive ]]
[[ "$(sed -n '2p' "$TMP/state")" == enabled ]]
[[ "$(readlink -f "$MESHCORE_RELEASES_DIR/current")" == "$v2_release" ]]
echo "Disposable Companion lifecycle install/upgrade/rollback checks passed."
