#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Resolve a native GNU Libtool generator without requiring Python.
set -eu

whp_libtoolize_candidate()
{
    case "$1" in
        */*) candidate=$1 ;;
        *) candidate=$(command -v "$1") || return 1 ;;
    esac
    case "$candidate" in
        /*) ;;
        *) candidate="$PWD/$candidate" ;;
    esac
    [ -f "$candidate" ] && [ -x "$candidate" ] || return 1
    version=$(unset _lt_pkgdatadir LIBTOOLIZE_OPTIONS; "$candidate" --version 2>/dev/null) || return 1
    case "$version" in
        *'GNU libtool'*) printf '%s\n' "$candidate" ;;
        *) return 1 ;;
    esac
}

requested=${WHP_LIBTOOLIZE_SEED:-${LIBTOOLIZE:-}}
if [ -n "$requested" ]; then
    whp_libtoolize_candidate "$requested" || {
        printf 'error: requested GNU libtoolize is unusable: %s\n' "$requested" >&2
        exit 1
    }
    exit 0
fi
if [ "$(uname -s)" = Darwin ]; then
    set -- glibtoolize libtoolize
else
    set -- libtoolize glibtoolize
fi
for name do
    if whp_libtoolize_candidate "$name"; then
        exit 0
    fi
done
printf '%s\n' 'error: GNU libtoolize is required (glibtoolize on macOS)' >&2
exit 1
