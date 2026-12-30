#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu

if [ "$#" -ne 1 ]; then
    echo "usage: $0 BUILD_DIRECTORY" >&2
    exit 2
fi

src=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
mkdir -p "$1"
build=$(CDPATH= cd -- "$1" && pwd)
tag=v2026.08.23
xed_pin=0bcb6237345c5066726dcc08b3d87928df3b5b26
mbuild_pin=1b437e409221a2b5703b4d8896baa20d43e4ba1a

checkout()
{
    name=$1
    pin=$2
    if [ ! -e "$build/$name" ]; then
        git clone --depth 1 --branch "$tag" \
            "https://github.com/intelxed/$name.git" "$build/$name"
    fi
    actual=$(git -C "$build/$name" rev-parse HEAD)
    if [ "$actual" != "$pin" ]; then
        echo "$name: expected $pin, found $actual" >&2
        exit 1
    fi
    if ! git -C "$build/$name" diff --quiet HEAD --; then
        echo "$name: tracked files modified; refusing to build" >&2
        exit 1
    fi
}

if [ -z "${XED_KIT:-}" ]; then
    checkout mbuild "$mbuild_pin"
    checkout xed "$xed_pin"
    XED_KIT="$build/kit"
    (cd "$build/xed" && "${PYTHON:-python3}" mfile.py \
        -j "${JOBS:-2}" --install-dir="$XED_KIT" install)
fi

"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -O2 \
    -I"$XED_KIT/include/xed" "$src/xed-observer.c" \
    "$XED_KIT/lib/libxed.a" -o "$build/xed-observer"

"$build/xed-observer" --selftest
