#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Optional native Apple Mach-O linker; not GNU ld, LLD or a cross-linker.
set -eu

case "${1:-}" in
    --whp-apple-ld-adapter-probe)
        printf '%s\n' whp-qemu-apple-ld-seed-adapter
        exit 0 ;;
    --whp-ld-adapter-probe)
        # The generic seed must not recursively admit this adapter.
        printf '%s\n' whp-qemu-ld-seed-adapter
        exit 0 ;;
esac

if [ "$(uname -s)" != Darwin ]; then
    case "${1:-}" in
        --check)
            printf '%s\n' 'WHP Apple linker seed: not applicable (non-macOS)'
            exit 0 ;;
    esac
    printf '%s\n' 'error: Appleld.sh requires a native macOS host' >&2
    exit 1
fi

entry=$0
case "$entry" in */*) ;; *) entry=$(command -v "$entry") || exit 1 ;; esac
depth=0
while [ -L "$entry" ]; do
    depth=$((depth + 1))
    [ "$depth" -le 16 ] || {
        printf '%s\n' 'error: Apple linker seed symlink loop' >&2
        exit 1
    }
    link=$(readlink "$entry") || exit 1
    case "$link" in
        /*) entry=$link ;;
        *) entry=${entry%/*}/$link ;;
    esac
done
root=$(CDPATH= cd -P -- "${entry%/*}/.." && pwd -P) || exit 1
. "$root/scripts/whp-build/macos-developer-tools.sh"

apple_ld_identity()
(
    candidate=$1
    [ -f "$candidate" ] && [ -x "$candidate" ] || exit 1
    marker=$("$candidate" --whp-ld-adapter-probe 2>/dev/null || true)
    [ "$marker" != whp-qemu-ld-seed-adapter ] || exit 1
    banner=$(LC_ALL=C "$candidate" -v 2>&1) || exit 1
    first=${banner%%'
'*}
    # Apple ld and ld-classic use different whitespace and may append
    # build metadata. Parse the first two fields without pathname expansion.
    set -f
    IFS=' 	'
    set -- $first
    [ "$#" -ge 2 ] || exit 1
    case "$1:$2" in
        '@(#)PROGRAM:ld:PROJECT:ld-'[0-9]*|\
        '@(#)PROGRAM:ld:PROJECT:ld64-'[0-9]*|\
        '@(#)PROGRAM:ld-classic:PROJECT:ld64-'[0-9]*)
            version=${2#PROJECT:ld-}
            version=${version#PROJECT:ld64-} ;;
        *) exit 1 ;;
    esac
    case "$version" in
        *[!0-9.]*|.*|*.|*..*) exit 1 ;;
    esac
    printf '%s\n' "$first"
)

validate_apple_candidate()
(
    candidate=$1
    if ! identity=$(apple_ld_identity "$candidate"); then
        printf 'error: selected linker is not an Apple Mach-O linker: %s\n' "$candidate" >&2
        exit 1
    fi
    if [ "$probe" = yes ]; then
        # Reuse the generic seed's native object/link check. Never admit an
        # unrelated LD_FOR_BUILD or turn the optional seed into target LD.
        if validated=$(WHP_LD_SEED="$candidate" LD_FOR_BUILD= \
            /bin/sh "$root/seeds/ld.sh" --print-ld); then
            [ "$validated" = "$candidate" ] || {
                printf 'error: Apple linker failed native relocatable link probe: %s\n' "$candidate" >&2
                exit 1
            }
        else
            status=$?
            printf 'error: Apple linker failed native relocatable link probe: %s\n' "$candidate" >&2
            exit "$status"
        fi
    fi
    if [ "${report:-no}" = yes ]; then
        printf 'WHP Apple linker seed: %s (%s)\n' "$candidate" "$identity"
    else
        printf '%s\n' "$candidate"
    fi
)

select_apple_ld()
(
    if [ -n "${WHP_APPLE_LD_SEED:-}" ]; then
        candidate=$WHP_APPLE_LD_SEED
        case "$candidate" in
            */*) ;;
            *[[:space:]]*) exit 1 ;;
            *) candidate=$(command -v "$candidate" 2>/dev/null) || exit 1 ;;
        esac
        case "$candidate" in
            /*) ;;
            */*) candidate=$(CDPATH= cd -P -- "${candidate%/*}" && pwd -P)/${candidate##*/} || exit 1 ;;
            *) exit 1 ;;
        esac
        validate_apple_candidate "$candidate"
        exit $?
    fi
    whp_apple_developer_root >/dev/null || exit 1
    if [ -n "${SDKROOT:-}" ]; then
        whp_apple_select_sdk >/dev/null || exit 1
    fi
    for name in ld ld-classic ld64; do
        if [ "$name" = ld ]; then
            candidate=$(whp_apple_find_tool ld system) || continue
        else
            candidate=$(whp_apple_find_tool "$name" developer 2>/dev/null) || continue
        fi
        if validate_apple_candidate "$candidate"; then
            exit 0
        else
            status=$?
            [ "$status" -lt 129 ] || exit "$status"
        fi
        printf 'warning: trying another Apple linker after %s\n' "$candidate" >&2
    done
    exit 1
)

report=no
case "${1:-}" in
    --print-seed|--print-ld)
        probe=yes
        select_apple_ld ;;
    --check)
        probe=yes
        report=yes
        select_apple_ld ;;
    *)
        # Keep identity validation, but do not compile a new smoke object on
        # each link. Forward the caller's arguments unchanged.
        probe=no
        selected=$(select_apple_ld) || exit 1
        exec "$selected" "$@" ;;
esac
