#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Pre-GNU-sed adapter for the WHP QEMU bootstrap graph.
#
# GNU sed's Git bootstrap itself requires sed. This adapter therefore has one
# deliberately small job: resolve a real host sed, verify the subset QEMU's
# bootstrap needs, reject recursion, and delegate arguments unchanged. Once
# the pinned GNU sed is installed, the build exports that binary directly and
# this adapter leaves the active path.

set -eu

WHP_SED_ADAPTER_MARKER=whp-qemu-sed-seed-adapter

if [ "${1:-}" = --whp-sed-adapter-probe ]; then
    printf '%s\n' "$WHP_SED_ADAPTER_MARKER"
    exit 0
fi

is_self()
{
    candidate=$1
    marker=$("$candidate" --whp-sed-adapter-probe 2>/dev/null || true)
    case "$marker" in
        "$WHP_SED_ADAPTER_MARKER"|whp-qemu-gnu-sed-seed-adapter) return 0 ;;
    esac
    return 1
}

semantic_probe()
{
    candidate=$1

    result=$(printf 'alpha\n' | "$candidate" -n 's/^alpha$/beta/p' 2>/dev/null || true)
    [ "$result" = beta ] || return 1

    result=$(printf 'A B/C\n' | "$candidate" 's,[^A-Za-z0-9_.-],-,g' 2>/dev/null || true)
    [ "$result" = A-B-C ] || return 1

    result=$(printf 'AR=/tmp/llvm-ar|LLVM\n' | \
        "$candidate" -n 's#^AR=\([^|]*\)|.*$#\1#p' 2>/dev/null || true)
    [ "$result" = /tmp/llvm-ar ] || return 1

    result=$(printf 'one\ntwo\n' | "$candidate" -n '1p' 2>/dev/null || true)
    [ "$result" = one ] || return 1
}

resolve_candidate()
{
    value=$1
    [ -n "$value" ] || return 1

    case "$value" in
        */*) candidate=$value ;;
        *[[:space:]]*) return 1 ;;
        *) candidate=$(command -v "$value" 2>/dev/null) || return 1 ;;
    esac
    # Export an executable path that remains valid after changing cwd.
    case "$candidate" in
        *'
'*|*"$(printf '\r')"*) return 1 ;;
        /*) ;;
        */*) candidate=$(CDPATH= cd -P -- "${candidate%/*}" && pwd -P)/${candidate##*/} || return 1 ;;
        *) return 1 ;;
    esac
    [ -f "$candidate" ] && [ -x "$candidate" ] || return 1

    is_self "$candidate" && return 3
    semantic_probe "$candidate" || return 1
    printf '%s\n' "$candidate"
}

select_seed()
{
    if [ -n "${WHP_SED_SEED:-}" ]; then
        if seed=$(resolve_candidate "$WHP_SED_SEED"); then
            printf '%s\n' "$seed"
            return 0
        else
            rc=$?
        fi
        if [ "$rc" -eq 3 ]; then
            printf '%s\n' \
                'error: WHP_SED_SEED points back to the QEMU sed adapter' >&2
        else
            printf 'error: WHP_SED_SEED is not a usable sed: %s\n' \
                "$WHP_SED_SEED" >&2
        fi
        return 1
    fi

    if [ -n "${SED:-}" ]; then
        if seed=$(resolve_candidate "$SED"); then
            printf '%s\n' "$seed"
            return 0
        else
            rc=$?
        fi
        # Some pre-bootstrap callers deliberately set SED to our adapter.
        # That indirection can discover an independent seed; an invalid
        # actual executable must not silently switch to system sed.
        if [ "$rc" -ne 3 ]; then
            printf 'error: SED is not a usable sed: %s\n' "$SED" >&2
            return 1
        fi
        case "$SED" in
            */*) adapter=$SED ;;
            *) adapter=$(command -v "$SED" 2>/dev/null || true) ;;
        esac
        if [ -z "$adapter" ] ||
           [ "$("$adapter" --whp-sed-adapter-probe 2>/dev/null || true)" != "$WHP_SED_ADAPTER_MARKER" ]; then
            printf 'error: SED points to a different seed adapter: %s\n' "$SED" >&2
            return 1
        fi
    fi

    # Generic bootstrap prefers native sed; GNU-only consumers use GNUsed.sh.
    for value in /usr/bin/sed /bin/sed sed gsed; do
        if seed=$(resolve_candidate "$value"); then
            printf '%s\n' "$seed"
            return 0
        fi
    done

    printf '%s\n' \
        'error: no usable host sed is available for the QEMU bootstrap seed' >&2
    return 1
}

select_active_sed()
{
    if [ -n "${SED:-}" ]; then
        if active=$(resolve_candidate "$SED"); then
            printf '%s\n' "$active"
            return 0
        else
            rc=$?
        fi
        # Preserve the supported generic adapter indirection without
        # accepting another adapter in place of an actual active executable.
        if [ "$rc" -ne 3 ] ||
           [ "$("$SED" --whp-sed-adapter-probe 2>/dev/null || true)" != "$WHP_SED_ADAPTER_MARKER" ]; then
            printf 'error: SED is not a usable active sed: %s\n' "$SED" >&2
            return 1
        fi
    fi
    select_seed
}

case "${1:-}" in
    --print-seed)
        seed=$(select_seed) || exit 1
        printf '%s\n' "$seed"
        exit 0
        ;;
    --print-sed)
        select_active_sed
        exit $?
        ;;
    --check)
        seed=$(select_seed) || exit 1
        printf 'WHP sed seed: %s\n' "$seed"
        exit 0
        ;;
esac

seed=$(select_active_sed) || exit 1

# Keep the normal hot path as an exec.  Only opt-in failure tracing keeps
# the adapter alive to report the actual argv handed to the seed sed.  This
# catches malformed generated substitutions without changing their semantics.
if [ "${WHP_SED_TRACE:-0}" = errors ]; then
    if "$seed" "$@"; then
        exit 0
    else
        rc=$?
        printf 'WHP sed seed failed (exit %s): %s\n' "$rc" "$seed" >&2
        index=0
        for arg do
            printf '  argv[%s]=<%s>\n' "$index" "$arg" >&2
            index=$((index + 1))
        done
        exit "$rc"
    fi
fi

exec "$seed" "$@"
