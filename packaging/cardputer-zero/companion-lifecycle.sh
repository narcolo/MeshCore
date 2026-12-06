#!/usr/bin/env bash
set -euo pipefail

UNIT=meshcore-companion.service
INSTALL_HOME="${MESHCORE_INSTALL_HOME:-$HOME}"
RUNTIME="${MESHCORE_RUNTIME_DIR:-$INSTALL_HOME/meshcore-native-linux-test/real-radio-ble-rxdiag}"
RELEASES="${MESHCORE_RELEASES_DIR:-$INSTALL_HOME/.local/lib/meshcore-companion/releases}"
UNIT_FILE="${MESHCORE_UNIT_FILE:-$INSTALL_HOME/.config/systemd/user/$UNIT}"
SYSTEMCTL="${MESHCORE_SYSTEMCTL:-/usr/bin/systemctl}"
PGREP="${MESHCORE_PGREP:-pgrep}"
SOURCE_UNIT="$(cd -- "$(dirname -- "$0")/../systemd/user" && pwd)/$UNIT"

die() { printf 'meshcore lifecycle: %s\n' "$*" >&2; exit 1; }
valid_version() { [[ "$1" =~ ^[A-Za-z0-9][A-Za-z0-9._+-]*$ ]]; }
active_state() { "$SYSTEMCTL" --user is-active "$UNIT" 2>/dev/null || true; }
enabled_state() { "$SYSTEMCTL" --user is-enabled "$UNIT" 2>/dev/null || true; }

preserve_first_install_state() {
  local backup_root backup_dir archive
  install -d -m 0700 "$INSTALL_HOME/.local/backups/meshcore-companion"
  backup_root="$INSTALL_HOME/.local/backups/meshcore-companion"
  backup_dir="$backup_root/pre-service-$(date -u +%Y%m%dT%H%M%SZ)"
  install -d -m 0700 "$backup_dir"
  if [[ -d "$RUNTIME/sim_data" ]]; then
    archive="$backup_dir/sim_data.tar"
    tar --acls --xattrs --numeric-owner -cpf "$archive" -C "$RUNTIME" sim_data
    chmod 0600 "$archive"
    tar -tf "$archive" >/dev/null || die "data backup archive did not verify"
    sha256sum "$archive" > "$archive.sha256"
    chmod 0600 "$archive.sha256"
    sha256sum -c "$archive.sha256" >/dev/null || die "data backup checksum did not verify"
    printf 'Verified pre-install data backup: %s\n' "$archive"
  else
    printf 'No pre-existing sim_data directory; first start will initialize a new identity.\n'
  fi

  if [[ -x "$RUNTIME/companion" ]]; then
    install -d -m 0755 "$RELEASES/pre-service"
    install -m 0755 "$RUNTIME/companion" "$RELEASES/pre-service/companion"
    sha256sum "$RELEASES/pre-service/companion" > "$RELEASES/pre-service/companion.sha256"
    chmod 0644 "$RELEASES/pre-service/companion.sha256"
    sha256sum -c "$RELEASES/pre-service/companion.sha256" >/dev/null || die "previous executable backup did not verify"
    printf 'Preserved previous executable: %s\n' "$RELEASES/pre-service/companion"
  fi
}

install_release() {
  local binary="$1" version="$2" dest
  [[ -f "$binary" && -x "$binary" ]] || die "binary must exist and be executable: $binary"
  valid_version "$version" || die "invalid release version: $version"
  dest="$RELEASES/$version"
  [[ ! -e "$dest" ]] || die "release already exists: $dest"
  install -d -m 0755 "$dest"
  install -m 0755 "$binary" "$dest/companion"
  sha256sum "$dest/companion" > "$dest/companion.sha256"
  sha256sum -c "$dest/companion.sha256" >/dev/null || die "installed executable checksum failed"
  ln -sfn "$dest" "$RELEASES/current.new"
  mv -Tf "$RELEASES/current.new" "$RELEASES/current"
}

case "${1:-}" in
  install-binary)
    # AppStore installs and owns the system unit. This operation only stages
    # the versioned Companion executable before postinst starts that unit.
    [[ $# == 3 ]] || die "usage: $0 install-binary ARM64_BINARY VERSION"
    install_release "$2" "$3"
    ;;
  install)
    [[ $# == 3 ]] || die "usage: $0 install ARM64_BINARY VERSION"
    [[ ! -e "$UNIT_FILE" ]] || die "unit already exists; use upgrade"
    [[ "$(active_state)" != active ]] || die "Companion unit is already active"
    if "$PGREP" -x companion >/dev/null 2>&1; then
      die "a legacy Companion process exists; inspect its PID and stop only that intended instance before installing"
    fi
    preserve_first_install_state
    install -d -m 0755 "$RUNTIME" "$RELEASES" "$(dirname "$UNIT_FILE")"
    install_release "$2" "$3"
    install -m 0644 "$SOURCE_UNIT" "$UNIT_FILE"
    "$SYSTEMCTL" --user daemon-reload
    "$SYSTEMCTL" --user enable --now "$UNIT"
    "$SYSTEMCTL" --user --no-pager --full status "$UNIT"
    ;;
  upgrade)
    [[ $# == 3 ]] || die "usage: $0 upgrade ARM64_BINARY VERSION"
    [[ -f "$UNIT_FILE" ]] || die "service is not installed"
    prior_active=0
    [[ "$(active_state)" == active ]] && prior_active=1
    if [[ "$(active_state)" != active ]] && "$PGREP" -x companion >/dev/null 2>&1; then
      die "an unmanaged Companion process exists; inspect it before upgrade"
    fi
    install_release "$2" "$3"
    "$SYSTEMCTL" --user daemon-reload
    if (( prior_active )); then
      "$SYSTEMCTL" --user restart "$UNIT"
      "$SYSTEMCTL" --user --no-pager --full status "$UNIT"
    else
      printf 'Installed %s; service remains stopped and the autostart setting was left unchanged.\n' "$3"
    fi
    ;;
  rollback)
    [[ $# == 2 ]] || die "usage: $0 rollback VERSION"
    valid_version "$2" || die "invalid release version: $2"
    target="$RELEASES/$2"
    [[ -x "$target/companion" ]] || die "release does not exist: $target"
    prior_active=0
    [[ "$(active_state)" == active ]] && prior_active=1
    ln -sfn "$target" "$RELEASES/current.new"
    mv -Tf "$RELEASES/current.new" "$RELEASES/current"
    "$SYSTEMCTL" --user daemon-reload
    if (( prior_active )); then
      "$SYSTEMCTL" --user restart "$UNIT"
      "$SYSTEMCTL" --user --no-pager --full status "$UNIT"
    else
      printf 'Rolled back executable to %s; service remains stopped.\n' "$2"
    fi
    ;;
  *) die "usage: $0 {install ARM64_BINARY VERSION|upgrade ARM64_BINARY VERSION|rollback VERSION}" ;;
esac
