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
  local binary="$1" version="$2" checksum dest staging existing_checksum
  [[ -f "$binary" && -x "$binary" ]] || die "binary must exist and be executable: $binary"
  valid_version "$version" || die "invalid release version: $version"
  checksum="$(sha256sum "$binary" | awk '{print $1}')"
  dest="$RELEASES/${version}-${checksum}"

  # Keep each binary immutable and address it by its content. A retry or a
  # same-version rebuild reuses only a directory whose executable verifies.
  install -d -m 0755 "$RELEASES"
  if [[ -e "$dest" ]]; then
    [[ -x "$dest/companion" ]] || die "stored release is incomplete: $dest"
    existing_checksum="$(sha256sum "$dest/companion" | awk '{print $1}')"
    [[ "$existing_checksum" == "$checksum" ]] || die "stored release checksum mismatch: $dest"
    if [[ -f "$dest/companion.sha256" ]]; then
      (cd "$dest" && sha256sum -c companion.sha256 >/dev/null) ||
        die "stored release checksum file is invalid: $dest"
    else
      printf '%s  companion\n' "$checksum" > "$dest/companion.sha256"
      chmod 0644 "$dest/companion.sha256"
    fi
  else
    staging="$(mktemp -d "$RELEASES/.staging-${version}-${checksum}.XXXXXX")"
    if ! install -m 0755 "$binary" "$staging/companion"; then
      rm -rf "$staging"
      die "could not stage Companion binary"
    fi
    printf '%s  companion\n' "$checksum" > "$staging/companion.sha256"
    chmod 0644 "$staging/companion.sha256"
    (cd "$staging" && sha256sum -c companion.sha256 >/dev/null) || {
      rm -rf "$staging"
      die "staged executable checksum failed"
    }
    if ! mv -T "$staging" "$dest"; then
      rm -rf "$staging"
      [[ -x "$dest/companion" ]] || die "could not store verified release: $dest"
      existing_checksum="$(sha256sum "$dest/companion" | awk '{print $1}')"
      [[ "$existing_checksum" == "$checksum" ]] || die "stored release checksum mismatch: $dest"
      (cd "$dest" && sha256sum -c companion.sha256 >/dev/null) ||
        die "stored release checksum file is invalid: $dest"
    fi
  fi

  # The active link changes only after the new executable is stored and
  # verified. postinst owns service activation and its rollback transaction.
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
    if [[ ! -x "$target/companion" ]]; then
      matches=("$RELEASES/$2"-*)
      valid_matches=()
      for candidate in "${matches[@]}"; do
        [[ -x "$candidate/companion" ]] && valid_matches+=("$candidate")
      done
      if (( ${#valid_matches[@]} == 1 )); then
        target="${valid_matches[0]}"
      elif (( ${#valid_matches[@]} > 1 )); then
        die "multiple builds exist for $2; specify a version-build identifier"
      else
        die "release does not exist: $target"
      fi
    fi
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
  *) die "usage: $0 {install ARM64_BINARY VERSION|upgrade ARM64_BINARY VERSION|rollback VERSION[-BUILD-SHA256]}" ;;
esac
