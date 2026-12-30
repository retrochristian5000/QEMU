#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Native build-machine pkg-config/pkgconf selection; not a package installer.
set -eu

# pkgconf.sh uses the same runner and metadata probe, with a strict selector.
pkgconf_only=0
if [ "${1:-}" = --whp-pkgconf-only ]; then
    pkgconf_only=1
    shift
fi

marker=whp-qemu-pkg-config-seed-adapter
if [ "${1:-}" = --whp-pkg-config-adapter-probe ]; then
    printf '%s\n' "$marker"
    exit 0
fi

resolve_pkg_config()
(
    value=$1
    [ -n "$value" ] || exit 1
    case "$value" in
        */*) candidate=$value ;;
        *[[:space:]]*) exit 1 ;;
        *) candidate=$(command -v "$value" 2>/dev/null) || exit 1 ;;
    esac
    [ -f "$candidate" ] && [ -x "$candidate" ] || exit 1
    case "$candidate" in
        *'
'*|*"$(printf '\r')"*) exit 1 ;;
        /*) ;;
        */*) candidate=$(CDPATH= cd -P -- "${candidate%/*}" && pwd -P)/${candidate##*/} || exit 1 ;;
        *) candidate=$(pwd -P)/$candidate ;;
    esac
    identity=$("$candidate" --whp-pkg-config-adapter-probe 2>/dev/null || true)
    [ "$identity" != "$marker" ] || exit 1
    version=$("$candidate" --version 2>/dev/null) || exit "$?"
    [ -n "$version" ] || exit 1
    if [ "$pkgconf_only" = 1 ]; then
        about=$("$candidate" --about 2>/dev/null) || exit "$?"
        case "$about" in
            'pkgconf '*) ;;
            *) exit 1 ;;
        esac
    fi
    printf '%s\n' "$candidate"
)

# Automatic discovery walks all PATH entries; explicit overrides still use
# the first named command or exactly the supplied executable path.
search_pkg_config()
(
    name=$1
    remaining=${PATH-}
    while :; do
        case "$remaining" in
            *:*) directory=${remaining%%:*}; remaining=${remaining#*:}; more=1 ;;
            *) directory=$remaining; more=0 ;;
        esac
        [ -n "$directory" ] || directory=.
        candidate=$directory/$name
        if selected=$(resolve_pkg_config "$candidate"); then
            printf '%s\n' "$selected"
            exit 0
        else
            status=$?
            [ "$status" -lt 129 ] || exit "$status"
        fi
        [ "$more" -eq 1 ] || break
    done
    exit 1
)

select_pkg_config()
{
    if [ "$pkgconf_only" = 1 ]; then
        if [ -n "${WHP_PKGCONF_SEED:-}" ]; then
            candidate=$WHP_PKGCONF_SEED
            if resolve_pkg_config "$candidate"; then
                return 0
            fi
            printf 'error: WHP_PKGCONF_SEED is not a usable pkgconf: %s\n' "$candidate" >&2
        else
            if search_pkg_config pkgconf; then
                return 0
            else
                status=$?
                [ "$status" -lt 129 ] || return "$status"
            fi
            printf 'error: no usable pkgconf found; set WHP_PKGCONF_SEED to a pkgconf executable\n' >&2
        fi
        return 1
    fi

    # A build-machine override is authoritative, including after MacPorts
    # selects its isolated pkgconf or Homebrew installs an output wrapper.
    for name in WHP_PKG_CONFIG_SEED PKG_CONFIG_FOR_BUILD PKG_CONFIG; do
        case "$name" in
            WHP_PKG_CONFIG_SEED) value=${WHP_PKG_CONFIG_SEED:-} ;;
            PKG_CONFIG_FOR_BUILD) value=${PKG_CONFIG_FOR_BUILD:-} ;;
            PKG_CONFIG) value=${PKG_CONFIG:-} ;;
        esac
        [ -n "$value" ] || continue
        if selected=$(resolve_pkg_config "$value"); then
            printf '%s\n' "$selected"
            return 0
        fi
        printf 'error: %s is not a usable pkg-config/pkgconf: %s\n' "$name" "$value" >&2
        return 1
    done

    # The package-manager stage prepends the selected provider's bin directory.
    # Do not use another provider's hard-coded prefix as a fallback.
    for value in pkg-config pkgconf; do
        if selected=$(search_pkg_config "$value"); then
            printf '%s\n' "$selected"
            return 0
        else
            status=$?
            [ "$status" -lt 129 ] || return "$status"
        fi
    done
    printf '%s\n' 'error: no usable host pkg-config or pkgconf found' >&2
    return 1
}

# Explicit diagnostics must verify metadata resolution, not just a version
# banner. Isolate the fixture from the caller's target paths and sysroot.
check_pkg_config()
(
    selected=$1
    umask 077
    probe=$(mktemp -d "${TMPDIR:-/tmp}/whp-pkg-config.XXXXXXXX") || exit 1
    trap 'rm -rf -- "$probe"' 0
    trap 'exit 1' 1 2 3 15
    printf '%s\n' \
        'Name: whp-pc-probe' 'Description: WHP native metadata probe' \
        'Version: 1.2.3' 'Cflags: -DWHP_PKGCONF_PROBE=1' \
        'Libs: -lwhp_pc_probe' > "$probe/whp-pc-probe.pc"
    unset PKG_CONFIG_SYSROOT_DIR PKG_CONFIG_TOP_BUILD_DIR
    unset PKG_CONFIG_PRELOADED_FILES PKG_CONFIG_PERSONALITY
    export PKG_CONFIG_LIBDIR="$probe" PKG_CONFIG_PATH=
    version=$("$selected" --modversion whp-pc-probe) || exit 1
    [ "$version" = 1.2.3 ] || exit 1
    "$selected" --exists 'whp-pc-probe >= 1.2' || exit 1
    if "$selected" --exists 'whp-pc-probe >= 2.0'; then
        exit 1
    fi
    # Implementations may append whitespace to flag output. Split only
    # this controlled single-token fixture, with pathname expansion off.
    set -f
    flags=$("$selected" --cflags whp-pc-probe) || exit 1
    set -- $flags
    [ "$#" = 1 ] && [ "$1" = '-DWHP_PKGCONF_PROBE=1' ] || exit 1
    flags=$("$selected" --libs whp-pc-probe) || exit 1
    set -- $flags
    [ "$#" = 1 ] && [ "$1" = '-lwhp_pc_probe' ] || exit 1
)

case "${1:-}" in
    --print-seed|--print-pkg-config)
        select_pkg_config ;;
    --check)
        selected=$(select_pkg_config) || exit "$?"
        if ! check_pkg_config "$selected"; then
            printf 'error: pkg-config metadata probe failed: %s\n' "$selected" >&2
            exit 1
        fi
        printf 'WHP pkg-config seed: %s (metadata probe passed)\n' "$selected" ;;
    *)
        selected=$(select_pkg_config) || exit "$?"
        exec "$selected" "$@" ;;
esac
