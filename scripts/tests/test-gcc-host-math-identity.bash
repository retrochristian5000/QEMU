#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
root=$(CDPATH= cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
script=${1:-"$root/scripts/bootstrap-powerpc-toolchain.bash"}
# Use the real cache-key and cleanup functions, not a duplicate policy.
eval "$(sed -n '/^gcc_host_math_cache_matches()/,/^prepare_target_tool_layout()/p' "$script" | sed '$d')"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
gcc_math_kind=fork
gcc_math_identity='mpfr=pin1; mpc=pin2'
binutils_config_identity=binutils-old
TOOLCHAIN_DIR="$tmp/install"
gcc_src="$tmp/gcc"
gcc_build="$tmp/build"
mkdir -p "$gcc_src" "$gcc_build"
hash_cmd=(sha256sum)
if ! command -v "${hash_cmd[0]}" >/dev/null; then hash_cmd=(shasum -a 256); fi
for f in configure Makefile.in config.sub; do printf '%s\n' "$f" > "$gcc_src/$f"; done
for lib in gmp mpfr mpc; do
    mkdir "$gcc_src/$lib"
    printf '%s\n' "$lib" > "$gcc_src/$lib/configure"
    chmod +x "$gcc_src/$lib/configure"
    mkdir "$gcc_build/$lib"
    echo mock > "$gcc_build/$lib/Makefile"
    echo mock > "$gcc_build/$lib/config.status"
done
whp_gcc_math_generated_digest() { "${hash_cmd[@]}" "$1/configure"; }
MAKE_CMD=make
gcc_configure_args=("$gcc_src/configure" --target=i386-none-elf)
common_host_env=('CC=clang' 'CXX=clang++' 'CFLAGS=-arch arm64e')
target_tool_env=('AS_FOR_TARGET=/stage/bin/i386-none-elf-as')
expected_marker='BOOTSTRAP_SCHEMA=20
GCC_SOURCE_REVISION=gcc-old
BINUTILS_SOURCE_REVISION=binutils-old
HOST_TRIPLET=arm64e-apple-darwin
HOST_CC_IDENTITY=compiler-old
SDK_SETTINGS_IDENTITY=sdk-old'
unset CONFIG_SITE || true
old=$(gcc_host_math_build_identity)
gcc_host_math_identity="$old"
gcc_make_args=(MAKEINFO=true)
TOOLCHAIN_TARGET=i386-none-elf
staged_toolchain="$tmp/staged"
binutils_tools=(as ld)
mkdir -p "$staged_toolchain/bin"
for tool in "${binutils_tools[@]}"; do echo "$tool" > "$staged_toolchain/bin/$TOOLCHAIN_TARGET-$tool"; done
old_gcc=$(gcc_incremental_identity)
printf '%s\n' "$old" > "$gcc_build/.whp-gcc-host-math"
mkdir "$gcc_build/gcc"
touch "$gcc_build/gcc/rebuild-me"
# Neither a target assembler update nor a GCC-only source update requires
# rebuilding unchanged host math objects.
binutils_config_identity=binutils-new
expected_marker=${expected_marker/binutils-old/binutils-new}
expected_marker=${expected_marker/gcc-old/gcc-new}
new=$(gcc_host_math_build_identity)
[[ "$new" == "$old" ]] || { echo 'target Binutils invalidated host math' >&2; exit 1; }
# Full compiler configuration must still observe the target Binutils change.
[[ "$(gcc_incremental_identity)" != "$old_gcc" ]]
gcc_host_math_cache_matches "$gcc_build" "$new"
gcc_clean_except_host_math "$gcc_build"
for lib in gmp mpfr mpc; do [[ -f "$gcc_build/$lib/Makefile" ]]; done
[[ ! -e "$gcc_build/gcc" ]]
# Compiler, SDK, ABI, flags, sources and configuration remain binding.
base_marker=$expected_marker
for change in 'compiler-old:compiler-new' 'sdk-old:sdk-new' 'arm64e-apple-darwin:aarch64-apple-darwin'; do
    expected_marker=${base_marker/${change%%:*}/${change#*:}}
    [[ "$(gcc_host_math_build_identity)" != "$new" ]]
done
expected_marker=$base_marker
common_host_env+=('CXXFLAGS=-O0')
[[ "$(gcc_host_math_build_identity)" != "$new" ]]
unset 'common_host_env[3]'
gcc_math_identity='mpfr=pin3; mpc=pin2'
[[ "$(gcc_host_math_build_identity)" != "$new" ]]
gcc_math_identity='mpfr=pin1; mpc=pin2'
printf update >> "$gcc_src/mpfr/configure"
[[ "$(gcc_host_math_build_identity)" != "$new" ]]
echo 'Host math survives target Binutils refresh, invalidates on host ABI/compiler/SDK/flags/math changes'
