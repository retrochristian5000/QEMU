#!/usr/bin/env bash

set -euo pipefail

# This helper can be invoked directly as well as through the sanitized PowerPC
# orchestrator. Keep QEMU host-object policy out of LLVM's own CMake profile;
# platform ABI inputs such as SDKROOT and MACOSX_DEPLOYMENT_TARGET are supplied
# explicitly below.
unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS OBJCFLAGS
# Keep foreign library paths and runtime injection out of this host LLVM ABI.
unset LIBRARY_PATH COMPILER_PATH GCC_EXEC_PREFIX LD_PRELOAD
unset DYLD_LIBRARY_PATH DYLD_FALLBACK_LIBRARY_PATH DYLD_INSERT_LIBRARIES
# Host LLVM must not load a target-specific CMake toolchain or pkg-config
# sysroot from an outer firmware build.
unset CMAKE_TOOLCHAIN_FILE CMAKE_GENERATOR CMAKE_GENERATOR_PLATFORM
unset CMAKE_GENERATOR_TOOLSET CMAKE_GENERATOR_INSTANCE
unset CMAKE_PROJECT_TOP_LEVEL_INCLUDES CMAKE_PROJECT_INCLUDE
unset CMAKE_PROJECT_INCLUDE_BEFORE PKG_CONFIG_SYSROOT_DIR PKG_CONFIG_LIBDIR

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
SOURCE_DIR="$(cd -- "$SCRIPT_DIR/.." && pwd)"
TOOLCHAIN_TARGET="${POWERPC_TOOLCHAIN_TARGET:-powerpc-elf}"
TOOLCHAIN_DIR="${POWERPC_TOOLCHAIN_DIR:-$SOURCE_DIR/build/toolchains/$TOOLCHAIN_TARGET}"
TOOLCHAIN_WORK_DIR="${POWERPC_TOOLCHAIN_WORK_DIR:-$SOURCE_DIR/build/toolchain-work/$TOOLCHAIN_TARGET-clang}"
TOOLCHAIN_FORCE_REBUILD="${POWERPC_TOOLCHAIN_FORCE_REBUILD:-0}"
TOOLCHAIN_HOST_CC="${TOOLCHAIN_HOST_CC:-${CC_FOR_BUILD:-${CC:-cc}}}"
TOOLCHAIN_HOST_CXX="${TOOLCHAIN_HOST_CXX:-${CXX_FOR_BUILD:-${CXX:-c++}}}"
JOBS="${JOBS:-}"

# Keep compiler source selection under WHP control. Standalone use follows the
# LLVM remote's default branch through HEAD; the QEMU orchestrator supplies the
# exact submodule gitlink commit so normal project builds remain reproducible.
LLVM_GIT_URL="${POWERPC_LLVM_GIT_URL:-https://github.com/retrochristian5000/LLVM.git}"
LLVM_GIT_REF="${POWERPC_LLVM_GIT_REF:-HEAD}"
LLVM_GIT_COMMIT="${POWERPC_LLVM_GIT_COMMIT:-}"
LLVM_GIT_OFFLINE="${POWERPC_LLVM_GIT_OFFLINE:-0}"
LLVM_SOURCE_DIR="${POWERPC_LLVM_SOURCE_DIR:-$TOOLCHAIN_WORK_DIR/llvm-source}"
LLVM_BUILD_DIR="${POWERPC_LLVM_BUILD_DIR:-$TOOLCHAIN_WORK_DIR/llvm-build}"
LLVM_CXX_OPTIMIZATION="${POWERPC_LLVM_CXX_OPTIMIZATION:-toolchain-default}"
LLVM_ACCURACY_CHECKS="${POWERPC_LLVM_ACCURACY_CHECKS:-0}"
LLVM_LINK_JOBS="${POWERPC_LLVM_LINK_JOBS:-2}"

stage_root=""
bootstrap_stage="initialization"

case "$TOOLCHAIN_TARGET" in
    powerpc-elf) ;;
    *)
        printf 'error: the Clang migration lane currently supports only powerpc-elf\n' >&2
        exit 1
        ;;
esac
case "$TOOLCHAIN_FORCE_REBUILD" in
    0|1) ;;
    *)
        printf 'error: POWERPC_TOOLCHAIN_FORCE_REBUILD must be 0 or 1\n' >&2
        exit 1
        ;;
esac
case "$LLVM_GIT_OFFLINE" in
    0|1) ;;
    *)
        printf 'error: POWERPC_LLVM_GIT_OFFLINE must be 0 or 1\n' >&2
        exit 1
        ;;
esac
case "$LLVM_CXX_OPTIMIZATION" in
    toolchain-default|-O0|-O1|-O2|-O3|-Os|-Og) ;;
    *)
        printf '%s\n' \
            'error: POWERPC_LLVM_CXX_OPTIMIZATION must be toolchain-default, -O0, -O1, -O2, -O3, -Os, or -Og' >&2
        exit 1
        ;;
esac
case "$LLVM_ACCURACY_CHECKS" in
    0|1) ;;
    *)
        printf 'error: POWERPC_LLVM_ACCURACY_CHECKS must be 0 or 1\n' >&2
        exit 1
        ;;
esac
case "$LLVM_LINK_JOBS" in
    0|*[!0-9]*)
        printf 'error: POWERPC_LLVM_LINK_JOBS must be a positive integer: %s\n' \
            "$LLVM_LINK_JOBS" >&2
        exit 1
        ;;
    *) ;;
esac

llvm_enable_assertions=OFF
llvm_optimized_tablegen=OFF
if [[ "$LLVM_ACCURACY_CHECKS" == 1 ]]; then
    llvm_enable_assertions=ON
    llvm_optimized_tablegen=ON
fi

cmake_parallel_args=(--parallel)
if [[ -n "$JOBS" ]]; then
    case "$JOBS" in
        0|*[!0-9]*)
            printf 'error: JOBS must be a positive integer when set: %s\n' "$JOBS" >&2
            exit 1
            ;;
    esac
    cmake_parallel_args=(--parallel "$JOBS")
fi

for build_path in "$SOURCE_DIR" "$TOOLCHAIN_DIR" "$TOOLCHAIN_WORK_DIR" \
                  "$LLVM_SOURCE_DIR" "$LLVM_BUILD_DIR"; do
    case "$build_path" in
        *[' ':]*)
            printf 'error: PowerPC Clang build paths cannot contain spaces or colons: %s\n' \
                "$build_path" >&2
            exit 1
            ;;
    esac
done

for required in git grep awk ln mkdir mv rm; do
    if ! command -v "$required" >/dev/null 2>&1; then
        printf 'error: PowerPC Clang bootstrap dependency not found: %s\n' \
            "$required" >&2
        exit 1
    fi
done

case "$TOOLCHAIN_HOST_CC" in
    ''|*' '*|*$'\t'*|*';'*|*'|'*|*'&'*|*'<'*|*'>')
        printf 'error: LLVM bootstrap requires a single host C compiler executable: %s\n' \
            "$TOOLCHAIN_HOST_CC" >&2
        exit 1
        ;;
esac
case "$TOOLCHAIN_HOST_CXX" in
    ''|*' '*|*$'\t'*|*';'*|*'|'*|*'&'*|*'<'*|*'>')
        printf 'error: LLVM bootstrap requires a single host C++ compiler executable: %s\n' \
            "$TOOLCHAIN_HOST_CXX" >&2
        exit 1
        ;;
esac
if ! command -v "$TOOLCHAIN_HOST_CC" >/dev/null 2>&1; then
    printf 'error: host C compiler is not executable: %s\n' "$TOOLCHAIN_HOST_CC" >&2
    exit 1
fi
if ! command -v "$TOOLCHAIN_HOST_CXX" >/dev/null 2>&1; then
    printf 'error: host C++ compiler is not executable: %s\n' "$TOOLCHAIN_HOST_CXX" >&2
    exit 1
fi

# Match the native and i386 LLVM bootstrap contract by default: CMake's Release
# profile owns host optimization for the active compiler. The older PowerPC
# latency profile remains an explicit opt-in through
# POWERPC_LLVM_CXX_OPTIMIZATION. When selected, C stays at -O2 while C++ uses
# the requested level and section splitting remains disabled because this lane
# also disables dead stripping.
cmake_host_release_args=()
cmake_host_linker_args=()
host_c_release_flags="toolchain-default"
host_cxx_release_flags="toolchain-default"
host_linker="toolchain-default"
host_gcc_compatible=0
if "$TOOLCHAIN_HOST_CC" -dM -E -x c /dev/null 2>/dev/null |
       grep -Eq '^#define (__clang__|__GNUC__) ' &&
   "$TOOLCHAIN_HOST_CXX" -dM -E -x c++ /dev/null 2>/dev/null |
       grep -Eq '^#define (__clang__|__GNUC__) '; then
    host_gcc_compatible=1
    if [[ "$LLVM_CXX_OPTIMIZATION" != toolchain-default ]]; then
        host_c_release_flags="-O2 -DNDEBUG -fno-function-sections -fno-data-sections"
        host_cxx_release_flags="$LLVM_CXX_OPTIMIZATION -DNDEBUG -fno-function-sections -fno-data-sections"
        cmake_host_release_args=(
            "-DCMAKE_C_FLAGS_RELEASE=$host_c_release_flags"
            "-DCMAKE_CXX_FLAGS_RELEASE=$host_cxx_release_flags"
        )
    fi
fi

host_cflags=""
host_cxxflags=""
host_cppflags=""
host_ldflags=""
cmake_darwin_args=()
host_link_probe_flags=()

if [[ "$(uname -s)" == Darwin ]]; then
    for required in xcrun; do
        if ! command -v "$required" >/dev/null 2>&1; then
            printf 'error: required Apple tool is missing: %s\n' "$required" >&2
            exit 1
        fi
    done
    if ! "$TOOLCHAIN_HOST_CC" -dM -E -x c /dev/null 2>/dev/null |
         grep -q '^#define __clang__ '; then
        printf '%s\n' \
            'error: the macOS LLVM bootstrap host compiler must be Apple/LLVM Clang.' \
            "selected: $TOOLCHAIN_HOST_CC" >&2
        exit 1
    fi

    # Resolve a standalone native SDK with the same Xcode/CLT containment
    # policy as build.sh, without overwriting an already-canonical selection.
    source "$SOURCE_DIR/scripts/whp-build/macos-developer-tools.sh"
    selected_sdkroot="$(whp_apple_select_sdk)" || exit 1
    if [[ "${SDKROOT:-}" != "$selected_sdkroot" ]]; then
        SDKROOT="$selected_sdkroot"
        export SDKROOT
    fi
    unset selected_sdkroot
    if [[ -z "${MACOSX_DEPLOYMENT_TARGET:-}" ]]; then
        source "$SOURCE_DIR/scripts/whp-build/macos-target-abi.bash"
        host_product_version="$(macos_system_product_version)" || exit 1
        MACOSX_DEPLOYMENT_TARGET="$(macos_default_deployment_version "$host_product_version")" || exit 1
    else
        MACOSX_DEPLOYMENT_TARGET="$MACOSX_DEPLOYMENT_TARGET"
    fi
    case "$(uname -m)" in
        arm64|aarch64) darwin_arch=arm64 ;;
        x86_64) darwin_arch=x86_64 ;;
        *)
            printf 'error: unsupported Darwin host architecture: %s\n' "$(uname -m)" >&2
            exit 1
            ;;
    esac
    if [[ ! -d "$SDKROOT" ]]; then
        printf 'error: macOS SDK does not exist: %s\n' "$SDKROOT" >&2
        exit 1
    fi
    # The standalone PowerPC bootstrap does not necessarily pass through
    # macos-builder. Never substitute an inherited iOS/iPad simulator SDK for
    # the native macOS headers used to compile the LLVM host binaries.
    sdk_real_path="$(cd "$SDKROOT" && pwd -P)" || exit 1
    case "${sdk_real_path##*/}" in
        MacOSX*.sdk) ;;
        *)
            printf 'error: LLVM macOS host bootstrap requires a MacOSX.sdk; got: %s\n' "$SDKROOT" >&2
            exit 1
            ;;
    esac
    # Pass the validated physical SDK pathname into compiler and CMake
    # subprocesses. A symlink spelling must not create a second SDK identity.
    SDKROOT="$sdk_real_path"
    export SDKROOT
    unset sdk_real_path
    case "$SDKROOT" in
        *' '*)
            printf 'error: macOS SDK path contains spaces: %s\n' "$SDKROOT" >&2
            exit 1
            ;;
    esac

    # TargetConditionals.h distinguishes macOS from iOS, Mac Catalyst, and
    # simulator SDKs. Check the actual header wiring before creating CMake's
    # CMAKE_OSX_SYSROOT cache entry.
    if ! "$TOOLCHAIN_HOST_CC" -arch "$darwin_arch" -isysroot "$SDKROOT" \
            "-mmacosx-version-min=$MACOSX_DEPLOYMENT_TARGET" \
            -x c -fsyntax-only - <<'WHP_LLVM_MACOS_SDK'
#include <TargetConditionals.h>
#if !defined(TARGET_OS_OSX) || !TARGET_OS_OSX || \
    (defined(TARGET_OS_IOS) && TARGET_OS_IOS) || \
    (defined(TARGET_OS_MACCATALYST) && TARGET_OS_MACCATALYST) || \
    (defined(TARGET_OS_SIMULATOR) && TARGET_OS_SIMULATOR)
#error The LLVM host SDK must provide macOS headers
#endif
WHP_LLVM_MACOS_SDK
    then
        printf 'error: LLVM host SDK header probe failed: %s\n' "$SDKROOT" >&2
        exit 1
    fi

    # C++ SDK/stdlib availability is distinct from the C header check.
    if ! "$TOOLCHAIN_HOST_CXX" -arch "$darwin_arch" -isysroot "$SDKROOT" \
            "-mmacosx-version-min=$MACOSX_DEPLOYMENT_TARGET" \
            -std=c++17 -x c++ -fsyntax-only - <<'WHP_LLVM_MACOS_CXX_SDK'
#include <TargetConditionals.h>
#include <memory>
#if !defined(TARGET_OS_OSX) || !TARGET_OS_OSX || \
    (defined(TARGET_OS_IOS) && TARGET_OS_IOS) || \
    (defined(TARGET_OS_MACCATALYST) && TARGET_OS_MACCATALYST) || \
    (defined(TARGET_OS_SIMULATOR) && TARGET_OS_SIMULATOR)
#error The LLVM host C++ SDK must provide macOS headers
#endif
WHP_LLVM_MACOS_CXX_SDK
    then
        printf 'error: LLVM host C++ SDK/libc++ probe failed: %s\n' "$SDKROOT" >&2
        exit 1
    fi

    host_link_probe_flags=(-arch "$darwin_arch" -isysroot "$SDKROOT"
                           "-mmacosx-version-min=$MACOSX_DEPLOYMENT_TARGET")
    host_cflags="-arch $darwin_arch -isysroot $SDKROOT -mmacosx-version-min=$MACOSX_DEPLOYMENT_TARGET"
    host_cxxflags="$host_cflags"
    host_cppflags="$host_cflags"
    host_ldflags="$host_cflags"
    cmake_darwin_args=(
        -DLLVM_MACOS_HOST_SDK_RESOLVE=ON
        "-DCMAKE_OSX_SYSROOT=$SDKROOT"
        "-DCMAKE_OSX_ARCHITECTURES=$darwin_arch"
        "-DCMAKE_OSX_DEPLOYMENT_TARGET=$MACOSX_DEPLOYMENT_TARGET"
    )
fi

cleanup()
{
    local status=$?
    [[ -z "$stage_root" ]] || rm -rf "$stage_root"
    if [[ "$status" -ne 0 ]]; then
        printf 'error: PowerPC Clang bootstrap failed during %s (status %s)\n' \
            "$bootstrap_stage" "$status" >&2
    fi
    exit "$status"
}
trap cleanup EXIT

mkdir -p "$TOOLCHAIN_WORK_DIR"

# LLVM links large host tools.  Detect the fastest usable linker by the
# selected C/C++ drivers and execute the result.  Linker support must not be
# guessed from the host OS (Mach-O and ELF backends differ by implementation).
if [[ "$host_gcc_compatible" == 1 ]]; then
    linker_probe="$TOOLCHAIN_WORK_DIR/.whp-linker-probe.$"
    host_linker_candidates=(mold lld toolchain-default)
    if [[ "$(uname -s)" == Darwin ]]; then
        # mold is an ELF linker, not a Mach-O host linker.
        host_linker_candidates=(lld toolchain-default)
    fi
    host_linker_verified=0
    for candidate in "${host_linker_candidates[@]}"; do
        candidate_flags=()
        if [[ "$candidate" != toolchain-default ]]; then
            candidate_flags=(-fuse-ld="$candidate")
        fi
        if printf 'int main(void) { return 0; }\n' |
               "$TOOLCHAIN_HOST_CC" ${host_link_probe_flags[@]+"${host_link_probe_flags[@]}"} \
                   ${candidate_flags[@]+"${candidate_flags[@]}"} -x c - \
                   -o "$linker_probe" >/dev/null 2>&1 &&
           "$linker_probe" >/dev/null 2>&1 &&
           printf 'int main() { return 0; }\n' |
               "$TOOLCHAIN_HOST_CXX" ${host_link_probe_flags[@]+"${host_link_probe_flags[@]}"} \
                   ${candidate_flags[@]+"${candidate_flags[@]}"} -x c++ - \
                   -o "$linker_probe" >/dev/null 2>&1 &&
           "$linker_probe" >/dev/null 2>&1; then
            host_linker="$candidate"
            if [[ "$candidate" != toolchain-default ]]; then
                cmake_host_linker_args=("-DLLVM_USE_LINKER=$candidate")
            fi
            host_linker_verified=1
            break
        fi
    done
    rm -f "$linker_probe"
    if ((host_linker_verified == 0)); then
        printf 'error: no host linker can link and run C/C++ with the configured host target and SDK\n' >&2
        exit 1
    fi
fi

bootstrap_stage="preparing LLVM source"
if [[ ! -d "$LLVM_SOURCE_DIR/.git" ]]; then
    if [[ "$LLVM_GIT_OFFLINE" == 1 ]]; then
        printf 'error: offline mode has no cached LLVM source: %s\n' \
            "$LLVM_SOURCE_DIR" >&2
        exit 1
    fi
    rm -rf "$LLVM_SOURCE_DIR"
    git clone --filter=blob:none --no-checkout "$LLVM_GIT_URL" "$LLVM_SOURCE_DIR"
    git -C "$LLVM_SOURCE_DIR" sparse-checkout init --cone
fi
git -C "$LLVM_SOURCE_DIR" remote set-url origin "$LLVM_GIT_URL"
# LLVM core now imports common utilities from the sibling libc project even
# when libc itself is not an enabled build project, so keep that source slice
# in the compiler cache alongside llvm/clang/cmake/third-party.
git -C "$LLVM_SOURCE_DIR" sparse-checkout set llvm clang cmake third-party libc
if [[ "$LLVM_GIT_OFFLINE" != 1 ]]; then
    if [[ -n "$LLVM_GIT_COMMIT" ]]; then
        git -C "$LLVM_SOURCE_DIR" fetch --depth=1 --force origin "$LLVM_GIT_COMMIT"
    else
        git -C "$LLVM_SOURCE_DIR" fetch --depth=1 --force origin "$LLVM_GIT_REF"
    fi
    llvm_revision="$(git -C "$LLVM_SOURCE_DIR" rev-parse FETCH_HEAD)"
else
    if [[ -n "$LLVM_GIT_COMMIT" ]]; then
        llvm_revision="$(git -C "$LLVM_SOURCE_DIR" rev-parse --verify "${LLVM_GIT_COMMIT}^{commit}")"
    else
        llvm_revision="$(git -C "$LLVM_SOURCE_DIR" rev-parse --verify "${LLVM_GIT_REF}^{commit}")"
    fi
fi
if [[ -n "$LLVM_GIT_COMMIT" && "$llvm_revision" != "$LLVM_GIT_COMMIT" ]]; then
    printf '%s\n' \
        'error: LLVM source did not resolve to the pinned commit.' \
        "resolved: $llvm_revision" \
        "pinned:   $LLVM_GIT_COMMIT" >&2
    exit 1
fi
git -C "$LLVM_SOURCE_DIR" checkout --detach --force "$llvm_revision"
git -C "$LLVM_SOURCE_DIR" clean -fdx >/dev/null
if [[ ! -d "$LLVM_SOURCE_DIR/libc" ]]; then
    printf 'error: LLVM compiler cache is missing required libc common utilities\n' >&2
    exit 1
fi

marker="$TOOLCHAIN_DIR/.whp-powerpc-toolchain"
expected_marker="$(cat <<MARKER
BOOTSTRAP_SCHEMA=21
COMPILER=clang
ASSEMBLER=clang-integrated
GNU_BINUTILS=disabled
SFRAME=disabled
TARGET=$TOOLCHAIN_TARGET
LLVM_GIT_URL=$LLVM_GIT_URL
LLVM_GIT_COMMIT=$llvm_revision
LLVM_CMAKE_MODE=incremental-distribution-fast-cmake
HOST_SYSTEM=$(uname -srm)
HOST_CC=$TOOLCHAIN_HOST_CC
HOST_CXX=$TOOLCHAIN_HOST_CXX
HOST_CFLAGS=$host_cflags
HOST_CXXFLAGS=$host_cxxflags
HOST_CPPFLAGS=$host_cppflags
HOST_LDFLAGS=$host_ldflags
HOST_C_RELEASE_FLAGS=$host_c_release_flags
HOST_CXX_RELEASE_FLAGS=$host_cxx_release_flags
HOST_LINKER=$host_linker
LLVM_ACCURACY_CHECKS=$LLVM_ACCURACY_CHECKS
LLVM_ENABLE_ASSERTIONS=$llvm_enable_assertions
LLVM_OPTIMIZED_TABLEGEN=$llvm_optimized_tablegen
LLVM_ENABLE_PLUGINS=OFF
LLVM_ENABLE_BACKTRACES=OFF
LLVM_ENABLE_CRASH_OVERRIDES=OFF
LLVM_ENABLE_UNWIND_TABLES=OFF
MARKER
)"

clang_toolchain_is_usable()
{
    local prefix="$1"
    local tool

    [[ -x "$prefix/bin/${TOOLCHAIN_TARGET}-gcc" ]] || return 1
    for tool in clang llvm-ar llvm-nm llvm-ranlib llvm-readelf llvm-strip \
                llvm-config llvm-tblgen; do
        [[ -x "$prefix/llvm/bin/$tool" ]] || return 1
    done
    for tool in as objcopy objdump readelf gprof; do
        [[ ! -e "$prefix/bin/${TOOLCHAIN_TARGET}-${tool}" ]] || return 1
        [[ ! -e "$prefix/$TOOLCHAIN_TARGET/bin/$tool" ]] || return 1
    done
    for tool in as ar ld nm objcopy objdump readelf strip ranlib; do
        [[ ! -e "$prefix/libexec/powerpc-clang-gnu/${tool}.bfd" ]] || return 1
    done
}

if [[ "$TOOLCHAIN_FORCE_REBUILD" == 0 ]] &&
   [[ -f "$marker" ]] &&
   [[ "$(cat "$marker")" == "$expected_marker" ]] &&
   clang_toolchain_is_usable "$TOOLCHAIN_DIR"; then
    # Refresh the compatibility script without recompiling the LLVM graph.
    driver_source="$SCRIPT_DIR/whp-build/powerpc-clang-driver.bash"
    driver_dest="$TOOLCHAIN_DIR/bin/${TOOLCHAIN_TARGET}-gcc"
    if ! cmp -s "$driver_source" "$driver_dest"; then
        driver_tmp="$(mktemp "$driver_dest.XXXXXX")"
        if ! cp "$driver_source" "$driver_tmp" ||
           ! chmod 755 "$driver_tmp" ||
           ! mv -f "$driver_tmp" "$driver_dest"; then
            rm -f "$driver_tmp"
            printf '%s\n' 'error: could not refresh PowerPC Clang compatibility driver' >&2
            exit 1
        fi
    fi
    printf 'PowerPC Clang toolchain is current: %s/bin/%s-\n' \
        "$TOOLCHAIN_DIR" "$TOOLCHAIN_TARGET"
    stage_root=""
    exit 0
fi

stage_root="$TOOLCHAIN_WORK_DIR/install-root.$$"
staged_toolchain="$stage_root$TOOLCHAIN_DIR"
rm -rf "$stage_root"
mkdir -p "$stage_root"

# Keep the CMake/Ninja graph alive across LLVM revisions. CMake reconfiguration
# updates changed rules in place, while Ninja retains object-level dependency
# state. A forced rebuild uses the backend's clean target instead of deleting
# CMakeCache.txt and rebuilding the project graph from scratch.
bootstrap_stage="configuring PowerPC-only Clang"
source "$SOURCE_DIR/scripts/whp-build/llvm-cmake-tools.bash"
whp_llvm_select_cmake_ninja || exit 1
whp_llvm_verify_ninja_cache "$LLVM_BUILD_DIR" || exit 1
llvm_distribution_components='clang;clang-resource-headers;llvm-ar;llvm-ranlib;llvm-nm;llvm-objcopy;llvm-strip;llvm-readobj;llvm-readelf;llvm-config;llvm-tblgen;llvm-headers;llvm-libraries;cmake-exports'
# The PowerPC backend is a cross target, but this compiler runs natively.
# Clear old host linker cache options without discarding the Ninja graph.
"$whp_llvm_cmake_cmd" -S "$LLVM_SOURCE_DIR/llvm" -B "$LLVM_BUILD_DIR" -G Ninja \
    -UCMAKE_MAKE_PROGRAM \
    "-DCMAKE_MAKE_PROGRAM=$whp_llvm_ninja_cmd" \
    -DCMAKE_BUILD_TYPE=Release \
    -UCMAKE_TOOLCHAIN_FILE \
    -UCMAKE_SYSROOT \
    -UCMAKE_FIND_ROOT_PATH \
    -UCMAKE_C_COMPILER_TARGET \
    -UCMAKE_CXX_COMPILER_TARGET \
    -UCMAKE_ASM_COMPILER_TARGET \
    -UCMAKE_C_COMPILER_EXTERNAL_TOOLCHAIN \
    -UCMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN \
    -DCMAKE_EXE_LINKER_FLAGS= \
    -DCMAKE_SHARED_LINKER_FLAGS= \
    -DCMAKE_MODULE_LINKER_FLAGS= \
    -DCMAKE_STATIC_LINKER_FLAGS= \
    -DCMAKE_EXE_LINKER_FLAGS_RELEASE= \
    -DCMAKE_SHARED_LINKER_FLAGS_RELEASE= \
    -DCMAKE_MODULE_LINKER_FLAGS_RELEASE= \
    -DCMAKE_STATIC_LINKER_FLAGS_RELEASE= \
    -DCMAKE_C_COMPILER="$TOOLCHAIN_HOST_CC" \
    -DCMAKE_CXX_COMPILER="$TOOLCHAIN_HOST_CXX" \
    ${cmake_host_release_args[@]+"${cmake_host_release_args[@]}"} \
    ${cmake_host_linker_args[@]+"${cmake_host_linker_args[@]}"} \
    -DCMAKE_INSTALL_PREFIX="$TOOLCHAIN_DIR/llvm" \
    -DCMAKE_EXPORT_COMPILE_COMMANDS=OFF \
    -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=OFF \
    -DCMAKE_SKIP_INSTALL_ALL_DEPENDENCY=ON \
    -DCMAKE_INSTALL_MESSAGE=NEVER \
    ${cmake_darwin_args[@]+"${cmake_darwin_args[@]}"} \
    -DLLVM_ENABLE_PROJECTS=clang \
    -DLLVM_TARGETS_TO_BUILD=PowerPC \
    -DLLVM_DISTRIBUTION_COMPONENTS="$llvm_distribution_components" \
    "-DLLVM_ENABLE_ASSERTIONS=$llvm_enable_assertions" \
    "-DLLVM_OPTIMIZED_TABLEGEN=$llvm_optimized_tablegen" \
    -DLLVM_APPEND_VC_REV=OFF \
    -DLLVM_UNREACHABLE_OPTIMIZE=OFF \
    "-DLLVM_PARALLEL_LINK_JOBS=$LLVM_LINK_JOBS" \
    -DLLVM_ENABLE_LTO=OFF \
    -DLLVM_ENABLE_FATLTO=OFF \
    -DLLVM_BUILD_INSTRUMENTED=OFF \
    -DLLVM_ENABLE_MODULES=OFF \
    -DLLVM_ENABLE_PLUGINS=OFF \
    -DLLVM_ENABLE_BACKTRACES=OFF \
    -DLLVM_ENABLE_CRASH_OVERRIDES=OFF \
    -DLLVM_ENABLE_UNWIND_TABLES=OFF \
    -DLLVM_ENABLE_LIBEDIT=OFF \
    -DLLVM_ENABLE_LIBPFM=OFF \
    -DLLVM_ENABLE_Z3_SOLVER=OFF \
    -DLLVM_ENABLE_WARNINGS=OFF \
    -DLLVM_ENABLE_PEDANTIC=OFF \
    -DLLVM_NO_DEAD_STRIP=ON \
    -DLINKER_SUPPORTS_RELR=FALSE \
    -DLINKER_SUPPORTS_COLOR_DIAGNOSTICS=FALSE \
    -DLLVM_INCLUDE_TESTS=OFF \
    -DLLVM_INCLUDE_EXAMPLES=OFF \
    -DLLVM_INCLUDE_BENCHMARKS=OFF \
    -DLLVM_INCLUDE_DOCS=OFF \
    -DLLVM_INCLUDE_UTILS=OFF \
    -DLLVM_INCLUDE_RUNTIMES=OFF \
    -DLLVM_ENABLE_BINDINGS=OFF \
    -DCLANG_INCLUDE_TESTS=OFF \
    -DCLANG_ENABLE_STATIC_ANALYZER=OFF \
    -DLLVM_ENABLE_ZLIB=OFF \
    -DLLVM_ENABLE_ZSTD=OFF \
    -DLLVM_ENABLE_LIBXML2=OFF
whp_llvm_verify_ninja_cache "$LLVM_BUILD_DIR" after || exit 1

if [[ "$TOOLCHAIN_FORCE_REBUILD" == 1 ]]; then
    bootstrap_stage="cleaning requested LLVM outputs"
    "$whp_llvm_cmake_cmd" --build "$LLVM_BUILD_DIR" --target clean "${cmake_parallel_args[@]}"
fi

bootstrap_stage="building PowerPC LLVM distribution"
# Keep traversing independent Ninja edges after a compile failure so the
# persistent build tree contains every object that can be built. Ninja still
# returns failure after exhausting the reachable graph, so errors remain fatal
# and installation is never attempted from an incomplete distribution.
"$whp_llvm_cmake_cmd" --build "$LLVM_BUILD_DIR" --target distribution "${cmake_parallel_args[@]}" -- -k 0
bootstrap_stage="installing PowerPC LLVM distribution"
DESTDIR="$stage_root" \
    "$whp_llvm_cmake_cmd" --build "$LLVM_BUILD_DIR" --target install-distribution "${cmake_parallel_args[@]}"

clang="$staged_toolchain/llvm/bin/clang"
llvm_readelf="$staged_toolchain/llvm/bin/llvm-readelf"
for tool in clang llvm-ar llvm-nm llvm-ranlib llvm-readelf llvm-strip \
            llvm-config llvm-tblgen; do
    if [[ ! -x "$staged_toolchain/llvm/bin/$tool" ]]; then
        printf 'error: LLVM distribution did not produce %s\n' "$tool" >&2
        exit 1
    fi
done
if [[ ! -f "$staged_toolchain/llvm/lib/cmake/llvm/LLVMConfig.cmake" ]]; then
    printf 'error: LLVM distribution did not install CMake package metadata\n' >&2
    exit 1
fi
if ! "$clang" --print-targets | grep -Eq '(^|[[:space:]])ppc32([[:space:]]|$)'; then
    printf 'error: bootstrapped Clang does not contain the PowerPC 32 backend\n' >&2
    exit 1
fi

bootstrap_stage="installing the OpenBIOS Clang compatibility driver"
shim_dir="$staged_toolchain/libexec/powerpc-clang-gnu"
mkdir -p "$staged_toolchain/bin" \
         "$staged_toolchain/$TOOLCHAIN_TARGET/bin" \
         "$staged_toolchain/$TOOLCHAIN_TARGET/sys-root" \
         "$shim_dir"

cp "$SCRIPT_DIR/whp-build/powerpc-clang-driver.bash" \
    "$staged_toolchain/bin/${TOOLCHAIN_TARGET}-gcc"
chmod +x "$staged_toolchain/bin/${TOOLCHAIN_TARGET}-gcc"

bootstrap_stage="validating Clang integrated assembler substitution"
clang_driver="$staged_toolchain/bin/${TOOLCHAIN_TARGET}-gcc"
smoke_dir="$TOOLCHAIN_WORK_DIR/clang-smoke"
rm -rf "$smoke_dir"
mkdir -p "$smoke_dir"
cat > "$smoke_dir/smoke.c" <<'SOURCE'
#if !defined(__powerpc__) && !defined(__POWERPC__) && !defined(__PPC__)
#error compiler is not targeting PowerPC
#endif
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_BIG_ENDIAN__
#error compiler does not default to big endian
#endif
#ifdef WHP_PPC64_SMOKE
# if !defined(__powerpc64__)
#  error compiler did not enter PPC64 mode
# endif
_Static_assert(__SIZEOF_POINTER__ == 8, "PPC64 pointer width mismatch");
#else
_Static_assert(__SIZEOF_POINTER__ == 4, "PPC32 pointer width mismatch");
#endif
int whp_powerpc_global = 7;
int whp_powerpc_clang_smoke(int value) { return whp_powerpc_global + value; }
SOURCE

"$clang_driver" \
    -m32 -mcpu=604 -msoft-float \
    -mcall-sysv-noeabi -msdata=none -G0 \
    -ffreestanding -fno-pic -fno-pie -O0 \
    -c "$smoke_dir/smoke.c" -o "$smoke_dir/smoke.o"
smoke_header="$(LC_ALL=C "$llvm_readelf" -hW "$smoke_dir/smoke.o")"
grep -q 'Class:.*ELF32' <<< "$smoke_header"
grep -q 'Machine:.*PowerPC' <<< "$smoke_header"
grep -q 'Data:.*big endian' <<< "$smoke_header"
smoke_sections="$(LC_ALL=C "$llvm_readelf" -SW "$smoke_dir/smoke.o")"
if grep -Eq '[[:space:]]\.s(data|bss)([[:space:]]|$)' <<< "$smoke_sections"; then
    printf 'error: Clang generated a PowerPC small-data section unexpectedly\n' >&2
    exit 1
fi

"$clang_driver" \
    -m64 -mcpu=970 -mno-altivec -Wa,-a64 -msoft-float \
    -ffreestanding -fno-pic -fno-pie -O0 -DWHP_PPC64_SMOKE \
    -c "$smoke_dir/smoke.c" -o "$smoke_dir/smoke64.o"
smoke64_header="$(LC_ALL=C "$llvm_readelf" -hW "$smoke_dir/smoke64.o")"
grep -q 'Class:.*ELF64' <<< "$smoke64_header"
grep -q 'Machine:.*PowerPC64' <<< "$smoke64_header"
grep -q 'Data:.*big endian' <<< "$smoke64_header"

bootstrap_stage="publishing staged PowerPC Clang toolchain"
# A cold build may not have the installation parent yet. Create only the
# parent, so mv publishes the staged directory at the exact intended prefix.
mkdir -p -- "$(dirname -- "$TOOLCHAIN_DIR")"
printf '%s\n' "$expected_marker" > "$staged_toolchain/.whp-powerpc-toolchain"
old_toolchain="${TOOLCHAIN_DIR}.old.$$"
rm -rf "$old_toolchain"
if [[ -e "$TOOLCHAIN_DIR" ]]; then
    mv "$TOOLCHAIN_DIR" "$old_toolchain"
fi
if ! mv "$staged_toolchain" "$TOOLCHAIN_DIR"; then
    [[ ! -e "$old_toolchain" ]] || mv "$old_toolchain" "$TOOLCHAIN_DIR"
    exit 1
fi
rm -rf "$old_toolchain" "$stage_root"
stage_root=""
bootstrap_stage="completed"
printf '%s\n' \
    "Bootstrapped PowerPC compiler: Clang ($llvm_revision)" \
    "Binary utilities: LLVM only (SFrame not required)" \
    "Assembler: Clang integrated assembler" \
    "Host linker: $host_linker" \
    "CMake parallelism: ${JOBS:-native}" \
    "LLVM link parallelism: $LLVM_LINK_JOBS" \
    "LLVM accuracy checks: $LLVM_ACCURACY_CHECKS" \
    "Compatibility prefix: $TOOLCHAIN_DIR/bin/$TOOLCHAIN_TARGET-"
