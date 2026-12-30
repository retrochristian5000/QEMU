#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
SOURCE_DIR="$ROOT"
PREPARE_SOURCES="$ROOT/scripts/whp-build/prepare-sources.bash"
CONFIGURE_OPENBIOS="$ROOT/scripts/whp-build/configure-openbios.bash"
CLANG_ORCHESTRATOR="$ROOT/scripts/bootstrap-powerpc-clang.bash"
CLANG_BOOTSTRAP="$ROOT/scripts/bootstrap-powerpc-clang-base.bash"
CLANG_CORE="$ROOT/scripts/bootstrap-powerpc-clang-core.bash"
LLVM_SOURCE_CACHE="$ROOT/scripts/bootstrap-powerpc-llvm-source-cache.bash"
REAL_BASH="$(command -v bash)"
tmpdir="$(mktemp -d)"
trap 'rm -rf "$tmpdir"' EXIT

git_log="$tmpdir/git.log"
bash_log="$tmpdir/bash.log"
bash_shim="$tmpdir/whp-build-bash"

git()
{
    printf '%s\n' "$*" >> "$git_log"
}
whp_git_submodule_prepare()
{
    # Later arguments select the Git command and access mode.
    printf 'prepare %s %s\n' "$1" "$2" >> "$git_log"
}


cat > "$bash_shim" <<EOF
#!/usr/bin/env bash
printf 'compiler=%s command=%s target=%s prefix=%s\\n' \
    "\${POWERPC_TOOLCHAIN_COMPILER:-unset}" "\$*" \
    "\${POWERPC_TOOLCHAIN_TARGET:-unset}" "\${POWERPC_TOOLCHAIN_DIR:-unset}" >> "$bash_log"
EOF
chmod +x "$bash_shim"

source "$PREPARE_SOURCES"

BUILD_OPENBIOS=1
BUILD_DIR="$tmpdir/build"
MACOS_VERIFY_TOOLCHAIN=0
QEMU_HOST_LTO=0
OPENBIOS_CROSS_COMPILE=""
OPENBIOS_FORCE_RECONFIGURE=0
BOOTSTRAP_POWERPC_TOOLCHAIN=1
POWERPC_TOOLCHAIN_FORCE_REBUILD=0
POWERPC_TOOLCHAIN_SOURCE_MODE=fork
POWERPC_TOOLCHAIN_DIR="$tmpdir/toolchain"
CC_FOR_BUILD=cc
CXX_FOR_BUILD=c++
STRIP_FOR_BUILD=strip
PKG_CONFIG_FOR_BUILD=pkg-config
MAKE_CMD=make
JOBS=1
WHP_BUILD_BASH="$bash_shim"

run_explicit_clang_case()
{
    : > "$git_log"
    : > "$bash_log"
    HOST_OS=Linux
    POWERPC_TOOLCHAIN_COMPILER=clang

    whp_prepare_sources

    grep -Fx -- "-C $ROOT submodule sync -- roms/openbios toolchains/llvm-project" \
        "$git_log"
    grep -Fx -- "prepare $ROOT roms/openbios" "$git_log"
    grep -Fx -- "prepare $ROOT toolchains/llvm-project" "$git_log"
    grep -Fq 'compiler=clang ' "$bash_log"
    if grep -Eq 'toolchains/(binutils-gdb|gcc)' "$git_log"; then
        printf 'error: Clang firmware lane prepared GNU fork sources\n' >&2
        exit 1
    fi
}

run_default_gcc_case()
{
    : > "$git_log"
    : > "$bash_log"
    HOST_OS=Darwin
    unset POWERPC_TOOLCHAIN_COMPILER

    whp_prepare_sources

    grep -Fx -- "-C $ROOT submodule sync -- roms/openbios toolchains/binutils-gdb toolchains/gcc" "$git_log"
    grep -Fx -- "prepare $ROOT toolchains/binutils-gdb" "$git_log"
    grep -Fx -- "prepare $ROOT toolchains/gcc" "$git_log"
    grep -Fx -- "prepare $ROOT roms/openbios" "$git_log"
    if grep -Fq 'toolchains/llvm-project' "$git_log"; then
        printf 'error: GCC OpenBIOS lane initialized the LLVM toolchain submodule\n' >&2
        exit 1
    fi
    grep -Fq 'compiler=gcc ' "$bash_log"
}

run_explicit_clang_case
run_default_gcc_case

# The separate LE request must not require or change OpenBIOS.
(
    : > "$git_log"
    : > "$bash_log"
    HOST_OS=Linux
    BUILD_OPENBIOS=0
    BUILD_SEABIOS=0
    BOOTSTRAP_POWERPC_TOOLCHAIN=0
    BOOTSTRAP_POWERPCLE_TOOLCHAIN=1
    POWERPCLE_TOOLCHAIN_DIR="$tmpdir/powerpcle-none-elf"
    whp_prepare_sources
    grep -Fq 'prepare '"$ROOT"' toolchains/binutils-gdb' "$git_log"
    grep -Fq 'prepare '"$ROOT"' toolchains/gcc' "$git_log"
    grep -Fq "target=powerpcle-none-elf prefix=$POWERPCLE_TOOLCHAIN_DIR" "$bash_log"
    if grep -Fq 'configure-openbios' "$bash_log"; then
        printf 'error: little-endian bootstrap activated OpenBIOS\n' >&2
        exit 1
    fi
)

clang_config_dir="$tmpdir/clang-config"
BUILD_DIR="$clang_config_dir" POWERPC_TOOLCHAIN_COMPILER=clang \
    "$REAL_BASH" "$CONFIGURE_OPENBIOS"
clang_config="$clang_config_dir/.whp-openbios-meson.env"
grep -Fxq 'POWERPC_TOOLCHAIN_COMPILER=clang' "$clang_config"
grep -Fxq 'POWERPC_TOOLCHAIN_TARGET=powerpc-elf' "$clang_config"
grep -Fq 'POWERPC_LLVM_SUBMODULE_PATH=' "$clang_config"
if grep -Eq '^POWERPC_(BINUTILS|GCC|TOOLCHAIN_GIT_)' "$clang_config"; then
    printf 'error: Clang configuration still exports GNU source settings\n' >&2
    exit 1
fi

gcc_config_dir="$tmpdir/gcc-config"
env -u POWERPC_TOOLCHAIN_COMPILER BUILD_DIR="$gcc_config_dir" \
    "$REAL_BASH" "$CONFIGURE_OPENBIOS"
gcc_config="$gcc_config_dir/.whp-openbios-meson.env"
grep -Fxq 'POWERPC_TOOLCHAIN_COMPILER=gcc' "$gcc_config"
grep -Fxq 'POWERPC_TOOLCHAIN_TARGET=powerpc-none-elf' "$gcc_config"
grep -Fxq 'POWERPC_TOOLCHAIN_SOURCE_MODE=fork' "$gcc_config"
legacy_config_dir="$tmpdir/legacy-config"
BUILD_DIR="$legacy_config_dir" POWERPC_TOOLCHAIN_COMPILER=gcc \
    POWERPC_TOOLCHAIN_TARGET=powerpc-elf "$REAL_BASH" "$CONFIGURE_OPENBIOS"
grep -Fxq 'POWERPC_TOOLCHAIN_TARGET=powerpc-elf' \
    "$legacy_config_dir/.whp-openbios-meson.env"
if BUILD_DIR="$tmpdir/invalid-config" POWERPC_TOOLCHAIN_COMPILER=gcc \
    POWERPC_TOOLCHAIN_TARGET=powerpc-linux-gnu "$REAL_BASH" "$CONFIGURE_OPENBIOS"; then
    printf 'error: non-freestanding target accepted\n' >&2
    exit 1
fi
grep -Fq 'POWERPC_BINUTILS_GIT_URL=' "$gcc_config"
grep -Fq 'POWERPC_GCC_GIT_URL=' "$gcc_config"
if grep -Fq 'POWERPC_LLVM_' "$gcc_config"; then
    printf 'error: explicit GCC configuration still exports LLVM settings\n' >&2
    exit 1
fi

if grep -Fq 'rm -rf "$LLVM_BUILD_DIR"' "$CLANG_BOOTSTRAP"; then
    printf 'error: base LLVM bootstrap destroys its per-revision CMake graph\n' >&2
    exit 1
fi
grep -Fq 'POWERPC_LLVM_BUILD_DIR="$TOOLCHAIN_WORK_DIR/llvm-build/$llvm_revision"' \
    "$CLANG_ORCHESTRATOR"
grep -Fq 'POWERPC_LLVM_BUILD_DIR="$POWERPC_LLVM_BUILD_DIR"' \
    "$CLANG_ORCHESTRATOR"
if grep -Fq 'JOBS="${JOBS:-1}"' "$CLANG_BOOTSTRAP"; then
    printf 'error: LLVM bootstrap still serializes standalone builds by default\n' >&2
    exit 1
fi
grep -Eq '^BOOTSTRAP_SCHEMA=[1-9][0-9]*$' "$CLANG_BOOTSTRAP"
grep -Fq 'LLVM_CMAKE_MODE=incremental-distribution-fast-cmake' "$CLANG_BOOTSTRAP"
grep -Fq 'cmake_parallel_args=(--parallel)' "$CLANG_BOOTSTRAP"
grep -Fq -- '"${cmake_parallel_args[@]}"' "$CLANG_BOOTSTRAP"
grep -Fq -- '-DLLVM_DISTRIBUTION_COMPONENTS=' "$CLANG_BOOTSTRAP"
grep -Fq -- '"$whp_llvm_cmake_cmd" --build "$LLVM_BUILD_DIR" --target distribution' "$CLANG_BOOTSTRAP"
grep -Fq -- '"$whp_llvm_cmake_cmd" --build "$LLVM_BUILD_DIR" --target install-distribution' "$CLANG_BOOTSTRAP"
grep -Fq -- 'llvm-headers;llvm-libraries;cmake-exports' "$CLANG_BOOTSTRAP"
for cmake_flag in \
    '-DCMAKE_EXPORT_COMPILE_COMMANDS=OFF' \
    '-DCMAKE_INTERPROCEDURAL_OPTIMIZATION=OFF' \
    '-DCMAKE_SKIP_INSTALL_ALL_DEPENDENCY=ON' \
    '-DCMAKE_INSTALL_MESSAGE=NEVER' \
    '-DLLVM_ENABLE_LTO=OFF' \
    '-DLLVM_ENABLE_FATLTO=OFF' \
    '-DLLVM_BUILD_INSTRUMENTED=OFF' \
    '-DLLVM_ENABLE_MODULES=OFF' \
    '-DLLVM_ENABLE_LIBEDIT=OFF' \
    '-DLLVM_ENABLE_LIBPFM=OFF' \
    '-DLLVM_ENABLE_Z3_SOLVER=OFF' \
    '-DLLVM_INCLUDE_DOCS=OFF' \
    '-DLLVM_INCLUDE_UTILS=OFF' \
    '-DLLVM_INCLUDE_RUNTIMES=OFF' \
    '-DLLVM_ENABLE_BINDINGS=OFF' \
    '-DLLVM_ENABLE_WARNINGS=OFF' \
    '-DLLVM_ENABLE_PEDANTIC=OFF' \
    '-DLLVM_NO_DEAD_STRIP=ON' \
    '-DLINKER_SUPPORTS_RELR=FALSE' \
    '-DLINKER_SUPPORTS_COLOR_DIAGNOSTICS=FALSE'; do
    grep -Fq -- "$cmake_flag" "$CLANG_BOOTSTRAP"
done
grep -Fq 'host_c_release_flags="-O2 -DNDEBUG -fno-function-sections -fno-data-sections"' \
    "$CLANG_BOOTSTRAP"
grep -Fq 'host_cxx_release_flags="$LLVM_CXX_OPTIMIZATION -DNDEBUG -fno-function-sections -fno-data-sections"' \
    "$CLANG_BOOTSTRAP"
grep -Fq 'host_linker_candidates=(mold lld toolchain-default)' "$CLANG_BOOTSTRAP"
# mold cannot link Mach-O hosts.
grep -Fq 'host_linker_candidates=(lld toolchain-default)' "$CLANG_BOOTSTRAP"
grep -Fq -- '-fuse-ld="$candidate"' "$CLANG_BOOTSTRAP"
grep -Fq 'HOST_LINKER=' "$CLANG_BOOTSTRAP"

# Both stages must use the same descendant/shallow-history guard. Duplicated
# bare merge-base tests can reject a source already accepted by preparation.
grep -Fq 'whp_git_submodule_prepare "$SOURCE_DIR" "$LLVM_SUBMODULE_PATH"' "$CLANG_CORE"
grep -Fq 'whp_git_submodule_prepare "$SOURCE_DIR" "$LLVM_SUBMODULE_PATH" git "$llvm_access"' "$LLVM_SOURCE_CACHE"
grep -Fq 'POWERPC_LLVM_GIT_OFFLINE:-0' "$LLVM_SOURCE_CACHE"
if grep -Fq 'merge-base --is-ancestor' "$CLANG_CORE" ||
   grep -Fq 'merge-base --is-ancestor' "$LLVM_SOURCE_CACHE"; then
    printf 'error: PowerPC LLVM bootstraps duplicated the shared ancestry guard\n' >&2
    exit 1
fi

# A cached linker that fails its semantic check is rebuilt from scratch. That
# recovery follows the marker removal; no other path may drop the build tree.
if awk '/rm -rf "\$LLD_BUILD_DIR"/ && previous !~ /rm -f "\$lld_marker"/ { found=1 }
        { previous=$0 } END { exit !found }' "$CLANG_CORE"; then
    printf 'error: LLD bootstrap still destroys its CMake build directory\n' >&2
    exit 1
fi
if grep -Fq 'JOBS="${JOBS:-1}"' "$CLANG_CORE"; then
    printf 'error: LLD bootstrap still serializes standalone builds by default\n' >&2
    exit 1
fi
grep -Fq 'LLD_SCHEMA=6' "$CLANG_CORE"
grep -Fq 'LLD_BUILD_MODE=incremental-elf-only' "$CLANG_CORE"
grep -Fq 'cmake_parallel_args=(--parallel)' "$CLANG_CORE"
grep -Fq -- '-DLLD_ENABLE_BACKENDS=ELF' "$CLANG_CORE"
grep -Fq -- '-DLLVM_TARGETS_TO_BUILD=PowerPC' "$CLANG_CORE"
grep -Fq -- 'cmake --build "$LLD_BUILD_DIR" --target lld' "$CLANG_CORE"
grep -Fq -- '"${cmake_parallel_args[@]}"' "$CLANG_CORE"

printf 'PowerPC LLVM submodule preparation: verified\n'
