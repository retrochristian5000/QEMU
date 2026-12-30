#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# macOS product identity comes from the running OS, never the selected SDK.
set -eu

marker=whp-qemu-sw-vers-seed-adapter
case "${1:-}" in
    --whp-sw-vers-adapter-probe) printf '%s\n' "$marker"; exit 0 ;;
esac

if [ "$(/usr/bin/uname -s)" != Darwin ]; then
    case "${1:-}" in
        --check) printf '%s\n' 'WHP sw_vers seed: not applicable (non-macOS)'; exit 0 ;;
    esac
    printf '%s\n' 'error: sw_vers is a macOS-only root tool' >&2
    exit 1
fi

# Bypass PATH and Xcode; compare explicit alternatives to the system utility.
export SYSTEM_VERSION_COMPAT=0
reference=/usr/bin/sw_vers
[ -f "$reference" ] && [ -x "$reference" ] || {
    printf '%s\n' 'error: system sw_vers is unavailable' >&2
    exit 1
}
selected=$reference
if [ -n "${WHP_SW_VERS_SEED:-}" ]; then
    case "$WHP_SW_VERS_SEED" in
        */*) selected=$WHP_SW_VERS_SEED ;;
        *[!a-zA-Z0-9_.+-]*) exit 1 ;;
        *) selected=$(command -v "$WHP_SW_VERS_SEED") || exit 1 ;;
    esac
fi
[ -f "$selected" ] && [ -x "$selected" ] || {
    printf 'error: sw_vers seed is not executable: %s\n' "$selected" >&2
    exit 1
}
case "$selected" in
    /*) ;;
    */*) selected=$(CDPATH= cd -P -- "${selected%/*}" && pwd -P)/${selected##*/} || exit 1 ;;
    *) exit 1 ;;
esac
if [ "$selected" != "$reference" ]; then
    identity=$("$selected" --whp-sw-vers-adapter-probe 2>/dev/null || true)
    [ "$identity" != "$marker" ] || {
        printf '%s\n' 'error: sw_vers seed cannot select its own adapter' >&2
        exit 1
    }
fi

for option in -productName -productVersion -buildVersion; do
    expected=$("$reference" "$option") || exit 1
    if [ "$selected" = "$reference" ]; then
        actual=$expected
    else
        actual=$("$selected" "$option") || exit 1
    fi
    case "$actual" in ''|*'
'*) printf 'error: invalid sw_vers %s output\n' "$option" >&2; exit 1 ;; esac
    [ "$actual" = "$expected" ] || {
        printf 'error: selected sw_vers disagrees with system %s: %s (expected %s)\n' \
            "$option" "$actual" "$expected" >&2
        exit 1
    }
    case "$option" in
        -productVersion)
            printf '%s\n' "$actual" | LC_ALL=C awk '
                /^[0-9]+[.][0-9]+([.][0-9]+)?$/ { ok=1 }
                END { exit !(NR == 1 && ok) }
            ' || { printf 'error: invalid macOS product version: %s\n' "$actual" >&2; exit 1; }
            product_version=$actual ;;
        -buildVersion)
            case "$actual" in *[!a-zA-Z0-9]*) printf 'error: invalid macOS build version: %s\n' "$actual" >&2; exit 1 ;; esac
            build_version=$actual ;;
    esac
done
# The OS may have been updated while an existing build process is running.
if [ -n "${WHP_MACOS_HOST_PRODUCT_VERSION:-}" ] &&
   { [ "$product_version" != "$WHP_MACOS_HOST_PRODUCT_VERSION" ] ||
     [ "$build_version" != "${WHP_MACOS_HOST_BUILD_VERSION:-}" ]; }; then
    printf '%s\n' 'error: macOS host product/build identity changed during build' >&2
    exit 1
fi

case "${1:-}" in
    --print-seed|--print-sw-vers) printf '%s\n' "$selected" ;;
    --check) printf 'WHP macOS sw_vers seed: %s (%s, build %s)\n' "$selected" "$product_version" "$build_version" ;;
    -productVersion) [ "$#" = 1 ] || exit 1; printf '%s\n' "$product_version" ;;
    -buildVersion) [ "$#" = 1 ] || exit 1; printf '%s\n' "$build_version" ;;
    *) exec "$selected" "$@" ;;
esac
