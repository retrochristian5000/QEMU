#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
SOURCE_DIR="$(cd -- "$SCRIPT_DIR/.." && pwd)"
target="${I386_GNU_TOOLCHAIN_TARGET:-i386-none-elf}"
case "$target" in
    i[3456]86-none-elf) ;;
    *) printf 'error: I386_GNU_TOOLCHAIN_TARGET must be i386, i486, i586 or i686 with -none-elf\n' >&2; exit 1 ;;
esac
prefix="${I386_GNU_TOOLCHAIN_DIR:-$SOURCE_DIR/build/toolchains/gnu-$target}"
case "$prefix" in
    /*) ;;
    *) printf 'error: I386_GNU_TOOLCHAIN_DIR must be absolute\n' >&2; exit 1 ;;
esac
# Reuse the established GNU build engine and its host SDK, math-library,
# staged-install and pinned-source checks. These legacy variable names
# are private to the child process, not the PowerPC build configuration.
export POWERPC_TOOLCHAIN_TARGET="$target"
export POWERPC_TOOLCHAIN_DIR="$prefix"
export POWERPC_TOOLCHAIN_SOURCE_MODE=fork
export POWERPC_TOOLCHAIN_FORCE_REBUILD="${I386_TOOLCHAIN_FORCE_REBUILD:-0}"
export POWERPC_TOOLCHAIN_BUILD="${I386_GNU_TOOLCHAIN_BUILD:-}"
export POWERPC_TOOLCHAIN_HOST="${I386_GNU_TOOLCHAIN_HOST:-}"
export SCCACHE_BYPASS=1 SCCACHE_NO_CACHE=1 SCCACHE_DIRECT=false
unset SCCACHE_RECACHE
exec bash "$SCRIPT_DIR/bootstrap-powerpc-toolchain.bash" "$@"
