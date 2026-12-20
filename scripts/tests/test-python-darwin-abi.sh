#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# The bundled Python's Darwin ABI admission must require pointer
# authentication for arm64e, not only the __arm64e__ macro.
set -eu
ROOT=$(CDPATH= cd -P -- "$(dirname -- "$0")/../.." && pwd -P)
. "$ROOT/scripts/whp-build/python-darwin-abi.sh"

nl='
'
arm64="#define __aarch64__ 1${nl}#define __ARM_FEATURE_PAUTH 1"
# Clang 18 for arm64e: the arch macro without the ptrauth ABI.
arm64e_no_pac="#define __aarch64__ 1${nl}#define __arm64e__ 1${nl}#define __ARM_FEATURE_PAUTH 1"
arm64e="$arm64e_no_pac${nl}#define __PTRAUTH__ 1"

expect()
{
    want=$1 arch=$2 macros=$3 message=$4
    if got=$(whp_python_check_darwin_abi "$arch" "$macros"); then
        status=ok
    else
        status=fail
    fi
    if [ "$status" != "$want" ] || [ "$got" != "$message" ]; then
        printf 'error: %s with %s gave %s "%s", expected %s "%s"\n' \
            "$arch" "$5" "$status" "$got" "$want" "$message" >&2
        exit 1
    fi
}

expect ok arm64e "$arm64e" '' 'arm64e+ptrauth'
expect ok arm64 "$arm64" '' 'arm64'
expect fail arm64e "$arm64e_no_pac" \
    'compiler targets arm64e without pointer authentication' 'arm64e only'
expect fail arm64 "$arm64e" 'compiler selected arm64e instead of arm64' 'arm64e'
expect fail arm64e "$arm64" 'compiler did not select arm64e' 'arm64'
expect fail arm64e '#define __x86_64__ 1' 'compiler did not select arm64e' 'x86_64'
printf '%s\n' 'WHP Python Darwin ABI admission: verified'
