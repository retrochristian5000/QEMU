#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
source "$root/scripts/whp-build/gcc-host-math.bash"
SOURCE_DIR=$(mktemp -d)
trap 'rm -rf "$SOURCE_DIR"' EXIT
git -C "$SOURCE_DIR" init -q
git -C "$SOURCE_DIR" -c user.name=Test -c user.email=test@example.invalid \
    commit -q --allow-empty -m initial
gcc_source_mode=fork
unset POWERPC_GCC_MATH_MODE POWERPC_GCC_MATH_PREFIX
if whp_gcc_math_select; then
    printf 'missing MPC pin accepted\n' >&2
    exit 1
fi
pin=d5ef182c460907d5b67e801a5e9c40f051a179d1
git -C "$SOURCE_DIR" update-index --add --cacheinfo "160000,$pin,toolchains/mpc"
git -C "$SOURCE_DIR" -c user.name=Test -c user.email=test@example.invalid \
    commit -q -m 'pin MPC'
if whp_gcc_math_select; then
    printf 'missing MPFR pin accepted\n' >&2
    exit 1
fi
mpfr_pin=445b79acaf0ca77aa52ac1c1c3ebef73f9f82264
git -C "$SOURCE_DIR" update-index --add --cacheinfo "160000,$mpfr_pin,toolchains/mpfr"
git -C "$SOURCE_DIR" -c user.name=Test -c user.email=test@example.invalid \
    commit -q -m 'pin MPFR'
whp_gcc_math_select
[[ "$gcc_math_kind" == fork && "$mpc_revision" == "$pin" ]]
[[ "$mpfr_revision" == "$mpfr_pin" ]]
[[ "$gcc_math_identity" == "fork-mpfr=$mpfr_pin; fork-mpc=$pin; bundled-gmp" ]]
# Moving MPFR alone must invalidate the math identity.
old_identity="$gcc_math_identity"
git -C "$SOURCE_DIR" update-index --cacheinfo "160000,$pin,toolchains/mpfr"
git -C "$SOURCE_DIR" -c user.name=Test -c user.email=test@example.invalid \
    commit -q -m 'change synthetic MPFR pin'
whp_gcc_math_select
[[ "$gcc_math_identity" != "$old_identity" && "$mpfr_revision" == "$pin" ]]
POWERPC_GCC_MATH_MODE=bundled
whp_gcc_math_select
[[ "$gcc_math_kind" == bundled && -z "$mpc_revision" && -z "$mpfr_revision" ]]
POWERPC_GCC_MATH_MODE=fork
POWERPC_GCC_MATH_PREFIX=/explicit
if whp_gcc_math_select; then
    printf 'conflicting MPC prefix accepted\n' >&2
    exit 1
fi
unset POWERPC_GCC_MATH_PREFIX
gcc_source_mode=release
if whp_gcc_math_select; then
    printf 'fork math accepted with release GCC\n' >&2
    exit 1
fi

# The same generation helper must preserve source/configure files and reject
# stale or incomplete inputs. Use small real Git exports with GNU generators.
if command -v autoconf >/dev/null && command -v autoreconf >/dev/null &&
   command -v automake >/dev/null && command -v aclocal >/dev/null &&
   command -v autom4te >/dev/null && command -v autoheader >/dev/null &&
   command -v m4 >/dev/null &&
   LIBTOOLIZE=$(command -v glibtoolize || command -v libtoolize); then
    if command -v shasum >/dev/null; then
        hash_cmd=(shasum -a 256)
    else
        hash_cmd=(sha256sum)
    fi
    AUTOCONF=$(command -v autoconf)
    AUTOM4TE=$(command -v autom4te)
    AUTORECONF=$(command -v autoreconf)
    AUTOHEADER=$(command -v autoheader)
    AUTOMAKE=$(command -v automake)
    ACLOCAL=$(command -v aclocal)
    M4=$(command -v m4)
    export AUTOCONF AUTOM4TE AUTORECONF AUTOHEADER AUTOMAKE ACLOCAL M4 LIBTOOLIZE
    unset LIBTOOL LIBTOOLIZE_OPTIONS _lt_pkgdatadir
    TOOLCHAIN_FORCE_REBUILD=0
    for library in mpfr mpc; do
        src="$SOURCE_DIR/$library-src"
        work="$SOURCE_DIR/$library-work"
        mkdir -p "$src/src" "$src/m4"
        aux=
        if [[ "$library" == mpfr ]]; then
            header=src/mpfr.h
            printf '#!/bin/sh\nexec "$AUTORECONF" -i\n' > "$src/autogen.sh"
        else
            header=src/mpc.h.in
            aux='AC_CONFIG_AUX_DIR([build-aux])'
        fi
        printf 'AC_INIT([mathfixture],[1])\n%s\nAC_CONFIG_MACRO_DIRS([m4])\nAM_INIT_AUTOMAKE([foreign])\nAC_PROG_CC\nLT_INIT([win32-dll])\nAC_CONFIG_FILES([Makefile])\nAC_OUTPUT\n' "$aux" > "$src/configure.ac"
        printf 'noinst_LTLIBRARIES = libfixture.la\nlibfixture_la_SOURCES = fixture.c\n' > "$src/Makefile.am"
        printf 'int fixture(void) { return 0; }\n' > "$src/fixture.c"
        printf '/* fixture header */\n' > "$src/$header"
        git -C "$src" init -q
        git -C "$src" add .
        git -C "$src" -c user.name=Test -c user.email=test@example.invalid commit -qm initial
        revision=$(git -C "$src" rev-parse HEAD)
        identity="fixture-$revision"
        whp_gcc_math_generate "$work" "$src" "$revision" "$library" "$header" "$identity"
        cp -p "$work/configure" "$SOURCE_DIR/configure-before"
        whp_gcc_math_generate "$work" "$src" "$revision" "$library" "$header" "$identity" |
            grep -F 'configuration inputs unchanged'
        cmp "$SOURCE_DIR/configure-before" "$work/configure"
        [[ ! "$work/configure" -nt "$SOURCE_DIR/configure-before" &&
           ! "$work/configure" -ot "$SOURCE_DIR/configure-before" ]]
        rm "$work/m4/ltoptions.m4"
        whp_gcc_math_generate "$work" "$src" "$revision" "$library" "$header" "$identity"
        [[ -s "$work/m4/ltoptions.m4" ]]
        whp_gcc_math_generate "$work" "$src" "$revision" "$library" "$header" "$identity-changed"
        grep -Fxq "$identity-changed" "$work/.whp-math-generation"
        # Cache digest ignores autom4te.cache, but force must remove it.
        mkdir -p "$work/autom4te.cache"
        touch "$work/autom4te.cache/force-sentinel"
        TOOLCHAIN_FORCE_REBUILD=1 whp_gcc_math_generate "$work" "$src" "$revision" "$library" "$header" "$identity-changed"
        [[ ! -e "$work/autom4te.cache/force-sentinel" ]]
    done
fi

printf 'MPFR/MPC fork selection and generation regression passed\n'
