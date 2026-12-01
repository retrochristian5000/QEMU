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
printf 'Python library input identity: passed\n'
