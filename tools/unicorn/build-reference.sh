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
pin=8028ec436f2d9376525352dd38ed9ed6b9f6be10
dep="$build/unicorn"
if [ ! -e "$dep" ]; then
    git clone --depth 1 --branch 2.1.4 \
        https://github.com/unicorn-engine/unicorn.git "$dep"
fi
actual=$(git -C "$dep" rev-parse HEAD)
if [ "$actual" != "$pin" ] ||
   ! git -C "$dep" diff --quiet HEAD --; then
    echo "Unicorn: expected clean tracked files at $pin, got $actual" >&2
    exit 1
fi

# Upstream defaults to a universal Darwin build unless ARCHFLAGS is set.
# Use the native host architecture rather than building unused slices.
if [ "$(uname -s)" = Darwin ]; then
    case "$(uname -m)" in
        arm64|arm64e) arch=arm64 ;;
        x86_64) arch=x86_64 ;;
        *) echo "Unsupported Darwin host architecture" >&2; exit 1 ;;
    esac
    ARCHFLAGS="-arch $arch"
    export ARCHFLAGS
    set -- "-DCMAKE_OSX_ARCHITECTURES=$arch"
else
    set --
fi
"${CMAKE:-cmake}" -S "$src" -B "$build/obj" \
    -DUNICORN_SOURCE_DIR="$dep" -DCMAKE_BUILD_TYPE=Release "$@"
"${CMAKE:-cmake}" --build "$build/obj" --config Release \
    --target unicorn-reference --parallel "${JOBS:-2}"
"$build/obj/unicorn-reference"
