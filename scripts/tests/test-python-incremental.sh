#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
. "$root/scripts/whp-build/python-incremental.sh"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git -C "$tmp" init -q
git -C "$tmp" config user.email test@example.invalid
git -C "$tmp" config user.name test
mkdir -p "$tmp/Lib/example" "$tmp/Doc" "$tmp/Modules"
printf 'old\n' > "$tmp/Lib/example/sample.py"
printf 'old\n' > "$tmp/Doc/sample.rst"
printf 'old\n' > "$tmp/Modules/sample.c"
git -C "$tmp" add .
git -C "$tmp" commit -qm initial
old=$(git -C "$tmp" rev-parse HEAD)
[ -z "$(whp_python_incremental_sources git "$tmp" "$old" "$old")" ]
printf 'new\n' > "$tmp/Lib/example/sample.py"
printf 'new\n' > "$tmp/Doc/sample.rst"
git -C "$tmp" commit -qam python
new=$(git -C "$tmp" rev-parse HEAD)
[ "$(whp_python_incremental_sources git "$tmp" "$old" "$new")" = Lib/example/sample.py ]
if whp_python_incremental_sources git "$tmp" "$new" "$old"; then exit 1; fi
printf 'new\n' > "$tmp/Modules/sample.c"
git -C "$tmp" commit -qam native
native=$(git -C "$tmp" rev-parse HEAD)
if whp_python_incremental_sources git "$tmp" "$new" "$native"; then exit 1; fi
git -C "$tmp" rm -q Lib/example/sample.py
git -C "$tmp" commit -qm deletion
deleted=$(git -C "$tmp" rev-parse HEAD)
if whp_python_incremental_sources git "$tmp" "$native" "$deleted"; then exit 1; fi
# Exercise the real Make VPATH behavior, including restored old timestamps.
make_cmd=$(command -v gmake || command -v make)
mkdir -p "$tmp/source/Lib" "$tmp/build"
printf 'old' > "$tmp/source/Lib/sample.py"
printf 'VPATH := %s\nall: frozen\nfrozen: Lib/sample.py\n\tcat $< > $@\n' \
    "$tmp/source" > "$tmp/build/Makefile"
"$make_cmd" -s -C "$tmp/build"
printf 'new' > "$tmp/source/Lib/sample.py"
touch -t 200001010000 "$tmp/source/Lib/sample.py"
"$make_cmd" -s -C "$tmp/build" -W "$tmp/source/Lib/sample.py"
[ "$(cat "$tmp/build/frozen")" = new ]
printf 'Python incremental source policy and Make VPATH: passed\n'
