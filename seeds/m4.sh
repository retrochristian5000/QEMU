#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Generic M4 seed: portable macros only; GNU-only consumers use gnum4.sh.
set -eu

marker=whp-qemu-m4-seed-adapter
if [ "${1:-}" = --whp-m4-adapter-probe ] ||
   [ "${1:-}" = --whp-gnum4-adapter-probe ]; then
    printf '%s\n' "$marker"
    exit 0
fi

m4_resolve()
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
        /*) ;;
        */*) candidate=$(CDPATH= cd -P -- "${candidate%/*}" && pwd -P)/${candidate##*/} || exit 1 ;;
        *) exit 1 ;;
    esac
    identity=$("$candidate" --whp-m4-adapter-probe 2>/dev/null || true)
    case "$identity" in
        whp-qemu-m4-seed-adapter|whp-qemu-gnum4-seed-adapter) exit 1 ;;
    esac
    # No GNU options or builtins: check quotation, scope, arguments and
    # diversion ordering using the portable M4 language.
    result=$("$candidate" 2>/dev/null <<'WHP_M4_CORE'
changequote([,])dnl
define([WHP_M4_SEED_PROBE],[ready])dnl
WHP_M4_SEED_PROBE
pushdef([WHP_M4_SEED_PROBE],[inner])dnl
WHP_M4_SEED_PROBE
popdef([WHP_M4_SEED_PROBE])dnl
WHP_M4_SEED_PROBE
ifelse([a],[a],[match],[bad])
define([WHP_ARGS],[$#:$1:$2])dnl
WHP_ARGS([a,b],[c])
divert(1)dnl
deferred
divert(0)dnl
undivert(1)dnl
WHP_M4_CORE
    ) || exit 1
    expected='ready
inner
ready
match
2:a,b:c
deferred'
    [ "$result" = "$expected" ] || exit 1
    printf '%s\n' "$candidate"
)

m4_select()
{
    for variable in WHP_M4_SEED M4; do
        case "$variable" in
            WHP_M4_SEED) requested=${WHP_M4_SEED:-} ;;
            M4) requested=${M4:-} ;;
        esac
        [ -n "$requested" ] || continue
        if selected=$(m4_resolve "$requested"); then
            printf '%s\n' "$selected"
            return 0
        fi
        printf 'error: %s does not select a working generic M4: %s\n' \
            "$variable" "$requested" >&2
        return 1
    done
    for candidate in m4 gm4 gnum4; do
        if selected=$(m4_resolve "$candidate"); then
            printf '%s\n' "$selected"
            return 0
        fi
    done
    printf '%s\n' 'error: no working generic M4 is available' >&2
    return 1
}

case "${1:-}" in
    --print-seed|--print-m4) m4_select ;;
    --check)
        selected=$(m4_select) || exit 1
        printf 'WHP generic M4 seed: %s\n' "$selected" ;;
    *)
        selected=$(m4_select) || exit 1
        exec "$selected" "$@" ;;
esac
