#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Exercise the provider policy without downloading or compiling a dependency.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
. "$root/scripts/whp-build/python-libffi.sh"
fail() { printf '%s\n' "$*" >&2; exit 1; }
build_mode=posix
unset WHP_BOOTSTRAP_PYTHON_LIBFFI WHP_PYTHON_LIBFFI_PREFIX LIBFFI_CFLAGS LIBFFI_LIBS
whp_python_libffi_prepare
[ -z "$python_libffi_identity" ]
[ "${LIBFFI_LIBS+x}" != x ]
if (WHP_BOOTSTRAP_PYTHON_LIBFFI=invalid; whp_python_libffi_prepare); then
    exit 1
fi
if (build_mode=pcbuild; WHP_BOOTSTRAP_PYTHON_LIBFFI=1; whp_python_libffi_prepare); then
    exit 1
fi
if (WHP_PYTHON_LIBFFI_PREFIX=/missing; LIBFFI_CFLAGS=-Iother; whp_python_libffi_prepare); then
    exit 1
fi
if (WHP_BOOTSTRAP_PYTHON_LIBFFI=1; WHP_PYTHON_LIBFFI_PREFIX=/missing; whp_python_libffi_prepare); then
    exit 1
fi
fixture=$(mktemp -d)
trap 'rm -rf -- "$fixture"' 0
mkdir "$fixture/include" "$fixture/lib"
printf 'header\n' > "$fixture/include/ffi.h"
printf 'target\n' > "$fixture/include/ffitarget.h"
printf 'archive\n' > "$fixture/lib/libffi.a"
bootstrap_git=$(command -v git)
whp_python_libffi_probe() { [ -r "$LIBFFI_LIBS" ]; }
WHP_PYTHON_LIBFFI_PREFIX=$fixture
whp_python_libffi_prepare
[ "$LIBFFI_CFLAGS" = "-I$libffi_prefix/include" ]
[ "$LIBFFI_LIBS" = "$libffi_prefix/lib/libffi.a" ]
old_identity=$python_libffi_identity
printf 'changed archive\n' >> "$LIBFFI_LIBS"
whp_python_libffi_flags "$fixture"
[ "$old_identity" != "$python_libffi_identity" ]
printf '%s\n' 'Python libffi provider policy: passed'
