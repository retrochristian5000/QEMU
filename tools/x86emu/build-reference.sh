#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

if [ "$#" -ne 1 ]; then
    echo "usage: $0 BUILD_DIRECTORY" >&2
    exit 2
fi
src=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
mkdir -p "$1"
build=$(CDPATH= cd -- "$1" && pwd)
pin=ce81129c57fdfbf690bebc210a8db97d926cc5e7
dep="$build/libx86emu"
if [ ! -e "$dep" ]; then
    git clone --no-checkout https://github.com/wfeldt/libx86emu.git "$dep"
    git -C "$dep" checkout --detach "$pin"
fi
actual=$(git -C "$dep" rev-parse HEAD)
if [ "$actual" != "$pin" ] ||
   ! git -C "$dep" diff --quiet HEAD --; then
    echo "libx86emu: expected clean tracked files at $pin, got $actual" >&2
    exit 1
fi

# The upstream shared-library Makefile uses ELF sonames and Linux ldd.
# Compile the explicit source list directly into the separate host tool.
"${CC:-cc}" -std=gnu11 -O2 -I"$dep/include" \
    "$src/reference.c" "$dep/api.c" "$dep/decode.c" "$dep/mem.c" \
    "$dep/ops.c" "$dep/ops2.c" "$dep/prim_ops.c" \
    -o "$build/x86emu-reference"
"$build/x86emu-reference"
