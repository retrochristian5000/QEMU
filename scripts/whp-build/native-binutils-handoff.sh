# SPDX-License-Identifier: GPL-2.0-or-later
# Publish the admitted managed archive pair only to build-machine consumers.
# The independent root pair remains available to build Binutils itself.
whp_native_binutils_promote()
{
    if [ "${WHP_NATIVE_BINUTILS_ADMITTED:-0}" = 1 ]; then
        [ -n "${WHP_NATIVE_BINUTILS_PREFIX:-}" ] &&
        [ "$AR_FOR_BUILD" = "$WHP_NATIVE_BINUTILS_PREFIX/bin/ar" ] &&
        [ "$RANLIB_FOR_BUILD" = "$WHP_NATIVE_BINUTILS_PREFIX/bin/ranlib" ] &&
        [ -x "$AR_FOR_BUILD" ] && [ -x "$RANLIB_FOR_BUILD" ] || {
            printf '%s\n' 'error: admitted native Binutils pair changed during bootstrap' >&2
            return 1
        }
        return 0
    fi
    if [ "${WHP_ARCHIVE_ROOT_AUTOMATIC:-0}" != 1 ] ||
       [ "${AR_FOR_BUILD:-}" != "${WHP_ARCHIVE_ROOT_AR:-}" ] ||
       [ "${RANLIB_FOR_BUILD:-}" != "${WHP_ARCHIVE_ROOT_RANLIB:-}" ] ||
       [ -n "${WHP_AR_SEED:-}${WHP_RANLIB_SEED:-}${WHP_GNU_AR_SEED:-}${WHP_LLVM_AR_SEED:-}${WHP_LLVM_RANLIB_SEED:-}" ] ||
       { [ "${WHP_NATIVE_LLVM_ARCHIVE_PROVIDER:-auto}" != auto ] &&
         [ "$WHP_NATIVE_LLVM_ARCHIVE_PROVIDER" != native ]; }; then
        printf '%s\n' 'error: managed native Binutils conflicts with an explicit archive provider' >&2
        return 1
    fi
    [ -n "${WHP_ARCHIVE_ROOT_AR:-}" ] && [ -n "${WHP_ARCHIVE_ROOT_RANLIB:-}" ] || return 1
    # Only the early CPython path needs an independent Bash seed.
    whp_binutils_python=$1
    if [ "${WHP_BUILD_BASH_ADMITTED:-0}" = 1 ]; then
        whp_binutils_bash=${WHP_BUILD_BASH:-}
        [ -x "$whp_binutils_bash" ] || {
            printf '%s\n' 'error: selected Bash unavailable for native Binutils' >&2
            return 1
        }
    else
        whp_binutils_bash=$(/bin/sh "$SEEDS_DIR/bash.sh" --print-seed) || return 1
    fi
    whp_binutils_prefix=$(
        PYTHON="$whp_binutils_python" \
        AR_FOR_BUILD="$WHP_ARCHIVE_ROOT_AR" RANLIB_FOR_BUILD="$WHP_ARCHIVE_ROOT_RANLIB" \
        env -u BASH_ENV -u ENV -u POSIXLY_CORRECT -u SHELLOPTS -u BASHOPTS \
            "$whp_binutils_bash" --noprofile --norc \
            "$SOURCE_DIR/scripts/bootstrap-native-binutils.bash"
    ) || return 1
    case "$whp_binutils_prefix" in /*) ;; *) return 1 ;; esac
    case "$whp_binutils_prefix" in *'
'*) return 1 ;; esac
    if [ ! -x "$whp_binutils_prefix/bin/ar" ] ||
       [ ! -x "$whp_binutils_prefix/bin/ranlib" ]; then
        printf '%s\n' 'error: native Binutils producer returned an incomplete pair' >&2
        return 1
    fi
    WHP_NATIVE_BINUTILS_PREFIX=$whp_binutils_prefix
    AR_FOR_BUILD=$whp_binutils_prefix/bin/ar
    RANLIB_FOR_BUILD=$whp_binutils_prefix/bin/ranlib
    WHP_NATIVE_BINUTILS_ADMITTED=1
    WHP_NATIVE_BINUTILS_EARLY=1
    export AR_FOR_BUILD RANLIB_FOR_BUILD WHP_NATIVE_BINUTILS_PREFIX \
        WHP_NATIVE_BINUTILS_ADMITTED WHP_NATIVE_BINUTILS_EARLY
    printf 'QEMU managed native Binutils: ar=%s; ranlib=%s\n' "$AR_FOR_BUILD" "$RANLIB_FOR_BUILD" >&2
    unset whp_binutils_python whp_binutils_bash whp_binutils_prefix
}
