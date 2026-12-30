#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Admit one native archive/indexer pair before any compiled bootstrap starts.
# Export absolute executable names, never a PATH rediscovery or target AR.
whp_archive_session_begin()
{
    # PGO/source-refresh re-entry may inherit the last managed pair.
    # Restore the independent root before trying to build Binutils again;
    # a new explicit caller override remains authoritative.
    if [ "${WHP_NATIVE_BINUTILS_ADMITTED:-0}" = 1 ] &&
       [ -n "${WHP_NATIVE_BINUTILS_PREFIX:-}" ] &&
       [ "${AR_FOR_BUILD:-}" = "$WHP_NATIVE_BINUTILS_PREFIX/bin/ar" ] &&
       [ "${RANLIB_FOR_BUILD:-}" = "$WHP_NATIVE_BINUTILS_PREFIX/bin/ranlib" ]; then
        AR_FOR_BUILD=${WHP_ARCHIVE_ROOT_AR:-}
        RANLIB_FOR_BUILD=${WHP_ARCHIVE_ROOT_RANLIB:-}
        export AR_FOR_BUILD RANLIB_FOR_BUILD
    fi
    unset WHP_NATIVE_BINUTILS_ADMITTED WHP_NATIVE_BINUTILS_PREFIX WHP_NATIVE_BINUTILS_EARLY
    whp_archive_auto=0
    if [ -z "${WHP_AR_SEED:-}${WHP_RANLIB_SEED:-}" ] &&
       { [ -z "${AR_FOR_BUILD:-}${RANLIB_FOR_BUILD:-}" ] ||
         { [ "${WHP_ARCHIVE_ROOT_AUTOMATIC:-0}" = 1 ] &&
           [ "${AR_FOR_BUILD:-}" = "${WHP_ARCHIVE_ROOT_AR:-}" ] &&
           [ "${RANLIB_FOR_BUILD:-}" = "${WHP_ARCHIVE_ROOT_RANLIB:-}" ]; }; }; then
        whp_archive_auto=1
    fi

    whp_root_ar=$(/bin/sh "$SEEDS_DIR/ar.sh" --print-seed) || return 1
    whp_root_ranlib=$(WHP_AR_SEED="$whp_root_ar" \
        /bin/sh "$SEEDS_DIR/ranlib.sh" --print-seed) || return 1
    case "$whp_root_ar:$whp_root_ranlib" in
        *'
'*) printf '%s\n' 'error: archive seed contains a newline' >&2; return 1 ;;
    esac
    case "$whp_root_ar" in /*) ;; *) return 1 ;; esac
    case "$whp_root_ranlib" in /*) ;; *) return 1 ;; esac
    [ "$whp_root_ar" != "$whp_root_ranlib" ] || return 1

    # Freeze explicit aliases too: a later PATH prepend must not resolve an
    # originally requested bare name to a different provider.
    if [ -n "${WHP_AR_SEED:-}" ]; then
        WHP_AR_SEED=$whp_root_ar
        export WHP_AR_SEED
    fi
    if [ -n "${WHP_RANLIB_SEED:-}" ]; then
        WHP_RANLIB_SEED=$whp_root_ranlib
        export WHP_RANLIB_SEED
    fi
    AR_FOR_BUILD=$whp_root_ar
    RANLIB_FOR_BUILD=$whp_root_ranlib
    WHP_ARCHIVE_ROOT_AR=$whp_root_ar
    WHP_ARCHIVE_ROOT_RANLIB=$whp_root_ranlib
    WHP_ARCHIVE_ROOT_AUTOMATIC=$whp_archive_auto
    export AR_FOR_BUILD RANLIB_FOR_BUILD WHP_ARCHIVE_ROOT_AR \
        WHP_ARCHIVE_ROOT_RANLIB WHP_ARCHIVE_ROOT_AUTOMATIC
    printf 'QEMU native archive seed: ar=%s; ranlib=%s\n' \
        "$AR_FOR_BUILD" "$RANLIB_FOR_BUILD" >&2
    unset whp_root_ar whp_root_ranlib whp_archive_auto
}
