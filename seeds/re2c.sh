#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Native re2c, using Ninja's minimum numeric version contract.
set -eu
marker=whp-qemu-re2c-seed-adapter
if [ "${1:-}" = --whp-re2c-adapter-probe ]; then
    printf '%s\n' "$marker"
    exit 0
fi

resolve_re2c()
(
    case "$1" in
        */*) candidate=$1 ;;
        *) candidate=$(command -v "$1" 2>/dev/null) || exit 1 ;;
    esac
    [ -f "$candidate" ] && [ -x "$candidate" ] || exit 1
    case "$candidate" in
        /*) ;;
        */*) candidate=$(CDPATH= cd -P -- "${candidate%/*}" && pwd -P)/${candidate##*/} || exit 1 ;;
        *) exit 1 ;;
    esac
    probe=$("$candidate" --whp-re2c-adapter-probe 2>/dev/null || true)
    [ "$probe" != "$marker" ] || exit 1
    version=$(LC_ALL=C "$candidate" -V 2>/dev/null) || exit 1
    case "$version" in ''|*[!0-9]*) exit 1 ;; esac
    [ "$version" -ge 1503 ] 2>/dev/null || exit 1
    printf '%s\n' "$candidate"
)

select_re2c()
{
    for name in WHP_RE2C_SEED RE2C; do
        case "$name" in
            WHP_RE2C_SEED) value=${WHP_RE2C_SEED:-} ;;
            RE2C)
                # Explicit empty RE2C disables optional regeneration.
                if [ "${RE2C+x}" = x ] && [ -z "$RE2C" ]; then
                    [ "$1" = optional ] && return 0
                    printf '%s\n' 'error: RE2C regeneration is disabled' >&2
                    return 1
                fi
                value=${RE2C:-} ;;
        esac
        [ -n "$value" ] || continue
        if selected=$(resolve_re2c "$value"); then
            printf '%s\n' "$selected"
            return 0
        fi
        printf 'error: %s must select re2c >= 0.15.3: %s\n' "$name" "$value" >&2
        return 1
    done
    if [ "$(uname -s 2>/dev/null || true)" = Darwin ]; then
        case "${WHP_MACOS_DEPENDENCY_PROVIDER:-auto}" in
            macports|system) ;;
            *)
                seed_dir=$(CDPATH= cd -P -- "$(dirname -- "$0")" && pwd -P) || return 1
                if value=$(/bin/sh "$seed_dir/brew.sh" --formula-bin re2c re2c 2>/dev/null); then
                    if selected=$(resolve_re2c "$value"); then
                        printf '%s\n' "$selected"
                        return 0
                    fi
                fi ;;
        esac
    fi
    if selected=$(resolve_re2c re2c); then
        printf '%s\n' "$selected"
        return 0
    fi
    [ "$1" = optional ] && return 0
    printf '%s\n' 'error: no usable re2c >= 0.15.3 for the WHP seed' >&2
    return 1
}

case "${1:-}" in
    --print-optional) select_re2c optional ;;
    --print-seed|--print-re2c) select_re2c required ;;
    --check)
        selected=$(select_re2c required) || exit 1
        printf 'WHP re2c seed: %s\n' "$selected" ;;
    *)
        selected=$(select_re2c required) || exit 1
        exec "$selected" "$@" ;;
esac
