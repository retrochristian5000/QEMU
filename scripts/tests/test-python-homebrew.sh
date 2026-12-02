#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
root=$(CDPATH= cd -P -- "$(dirname "$0")/../.." && pwd)
. "$root/scripts/whp-build/python-homebrew.sh"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0
fail() { printf '%s\n' "$*" >&2; exit 1; }
SEEDS_DIR=$root/seeds
host_kernel=Darwin
host_arch=arm64
python_darwin_arch=native
bootstrap_cc=$(command -v cc)
unset WHP_PYTHON_HOMEBREW_MPDEC SDKROOT WHP_BREW_SEED WHP_HOMEBREW_BREW HOMEBREW_PREFIX WHP_MACOS_DEPENDENCY_PROVIDER MACOS_ALLOW_MIXED_HOMEBREW
unset LIBMPDEC_CFLAGS LIBMPDEC_LIBS WHP_PKG_CONFIG_SEED PKG_CONFIG_FOR_BUILD PKG_CONFIG
unset PKG_CONFIG_PATH_FOR_BUILD PKG_CONFIG_LIBDIR_FOR_BUILD PKG_CONFIG_SYSROOT_DIR_FOR_BUILD PKG_CONFIG_PATH PKG_CONFIG_LIBDIR PKG_CONFIG_SYSROOT_DIR
prefix=$tmp/brew
keg=$prefix/Cellar/mpdecimal/4.0.1
mkdir -p "$keg/include" "$keg/lib" "$prefix/opt" "$prefix/bin" "$prefix/lib/pkgconfig" "$prefix/share/pkgconfig"
ln -s ../Cellar/mpdecimal/4.0.1 "$prefix/opt/mpdecimal"
cat > "$keg/include/mpdecimal.h" <<'C'
#define MPD_VERSION_HEX 0x04000100
typedef struct { int n; } mpd_t;
mpd_t *mpd_qnew(void);
void mpd_del(mpd_t *);
const char *mpd_version(void);
C
cat > "$tmp/provider.c" <<'C'
#include <mpdecimal.h>
static mpd_t n;
mpd_t *mpd_qnew(void) { return &n; }
void mpd_del(mpd_t *d) { (void)d; }
const char *mpd_version(void) { return "4.0.1"; }
C
"$bootstrap_cc" -I"$keg/include" -c "$tmp/provider.c" -o "$tmp/provider.o"
ar crs "$keg/lib/libmpdec.a" "$tmp/provider.o"
cat > "$prefix/bin/brew" <<'BREW'
#!/bin/sh
[ "${HOMEBREW_NO_AUTO_UPDATE:-}" = 1 ] || exit 91
[ "${HOMEBREW_NO_ANALYTICS:-}" = 1 ] || exit 92
case "${1:-}" in
    --whp-brew-adapter-probe) exit 2 ;;
    --version) printf '%s\n' 'Homebrew 5.2.0' ;;
    --prefix)
        if [ "$#" = 1 ]; then printf '%s\n' "$TEST_PREFIX";
        elif [ "$*" = '--prefix --installed mpdecimal' ]; then printf '%s\n' "$TEST_FORMULA";
        else exit 1; fi ;;
    *) exit 99 ;;
esac
BREW
chmod +x "$prefix/bin/brew"
ln -s "$(command -v pkg-config)" "$prefix/bin/pkg-config"
export TEST_PREFIX=$prefix TEST_FORMULA=$prefix/opt/mpdecimal WHP_BREW_SEED=$prefix/bin/brew
(
    whp_python_homebrew_prepare
    [ "$PKG_CONFIG_FOR_BUILD" = "$prefix/bin/pkg-config" ]
    [ "$PKG_CONFIG_PATH_FOR_BUILD" = "$prefix/lib/pkgconfig:$prefix/share/pkgconfig" ]
    [ "${LIBMPDEC_CFLAGS+x}${LIBMPDEC_LIBS+x}" = '' ]
)
export WHP_PYTHON_HOMEBREW_MPDEC=1
(
    whp_python_homebrew_prepare
    [ "$LIBMPDEC_CFLAGS" = "-I$keg/include" ]
    [ "$LIBMPDEC_LIBS" = "$keg/lib/libmpdec.a -lm" ]
)
(
    export PKG_CONFIG_PATH_FOR_BUILD= LIBMPDEC_CFLAGS= LIBMPDEC_LIBS=
    whp_python_homebrew_prepare
    [ -z "$PKG_CONFIG_PATH_FOR_BUILD" ] && [ -z "$LIBMPDEC_LIBS" ]
    [ "${PKG_CONFIG_FOR_BUILD+x}" != x ]
)
(
    export LIBMPDEC_CFLAGS=-I/custom LIBMPDEC_LIBS=/custom/lib.a PKG_CONFIG_FOR_BUILD=/custom/pkgconf
    whp_python_homebrew_prepare
    [ "$LIBMPDEC_CFLAGS" = -I/custom ] && [ "$LIBMPDEC_LIBS" = /custom/lib.a ]
    [ "$PKG_CONFIG_FOR_BUILD" = /custom/pkgconf ]
)
(
    export TEST_FORMULA=$tmp
    whp_python_homebrew_prepare
    [ "${LIBMPDEC_LIBS+x}" != x ]
)
(
    bootstrap_cc=/bin/false
    whp_python_homebrew_prepare
    [ "${LIBMPDEC_LIBS+x}" != x ]
)
(
    export WHP_MACOS_DEPENDENCY_PROVIDER=system WHP_BREW_SEED=/missing
    whp_python_homebrew_prepare
    [ "${PKG_CONFIG_FOR_BUILD+x}" != x ]
)
(
    host_kernel=Linux
    export WHP_BREW_SEED=/missing
    whp_python_homebrew_prepare
    [ "${LIBMPDEC_LIBS+x}" != x ]
)
if (export WHP_BREW_SEED=/missing; whp_python_homebrew_prepare); then exit 1; fi
if (export TEST_PREFIX=/usr/local; whp_python_homebrew_prepare); then exit 1; fi
if (export WHP_PYTHON_HOMEBREW_MPDEC=bad; whp_python_homebrew_prepare); then exit 1; fi
printf '%s\n' 'native Python Homebrew discovery: passed'
