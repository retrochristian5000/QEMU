#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Native Flex 2.x for GNU toolchain lexer generation.
set -eu

marker=whp-qemu-flex-seed-adapter
if [ "${1:-}" = --whp-flex-adapter-probe ]; then
    printf '%s\n' "$marker"
    exit 0
fi

resolve_flex()
(
    value=$1
    [ -n "$value" ] || exit 1
    # LEX is a command-valued Autotools variable, not an argv array.
    case "$value" in *[[:space:]]*) exit 1 ;; esac
    case "$value" in
        */*) candidate=$value ;;
        *) candidate=$(command -v "$value" 2>/dev/null) || exit 1 ;;
    esac
    [ -f "$candidate" ] && [ -x "$candidate" ] || exit 1
    case "$candidate" in
        /*) ;;
        */*) candidate=$(CDPATH= cd -P -- "${candidate%/*}" && pwd -P)/${candidate##*/} || exit 1 ;;
        *) exit 1 ;;
    esac
    case "$candidate" in *[[:space:]]*) exit 1 ;; esac
    probe=$("$candidate" --whp-flex-adapter-probe 2>/dev/null || true)
    [ "$probe" != "$marker" ] || exit 1
    version=$(LC_ALL=C "$candidate" --version 2>/dev/null) || exit 1
    first=${version%%'
'*}
    case "$first" in
        'flex 2.'[0-9]*) printf '%s\n' "$candidate" ;;
        *) exit 1 ;;
    esac
)

select_flex()
{
    for name in WHP_FLEX_SEED FLEX WHP_LEX_SEED LEX; do
        case "$name" in
            WHP_FLEX_SEED) value=${WHP_FLEX_SEED:-} ;;
            FLEX) value=${FLEX:-} ;;
            WHP_LEX_SEED) value=${WHP_LEX_SEED:-} ;;
            LEX) value=${LEX:-} ;;
        esac
        [ -n "$value" ] || continue
        if selected=$(resolve_flex "$value"); then
            printf '%s\n' "$selected"
            return 0
        fi
        printf 'error: %s must select Flex 2.x: %s\n' "$name" "$value" >&2
        return 1
    done

    if [ "$(uname -s 2>/dev/null || true)" = Darwin ]; then
        case "${WHP_MACOS_DEPENDENCY_PROVIDER:-auto}" in
            macports|system) ;;
            *)
                seed_dir=$(CDPATH= cd -P -- "$(dirname -- "$0")" && pwd -P) || return 1
                if value=$(/bin/sh "$seed_dir/brew.sh" --formula-bin flex flex 2>/dev/null); then
                    if selected=$(resolve_flex "$value"); then
                        printf '%s\n' "$selected"
                        return 0
                    fi
                fi
                ;;
        esac
    fi

    for value in flex /usr/bin/flex; do
        if selected=$(resolve_flex "$value"); then
            printf '%s\n' "$selected"
            return 0
        fi
    done
    printf '%s\n' 'error: no usable Flex 2.x for the WHP lexer seed' >&2
    return 1
}

case "${1:-}" in
    --print-seed|--print-flex|--print-lex) select_flex ;;
    --check)
        selected=$(select_flex) || exit 1
        printf 'WHP Flex seed: %s\n' "$selected" ;;
    *)
        selected=$(select_flex) || exit 1
        exec "$selected" "$@" ;;
esac
