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
whp_gcc_math_select
[[ "$gcc_math_kind" == fork && "$mpc_revision" == "$pin" ]]
[[ "$gcc_math_identity" == "fork-mpc=$pin; bundled-gmp-mpfr" ]]
POWERPC_GCC_MATH_MODE=bundled
whp_gcc_math_select
[[ "$gcc_math_kind" == bundled && -z "$mpc_revision" ]]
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
printf 'MPC fork selection regression passed\n'
