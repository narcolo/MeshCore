#!/usr/bin/env bash

# Load the three independent release inputs and derive all public version
# strings from them. Package revision 0 means no Debian revision suffix.
meshcore_load_versions() {
  local root="$1"
  MESHCORE_UPSTREAM_VERSION="$(<"$root/packaging/cardputer-zero-deb/upstream-version")"
  MESHCORE_GUI_VERSION="$(<"$root/platform/linux/app/gui-version")"
  MESHCORE_PACKAGE_REVISION="$(<"$root/packaging/cardputer-zero-deb/package-revision")"

  [[ "$MESHCORE_UPSTREAM_VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || {
    echo "invalid upstream Companion version: $MESHCORE_UPSTREAM_VERSION" >&2
    return 1
  }
  [[ "$MESHCORE_GUI_VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || {
    echo "invalid GUI version: $MESHCORE_GUI_VERSION" >&2
    return 1
  }
  [[ "$MESHCORE_PACKAGE_REVISION" =~ ^(0|[1-9][0-9]*)$ ]] || {
    echo "package revision must be 0 or a positive integer: $MESHCORE_PACKAGE_REVISION" >&2
    return 1
  }

  MESHCORE_RELEASE_TAG="v${MESHCORE_UPSTREAM_VERSION}-gui${MESHCORE_GUI_VERSION}"
  MESHCORE_RELEASE_TITLE="MeshCore ${MESHCORE_UPSTREAM_VERSION} · GUI ${MESHCORE_GUI_VERSION}"
  MESHCORE_DEBIAN_VERSION="${MESHCORE_UPSTREAM_VERSION}.gui${MESHCORE_GUI_VERSION}"
  if (( MESHCORE_PACKAGE_REVISION > 0 )); then
    MESHCORE_DEBIAN_VERSION+="-${MESHCORE_PACKAGE_REVISION}"
    # Keep every source release immutable even when only Linux packaging has
    # changed and the upstream/GUI versions remain constant.
    MESHCORE_RELEASE_TAG+="-pkg${MESHCORE_PACKAGE_REVISION}"
    MESHCORE_RELEASE_TITLE+=" · package revision ${MESHCORE_PACKAGE_REVISION}"
  fi
  MESHCORE_APP_VERSION="$MESHCORE_RELEASE_TAG"
  MESHCORE_INSTALL_VERSION="${MESHCORE_RELEASE_TAG#v}"
}

meshcore_check_app_builder_version() {
  local root="$1" metadata_version
  metadata_version="$(sed -n 's/^[[:space:]]*"version":[[:space:]]*"\([^"]*\)".*/\1/p' \
    "$root/app-builder.json" | head -n 1)"
  [[ "$metadata_version" == "$MESHCORE_DEBIAN_VERSION" ]] || {
    echo "AppBuilder version $metadata_version differs from derived Debian version $MESHCORE_DEBIAN_VERSION" >&2
    return 1
  }
}

# Keep Developer Center metadata aligned when the upstream or GUI component
# version changes. The JSON is intentionally kept simple for AppBuilder.
meshcore_set_app_builder_version() {
  local root="$1" tmp
  tmp="$(mktemp "${TMPDIR:-/tmp}/meshcore-app-builder.XXXXXX")"
  sed -E "s/^([[:space:]]*\"version\":[[:space:]]*\")[^\"]*(\".*)$/\\1${MESHCORE_DEBIAN_VERSION}\\2/" \
    "$root/app-builder.json" > "$tmp"
  if ! cmp -s "$tmp" "$root/app-builder.json"; then
    chmod --reference="$root/app-builder.json" "$tmp"
    mv -f "$tmp" "$root/app-builder.json"
  else
    rm -f "$tmp"
  fi
}
