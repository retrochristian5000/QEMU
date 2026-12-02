#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Independent legacy interpreter seed; never builds or installs Python 2.
set -eu
case "${1:-}" in
    --whp-python-adapter-probe)
        printf '%s\n' whp-qemu-python-seed-adapter; exit 0 ;;
    --whp-python2-adapter-probe)
        printf '%s\n' whp-qemu-python2-seed-adapter; exit 0 ;;
esac

python2_resolve()
(
    requested=$1
    [ -n "$requested" ] || exit 1
    case "$requested" in
        */*) candidate=$requested ;;
        *[[:space:]]*) exit 1 ;;
        *) candidate=$(command -v "$requested" 2>/dev/null) || exit 1 ;;
    esac
    [ -f "$candidate" ] && [ -x "$candidate" ] || exit 1
    case "$candidate" in
        /*) ;;
        */*) candidate=$(CDPATH= cd -P -- "${candidate%/*}" && pwd -P)/${candidate##*/} || exit 1 ;;
        *) exit 1 ;;
    esac
    identity=$("$candidate" --whp-python-adapter-probe 2>/dev/null || true)
    [ "$identity" != whp-qemu-python-seed-adapter ] || exit 1
    # Python 2 has no -I; -E and -S exclude Python environment and site hooks.
    result=$("$candidate" -E -S -c 'import sys; sys.stdout.write("whp-qemu-python2-ok"); sys.exit(sys.version_info[0] != 2)' 2>/dev/null) || exit 1
    [ "$result" = whp-qemu-python2-ok ] || exit 1
    printf '%s\n' "$candidate"
)

python2_select()
{
    for variable in PYTHON2 WHP_PYTHON2_SEED; do
        case "$variable" in
            PYTHON2) requested=${PYTHON2:-} ;;
            WHP_PYTHON2_SEED) requested=${WHP_PYTHON2_SEED:-} ;;
        esac
        [ -n "$requested" ] || continue
        if chosen=$(python2_resolve "$requested"); then
            printf '%s\n' "$chosen"
            return 0
        fi
        printf 'error: %s must select installed Python 2.x: %s\n' "$variable" "$requested" >&2
        return 1
    done
    # Do not use PYTHON or WHP_PYTHON_SEED: they belong to the Python 3 root.
    for requested in python2 python2.7 python; do
        if chosen=$(python2_resolve "$requested"); then
            printf '%s\n' "$chosen"
            return 0
        fi
    done
    case "${WHP_HOST_OS:-$(uname -s 2>/dev/null || true)}" in
        windows|MINGW*|MSYS*|CYGWIN*)
            if launcher=$(command -v py 2>/dev/null); then
                requested=$("$launcher" -2 -E -S -c 'import sys; sys.stdout.write(sys.executable.replace("\\", "/"))' 2>/dev/null || true)
                if chosen=$(python2_resolve "$requested"); then
                    printf '%s\n' "$chosen"
                    return 0
                fi
            fi ;;
    esac
    printf '%s\n' 'error: no installed Python 2.x; set PYTHON2 for legacy tools' >&2
    return 1
}

case "${1:-}" in
    --print-seed|--print-python|--print-python2) python2_select ;;
    --check)
        chosen=$(python2_select) || exit 1
        printf 'WHP Python 2 seed: %s (Python 2.x runtime verified)\n' "$chosen" ;;
    *)
        chosen=$(python2_select) || exit 1
        exec "$chosen" "$@" ;;
esac
