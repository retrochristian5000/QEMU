# SPDX-License-Identifier: GPL-2.0-or-later
# Sourced by builder.bash at its ordered build-stage boundary.

if [[ "$HOST_OS" == Darwin ]]; then
    whp_refresh_macos_dependency_identity
fi
# Explicit system GTK cannot consume the private GLib provider. Fail before
# GTK's transitive GLib probes rather than discovering the conflict in Meson.
if [[ "$HOST_OS" == Darwin && "$MACOS_ENABLE_GTK" == 1 ]]; then
    case "${BOOTSTRAP_GLIB:-0}:${BOOTSTRAP_GTK:-0}" in
        1:0|1:n|y:0|y:n)
            printf '%s\n' 'error: MACOS_ENABLE_GTK=1 conflicts with BOOTSTRAP_GLIB=1; select installed GLib or disable GTK' >&2
            exit 1
            ;;
    esac
fi
if [[ "$HOST_OS" == Darwin && "$MACOS_ENABLE_GTK" == 1 &&
      "${BOOTSTRAP_GTK:-0}" != 1 && "${BOOTSTRAP_GTK:-0}" != y ]]; then
    # With automatic GTK and a possible private GLib, configure must first
    # select the provider. Do not require an unrelated system GTK here.
    case "${BOOTSTRAP_GLIB:-0}:${BOOTSTRAP_GTK:-0}" in
        1:auto|y:auto|auto:auto) return 0 ;;
    esac
    source "$SOURCE_DIR/scripts/macos-gtk-environment.bash"
    "$WHP_BUILD_BASH" --noprofile --norc \
        "$SOURCE_DIR/scripts/verify-macos-gtk.sh"
fi
