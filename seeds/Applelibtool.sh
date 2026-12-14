#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Native Apple cctools libtool, not the GNU driver or LLVM replacement.
set -eu

case "${1:-}" in
    --whp-apple-libtool-adapter-probe|--whp-libtool-adapter-probe|--whp-libtoolize-adapter-probe)
        printf '%s\n' whp-qemu-apple-libtool-seed-adapter
        exit 0 ;;
esac

if [ "$(uname -s 2>/dev/null || true)" != Darwin ]; then
    case "${1:-}" in
        --check) printf '%s\n' 'WHP Apple libtool seed: not applicable (non-macOS)'; exit 0 ;;
    esac
    printf '%s\n' 'error: Apple libtool seed is macOS-only' >&2
    exit 1
fi

resolve()
(
    requested=$1
    case "$requested" in
        */*) candidate=$requested ;;
        ''|*[[:space:]]*) exit 1 ;;
        *) candidate=$(command -v "$requested" 2>/dev/null) || exit 1 ;;
    esac
    case "$candidate" in
        /*) ;;
        */*) candidate=$(CDPATH= cd -P -- "${candidate%/*}" && pwd -P)/${candidate##*/} || exit 1 ;;
        *) exit 1 ;;
    esac
    case "$candidate" in *'
'*|*"$(printf '\r')"*) exit 1 ;; esac
    [ -f "$candidate" ] && [ -x "$candidate" ] || exit 1
    identity=$("$candidate" --whp-apple-libtool-adapter-probe 2>/dev/null || true)
    case "$identity" in whp-qemu-apple-libtool-seed-adapter) exit 1 ;; esac
    identity=$("$candidate" --whp-libtool-adapter-probe 2>/dev/null || true)
    case "$identity" in whp-qemu-*-seed-adapter) exit 1 ;; esac
    # cctools -V may print its version followed by usage and return nonzero.
    banner=$(LC_ALL=C "$candidate" -V 2>&1 || true)
    first=${banner%%'
'*}
    case "$first" in
        *'Apple'*'cctools-'[0-9]*) ;;
        *) exit 1 ;;
    esac
    case "$first" in *'GNU libtool'*|*'LLVM'*) exit 1 ;; esac
    printf '%s\n' "$candidate"
)

select_seed()
{
    requested=${WHP_APPLE_LIBTOOL_SEED:-${APPLE_LIBTOOL:-}}
    if [ -n "$requested" ]; then
        resolve "$requested" || {
            printf 'error: requested Apple cctools libtool is unusable: %s\n' "$requested" >&2
            return 1
        }
        return 0
    fi
    # Reuse the validated developer/SDK dispatcher, never GNU LIBTOOL or PATH.
    entry=$0
    case "$entry" in */*) ;; *) entry=$(command -v "$entry") || return 1 ;; esac
    depth=0
    while [ -L "$entry" ]; do
        depth=$((depth + 1))
        [ "$depth" -le 16 ] || return 1
        link=$(readlink "$entry") || return 1
        case "$link" in /*) entry=$link ;; *) entry=${entry%/*}/$link ;; esac
    done
    seed_dir=$(CDPATH= cd -P -- "${entry%/*}" && pwd -P) || return 1
    xcrun=$(/bin/sh "$seed_dir/xcrun.sh" --print-seed) || return 1
    sdk=${SDKROOT:-macosx}
    candidate=$("$xcrun" --sdk "$sdk" --find libtool) || return 1
    case "$candidate" in /*) ;; *) return 1 ;; esac
    resolve "$candidate" || {
        printf 'error: xcrun did not resolve Apple cctools libtool: %s\n' "$candidate" >&2
        return 1
    }
}

case "${1:-}" in
    --print-seed|--print-apple-libtool) select_seed ;;
    --check)
        selected=$(select_seed) || exit 1
        printf 'WHP Apple libtool seed: %s\n' "$selected" ;;
    *)
        selected=$(select_seed) || exit 1
        exec "$selected" "$@" ;;
esac
