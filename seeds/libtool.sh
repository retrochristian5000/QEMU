#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Shared installed GNU Libtool selector; configure still generates local libtool.
set -eu

case "${1:-}" in
    --whp-libtool-adapter-probe|--whp-libtoolize-adapter-probe)
        printf '%s\n' whp-qemu-libtool-seed-adapter
        exit 0 ;;
esac

role=libtool
case "${1:-}" in
    --libtoolize) role=libtoolize; shift ;;
    --print-libtoolize) role=libtoolize; shift; set -- --print-seed "$@" ;;
    --print-libtool) shift; set -- --print-seed "$@" ;;
esac

candidate_path()
(
    value=$1
    case "$value" in
        */*) candidate=$value ;;
        *[[:space:]]*|'') exit 1 ;;
        *) candidate=$(command -v "$value" 2>/dev/null) || exit 1 ;;
    esac
    case "$candidate" in
        /*) ;;
        *) candidate=$PWD/$candidate ;;
    esac
    case "$candidate" in
        *'
'*|*"$(printf '\r')"*) exit 1 ;;
    esac
    [ -f "$candidate" ] && [ -x "$candidate" ] || exit 1
    unset _lt_pkgdatadir LIBTOOLIZE_OPTIONS LIBTOOL LIBTOOLIZE
    identity=$("$candidate" --whp-libtool-adapter-probe 2>/dev/null || true)
    case "$identity" in
        whp-qemu-libtool-seed-adapter|whp-qemu-libtoolize-seed-adapter|whp-qemu-apple-libtool-seed-adapter) exit 1 ;;
    esac
    version=$(LC_ALL=C "$candidate" --version 2>/dev/null) || exit 1
    first=${version%%'
'*}
    case "$role:$first" in
        libtool:libtool\ \(GNU\ libtool\)\ *|libtool:glibtool\ \(GNU\ libtool\)\ *|libtool:ltmain.sh\ \(GNU\ libtool\)\ *|\
        libtoolize:libtoolize\ \(GNU\ libtool\)\ *|libtoolize:glibtoolize\ \(GNU\ libtool\)\ *) ;;
        *) exit 1 ;;
    esac
    printf '%s\n' "$candidate"
)

# command -v reports only the first name match, even if that executable
# belongs to the wrong libtool family. Follow PATH order until the requested
# GNU role is actually admitted, including directories containing spaces.
search_role()
(
    name=$1
    case "$name" in
        */*) candidate_path "$name"; exit $? ;;
        ''|*[[:space:]]*) exit 1 ;;
    esac
    remaining=${PATH-}
    [ -n "$remaining" ] || exit 1
    while :; do
        dir=${remaining%%:*}
        [ -n "$dir" ] || dir=.
        if candidate_path "$dir/$name"; then
            exit 0
        fi
        case "$remaining" in
            *:*) remaining=${remaining#*:} ;;
            *) exit 1 ;;
        esac
    done
)

select_tool()
{
    # The current launcher publishes this only after bootstrap validation.
    # Never fall back to an older seed when a managed installation is selected.
    if [ -n "${WHP_LIBTOOL_PREFIX:-}" ]; then
        if [ -s "$WHP_LIBTOOL_PREFIX/.whp-libtool-bootstrap" ] &&
           [ -x "$WHP_LIBTOOL_PREFIX/bin/libtool" ] &&
           [ -x "$WHP_LIBTOOL_PREFIX/bin/libtoolize" ] &&
           candidate_path "$WHP_LIBTOOL_PREFIX/bin/$role"; then
            return 0
        fi
        printf 'error: managed GNU %s is unavailable: %s\n' "$role" "$WHP_LIBTOOL_PREFIX" >&2
        return 1
    fi
    case "$role" in
        libtool) requested=${WHP_LIBTOOL_SEED:-${LIBTOOL:-}} ;;
        libtoolize) requested=${WHP_LIBTOOLIZE_SEED:-${LIBTOOLIZE:-}} ;;
    esac
    if [ -n "$requested" ]; then
        search_role "$requested" || {
            printf 'error: requested GNU %s is unusable: %s\n' "$role" "$requested" >&2
            return 1
        }
        return 0
    fi
    if [ "$(uname -s 2>/dev/null || true)" = Darwin ]; then
        set -- "g$role" "$role"
    else
        set -- "$role" "g$role"
    fi
    for name do
        if search_role "$name"; then
            return 0
        fi
    done
    printf 'error: GNU %s is required (g%s on macOS)\n' "$role" "$role" >&2
    return 1
}

case "${1:-}" in
    ''|--print-seed) select_tool ;;
    --check)
        selected=$(select_tool) || exit 1
        printf 'WHP GNU %s seed: %s\n' "$role" "$selected" ;;
    *)
        selected=$(select_tool) || exit 1
        exec "$selected" "$@" ;;
esac
