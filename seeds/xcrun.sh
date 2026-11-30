#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# macOS-only root xcrun seed. Never require Apple tools on other platforms.
# Admission shares developer-root checks but invokes the resolved dispatcher directly.
set -eu

marker=whp-qemu-xcrun-seed-adapter
if [ "${1:-}" = --whp-xcrun-adapter-probe ]; then
    printf '%s\n' "$marker"
    exit 0
fi

if [ "$(uname -s 2>/dev/null || true)" != Darwin ]; then
    case "${1:-}" in
        --check) printf '%s\n' 'WHP xcrun seed: not applicable (non-macOS)'; exit 0 ;;
    esac
    printf '%s\n' 'error: xcrun is a macOS-only root tool' >&2
    exit 1
fi

resolve()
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
    identity=$("$candidate" --whp-xcrun-adapter-probe 2>/dev/null || true)
    [ "$identity" != "$marker" ] || exit 1
    printf '%s\n' "$candidate"
)

probe()
(
    candidate=$1
    # Resolve the adapter location even when called through a symlink.
    entry=$0
    case "$entry" in */*) ;; *) entry=$(command -v "$entry") || exit 1 ;; esac
    depth=0
    while [ -L "$entry" ]; do
        depth=$((depth + 1))
        [ "$depth" -le 16 ] || exit 1
        link=$(readlink "$entry") || exit 1
        case "$link" in /*) entry=$link ;; *) entry=${entry%/*}/$link ;; esac
    done
    root=$(CDPATH= cd -P -- "$(dirname -- "$entry")/.." && pwd -P) || exit 1
    . "$root/scripts/whp-build/macos-developer-tools.sh"
    DEVELOPER_DIR=$(whp_apple_developer_root) || exit 1
    export DEVELOPER_DIR

    requested=macosx
    if [ -n "${SDKROOT:-}" ]; then
        whp_apple_check_sdkroot "$SDKROOT" || exit 1
        requested=$(CDPATH= cd -P -- "$SDKROOT" && pwd -P) || exit 1
    fi
    # Fresh admission only; ordinary dispatch retains xcrun's caching.
    sdk=$("$candidate" --no-cache --sdk "$requested" --show-sdk-path) || exit 1
    case "$sdk" in /*) ;; *) exit 1 ;; esac
    whp_apple_check_sdkroot "$sdk" || exit 1
    sdk=$(CDPATH= cd -P -- "$sdk" && pwd -P) || exit 1
    if [ "$requested" != macosx ] && [ "$sdk" != "$requested" ]; then
        printf 'error: xcrun did not honor selected SDK: %s\n' "$requested" >&2
        exit 1
    fi
    clang=$("$candidate" --no-cache --sdk "$sdk" --find clang) || exit 1
    case "$clang" in /*) ;; *) exit 1 ;; esac
    [ -f "$clang" ] && [ -x "$clang" ] || exit 1
    whp_apple_require_macos_platform "$clang" || exit 1
    whp_apple_require_under_root "${clang%/*}" "clang tool" || exit 1
    # A file symlink must not escape the selected developer installation.
    depth=0
    while [ -L "$clang" ]; do
        depth=$((depth + 1))
        [ "$depth" -le 16 ] || exit 1
        link=$(readlink "$clang") || exit 1
        case "$link" in /*) clang=$link ;; *) clang=${clang%/*}/$link ;; esac
    done
    [ -f "$clang" ] && [ -x "$clang" ] || exit 1
    clang_dir=$(CDPATH= cd -P -- "${clang%/*}" && pwd -P) || exit 1
    whp_apple_require_under_root "$clang_dir" "clang tool" || exit 1
    whp_apple_require_macos_platform "$clang_dir/${clang##*/}" || exit 1
)

select_seed()
{
    if [ -n "${WHP_XCRUN_SEED:-}" ]; then
        candidate=$(resolve "$WHP_XCRUN_SEED") || {
            printf 'error: invalid WHP_XCRUN_SEED: %s\n' "$WHP_XCRUN_SEED" >&2
            return 1
        }
        if [ "${probe:-yes}" = yes ]; then
            probe "$candidate" || {
                printf 'error: WHP_XCRUN_SEED cannot resolve macOS SDK and clang: %s\n' "$candidate" >&2
                return 1
            }
        fi
        printf '%s\n' "$candidate"
        return 0
    fi
    # macOS provides the native developer-tool dispatcher at /usr/bin.
    # PATH fallback is only for an unavailable dispatcher, not a broken SDK.
    for value in /usr/bin/xcrun xcrun; do
        candidate=$(resolve "$value") || continue
        if [ "${probe:-yes}" = yes ] && ! probe "$candidate"; then
            printf 'error: xcrun cannot resolve selected macOS SDK and clang: %s\n' "$candidate" >&2
            return 1
        fi
        printf '%s\n' "$candidate"
        return 0
    done
    printf '%s\n' 'error: no xcrun resolved the selected macOS SDK and clang' >&2
    return 1
}

case "${1:-}" in
    --print-seed|--print-xcrun) probe=yes; select_seed ;;
    --check)
        probe=yes
        selected=$(select_seed) || exit 1
        printf 'WHP macOS xcrun seed: %s\n' "$selected"
        ;;
    *)
        # Discovery validates once; individual xcrun calls do not repeat probes.
        probe=no
        selected=$(select_seed) || exit 1
        exec "$selected" "$@"
        ;;
esac
