#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Select an installed GNU Autoconf/autom4te pair for native maintainer tools.
# This adapter never builds Autoconf or consumes a pending managed bootstrap.
set -eu

marker=whp-qemu-autom4te-seed-adapter
if [ "${1:-}" = --whp-autom4te-adapter-probe ]; then
    printf '%s\n' "$marker"
    exit 0
fi

resolve_seed()
(
    value=$1
    [ -n "$value" ] || exit 1
    case "$value" in
        *'
'*) exit 1 ;;
        */*) path=$value ;;
        # A bare command name must not include shell argument text.
        *[[:space:]]*) exit 1 ;;
        *) path=$(command -v "$value" 2>/dev/null) || exit 1 ;;
    esac
    [ -f "$path" ] && [ -x "$path" ] || exit 1
    case "$path" in
        /*) ;;
        */*) path=$(CDPATH= cd -P -- "${path%/*}" && pwd -P)/${path##*/} || exit 1 ;;
        *) exit 1 ;;
    esac
    identity=$("$path" --whp-autom4te-adapter-probe 2>/dev/null || true)
    # Reject both adapters, including symlinks to autoconf.sh, before
    # invoking --version or attempting a recursive pair selection.
    case "$identity" in
        "$marker"|whp-qemu-autoconf-seed-adapter|whp-qemu-autoreconf-seed-adapter) exit 1 ;;
    esac
    printf '%s\n' "$path"
)

gnu_autoconf_version()
(
    LC_ALL=C
    export LC_ALL
    banner=$("$1" --version 2>/dev/null) || exit 1
    first=${banner%%'
'*}
    case "$first" in
        *'(GNU Autoconf)'*) ;;
        *) exit 1 ;;
    esac
    version=${first##* }
    # Keep the exact pinned source identity for Autoconf/autom4te pairing.
    case "$version" in
        *.git-*)
            release=${version%.git-*}
            revision=${version##*.git-} ;;
        *.archive-*)
            release=${version%.archive-*}
            revision=${version##*.archive-} ;;
        *)
            release=$version
            revision= ;;
    esac
    if [ -n "$revision" ]; then
        [ "${#revision}" -eq 12 ] || exit 1
        case "$revision" in
            *[!0123456789abcdefABCDEF]*) exit 1 ;;
        esac
    elif [ "$release" != "$version" ]; then
        exit 1
    fi
    case "$release" in
        [0-9]*.[0-9]*) ;;
        *) exit 1 ;;
    esac
    case "$release" in
        *[!0-9.]*|*..*|*.) exit 1 ;;
    esac
    printf '%s\n' "$version"
)

select_pair()
(
    requested_autom4te=${WHP_AUTOM4TE_SEED:-${AUTOM4TE:-}}
    requested_autoconf=${WHP_AUTOCONF_SEED:-${AUTOCONF:-}}
    if [ -n "${WHP_AUTOCONF_PREFIX:-}" ]; then
        if [ ! -s "$WHP_AUTOCONF_PREFIX/.whp-autoconf-bootstrap" ]; then
            printf 'error: managed Autoconf marker missing: %s\n' "$WHP_AUTOCONF_PREFIX" >&2
            exit 1
        fi
        requested_autom4te="$WHP_AUTOCONF_PREFIX/bin/autom4te"
        requested_autoconf="$WHP_AUTOCONF_PREFIX/bin/autoconf"
    fi
    if [ -n "$requested_autom4te" ]; then
        autom4te=$(resolve_seed "$requested_autom4te") || {
            printf 'error: invalid explicit autom4te seed: %s\n' "$requested_autom4te" >&2
            exit 1
        }
    elif [ -n "$requested_autoconf" ]; then
        autoconf=$(resolve_seed "$requested_autoconf") || {
            printf 'error: invalid explicit Autoconf seed: %s\n' "$requested_autoconf" >&2
            exit 1
        }
        autom4te=$(resolve_seed "${autoconf%/*}/autom4te") || {
            printf 'error: no autom4te alongside selected Autoconf: %s\n' "$autoconf" >&2
            exit 1
        }
    else
        autom4te=$(resolve_seed autom4te) || {
            printf '%s\n' 'error: no usable autom4te seed on PATH' >&2
            exit 1
        }
    fi

    if [ -n "$requested_autoconf" ]; then
        autoconf=$(resolve_seed "$requested_autoconf") || {
            printf 'error: invalid explicit Autoconf seed: %s\n' "$requested_autoconf" >&2
            exit 1
        }
    elif [ -x "${autom4te%/*}/autoconf" ]; then
        autoconf=$(resolve_seed "${autom4te%/*}/autoconf") || exit 1
    else
        # A split installation is allowed only with an explicit partner.
        printf '%s\n' 'error: selected autom4te has no adjacent Autoconf; specify WHP_AUTOCONF_SEED for a split installation' >&2
        exit 1
    fi
    av=$(gnu_autoconf_version "$autom4te") || {
        printf 'error: autom4te is not GNU Autoconf: %s\n' "$autom4te" >&2
        exit 1
    }
    cv=$(gnu_autoconf_version "$autoconf") || {
        printf 'error: autoconf is not GNU Autoconf: %s\n' "$autoconf" >&2
        exit 1
    }
    [ "$av" = "$cv" ] || {
        printf 'error: Autoconf/autom4te release mismatch: %s != %s\n' "$cv" "$av" >&2
        exit 1
    }
    printf '%s\n%s\n' "$autom4te" "$autoconf"
)

select_autoreconf()
(
    requested=${WHP_AUTORECONF_SEED:-${AUTORECONF:-}}
    if [ -n "${WHP_AUTOCONF_PREFIX:-}" ]; then
        requested="$WHP_AUTOCONF_PREFIX/bin/autoreconf"
    elif [ -z "$requested" ]; then
        # No PATH fallback: the admitted Autoconf identifies its installation.
        requested="${autoconf%/*}/autoreconf"
    fi
    candidate=$(resolve_seed "$requested") || {
        printf 'error: no usable autoreconf in selected Autoconf suite: %s\n' "$requested" >&2
        exit 1
    }
    banner=$(LC_ALL=C "$candidate" --version 2>/dev/null) || exit 1
    case "${banner%%'
'*}" in
        'autoreconf (GNU Autoconf) '*) ;;
        *) printf 'error: selected executable is not GNU autoreconf: %s\n' "$candidate" >&2; exit 1 ;;
    esac
    av=$(gnu_autoconf_version "$autoconf") || exit 1
    rv=$(gnu_autoconf_version "$candidate") || exit 1
    [ "$av" = "$rv" ] || {
        printf 'error: Autoconf/autoreconf release mismatch: %s != %s\n' "$av" "$rv" >&2
        exit 1
    }
    printf '%s\n' "$candidate"
)

pair=$(select_pair) || exit 1
autom4te=${pair%%'
'*}
autoconf=${pair#*'
'}
case "${1:-}" in
    --print-pair) printf '%s\n' "$pair" ;;
    --print-seed|--print-autom4te) printf '%s\n' "$autom4te" ;;
    --print-autoconf) printf '%s\n' "$autoconf" ;;
    --print-autoreconf) select_autoreconf ;;
    --check-autoreconf)
        autoreconf=$(select_autoreconf) || exit 1
        printf 'WHP GNU autoreconf seed: %s\n' "$autoreconf" ;;
    --autoreconf)
        shift
        autoreconf=$(select_autoreconf) || exit 1
        AUTOCONF=$autoconf
        AUTOM4TE=$autom4te
        export AUTOCONF AUTOM4TE
        if [ -n "${WHP_AUTOCONF_PREFIX:-}" ]; then
            AUTOHEADER="$WHP_AUTOCONF_PREFIX/bin/autoheader"
            export AUTOHEADER
        fi
        exec "$autoreconf" "$@" ;;
    --check)
        printf 'WHP GNU autom4te seed: %s\nWHP GNU Autoconf seed: %s\n' "$autom4te" "$autoconf" ;;
    --autoconf)
        shift
        exec "$autoconf" "$@" ;;
    *)
        exec "$autom4te" "$@" ;;
esac
