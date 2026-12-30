#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Native ACPICA ASL compiler/disassembler seed.
set -eu

marker=whp-qemu-iasl-seed-adapter
if [ "${1:-}" = --whp-iasl-adapter-probe ]; then
    printf '%s\n' "$marker"
    exit 0
fi

resolve_iasl()
(
    case "$1" in
        */*) candidate=$1 ;;
        ''|*[[:space:]]*) exit 1 ;;
        *) candidate=$(command -v "$1" 2>/dev/null) || exit 1 ;;
    esac
    [ -f "$candidate" ] && [ -x "$candidate" ] || exit 1
    case "$candidate" in
        /*) ;;
        */*) candidate=$(CDPATH= cd -P -- "${candidate%/*}" && pwd -P)/${candidate##*/} || exit 1 ;;
        *) exit 1 ;;
    esac
    probe=$("$candidate" --whp-iasl-adapter-probe 2>/dev/null || true)
    [ "$probe" != "$marker" ] || exit 1
    version=$(LC_ALL=C "$candidate" -v 2>&1) || exit 1
    case "$version" in
        *'ASL+ Optimizing Compiler version '*|*'ASL+ Optimizing Compiler/Disassembler version '*|*'ASL Optimizing Compiler version '*) ;;
        *) exit 1 ;;
    esac
    printf '%s\n' "$candidate"
)

select_iasl()
{
    for name in WHP_IASL_SEED IASL; do
        case "$name" in
            WHP_IASL_SEED) value=${WHP_IASL_SEED:-} ;;
            IASL) value=${IASL:-} ;;
        esac
        [ -n "$value" ] || continue
        if selected=$(resolve_iasl "$value"); then
            printf '%s\n' "$selected"
            return 0
        fi
        printf 'error: %s must select a usable ACPICA iASL: %s\n' "$name" "$value" >&2
        return 1
    done

    if [ "$(uname -s 2>/dev/null || true)" = Darwin ]; then
        case "${WHP_MACOS_DEPENDENCY_PROVIDER:-auto}" in
            macports|system) ;;
            *)
                seed_dir=$(CDPATH= cd -P -- "$(dirname -- "$0")" && pwd -P) || return 1
                if value=$(/bin/sh "$seed_dir/brew.sh" --formula-bin acpica iasl 2>/dev/null); then
                    if selected=$(resolve_iasl "$value"); then
                        printf '%s\n' "$selected"
                        return 0
                    fi
                fi
                ;;
        esac
    fi

    for value in iasl /usr/bin/iasl; do
        if selected=$(resolve_iasl "$value"); then
            printf '%s\n' "$selected"
            return 0
        fi
    done
    printf '%s\n' 'error: no usable ACPICA iASL; set WHP_IASL_SEED to an installed executable' >&2
    return 1
}

case "${1:-}" in
    --print-seed|--print-iasl) select_iasl ;;
    --check)
        selected=$(select_iasl) || exit 1
        printf 'WHP iASL seed: %s\n' "$selected" ;;
    *)
        selected=$(select_iasl) || exit 1
        exec "$selected" "$@" ;;
esac
