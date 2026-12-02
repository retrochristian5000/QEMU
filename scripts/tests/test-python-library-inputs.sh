#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
# Load only the function, not the executable bootstrap.
eval "$(sed -n '/^python_library_inputs()$/,/^}$/p' "$root/scripts/bootstrap-python.sh")"
unset LIBSQLITE3_CFLAGS LIBSQLITE3_LIBS PKG_CONFIG CPATH
baseline=$(python_library_inputs)
LIBSQLITE3_CFLAGS=
changed=$(python_library_inputs)
[ "$baseline" != "$changed" ]
LIBSQLITE3_CFLAGS='-I/host/sqlite include'
LIBSQLITE3_LIBS='-L/host/sqlite -lsqlite3'
changed=$(python_library_inputs)
printf '%s\n' "$changed" | grep -Fx 'LIBSQLITE3_CFLAGS=-I/host/sqlite include'
printf '%s\n' "$changed" | grep -Fx 'LIBSQLITE3_CFLAGS_PRESENT=set'
printf '%s\n' "$changed" | grep -Fx 'LIBSQLITE3_LIBS=-L/host/sqlite -lsqlite3'
PKG_CONFIG=/opt/host/pkgconf
CPATH=/opt/host/include
next=$(python_library_inputs)
[ "$next" != "$changed" ]
printf '%s\n' "$next" | grep -Fx 'PKG_CONFIG=/opt/host/pkgconf'
printf '%s\n' "$next" | grep -Fx 'CPATH=/opt/host/include'
[ "$(python_library_inputs)" = "$next" ]
CPP='/opt/native/clang -E'
CXX=/opt/native/clang++
GREP=/opt/native/grep
SED=/opt/native/sed
INSTALL=/opt/native/install
for key in CPP CXX GREP SED INSTALL; do
    eval 'expected=
printf 'Python library input identity: passed\n'
"$key"
    python_library_inputs | grep -Fx "$key=$expected"
done
printf 'Python library input identity: passed\n'

# Exercise admission without compiling Python or using a package manager.
eval "$(sed -n '/^python_configure_seeds()$/,/^}$/p' "$root/scripts/bootstrap-python.sh")"
fail() { printf '%s\n' "$*" >&2; exit 1; }
fixture=$(mktemp -d)
trap 'rm -rf "$fixture"' 0
SEEDS_DIR=$fixture
for seed in sed grep install cpp cxx pkg-config; do
    cat > "$fixture/$seed.sh" <<'EOF'
#!/bin/sh
case "${0##*/}" in
    cpp.sh) printf '%s\n' "$WHP_CPP_SEED" ;;
    cxx.sh) [ "${NO_CXX:-0}" = 0 ] || exit 1
        printf '%s\n' /native/c++ ;;
    pkg-config.sh)
        [ "${NO_PKG_CONFIG:-0}" = 0 ] || exit 1
        case "$1" in
            --print-seed) printf '%s\n' "${PKG_CONFIG_FOR_BUILD:-/native/pkgconf}" ;;
            --check) [ "$WHP_PKG_CONFIG_SEED" = "${PKG_CONFIG_FOR_BUILD:-/native/pkgconf}" ] ;;
            *) exit 1 ;;
        esac ;;
    *) printf '/native/%s\n' "${0##*/}" ;;
esac
EOF
done
bootstrap_cc=/native/cc
python_darwin_arch=native
unset WHP_PKG_CONFIG_SEED WHP_CXX_SEED CXX_FOR_BUILD
PKG_CONFIG=/target/pkgconf
PKG_CONFIG_FOR_BUILD=/native/pkgconf
PKG_CONFIG_PATH=/target/metadata
PKG_CONFIG_PATH_FOR_BUILD=
PKG_CONFIG_LIBDIR_FOR_BUILD=/native/lib/pkgconfig
PKG_CONFIG_SYSROOT_DIR_FOR_BUILD=
export PKG_CONFIG_FOR_BUILD
python_configure_seeds
[ "$CPP" = '/native/cc -E' ]
[ "$CXX" = /native/c++ ]
[ "$GREP" = /native/grep.sh ]
[ "$SED" = /native/sed.sh ]
[ "$INSTALL" = /native/install.sh ]
[ "$PKG_CONFIG" = /native/pkgconf ]
[ -z "$PKG_CONFIG_PATH" ]
[ "$PKG_CONFIG_LIBDIR" = /native/lib/pkgconfig ]
[ -z "$PKG_CONFIG_SYSROOT_DIR" ]
[ "$python_pkg_config_mode" = check ]
python_darwin_arch=arm64e
python_configure_seeds
[ "$CPP" = '/native/cc -E -arch arm64e' ]
NO_PKG_CONFIG=1
NO_CXX=1
export NO_PKG_CONFIG NO_CXX
if (python_configure_seeds); then
    printf '%s\n' 'invalid explicit pkg-config unexpectedly accepted' >&2
    exit 1
fi
unset PKG_CONFIG PKG_CONFIG_FOR_BUILD
python_configure_seeds
[ "$python_pkg_config_mode" = no ]
[ "${PKG_CONFIG+x}" != x ]
[ "${CXX+x}" != x ]
printf '%s\n' 'Python configure seed admission: passed'
