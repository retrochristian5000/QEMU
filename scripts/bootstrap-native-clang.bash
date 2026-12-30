#!/usr/bin/env bash
set -euo pipefail

# build.sh captures stdout to obtain exactly one value: the installed prefix.
# Send CMake/Ninja/git chatter to stderr so the compiler path cannot be
# contaminated by bootstrap progress output.
exec 3>&1
exec 1>&2

SCRIPT_DIR="$(CDPATH= cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
SOURCE_DIR="$(CDPATH= cd -P -- "$SCRIPT_DIR/.." && pwd -P)"
source "$SOURCE_DIR/scripts/whp-build/shell-functions.sh"
whp_select_seed_directory "$SOURCE_DIR" || exit 1
source "$SCRIPT_DIR/whp-build/macos-target-abi.bash"
source "$SCRIPT_DIR/whp-build/native-llvm-sanitizers.bash"
LLVM_SUBMODULE_PATH="${NATIVE_LLVM_SUBMODULE_PATH:-toolchains/llvm-project}"
LLVM_SOURCE_DIR="$SOURCE_DIR/$LLVM_SUBMODULE_PATH"
TOOLCHAIN_FORCE_REBUILD="${NATIVE_LLVM_FORCE_REBUILD:-0}"
JOBS="${JOBS:-}"
LLVM_LINK_JOBS="${NATIVE_LLVM_LINK_JOBS:-2}"
LLVM_COMPILE_JOBS="${NATIVE_LLVM_COMPILE_JOBS-}"
LLVM_TABLEGEN_JOBS="${NATIVE_LLVM_TABLEGEN_JOBS-}"
# The WHP Ninja fork can use timings from .ninja_log to schedule the expensive
# chain first on later incremental LLVM builds. A first build still uses normal
# graph depth; system Ninja ignores this optional environment setting.
# Keep it out of the installed LLVM toolchain's ABI/cache identity.
LLVM_NINJA_CRITICAL_PATH_TIMES="${NATIVE_LLVM_CRITICAL_PATH_TIMES:-auto}"
case "$LLVM_NINJA_CRITICAL_PATH_TIMES" in
    auto) LLVM_NINJA_CRITICAL_PATH_TIMES=1 ;; # System Ninja ignores the hint.
    0|1) ;;
    *)
        printf 'error: NATIVE_LLVM_CRITICAL_PATH_TIMES must be auto, 0, or 1: %s\n' \
            "$LLVM_NINJA_CRITICAL_PATH_TIMES" >&2
        exit 1
        ;;
esac
LLVM_CXX_STANDARD="${NATIVE_LLVM_CXX_STANDARD:-23}"
LLVM_PCH="${NATIVE_LLVM_PCH:-auto}"
# The managed compiler does not distribute standalone developer utilities.
case "${NATIVE_LLVM_LEAN_TOOLS:-1}" in
    0) llvm_lean_tools=OFF ;;
    1) llvm_lean_tools=ON ;;
    *)
        printf '%s\n' 'error: NATIVE_LLVM_LEAN_TOOLS must be 0 or 1' >&2
        exit 1
        ;;
esac
# Optional size optimization for the central host CodeGen library.
case "${NATIVE_LLVM_CODEGEN_OPTIMIZE_SIZE:-0}" in
    0) llvm_codegen_optimize_size=OFF ;;
    1) llvm_codegen_optimize_size=ON ;;
    *)
        printf '%s\n' 'error: NATIVE_LLVM_CODEGEN_OPTIMIZE_SIZE must be 0 or 1' >&2
        exit 1
        ;;
esac
# Optional Windows PE manifest merging for downstream CMake/Windows clients.
# The ordinary QEMU build uses llvm-rc/llvm-windres, not llvm-mt.
LLVM_WINDOWS_MANIFEST="${NATIVE_LLVM_WINDOWS_MANIFEST:-0}"
# Opt-in real TSan interception using the native macOS SDK libffi.
case "${NATIVE_LLVM_TSAN_OBJC:-0}" in
    0) llvm_tsan_objc=OFF ;;
    1) llvm_tsan_objc=ON ;;
    *)
        printf '%s\n' 'error: NATIVE_LLVM_TSAN_OBJC must be 0 or 1' >&2
        exit 1
        ;;
esac
case "${NATIVE_LLVM_TSAN_OBJCXX:-0}" in
    0) llvm_tsan_objcxx=OFF ;;
    1) llvm_tsan_objcxx=ON ;;
    *)
        printf '%s\n' 'error: NATIVE_LLVM_TSAN_OBJCXX must be 0 or 1' >&2
        exit 1
        ;;
esac
case "${NATIVE_LLVM_TSAN_LIBFFI:-0}" in
    0) llvm_tsan_libffi=OFF ;;
    1) llvm_tsan_libffi=ON ;;
    *)
        printf '%s\n' 'error: NATIVE_LLVM_TSAN_LIBFFI must be 0 or 1' >&2
        exit 1
        ;;
esac
# Default fork LLDB on macOS, where our ARM64e ASan/PAC diagnostics need it.
# Keep Linux builds lean and allow an explicit 0 opt-out. Resolve "auto"
# after host detection; do not confuse the debugger with ASan auto-replay.
NATIVE_LLVM_ENABLE_LLDB="${NATIVE_LLVM_ENABLE_LLDB:-auto}"
NATIVE_LLVM_ASAN_AUTO_DEBUG="${NATIVE_LLVM_ASAN_AUTO_DEBUG:-0}"
case "$NATIVE_LLVM_ENABLE_LLDB" in
    auto|0|1) ;;
    *)
        printf 'error: NATIVE_LLVM_ENABLE_LLDB must be auto, 0, or 1\n' >&2
        exit 1
        ;;
esac
case "$NATIVE_LLVM_ASAN_AUTO_DEBUG" in
    auto|0|1) ;;
    *)
        printf 'error: NATIVE_LLVM_ASAN_AUTO_DEBUG must be auto, 0, or 1\n' >&2
        exit 1
        ;;
esac
# An experimental host-only libLLVM/libclang-cpp shared linking profile.
# Static component archives remain default for stable incremental builds.
NATIVE_LLVM_SHARED_TOOLCHAIN="${NATIVE_LLVM_SHARED_TOOLCHAIN:-0}"
case "$NATIVE_LLVM_SHARED_TOOLCHAIN" in
    0|1) ;;
    *)
        printf 'error: NATIVE_LLVM_SHARED_TOOLCHAIN must be 0 or 1: %s\n' \
            "$NATIVE_LLVM_SHARED_TOOLCHAIN" >&2
        exit 1
        ;;
esac
# ASan is tested when QEMU actually requests it, without making otherwise
# usable non-sanitized native LLVM compilers rebuild unnecessarily.
NATIVE_LLVM_VALIDATE_ASAN="${NATIVE_LLVM_VALIDATE_ASAN:-auto}"
# Preserve explicit intent before QEMU_ASAN can resolve an automatic
# validation request. Only the explicit macOS-only choice must fail on Linux.
native_llvm_asan_setting="$NATIVE_LLVM_VALIDATE_ASAN"
case "$NATIVE_LLVM_VALIDATE_ASAN" in
    auto)
        case "${QEMU_ASAN:-0}" in
            1|y) NATIVE_LLVM_VALIDATE_ASAN=1 ;;
            *) NATIVE_LLVM_VALIDATE_ASAN=0 ;;
        esac
        ;;
    0|1) ;;
    *)
        printf 'error: NATIVE_LLVM_VALIDATE_ASAN must be auto, 0, or 1\n' >&2
        exit 1
        ;;
esac
if [[ "$NATIVE_LLVM_ASAN_AUTO_DEBUG" == 1 ]]; then
    if [[ "$native_llvm_asan_setting" == 0 ]]; then
        printf '%s\n' \
            'error: NATIVE_LLVM_ASAN_AUTO_DEBUG=1 conflicts with NATIVE_LLVM_VALIDATE_ASAN=0.' \
            'Use ASan validation=auto or 1, or disable replay.' >&2
        exit 1
    fi
    # An explicit debugging request must not silently skip the ASan validation
    # just because QEMU_ASAN was unset.
    NATIVE_LLVM_VALIDATE_ASAN=1
fi
# Build one host-native LLVM executable set for QEMU plus the freestanding
# firmware lanes. Target selection belongs at Clang invocation time via
# --target=..., not in separate host executable builds.
LLVM_TARGETS_TO_BUILD='AArch64;X86;PowerPC'
LLD_ENABLE_BACKENDS='ELF;COFF;MinGW;MachO'
ninja_cmd="${NINJA_CMD:-${NINJA:-ninja}}"
stage_root=""

# This script builds the compiler used by QEMU; it is not itself a QEMU host
# object build. Do not let outer optimization, sanitizer, coverage, or frame-
# pointer policy become part of LLVM's bootstrap ABI. Platform ABI inputs such
# as SDKROOT and MACOSX_DEPLOYMENT_TARGET are handled explicitly below.
# Retain only the fact that outer instrumentation flags need a runtime,
# not the flags themselves: they must not instrument the bootstrap compiler.
llvm_user_sanitizer_flags=0
case "${CFLAGS:-} ${CXXFLAGS:-} ${CPPFLAGS:-} ${LDFLAGS:-} ${OBJCFLAGS:-} ${OBJCXXFLAGS:-} ${ASMFLAGS:-}" in
    *-fsanitize=*) llvm_user_sanitizer_flags=1 ;;
esac
unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS OBJCFLAGS ASMFLAGS
# Block foreign target libraries and runtime injection into the host LLVM ABI.
unset LIBRARY_PATH COMPILER_PATH GCC_EXEC_PREFIX LD_PRELOAD
# Clang honors CCC_OVERRIDE_OPTIONS even with a pinned compiler executable;
# do not allow a silent --target override after the native seed ABI probe.
unset CCC_OVERRIDE_OPTIONS
unset TARGET TARGET_ARCH TARGET_OS TARGET_ABI TARGET_VENDOR TARGET_TRIPLE TARGET_SYSROOT
unset TARGET_CC TARGET_CXX TARGET_CPP TARGET_LD TARGET_AR TARGET_RANLIB
unset TARGET_CFLAGS TARGET_CXXFLAGS TARGET_CPPFLAGS TARGET_LDFLAGS
unset CC_FOR_TARGET CXX_FOR_TARGET CPP_FOR_TARGET LD_FOR_TARGET AR_FOR_TARGET
unset RANLIB_FOR_TARGET STRIP_FOR_TARGET PKG_CONFIG_FOR_TARGET CARGO_BUILD_TARGET
unset DYLD_LIBRARY_PATH DYLD_FALLBACK_LIBRARY_PATH DYLD_INSERT_LIBRARIES
# WHP_NATIVE_LLVM_CMAKE_ENV_BEGIN
# Do not let a host-tool LLVM build consume an outer cross-target CMake
# toolchain, generator, project injection or pkg-config cross sysroot.
# Host dependency search prefixes remain available.
# Default clang.cfg files can inject -march, --target, or another SDK.
# Set this only for the managed native build and its child compiler probes.
export CLANG_NO_DEFAULT_CONFIG=1
unset CLANG_CONFIG_PATH
unset IPHONEOS_DEPLOYMENT_TARGET TVOS_DEPLOYMENT_TARGET WATCHOS_DEPLOYMENT_TARGET
unset DRIVERKIT_DEPLOYMENT_TARGET XROS_DEPLOYMENT_TARGET
unset CMAKE_APPLE_SILICON_PROCESSOR CMAKE_OSX_SYSROOT CMAKE_OSX_DEPLOYMENT_TARGET
unset ASM ASMFLAGS CMAKE_ASM_COMPILER_LAUNCHER
unset CMAKE_C_COMPILER_LAUNCHER CMAKE_CXX_COMPILER_LAUNCHER
unset CMAKE_C_LINKER_LAUNCHER CMAKE_CXX_LINKER_LAUNCHER
unset CMAKE_TOOLCHAIN_FILE CMAKE_GENERATOR CMAKE_GENERATOR_PLATFORM
unset CMAKE_GENERATOR_TOOLSET CMAKE_GENERATOR_INSTANCE
unset CMAKE_PROJECT_TOP_LEVEL_INCLUDES CMAKE_PROJECT_INCLUDE
unset CMAKE_PROJECT_INCLUDE_BEFORE PKG_CONFIG_SYSROOT_DIR PKG_CONFIG_LIBDIR
unset CMAKE_SYSROOT CMAKE_FIND_ROOT_PATH CMAKE_OSX_ARCHITECTURES
unset CMAKE_C_COMPILER_TARGET CMAKE_CXX_COMPILER_TARGET CMAKE_ASM_COMPILER_TARGET
unset CMAKE_C_COMPILER_EXTERNAL_TOOLCHAIN CMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN
# The seed adapters test compilers with these paths removed.  Keep the LLVM
# configure/build phase on the same native header and loader search policy;
# otherwise a cross-compiler SDK or a target libc can leak in after admission.
unset CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH OBJC_INCLUDE_PATH
unset OBJCPLUS_INCLUDE_PATH LD_LIBRARY_PATH LIBS OBJCXXFLAGS ASFLAGS
# WHP_NATIVE_LLVM_CMAKE_ENV_END

case "$TOOLCHAIN_FORCE_REBUILD" in
    0|1) ;;
    *)
        printf 'error: NATIVE_LLVM_FORCE_REBUILD must be 0 or 1\n' >&2
        exit 1
        ;;
esac
# WHP_NATIVE_LLVM_MENU_LINK_JOBS_BEGIN
# Menu "auto" and a per-invocation environment override of "auto" must
# resolve to the same bootstrap default, not fail with a numeric parse error.
# On macOS the default is resolved against RAM once the host is known.
if [[ "$LLVM_LINK_JOBS" == auto ]]; then
    LLVM_LINK_JOBS=2
fi
case "$LLVM_LINK_JOBS" in
    0|*[!0-9]*)
        printf 'error: NATIVE_LLVM_LINK_JOBS must be a positive integer: %s\n' \
            "$LLVM_LINK_JOBS" >&2
        exit 1
        ;;
    *) ;;
esac
# WHP_NATIVE_LLVM_MENU_LINK_JOBS_END
# WHP_NATIVE_LLVM_EXTERNAL_JOBS_BEGIN
# Each nested Ninja build consumes one parent scheduler slot. Limit its own
# fan-out to that slot unless the caller explicitly budgets extra workers.
# In particular compiler-rt's builtins and runtimes must not independently
# use every host CPU while the main LLVM graph is busy.
llvm_external_jobs="${NATIVE_LLVM_EXTERNAL_PROJECT_JOBS:-1}"
case "$llvm_external_jobs" in
    0|0*|*[!0-9]*)
        printf 'error: NATIVE_LLVM_EXTERNAL_PROJECT_JOBS must be a positive integer: %s\n' \
            "$llvm_external_jobs" >&2
        exit 1 ;;
esac
# WHP_NATIVE_LLVM_EXTERNAL_JOBS_END
case "$LLVM_CXX_STANDARD" in
    17|20|23|26) ;;
    *)
        printf 'error: NATIVE_LLVM_CXX_STANDARD must be 17, 20, 23, or 26: %s\n' \
            "$LLVM_CXX_STANDARD" >&2
        exit 1
        ;;
esac
case "$LLVM_PCH" in
    auto|0|1) ;;
    *)
        printf 'error: NATIVE_LLVM_PCH must be auto, 0, or 1: %s\n' "$LLVM_PCH" >&2
        exit 1
        ;;
esac
case "$LLVM_WINDOWS_MANIFEST" in
    0|1) ;;
    *)
        printf 'error: NATIVE_LLVM_WINDOWS_MANIFEST must be 0 or 1: %s\n' \
            "$LLVM_WINDOWS_MANIFEST" >&2
        exit 1
        ;;
esac

# build.sh owns host detection. Treat its exported snapshot as a
# consistency check, not a way to override the running machine when this
# bootstrap is called directly. Query the kernel and architecture once:
# a stale WHP_HOST_OS=linux must not disable the native macOS SDK/runtime
# path or carry a Darwin kernel triple into an ELF LLVM configuration.
# WHP_NATIVE_LLVM_HOST_IDENTITY_BEGIN
host_os="${WHP_HOST_OS:-}"
# Revalidate the selected native uname when invoked without build.sh.
# Direct calls must not trust a cross-prefixed uname earlier in PATH.
WHP_UNAME_SEED=$("$SEEDS_DIR/uname.sh" --print-seed) || exit 1
host_kernel="$("$WHP_UNAME_SEED" -s)" || exit 1
host_arch="$("$WHP_UNAME_SEED" -m)" || exit 1
case "$host_kernel" in
    Darwin) detected_host_os=macos ;;
    Linux) detected_host_os=linux ;;
    CYGWIN*|MINGW*|MSYS*) detected_host_os=windows ;;
    FreeBSD) detected_host_os=freebsd ;;
    NetBSD) detected_host_os=netbsd ;;
    OpenBSD) detected_host_os=openbsd ;;
    DragonFly) detected_host_os=dragonfly ;;
    SunOS) detected_host_os=solaris ;;
    Haiku) detected_host_os=haiku ;;
    *) detected_host_os=other ;;
esac
if [[ ( -n "${WHP_HOST_KERNEL:-}" && "$WHP_HOST_KERNEL" != "$host_kernel" ) ||
      ( -n "${WHP_HOST_ARCH:-}" && "$WHP_HOST_ARCH" != "$host_arch" ) ]]; then
    printf 'error: stale native LLVM host snapshot: kernel=%s/%s architecture=%s/%s\n' \
        "${WHP_HOST_KERNEL:-<unset>}" "$host_kernel" \
        "${WHP_HOST_ARCH:-<unset>}" "$host_arch" >&2
    exit 1
fi
if [[ -z "$host_os" ]]; then
    host_os="$detected_host_os"
elif [[ "$host_os" != "$detected_host_os" ]]; then
    printf 'error: stale native LLVM host OS: snapshot=%s actual=%s (%s)\n' \
        "$host_os" "$detected_host_os" "$host_kernel" >&2
    exit 1
fi
unset detected_host_os
# WHP_NATIVE_LLVM_HOST_IDENTITY_END

if [[ "$NATIVE_LLVM_ENABLE_LLDB" == auto ]]; then
    case "$host_os" in
        macos) NATIVE_LLVM_ENABLE_LLDB=1 ;;
        *) NATIVE_LLVM_ENABLE_LLDB=0 ;;
    esac
fi
# Automatic replay is subordinate to an already requested ASan check.
# It must not activate validation or enable a debugger on its own.
if [[ "$NATIVE_LLVM_ASAN_AUTO_DEBUG" == auto ]]; then
    NATIVE_LLVM_ASAN_AUTO_DEBUG=0
    if [[ "$host_os" == macos && "$NATIVE_LLVM_ENABLE_LLDB" == 1 &&
          "$NATIVE_LLVM_VALIDATE_ASAN" == 1 ]]; then
        NATIVE_LLVM_ASAN_AUTO_DEBUG=1
    fi
fi
if [[ "$NATIVE_LLVM_ASAN_AUTO_DEBUG" == 1 &&
      "$NATIVE_LLVM_ENABLE_LLDB" != 1 ]]; then
    printf 'error: auto-debug requires NATIVE_LLVM_ENABLE_LLDB=1\n' >&2
    exit 1
fi
printf 'WHP native LLVM LLDB: %s (ASan replay: %s)\n' \
    "$([[ "$NATIVE_LLVM_ENABLE_LLDB" == 1 ]] && printf enabled || printf disabled)" \
    "$([[ "$NATIVE_LLVM_ASAN_AUTO_DEBUG" == 1 ]] && printf enabled || printf disabled)" >&2

case "$host_arch" in
    arm64e)
        [[ "$host_os" == macos ]] || { printf 'error: arm64e native host requires macOS\n' >&2; exit 1; }
        host_tag=aarch64
        darwin_cmake_arch=arm64
        llvm_target=AArch64
        smoke_macro=__aarch64__
        ;;
    arm64|aarch64)
        host_tag=aarch64
        darwin_cmake_arch=arm64
        llvm_target=AArch64
        smoke_macro=__aarch64__
        ;;
    x86_64|amd64)
        host_tag=x86_64
        darwin_cmake_arch=x86_64
        llvm_target=X86
        smoke_macro=__x86_64__
        ;;
    *)
        printf 'error: unsupported native LLVM host architecture: %s\n' "$host_arch" >&2
        exit 1
        ;;
esac
case "$host_os" in
    macos) host_platform=apple-darwin ;;
    linux) host_platform=linux ;;
    *)
        printf '%s\n' \
            'error: WHP native LLVM bootstrap does not support this host OS.' \
            "detected OS: $host_os" \
            "kernel:      $host_kernel" \
            "architecture: $host_arch" >&2
        exit 1
        ;;
esac

# Capture native system data before selecting any seed compiler or SDK.
if [[ "$host_os" == macos ]]; then
    host_product_version="$(macos_system_product_version)" || exit 1
fi

# WHP_NATIVE_LLVM_PLATFORM_MENU_GUARD_BEGIN
# The macOS-only ABI/ASan menu settings must never be accepted as no-ops on
# another host. An automatic ASan request remains host-sensitive by design.
if [[ "$host_os" != macos ]]; then
    if [[ "$llvm_tsan_objc" == ON ]]; then
        printf '%s\n' 'error: NATIVE_LLVM_TSAN_OBJC=1 requires native macOS' >&2
        exit 1
    fi
    if [[ "$llvm_tsan_objcxx" == ON ]]; then
        printf '%s\n' 'error: NATIVE_LLVM_TSAN_OBJCXX=1 requires native macOS' >&2
        exit 1
    fi
    if [[ "$llvm_tsan_libffi" == ON ]]; then
        printf '%s\n' 'error: NATIVE_LLVM_TSAN_LIBFFI=1 requires native macOS' >&2
        exit 1
    fi
    if [[ "${NATIVE_LLVM_MACOS_ARCH:-auto}" != auto ]]; then
        printf 'error: NATIVE_LLVM_MACOS_ARCH=%s requires a macOS native LLVM host (detected %s)\n' \
            "$NATIVE_LLVM_MACOS_ARCH" "$host_os" >&2
        exit 1
    fi
    if [[ "$native_llvm_asan_setting" == 1 ]]; then
        printf 'error: NATIVE_LLVM_VALIDATE_ASAN=1 requires a macOS native LLVM host (detected %s)\n' \
            "$host_os" >&2
        exit 1
    fi
fi
# WHP_NATIVE_LLVM_PLATFORM_MENU_GUARD_END
whp_native_llvm_sanitizer_policy || exit 1
if [[ "$host_os" == macos ]]; then
    printf 'WHP native LLVM sanitizer runtimes: %s\n' "$llvm_build_sanitizers" >&2
fi

# Cap expensive LLVM compile and TableGen work independently of -j and links.
# Scheduling controls do not affect the installed compiler ABI or cache key.
if [[ "$host_os" == macos ]]; then
    [[ -n "${NATIVE_LLVM_COMPILE_JOBS:-}" ]] || LLVM_COMPILE_JOBS=auto
    [[ -n "${NATIVE_LLVM_TABLEGEN_JOBS:-}" ]] || LLVM_TABLEGEN_JOBS=1
fi
for pool_name in COMPILE TABLEGEN; do
    pool_var="LLVM_${pool_name}_JOBS"
    pool_jobs="${!pool_var}"
    if [[ "$pool_jobs" == auto ]]; then
        # Explicit auto overrides must match omitted menu values on each OS.
        case "$host_os:$pool_name" in
            # Scale with the power profile and RAM, never below the former
            # fixed 2, at the larger per-job estimate for LLVM sources.
            macos:COMPILE)
                pool_jobs=$("${PYTHON:-python3}" "$SCRIPT_DIR/job-budget.py" \
                    --llvm-compile-pool) || exit 1 ;;
            macos:TABLEGEN) pool_jobs=1 ;;
            *) pool_jobs="" ;;
        esac
        printf -v "$pool_var" '%s' "$pool_jobs"
    fi
    pool_jobs_re='^(0|[1-9][0-9]*)$'
    if [[ -n "$pool_jobs" && ! "$pool_jobs" =~ $pool_jobs_re ]]; then
        printf 'error: NATIVE_LLVM_%s_JOBS must be 0 or a positive integer: %s\n' \
            "$pool_name" "$pool_jobs" >&2
        exit 1
    fi
    if [[ "$pool_jobs" == 0 ]]; then
        printf -v "$pool_var" "%s" ""
    fi
done
unset pool_name pool_var pool_jobs
# Links share the RAM the compile pool leaves; explicit link counts win.
if [[ "$host_os" == macos && ( -z "${NATIVE_LLVM_LINK_JOBS:-}" ||
      "${NATIVE_LLVM_LINK_JOBS:-}" == auto ) ]]; then
    LLVM_LINK_JOBS=$("${PYTHON:-python3}" "$SCRIPT_DIR/job-budget.py" \
        --llvm-link-pool --compile-pool "${LLVM_COMPILE_JOBS:-0}") || exit 1
    if [[ ! "$LLVM_LINK_JOBS" =~ ^[1-9][0-9]*$ ]]; then
        printf 'error: LLVM link pool budget is not a positive integer: %s\n' \
            "$LLVM_LINK_JOBS" >&2
        exit 1
    fi
fi

printf 'WHP native LLVM pools: compile=%s, link=%s, tablegen=%s\n' \
    "${LLVM_COMPILE_JOBS:-unlimited}" "$LLVM_LINK_JOBS" \
    "${LLVM_TABLEGEN_JOBS:-unlimited}" >&2
host_id="$host_tag-$host_platform"
source "$SCRIPT_DIR/whp-build/llvm-host-allocator.bash"
whp_select_llvm_host_allocator "$host_os" || exit 1

cleanup()
{
    local status=$?
    [[ -z "$stage_root" ]] || rm -rf "$stage_root"
    exit "$status"
}
trap cleanup EXIT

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

# Git and basic host utilities are needed to inspect the pinned source
# and validate an existing toolchain; CMake is rebuild-only.
for tool in git sed mkdir mv rm ln mktemp; do
    command -v "$tool" >/dev/null 2>&1 || {
        printf 'error: native LLVM bootstrap dependency not found: %s\n' "$tool" >&2
        exit 1
    }
done
# Ninja executes only LLVM's CMake build graph. Do not require it merely
# to validate and reuse a previously installed native toolchain.

# The normal QEMU build enables compiler caching later in builder.sh. Native
# LLVM is bootstrapped before that handoff, so opt it into the same cache policy
# explicitly. This avoids reparsing LLVM/Clang's large C++ headers on cache hits
# without changing Clang parser semantics or making cache state part of the
# installed toolchain ABI.
COMPILER_CACHE="${COMPILER_CACHE:-auto}"
case "$COMPILER_CACHE" in
    auto|ccache|sccache|none) ;;
    *)
        printf 'error: COMPILER_CACHE must be auto, ccache, sccache, or none: %s\n' \
            "$COMPILER_CACHE" >&2
        exit 1
        ;;
esac

compiler_cache_cmd="${WHP_COMPILER_CACHE_CMD:-}"
# Cache selection is explicit policy, not evidence from a previous stage.
if [[ -n "$compiler_cache_cmd" ]]; then
    if [[ "$COMPILER_CACHE" == none ]]; then
        printf 'error: COMPILER_CACHE=none conflicts with WHP_COMPILER_CACHE_CMD\n' >&2
        exit 1
    fi
    if [[ "$COMPILER_CACHE" != auto &&
          "${compiler_cache_cmd##*/}" != "$COMPILER_CACHE" ]]; then
        printf 'error: COMPILER_CACHE=%s conflicts with WHP_COMPILER_CACHE_CMD=%s\n' \
            "$COMPILER_CACHE" "$compiler_cache_cmd" >&2
        exit 1
    fi
fi
if [[ -z "$compiler_cache_cmd" ]]; then
    case "$COMPILER_CACHE" in
        auto)
            compiler_cache_cmd="$(command -v ccache 2>/dev/null || true)"
            if [[ -z "$compiler_cache_cmd" ]]; then
                compiler_cache_cmd="$(command -v sccache 2>/dev/null || true)"
            fi
            ;;
        ccache|sccache)
            compiler_cache_cmd="$(command -v "$COMPILER_CACHE" 2>/dev/null || true)"
            if [[ -z "$compiler_cache_cmd" ]]; then
                printf 'error: requested compiler cache is not installed: %s\n' \
                    "$COMPILER_CACHE" >&2
                exit 1
            fi
            ;;
        none)
            compiler_cache_cmd=""
            ;;
    esac
fi

cmake_compiler_launcher_args=(
    -DCMAKE_C_COMPILER_LAUNCHER=
    -DCMAKE_CXX_COMPILER_LAUNCHER=
)
if [[ -n "$compiler_cache_cmd" ]]; then
    case "$compiler_cache_cmd" in
        *' '*)
            printf 'error: WHP_COMPILER_CACHE_CMD must name one executable: %s\n' \
                "$compiler_cache_cmd" >&2
            exit 1
            ;;
        */*)
            [[ -x "$compiler_cache_cmd" ]] || {
                printf 'error: compiler cache is not executable: %s\n' \
                    "$compiler_cache_cmd" >&2
                exit 1
            }
            ;;
        *)
            resolved_cache="$(command -v "$compiler_cache_cmd" 2>/dev/null || true)"
            [[ -n "$resolved_cache" ]] || {
                printf 'error: compiler cache is not executable: %s\n' \
                    "$compiler_cache_cmd" >&2
                exit 1
            }
            compiler_cache_cmd="$resolved_cache"
            unset resolved_cache
            ;;
    esac

    cache_build_dir="${BUILD_DIR:-$SOURCE_DIR/build}"
    WHP_COMPILER_CACHE_ROOT="${WHP_COMPILER_CACHE_ROOT:-$(dirname -- "$cache_build_dir")/.whp-compiler-cache}"
    cache_tag="$host_kernel-$host_arch"
    cache_base="${compiler_cache_cmd##*/}"
    source "$SCRIPT_DIR/whp-build/compiler-cache-policy.sh"
    whp_compiler_cache_budget "$cache_base" || exit 1
    case "$cache_base" in
        ccache)
            CCACHE_DIR="${CCACHE_DIR:-$WHP_COMPILER_CACHE_ROOT/ccache-$cache_tag}"
            export CCACHE_DIR
            ;;
        sccache)
            SCCACHE_DIR="${SCCACHE_DIR:-$WHP_COMPILER_CACHE_ROOT/sccache-$cache_tag}"
            export SCCACHE_DIR
            source "$SCRIPT_DIR/whp-build/sccache-policy.sh"
            whp_sccache_memory_policy
            ;;
        *)
            printf 'error: unsupported compiler cache command: %s\n' \
                "$compiler_cache_cmd" >&2
            exit 1
            ;;
    esac
    WHP_COMPILER_CACHE_CMD="$compiler_cache_cmd"
    export WHP_COMPILER_CACHE_CMD WHP_COMPILER_CACHE_ROOT
    # Direct bootstrap invocations can inherit a stale success flag even
    # though build.sh clears it. Only the pinned managed executable with
    # matching source/profile metadata may enable PCH consumer caching.
    # On failure, retain ordinary C caching and bypass sccache for C++ PCH.
    if [[ "${WHP_MANAGED_SCCACHE:-0}" == 1 ]]; then
        if [[ "$cache_base" != sccache ]] ||
           ! "${PYTHON:-python3}" "$SOURCE_DIR/scripts/ensure-sccache.py" \
                --build-dir "$cache_build_dir" \
                --verify-executable "$compiler_cache_cmd"; then
            printf '%s\n' \
                'WHP native LLVM: unverified managed sccacher marker; disabling cached C++ PCH consumers' >&2
            unset WHP_MANAGED_SCCACHE
        fi
    fi
    cmake_compiler_launcher_args=(
        "-DCMAKE_C_COMPILER_LAUNCHER=$compiler_cache_cmd"
        "-DCMAKE_CXX_COMPILER_LAUNCHER=$compiler_cache_cmd"
    )
    printf 'WHP native LLVM compiler cache: %s (%s)\n' \
        "$cache_base" "$WHP_COMPILER_CACHE_ROOT" >&2
elif [[ "$COMPILER_CACHE" == none ]]; then
    CCACHE_DISABLE=1
    export CCACHE_DISABLE
    printf 'WHP native LLVM compiler cache: disabled\n' >&2
fi

cmake_host_args=()
cmake_darwin_runtime_args=()
darwin_runtime_native_arch_only=OFF
darwin_arm64e_compat_builtins=OFF
sdkroot=""
sdk_header_sha256=""
deployment_target=""

native_llvm_sdk_header_fingerprint()
{
    local result
    # The bootstrap already admits a native Python. Hash the same actual
    # header bytes without assuming an Apple-installed shasum implementation.
    result=$("${PYTHON:-python3}" -c 'import hashlib, sys; from pathlib import Path; print(hashlib.sha256(Path(sys.argv[1]).read_bytes()).hexdigest())' \
        "$1/usr/include/TargetConditionals.h") || return 1
    [[ "$result" =~ ^[0-9a-f]{64}$ ]] || return 1
    printf '%s\n' "$result"
}
# WHP_NATIVE_LLVM_GCC_SEED_BEGIN
# LLVM's host compiler otherwise varies with the build machine. The pinned GCC
# fork gives every Linux host the same one. It then passes through the normal
# explicit-seed admission below, and its revision is part of the LLVM marker.
case "${NATIVE_LLVM_BOOTSTRAP_COMPILER:-auto}" in
    auto) ;;
    gcc)
        if [[ -n "${NATIVE_LLVM_BOOTSTRAP_CC:-}${NATIVE_LLVM_BOOTSTRAP_CXX:-}" ]]; then
            printf '%s\n' \
                'error: NATIVE_LLVM_BOOTSTRAP_COMPILER=gcc conflicts with an explicit' \
                'NATIVE_LLVM_BOOTSTRAP_CC or NATIVE_LLVM_BOOTSTRAP_CXX.' >&2
            exit 1
        fi
        native_gcc_dir="$("$SCRIPT_DIR/bootstrap-native-gcc.sh")" || exit 1
        NATIVE_LLVM_BOOTSTRAP_CC="$native_gcc_dir/bin/gcc"
        NATIVE_LLVM_BOOTSTRAP_CXX="$native_gcc_dir/bin/g++"
        unset native_gcc_dir
        ;;
    *)
        printf 'error: NATIVE_LLVM_BOOTSTRAP_COMPILER must be auto or gcc: %s\n' \
            "$NATIVE_LLVM_BOOTSTRAP_COMPILER" >&2
        exit 1
        ;;
esac
# WHP_NATIVE_LLVM_GCC_SEED_END
# WHP_NATIVE_LLVM_SEED_SELECTION_BEGIN
# Do not probe an unrelated default compiler when an explicit LLVM seed is
# selected. Explicit overrides must still pass the normal native adapter
# compile/link/run check. CC_FOR_BUILD may reuse build.sh's admitted C seed;
# inherited CXX_FOR_BUILD is rechecked via cxx.sh because standalone
# bootstrap has not necessarily validated its native C++17/SDK ABI.
if [[ -n "${NATIVE_LLVM_BOOTSTRAP_CC:-}" ]]; then
    bootstrap_cc="$(WHP_CC_SEED="$NATIVE_LLVM_BOOTSTRAP_CC" \
        "$SEEDS_DIR/cc.sh" --print-cc)" || exit 1
elif [[ -n "${CC_FOR_BUILD:-}" ]]; then
    # Standalone bootstrap may inherit CC_FOR_BUILD without build.sh having
    # admitted it. Reuse the same native compile/link/run and SDK probe as
    # the C++ handoff; a stale target wrapper must not bypass the seed policy.
    bootstrap_cc="$(WHP_CC_SEED="$CC_FOR_BUILD" \
        "$SEEDS_DIR/cc.sh" --print-cc)" || exit 1
else
    bootstrap_cc="$("$SEEDS_DIR/cc.sh" --print-cc)" || exit 1
fi
if [[ -n "${NATIVE_LLVM_BOOTSTRAP_CXX:-}" ]]; then
    bootstrap_cxx="$(WHP_CXX_SEED="$NATIVE_LLVM_BOOTSTRAP_CXX" \
        "$SEEDS_DIR/cxx.sh" --print-cxx)" || exit 1
elif [[ -n "${CXX_FOR_BUILD:-}" ]]; then
    # Standalone LLVM invocation may inherit CXX_FOR_BUILD without build.sh
    # having admitted it. Reuse the same native C++17 link/run and SDK probe.
    bootstrap_cxx="$(WHP_CXX_SEED="$CXX_FOR_BUILD" \
        "$SEEDS_DIR/cxx.sh" --print-cxx)" || exit 1
else
    bootstrap_cxx="$("$SEEDS_DIR/cxx.sh" --print-cxx)" || exit 1
fi
# WHP_NATIVE_LLVM_SEED_SELECTION_END

if [[ "$host_os" == macos ]]; then
    for tool in xcrun; do
        command -v "$tool" >/dev/null 2>&1 || {
            printf 'error: native LLVM macOS dependency not found: %s\n' "$tool" >&2
            exit 1
        }
    done
    # Standalone LLVM bootstrap can bypass macos-builder: check SDK origin.
    source "$SCRIPT_DIR/whp-build/macos-developer-tools.sh"
    if [[ -n "${SDKROOT:-}" ]]; then
        sdkroot="$SDKROOT"
        whp_apple_check_sdkroot "$sdkroot" || exit 1
    else
        sdkroot="$(whp_apple_find_sdk)" || exit 1
    fi
    host_deployment_target="$(macos_default_deployment_version "$host_product_version")" || exit 1
    deployment_target="${MACOSX_DEPLOYMENT_TARGET:-$host_deployment_target}"
    [[ -d "$sdkroot" ]] || {
        printf 'error: native LLVM macOS SDK does not exist: %s\n' "$sdkroot" >&2
        exit 1
    }
    # The standalone native LLVM entry can bypass macos-builder. Resolve SDK
    # symlinks before allowing the CMake host build to inherit SDKROOT.
    # iPhoneOS, iPadOS (iPhoneOS), and simulator SDKs belong to cross-target
    # toolchains, not the LLVM executables running on this macOS host.
    sdk_real_path="$(cd "$sdkroot" && pwd -P)" || exit 1
    case "${sdk_real_path##*/}" in
        MacOSX*.sdk) ;;
        *)
            printf 'error: native LLVM host build requires a MacOSX.sdk: %s\n' \
                "$sdkroot" >&2
            exit 1
            ;;
    esac
    # Use this same canonical SDK path for the parent CMake configuration and
    # the separately configured compiler-rt/builtins runtime projects.
    sdkroot="$sdk_real_path"
    unset sdk_real_path
    sdk_header_sha256="$(native_llvm_sdk_header_fingerprint "$sdkroot")" || {
        printf 'error: cannot fingerprint SDK header: %s/usr/include/TargetConditionals.h\n' "$sdkroot" >&2
        exit 1
    }
    # The standalone LLVM bootstrap does not always run through QEMU's
    # macos-builder policy. Do not pass a pre-Apple-Silicon deployment
    # target into CMake/compiler-rt even if an installed compiler accepts it.
    if [[ "$host_tag" == aarch64 ]]; then
        deployment_re='^[0-9]+(\.[0-9]+){0,2}$'
        if [[ ! "$deployment_target" =~ $deployment_re ]] ||
           (( 10#${deployment_target%%.*} < 11 )); then
            printf 'error: native LLVM arm64/arm64e deployment target must be macOS 11.0 or newer: %s\n' \
                "$deployment_target" >&2
            exit 1
        fi
    fi
    # Direct driver calls and runtime ExternalProjects must inherit the same
    # normalized SDK and deployment target as the explicit CMake arguments.
    export SDKROOT="$sdkroot" MACOSX_DEPLOYMENT_TARGET="$deployment_target"
fi
unset seed_cc seed_cxx

for compiler in "$bootstrap_cc" "$bootstrap_cxx"; do
    [[ -x "$compiler" ]] || command -v "$compiler" >/dev/null 2>&1 || {
        printf 'error: native LLVM bootstrap compiler is not executable: %s\n' "$compiler" >&2
        exit 1
    }
done

compiler_supports_macos_arch()
{
    local compiler="$1"
    local language="$2"
    local arch="$3"
    local output log status probe_source

    output="$(mktemp "${TMPDIR:-/tmp}/whp-native-llvm-arch.XXXXXX")" || return 1
    log="${output}.log"
    # An ignored -arch can produce a runnable Rosetta binary. Require the
    # effective C/C++ target ABI, macOS SDK and LP64 data model, not only a link.
    probe_source="$(cat <<'SOURCE'
#if !defined(__APPLE__) || !defined(__MACH__) || !defined(__ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__)
#error Native LLVM host tools require a macOS compiler target
#endif
#include <TargetConditionals.h>
#if !defined(TARGET_OS_OSX) || !TARGET_OS_OSX
#error Native LLVM host tools require macOS SDK headers
#endif
#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
#error Native LLVM host tools must not use iOS-family SDK headers
#endif
#if defined(TARGET_OS_IOS) && TARGET_OS_IOS
#error Native LLVM host tools must not use iOS SDK headers
#endif
#if defined(TARGET_OS_MACCATALYST) && TARGET_OS_MACCATALYST
#error Native LLVM host tools must not use Mac Catalyst SDK headers
#endif
#if defined(TARGET_OS_SIMULATOR) && TARGET_OS_SIMULATOR
#error Native LLVM host tools must not use simulator SDK headers
#endif
#if defined(TARGET_OS_DRIVERKIT) && TARGET_OS_DRIVERKIT
#error Native LLVM host tools must not use DriverKit SDK headers
#endif
#if defined(TARGET_OS_WATCH) && TARGET_OS_WATCH
#error Native LLVM host tools must not use watchOS SDK headers
#endif
#if defined(TARGET_OS_TV) && TARGET_OS_TV
#error Native LLVM host tools must not use tvOS SDK headers
#endif
#if defined(TARGET_OS_VISION) && TARGET_OS_VISION
#error Native LLVM host tools must not use visionOS SDK headers
#endif
typedef char whp_native_lp64[(sizeof(void *) == 8 && sizeof(long) == 8) ? 1 : -1];
SOURCE
)"
    case "$arch" in
        arm64)
            probe_source+=$'\n#if !defined(__aarch64__) || defined(__arm64e__)\n#error compiler did not select native arm64 Mach-O ABI\n#endif'
            ;;
        arm64e)
            # The arm64e path must still exercise authenticated indirect calls
            # in both languages, not merely test a compiler argument spelling.
            probe_source+=$'\n#if !defined(__arm64e__) || !defined(__PTRAUTH__)\n#error arm64e pointer-authentication ABI is not enabled\n#endif'
            probe_source+=$'\n#if !__has_feature(ptrauth_calls)\n#error arm64e indirect-call authentication is unavailable\n#endif'
            probe_source+=$'\nstatic int whp_arm64e_callback(void) { return 0; }\nint main(void) {\n    int (*volatile callback)(void) = whp_arm64e_callback;\n    return callback();\n}'
            ;;
        x86_64)
            probe_source+=$'\n#if !defined(__x86_64__) || defined(__arm64e__)\n#error compiler did not select native x86_64 Mach-O ABI\n#endif'
            ;;
        *)
            printf 'error: unsupported native LLVM macOS ABI probe architecture: %s\n' "$arch" >&2
            rm -f "$output"
            return 1
            ;;
    esac
    if [[ "$arch" != arm64e ]]; then
        probe_source+=$'\nint main(void) { return 0; }'
    fi

    # Surface the responsible stage and actual compiler/linker diagnostics.
    # Missing SDK/libSystem, wrong ISA and failing executable differ.
    if printf '%s\n' "$probe_source" |
        "$compiler" -arch "$arch" \
            -isysroot "$sdkroot" \
            "-mmacosx-version-min=$deployment_target" \
            -x "$language" - -o "$output" >"$log" 2>&1; then
        :
    else
        status=$?
        printf 'error: native macOS %s %s ABI compile/link failed (exit %s)\n' \
            "$language" "$arch" "$status" >&2
        printf '  compiler: %s\n  SDK: %s\n  deployment: %s\n' \
            "$compiler" "$sdkroot" "$deployment_target" >&2
        cat "$log" >&2
        printf '  expected SDK header: %s/usr/include/TargetConditionals.h\n' "$sdkroot" >&2
        printf '%s\n' '  compiler include search and header trace:' >&2
        printf '%s\n' '#include <TargetConditionals.h>' |
            "$compiler" -arch "$arch" -isysroot "$sdkroot" \
                "-mmacosx-version-min=$deployment_target" \
                -x "$language" -E -v -H - >/dev/null || true
        rm -f "$output" "$log"
        return 1
    fi
    if "$output" >"$log" 2>&1; then
        rm -f "$output" "$log"
        return 0
    else
        status=$?
        printf 'error: native macOS %s %s ABI executable failed (exit %s)\n' \
            "$language" "$arch" "$status" >&2
        printf '  compiler: %s\n  SDK: %s\n  deployment: %s\n' \
            "$compiler" "$sdkroot" "$deployment_target" >&2
        cat "$log" >&2
        rm -f "$output" "$log"
        return 1
    fi
}

if [[ "$host_os" == macos ]]; then
    # Only a successful explicit arm64e C *and* C++ admission may set this
    # local shortcut. Reuse it only inside this invocation, never on disk.
    macos_arm64e_prechecked=0
    requested_macos_arch="${NATIVE_LLVM_MACOS_ARCH:-auto}"
    case "$requested_macos_arch" in
        auto|arm64|arm64e|x86_64) ;;
        *)
            printf 'error: NATIVE_LLVM_MACOS_ARCH must be auto, arm64, arm64e, or x86_64: %s\n' \
                "$requested_macos_arch" >&2
            exit 1
            ;;
    esac

    case "$host_tag" in
        aarch64)
            case "$requested_macos_arch" in
                auto)
                    # The normal macOS Apple Silicon host ABI is arm64.
                    # Being able to compile and run an arm64e probe does not
                    # authorize changing the LLVM/LLDB host ABI. Keep pointer
                    # authentication ABI selection an explicit user choice.
                    darwin_cmake_arch=arm64
                    ;;
                arm64)
                    darwin_cmake_arch=arm64
                    ;;
                arm64e)
                    if ! compiler_supports_macos_arch "$bootstrap_cc" c arm64e ||
                       ! compiler_supports_macos_arch "$bootstrap_cxx" c++ arm64e; then
                        printf '%s\n' \
                            'error: requested native LLVM arm64e bootstrap is unsupported.' \
                            "C compiler:   $bootstrap_cc" \
                            "C++ compiler: $bootstrap_cxx" \
                            "SDK:          $sdkroot" \
                            "target:       $deployment_target" >&2
                        exit 1
                    fi
                    darwin_cmake_arch=arm64e
                    macos_arm64e_prechecked=1
                    ;;
                *)
                    printf 'error: requested native LLVM macOS architecture is not native to Apple Silicon: %s\n' \
                        "$requested_macos_arch" >&2
                    exit 1
                    ;;
            esac
            ;;
        x86_64)
            case "$requested_macos_arch" in
                auto|x86_64) darwin_cmake_arch=x86_64 ;;
                *)
                    printf 'error: requested native LLVM macOS architecture is not native to x86_64: %s\n' \
                        "$requested_macos_arch" >&2
                    exit 1
                    ;;
            esac
            ;;
    esac

    # The effective host compiler ABI is the selected macOS target, not just
    # the processor reported by uname. Probe both languages for the exact ABI.
    # Explicit arm64e already compiled, linked and executed both authenticated
    # function-pointer probes above. Do not repeat them a second time.
    if [[ "$macos_arm64e_prechecked" != 1 ]]; then
        if ! compiler_supports_macos_arch "$bootstrap_cc" c "$darwin_cmake_arch" ||
           ! compiler_supports_macos_arch "$bootstrap_cxx" c++ "$darwin_cmake_arch"; then
            printf 'error: native LLVM macOS host ABI is unavailable: %s\n' \
                "$darwin_cmake_arch" >&2
            exit 1
        fi
    else
        printf 'WHP native LLVM: reusing verified C/C++ arm64e host ABI\n' >&2
    fi
    printf 'WHP native LLVM macOS arch: %s\n' "$darwin_cmake_arch" >&2
    cmake_host_args=(
        -DLLVM_MACOS_HOST_SDK_RESOLVE=ON
        "-DLLVM_MACOS_HOST_EXPECTED_TARGETCONDITIONALS_SHA256=$sdk_header_sha256"
        -DLLVM_MACOS_EXPLICIT_DEFAULT_TRIPLE=ON
        "-DCMAKE_OSX_SYSROOT=$sdkroot"
        "-DCMAKE_OSX_ARCHITECTURES=$darwin_cmake_arch"
        "-DCMAKE_OSX_DEPLOYMENT_TARGET=$deployment_target"
    )
    # Runtime and builtins ExternalProjects must agree with the selected
    # native Mach-O ABI.  Only runtime-specific feature knobs stay separate.
    # This prevents compiler-rt's legacy i386 probes from entering an ARM64
    # or ARM64e native bootstrap; Clang's X86 cross backend remains available.
    darwin_runtime_native_arch_only=ON
    if [[ "$darwin_cmake_arch" == arm64e ]]; then
        darwin_arm64e_compat_builtins=ON
    fi
    # Separate builtins and runtimes CMake projects both load compiler-rt's
    # Darwin configuration. Neither should discover the iPhoneOS SDK while
    # building the native macOS host toolchain.
    darwin_external_cmake_args="-DCMAKE_OSX_SYSROOT=$sdkroot;-DCMAKE_OSX_ARCHITECTURES=$darwin_cmake_arch;-DCMAKE_OSX_DEPLOYMENT_TARGET=$deployment_target;-DCMAKE_C_COMPILER_LAUNCHER=$compiler_cache_cmd;-DCMAKE_CXX_COMPILER_LAUNCHER=$compiler_cache_cmd;-DCOMPILER_RT_DARWIN_NATIVE_ARCH_ONLY=ON;-DCOMPILER_RT_ENABLE_IOS=OFF"
    darwin_runtimes_cmake_args="$darwin_external_cmake_args;-DLLVM_MACOS_EXPLICIT_DEFAULT_TRIPLE=ON;-DCOMPILER_RT_TSAN_LIBFFI=$llvm_tsan_libffi;-DCOMPILER_RT_TSAN_OBJCXX=$llvm_tsan_objcxx;-DCOMPILER_RT_TSAN_OBJC=$llvm_tsan_objc"
    for compiler_rt_option in \
        -DCOMPILER_RT_ENABLE_MACCATALYST=OFF \
        -DCOMPILER_RT_ENABLE_WATCHOS=OFF \
        -DCOMPILER_RT_ENABLE_TVOS=OFF \
        -DCOMPILER_RT_ENABLE_XROS=OFF \
        -DCOMPILER_RT_BUILD_XRAY=OFF \
        -DCOMPILER_RT_BUILD_CTX_PROFILE=OFF \
        -DCOMPILER_RT_BUILD_MEMPROF=OFF \
        -DCOMPILER_RT_BUILD_ORC=OFF \
        -DCOMPILER_RT_BUILD_GWP_ASAN=OFF \
        -DCOMPILER_RT_INCLUDE_TESTS=OFF \
        "-DCOMPILER_RT_BUILD_SANITIZERS=$llvm_build_sanitizers" \
        -DCOMPILER_RT_BUILD_LIBFUZZER=ON \
        -DCOMPILER_RT_BUILD_PROFILE=ON; do
        darwin_runtimes_cmake_args="${darwin_runtimes_cmake_args};${compiler_rt_option}"
    done
    cmake_darwin_runtime_args=(
        "-DRUNTIMES_CMAKE_ARGS=$darwin_runtimes_cmake_args"
        "-DBUILTINS_CMAKE_ARGS=$darwin_external_cmake_args;-DCOMPILER_RT_DARWIN_ARM64E_COMPAT_BUILTINS=$darwin_arm64e_compat_builtins"
    )
fi

compiler_supports_cxx_standard()
{
    local standard="$1"
    local candidate
    local minimum_cplusplus
    local standards=()
    local probe_source

    # A C++11 constexpr declaration alone cannot distinguish C++17/20/23.
    # Read real C++ standard-library headers and verify the requested mode
    # before admitting a driver to LLVM's native host build.
    case "$standard" in
        17)
            minimum_cplusplus=201703
            standards=(c++17)
            ;;
        20)
            minimum_cplusplus=202002
            standards=(c++20)
            ;;
        23)
            minimum_cplusplus=202302
            standards=(c++23)
            ;;
        26)
            minimum_cplusplus=202400
            standards=(c++26 c++2c)
            ;;
        *)
            return 1
            ;;
    esac

    probe_source="$(cat <<SOURCE
#include <cstddef>
#include <cstdlib>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>
#if !defined(__cplusplus) || __cplusplus < ${minimum_cplusplus}L
#error selected compiler did not enable the requested C++ language mode
#endif
static_assert(std::is_same_v<std::vector<int>::value_type, int>);
static_assert(sizeof(std::string) > 0);
constexpr std::size_t whp_cxx_standard_probe = sizeof(std::vector<int>);
SOURCE
)" || return 1

    for candidate in "${standards[@]}"; do
        if [[ "$host_os" == macos ]]; then
            if printf '%s\n' "$probe_source" |
                "$bootstrap_cxx" -arch "$darwin_cmake_arch" \
                    "-std=$candidate" -isysroot "$sdkroot" \
                    "-mmacosx-version-min=$deployment_target" \
                    -x c++ -c - -o /dev/null >/dev/null 2>&1; then
                return 0
            fi
        elif printf '%s\n' "$probe_source" |
            "$bootstrap_cxx" "-std=$candidate" -x c++ -c - -o /dev/null \
                >/dev/null 2>&1; then
            return 0
        fi
    done
    return 1
}
if ! compiler_supports_cxx_standard "$LLVM_CXX_STANDARD"; then
    printf '%s\n' \
        'error: native LLVM bootstrap C++ compiler does not support the selected standard.' \
        "compiler: $bootstrap_cxx" \
        "standard: C++$LLVM_CXX_STANDARD" >&2
    exit 1
fi
printf 'WHP native LLVM C++ standard: C++%s\n' "$LLVM_CXX_STANDARD" >&2

# WHP_NATIVE_LLVM_PROFILE_DIR_BEGIN
# The CPU-family host ID is not the selected Mach-O ABI. New Apple
# Silicon profiles have distinct paths, while a verified legacy profile
# can keep its absolute CMake/Ninja paths and avoid recompiling LLVM.
native_llvm_legacy_profile_matches()
{
    local profile="$1" arch="$2" cache marker evidence=0
    cache="$profile/work/llvm-build/CMakeCache.txt"
    marker="$profile/install/.whp-native-llvm"
    if [[ -f "$cache" ]]; then
        [[ "$(grep -E '^CMAKE_OSX_ARCHITECTURES:[^=]+=' "$cache")" =~ ^CMAKE_OSX_ARCHITECTURES:[^=]+="$arch"$ ]] || return 1
        evidence=1
    fi
    if [[ -f "$marker" ]]; then
        [[ "$(grep '^MACOS_BOOTSTRAP_ARCH=' "$marker")" == "MACOS_BOOTSTRAP_ARCH=$arch" ]] || return 1
        evidence=1
    fi
    [[ "$evidence" == 1 ]]
}

llvm_profile_id="$host_id$llvm_allocator_suffix"
llvm_component_dir=
if [[ -z "${NATIVE_LLVM_DIR:-}" || -z "${NATIVE_LLVM_WORK_DIR:-}" ]]; then
    llvm_component_dir=$(WHP_HOST_KERNEL="$host_kernel" WHP_HOST_ARCH="$host_arch" \
        "${PYTHON:-python3}" "$SOURCE_DIR/scripts/whp-build/portable-build.py" \
        --print-component-dir llvm) || exit 1
fi
if [[ "$host_os" == macos && "$host_tag" == aarch64 ]]; then
    legacy_profile_id="$llvm_profile_id"
    llvm_profile_id="$darwin_cmake_arch-$host_platform$llvm_allocator_suffix"
    # Do not move a CMake build tree: its cached paths are absolute.
    # Use only an exact, unambiguous legacy ABI and only when neither
    # directory is explicitly overridden or a new profile already exists.
    if [[ -z "${NATIVE_LLVM_DIR:-}" && -z "${NATIVE_LLVM_WORK_DIR:-}" &&
          -z "${NATIVE_LLVM_BUILD_DIR:-}" &&
          ! -e "$llvm_component_dir/$llvm_profile_id" &&
          ! -L "$llvm_component_dir/$llvm_profile_id" ]] &&
       native_llvm_legacy_profile_matches "$llvm_component_dir/$legacy_profile_id" "$darwin_cmake_arch"; then
        llvm_profile_id="$legacy_profile_id"
        printf 'WHP native LLVM: preserving verified %s incremental directory %s\n' \
            "$darwin_cmake_arch" "$llvm_component_dir/$llvm_profile_id" >&2
    fi
fi
TOOLCHAIN_DIR="${NATIVE_LLVM_DIR:-$llvm_component_dir/$llvm_profile_id/install}"
TOOLCHAIN_WORK_DIR="${NATIVE_LLVM_WORK_DIR:-$llvm_component_dir/$llvm_profile_id/work}"
LLVM_BUILD_DIR="${NATIVE_LLVM_BUILD_DIR:-$TOOLCHAIN_WORK_DIR/llvm-build}"
# WHP_NATIVE_LLVM_PROFILE_DIR_END

# The pinned Mach-O LLD now implements arm64e authenticated relocations.
# Reuse it only after proving the actual installed binary can emit an
# authenticated chained fixup. A trivial main() link is insufficient.
# Reset the CMake linker cache before choosing a linker for this rebuild.
WHP_ARM64E_USE_LLD="${WHP_ARM64E_USE_LLD:-0}"
case "$WHP_ARM64E_USE_LLD" in
    0|1) ;;
    *)
        printf 'error: WHP_ARM64E_USE_LLD must be 0 or 1\n' >&2
        exit 1
        ;;
esac

whp_bootstrap_arm64e_lld_auth_probe()
{
    "$BASH" "$SOURCE_DIR/scripts/whp-build/arm64e-lld-probe.bash" \
        "$bootstrap_cc" "$sdkroot" "$deployment_target" \
        "$TOOLCHAIN_DIR/bin/ld64.lld" "$TOOLCHAIN_DIR/bin/llvm-objdump"
}

bootstrap_lld_arch_ok=1
if [[ "$host_os" == macos && "$darwin_cmake_arch" == arm64e ]]; then
    bootstrap_lld_arch_ok=0
    if [[ "$WHP_ARM64E_USE_LLD" == 1 ]] &&
       whp_bootstrap_arm64e_lld_auth_probe; then
        bootstrap_lld_arch_ok=1
    elif [[ "$WHP_ARM64E_USE_LLD" == 1 ]]; then
        printf 'warning: previous arm64e ld64.lld failed authenticated relocation probe; using Apple ld for LLVM bootstrap\n' >&2
    fi
fi
# Inspect the actual Mach-O output. An explicit inspector is authoritative;
# otherwise prefer the previous pinned LLVM, a PATH tool, and finally the
# selected Xcode/CLT lipo. Retry only an unavailable/nonfunctional inspector,
# never a successful report that disagrees with the requested architecture.
native_llvm_macho_archs()
{
    local file="$1" candidate tool archs status
    local arch_report='^[[:space:]]*[[:alnum:]_]+([[:space:]]+[[:alnum:]_]+)*[[:space:]]*$'
    local candidates=()
    if [[ -n "${LIPO:-}" ]]; then
        candidates=("$LIPO")
    else
        if [[ -n "${TOOLCHAIN_DIR:-}" ]]; then
            candidates+=("$TOOLCHAIN_DIR/bin/llvm-lipo")
        fi
        candidates+=(llvm-lipo lipo whp-xcode-lipo-fallback)
    fi
    for candidate in "${candidates[@]}"; do
        if [[ "$candidate" == whp-xcode-lipo-fallback && -z "${LIPO:-}" ]]; then
            tool=$(whp_apple_find_tool lipo system 2>/dev/null) || continue
        else
            tool=$(command -v "$candidate" 2>/dev/null) || continue
        fi
        [[ -f "$tool" && -x "$tool" ]] || continue
        if archs=$("$tool" -archs "$file" 2>/dev/null); then
            if [[ "$archs" =~ $arch_report ]]; then
                printf '%s\n' "$archs"
                return 0
            fi
        else
            status=$?
            if whp_wrapped_failure_signal "$status" >/dev/null; then
                return "$status"
            fi
        fi
    done
    printf 'error: no usable Mach-O architecture inspector for %s (LIPO=%s)\n' \
        "$file" "${LIPO:-auto}" >&2
    return 1
}

# A successful driver exit is not enough; require a clean native output.
bootstrap_lld_link_probe()
{
    local probe_dir probe_output probe_log probe_archs
    probe_dir="$(mktemp -d "${TMPDIR:-/tmp}/whp-llvm-lld-probe.XXXXXX")" || return 1
    probe_output="$probe_dir/probe"
    probe_log="$probe_dir/link.log"
    if ! printf 'int main(void) { return 0; }\n' |
        PATH="$TOOLCHAIN_DIR/bin:$PATH" \
            "$bootstrap_cxx" -arch "$darwin_cmake_arch" -fuse-ld=lld \
            "--ld-path=$TOOLCHAIN_DIR/bin/ld64.lld" \
            -isysroot "$sdkroot" \
            "-mmacosx-version-min=$deployment_target" \
            -x c++ - -o "$probe_output" >"$probe_log" 2>&1 ||
        [[ ! -s "$probe_output" || ! -x "$probe_output" ]] ||
        grep -Eiq 'warning:.*(incompatible|wrong architecture|ignoring file|unknown (argument|option)|unused (argument|option)|argument unused|ignoring (argument|option)|unsupported (argument|option))' "$probe_log"; then
        cat "$probe_log" >&2
        rm -rf -- "$probe_dir"
        return 1
    fi
    if ! probe_archs="$(native_llvm_macho_archs "$probe_output")" ||
        ! [[ "$probe_archs" =~ ^[[:space:]]*"$darwin_cmake_arch"[[:space:]]*$ ]] ||
        ! "$probe_output" >/dev/null 2>&1; then
        cat "$probe_log" >&2
        rm -rf -- "$probe_dir"
        return 1
    fi
    # Non-ABI warnings (for example, duplicate libraries) are informative,
    # not sufficient evidence to reject a runnable, correctly sliced link.
    [[ ! -s "$probe_log" ]] || cat "$probe_log" >&2
    rm -rf -- "$probe_dir"
    return 0
}

bootstrap_linker_args=()
bootstrap_linker_args+=(
    -DLLVM_USE_LINKER=
    -DLLVM_USE_LINKER_PATH=
    -DCMAKE_EXE_LINKER_FLAGS=
    -DCMAKE_SHARED_LINKER_FLAGS=
    -DCMAKE_MODULE_LINKER_FLAGS=
)
bootstrap_linker_name=system
if [[ "$host_os" == macos && "$bootstrap_lld_arch_ok" == 1 &&
      -x "$TOOLCHAIN_DIR/bin/ld64.lld" ]]; then
    # First prove the installed linker can emit a real native executable.
    # Optional worker settings do not determine the base linker selection.
    if bootstrap_lld_link_probe; then
        PATH="$TOOLCHAIN_DIR/bin:$PATH"
        export PATH
        bootstrap_linker_name="$TOOLCHAIN_DIR/bin/ld64.lld"

        # Never forward optional input-prefetch knobs into global CMake
        # linker flags. Configure and compiler-rt exercise other link modes.
        bootstrap_linker_args=(
            -DLLVM_USE_LINKER=lld
            "-DLLVM_USE_LINKER_PATH=$bootstrap_linker_name"
            -DCMAKE_EXE_LINKER_FLAGS=
            -DCMAKE_SHARED_LINKER_FLAGS=
            -DCMAKE_MODULE_LINKER_FLAGS=
        )
    fi
fi
# An incremental Release cache retains link flags after ambient LDFLAGS are
# erased. Clear each linker class for both Apple ld and Mach-O LLD.
bootstrap_linker_args+=(
    # LLVM_ENABLE_LLD selects the linker used to build LLVM; it does not
    # decide whether the LLD project itself is built. Our explicit
    # LLVM_USE_LINKER/LLVM_USE_LINKER_PATH selection owns that decision.
    # A stale ON otherwise overrides system ld or conflicts with the path.
    -DLLVM_ENABLE_LLD=OFF
    -DCMAKE_STATIC_LINKER_FLAGS=
    -DCMAKE_EXE_LINKER_FLAGS_RELEASE=
    -DCMAKE_SHARED_LINKER_FLAGS_RELEASE=
    -DCMAKE_MODULE_LINKER_FLAGS_RELEASE=
    -DCMAKE_STATIC_LINKER_FLAGS_RELEASE=
)
printf 'WHP native LLVM bootstrap linker: %s\n' "$bootstrap_linker_name" >&2

# LLVM is a host build tool. Keep Release/NDEBUG and use -O2 instead of
# CMake's usual -O3 to reduce bootstrap optimization cost. Avoid implicit CPU
# model tuning: the installed-toolchain cache key records only the host arch.
# QEMU's host-object tuning policy remains independent of this bootstrap.
llvm_bootstrap_cflags='-O2 -DNDEBUG'
llvm_bootstrap_cxxflags='-O2 -DNDEBUG'
# LLVM Support is built by the seed pair before clang-tblgen can generate
# resource headers. Its hash implementations have portable paths when a
# seed lacks usable NEON headers. Keep the selected macOS ABI in either case.
macos_neon_codegen_usable()
{
    (
        local compiler="$1" language="$2" lipo="$3" work archs
        shift 3
        unset CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH OBJC_INCLUDE_PATH
        unset COMPILER_PATH GCC_EXEC_PREFIX
        work="$(mktemp -d "${TMPDIR:-/tmp}/whp-neon-codegen.XXXXXX")" || exit 1
        trap 'rm -rf -- "$work"' EXIT
        # A syntax-only pass can miss backend failures or emit no object.
        # Keep the selected CPU/ABI baseline and exercise the real optimizer.
        printf '%s\n' \
            '#include <arm_neon.h>' \
            '#ifndef __ARM_NEON' \
            '#error missing AArch64 NEON support' \
            '#endif' \
            'uint8x16_t whp_seed_neon_xor(uint8x16_t a, uint8x16_t b) {' \
            '    return veorq_u8(a, b);' \
            '}' |
            "$compiler" -arch "$darwin_cmake_arch" -isysroot "$sdkroot" \
                "-mmacosx-version-min=$deployment_target" \
                -O2 -DNDEBUG -Werror "$@" -x "$language" -c - \
                -o "$work/neon.o" >"$work/compile.log" 2>&1 || {
                    cat "$work/compile.log" >&2
                    exit 1
                }
        [[ -s "$work/neon.o" ]] || {
            printf 'NEON probe produced no object: %s (%s)\n' "$compiler" "$language" >&2
            exit 1
        }
        if [[ -n "$lipo" ]]; then
            archs="$("$lipo" -archs "$work/neon.o")" || exit 1
        else
            archs="$(native_llvm_macho_archs "$work/neon.o")" || exit 1
        fi
        if [[ ! "$archs" =~ ^[[:space:]]*"$darwin_cmake_arch"[[:space:]]*$ ]]; then
            printf 'NEON probe produced %s, expected single %s slice\n' \
                "$archs" "$darwin_cmake_arch" >&2
            exit 1
        fi
    )
}

macos_seed_has_neon()
{
    local compiler="$1" language="$2" resource_dir=''
    local lipo="${3:-}"

    # Check the seed's existing resource headers, not the ungenerated LLVM
    # tree or the destination of the compiler currently being bootstrapped.
    resource_dir="$("$compiler" -print-resource-dir 2>/dev/null)" || return 1
    [[ -n "$resource_dir" && -s "$resource_dir/include/arm_neon.h" ]] || return 1
    macos_neon_codegen_usable "$compiler" "$language" "$lipo"
}

if [[ "$host_os" == macos && "$host_tag" == aarch64 ]]; then
    if ! macos_seed_has_neon "$bootstrap_cc" c; then
        llvm_bootstrap_cflags+=' -DBLAKE3_USE_NEON=0'
        printf 'WHP native LLVM: %s cannot emit NEON objects; using portable BLAKE3\n' \
            "$bootstrap_cc" >&2
    fi
    if ! macos_seed_has_neon "$bootstrap_cxx" c++; then
        llvm_bootstrap_cxxflags+=' -DLLVM_XXH_USE_NEON=0'
        printf 'WHP native LLVM: %s cannot emit NEON objects; using portable xxHash\n' \
            "$bootstrap_cxx" >&2
    fi
fi
query_target_triple()
{
    local compiler="$1"
    local target='' option status signal_name

    for option in -print-target-triple -dumpmachine; do
        if target="$("$compiler" "$option" 2>/dev/null)"; then
            if [[ -n "$target" ]]; then
                printf '%s\n' "${target%%$'\n'*}"
                return 0
            fi
        else
            status=$?
            if signal_name="$(whp_wrapped_failure_signal "$status")"; then
                printf 'error: native LLVM target query %s %s failed: exit %s (possible wrapped %s)\n' \
                    "$compiler" "$option" "$status" "$signal_name" >&2
                return "$status"
            fi
        fi
    done
    return 0
}

canonical_native_arch()
{
    case "$1" in
        arm64|aarch64) printf 'aarch64\n' ;;
        arm64e) printf 'arm64e\n' ;;
        x86_64|amd64) printf 'x86_64\n' ;;
        *) return 1 ;;
    esac
}

canonical_native_target_triple()
{
    local target="$1"
    local target_arch canonical_arch

    [[ "$target" == *-* ]] || return 1
    target_arch="${target%%-*}"
    canonical_arch="$(canonical_native_arch "$target_arch")" || return 1
    printf '%s-%s\n' "$canonical_arch" "${target#*-}"
}

# GNU/Linux triples may vary in vendor spelling and x86 CPU generation without
# changing their calling ABI. Keep the libc/ABI environment, though: GNU x32
# and AArch64 ILP32 are not interchangeable with their LP64 counterparts.
# This only compares ABIs; native host support and CPU requirements are checked
# separately, so recognizing i386/i686 here does not enable 32-bit hosts.
linux_target_abi_key()
{
    local target="$1" arch vendor os environment extra

    IFS=- read -r arch vendor os environment extra <<< "$target"
    case "$arch" in
        i386|i486|i586|i686) arch=i386 ;;
        x86_64|amd64) arch=x86_64 ;;
        arm64|aarch64) arch=aarch64 ;;
        *) return 1 ;;
    esac
    [[ -n "$vendor" && -z "$extra" ]] || return 1
    if [[ "$vendor" == linux ]]; then
        [[ -z "$environment" ]] || return 1
        environment="${os:-unknown}"
    else
        [[ "$os" == linux ]] || return 1
        environment="${environment:-unknown}"
    fi
    [[ "$environment" =~ ^[a-z0-9_]+$ ]] || return 1
    printf '%s-linux-%s\n' "$arch" "$environment"
}

native_target_matches_host()
{
    local target="$1"
    local arch target_arch target_vendor target_os target_abi

    [[ -n "$target" ]] || return 1
    IFS='-' read -r arch target_vendor target_os _ <<< "$target"
    target_arch="$(canonical_native_arch "$arch" 2>/dev/null || true)"
    if [[ "$host_os" == macos && "$target_arch" == arm64e &&
          "$host_tag" == aarch64 && "$darwin_cmake_arch" == arm64e ]]; then
        :  # Explicit arm64e C/C++ probes have already validated this ABI.
    else
        [[ "$target_arch" == "$host_tag" ]] || return 1
    fi

    case "$host_os" in
        macos)
            [[ "$target_vendor" == apple ]] || return 1
            # Reject non-macOS Apple environments and extra target fields.
            [[ "$target" == "$arch-$target_vendor-$target_os" ]] || return 1
            # The seed compiler may report an unversioned Darwin/macOS
            # host triple. It is not a deployment target: the selected
            # MacOSX SDK and -mmacosx-version-min control compilation.
            # Reject iOS, Catalyst, simulators and extra target fields.
            local target_os_re='^(darwin|macosx|macos)([0-9]+(\.[0-9]+){0,2})?$'
            [[ "$target_os" =~ $target_os_re ]] || return 1
            ;;
        linux)
            target_abi="$(linux_target_abi_key "$target")" || return 1
            # The native LLVM lane builds LP64 host tools. An x32/ILP32
            # compiler can report the host CPU while emitting 32-bit pointers.
            case "${target_abi#"$host_tag"-linux-}" in
                *x32|*ilp32*) return 1 ;;
            esac
            ;;
        *) return 1 ;;
    esac
}

# Compare the ABI represented by native C/C++ triples, not their spelling.
# Clang can report the same macOS release as a Darwin kernel version or as a
# macOS product version; Linux compiler vendors can differ without changing
# the ABI. Preserve bootstrap identity only for admission, not as the installed
# native macOS toolchain's configured host triple.
# Installed Clang may report the same *versioned* macOS product ABI with
# a Darwin kernel triple. The caller compares its normalized ABI with the
# configured deployment and verifies the SDK, links and actual Mach-O outputs.
# Do not require a product spelling before those effective checks. An
# unversioned installed triple cannot establish the deployment minimum.
native_installed_target_matches_host()
{
    native_target_matches_host "$1" || return 1
    if [[ "$host_os" == macos ]]; then
        local installed_target_re='^(arm64|arm64e|aarch64|x86_64|amd64)-apple-(macosx|macos|darwin)[0-9]+(\.[0-9]+){0,2}$'
        [[ "$1" =~ $installed_target_re ]] || return 1
        # When arm64e is explicitly selected, an ordinary arm64 compiler
        # default is insufficient even if -arch arm64e works in smoke tests.
        if [[ "$darwin_cmake_arch" == arm64e ]]; then
            [[ "$1" == arm64e-apple-* ]] || return 1
        fi
    fi
}

native_target_abi_key()
{
    case "$host_os" in
        macos) macos_target_abi_key "$1" ;;
        linux) linux_target_abi_key "$1" ;;
        *) return 1 ;;
    esac
}

bootstrap_cc_target="$(query_target_triple "$bootstrap_cc")"
bootstrap_cxx_target="$(query_target_triple "$bootstrap_cxx")"
if ! native_target_matches_host "$bootstrap_cc_target"; then
    printf '%s\n' \
        'error: native LLVM bootstrap C compiler does not target the host ABI.' \
        "compiler: $bootstrap_cc" \
        "target:   ${bootstrap_cc_target:-<unknown>}" \
        "host:     $host_id ($host_os/$host_kernel)" >&2
    exit 1
fi
if ! native_target_matches_host "$bootstrap_cxx_target"; then
    printf '%s\n' \
        'error: native LLVM bootstrap C++ compiler does not target the host ABI.' \
        "compiler: $bootstrap_cxx" \
        "target:   ${bootstrap_cxx_target:-<unknown>}" \
        "host:     $host_id ($host_os/$host_kernel)" >&2
    exit 1
fi
bootstrap_cc_target_canonical="$(canonical_native_target_triple "$bootstrap_cc_target")" || {
    printf 'error: failed to canonicalize native LLVM bootstrap C target: %s\n' \
        "$bootstrap_cc_target" >&2
    exit 1
}
bootstrap_cxx_target_canonical="$(canonical_native_target_triple "$bootstrap_cxx_target")" || {
    printf 'error: failed to canonicalize native LLVM bootstrap C++ target: %s\n' \
        "$bootstrap_cxx_target" >&2
    exit 1
}
# Keep C and C++ on one host target ABI rather than silently mixing SDK
# and deployment assumptions from different bootstrap compilers. The macOS
# architecture/SDK/deployment link probes above also exercise both languages.
bootstrap_cc_abi="$(native_target_abi_key "$bootstrap_cc_target_canonical")" || {
    printf 'error: invalid native LLVM bootstrap C target ABI: %s\n' \
        "$bootstrap_cc_target_canonical" >&2
    exit 1
}
bootstrap_cxx_abi="$(native_target_abi_key "$bootstrap_cxx_target_canonical")" || {
    printf 'error: invalid native LLVM bootstrap C++ target ABI: %s\n' \
        "$bootstrap_cxx_target_canonical" >&2
    exit 1
}
# macOS compiler default versions need not agree: the selected SDK,
# explicit deployment, LP64 and executable probes above establish the
# effective ABI for both frontends. Linux still compares its libc ABI.
bootstrap_seed_abis_match=0
if [[ "$bootstrap_cc_abi" == "$bootstrap_cxx_abi" ]]; then
    bootstrap_seed_abis_match=1
elif [[ "$host_os" == macos ]]; then
    bootstrap_seed_abis_match=1
fi
if [[ "$bootstrap_seed_abis_match" != 1 ]]; then
    printf '%s\n' \
        'error: native LLVM bootstrap C and C++ compiler target triples differ.' \
        "C:   $bootstrap_cc_target_canonical" \
        "C++: $bootstrap_cxx_target_canonical" \
        "C ABI:   $bootstrap_cc_abi" \
        "C++ ABI: $bootstrap_cxx_abi" >&2
    exit 1
fi
# A compiler wrapper can still add -mx32/-mabi=ilp32 while reporting an LP64
# target triple. Check the actual C and C++ data models before configuring
# LLVM; the native toolchain cache does not distinguish 32-bit pointer ABIs.
native_bootstrap_lp64_probe()
{
    printf 'typedef char whp_native_lp64[(sizeof(void *) == 8 && sizeof(long) == 8) ? 1 : -1];\n' |
        "$1" -x "$2" -fsyntax-only - >/dev/null 2>&1
}
if [[ "$host_os" == linux ]]; then
    if ! native_bootstrap_lp64_probe "$bootstrap_cc" c; then
        printf 'error: native LLVM bootstrap C compiler does not use the LP64 host ABI: %s\n' \
            "$bootstrap_cc_target" >&2
        exit 1
    fi
    if ! native_bootstrap_lp64_probe "$bootstrap_cxx" c++; then
        printf 'error: native LLVM bootstrap C++ compiler does not use the LP64 host ABI: %s\n' \
            "$bootstrap_cxx_target" >&2
        exit 1
    fi
fi
# Preserve the actual process host identity separately from LLVM's
# configured binary ABI. The native macOS CMake contract requires both
# LLVM triples to describe the selected deployment, not the running OS.
# Compiler defaults are evidence for admission, not a source of identity.
# WHP_NATIVE_LLVM_TRIPLE_SELECTION_BEGIN
if [[ "$host_os" == macos ]]; then
    system_host_triple="$(macos_native_triple "$host_tag" "$host_product_version")" || {
        printf 'error: cannot form native macOS system triple: %s/%s\n' \
            "$host_tag" "$host_product_version" >&2
        exit 1
    }
    # The effective ABI probes above admitted both frontends. Upgrade each
    # reported seed identity independently; never infer ARM64e from spelling.
    llvm_host_triple="$(macos_upgrade_native_llvm_triple \
        "$bootstrap_cc_target_canonical" "$darwin_cmake_arch" "$deployment_target")" || {
        printf 'error: cannot upgrade native LLVM C seed triple: %s -> %s/%s\n' \
            "$bootstrap_cc_target_canonical" "$darwin_cmake_arch" "$deployment_target" >&2
        exit 1
    }
    llvm_cxx_target_triple="$(macos_upgrade_native_llvm_triple \
        "$bootstrap_cxx_target_canonical" "$darwin_cmake_arch" "$deployment_target")" || {
        printf 'error: cannot upgrade native LLVM C++ seed triple: %s -> %s/%s\n' \
            "$bootstrap_cxx_target_canonical" "$darwin_cmake_arch" "$deployment_target" >&2
        exit 1
    }
    if [[ "$llvm_host_triple" != "$llvm_cxx_target_triple" ]]; then
        printf 'error: upgraded native LLVM C/C++ triples disagree: %s vs %s\n' \
            "$llvm_host_triple" "$llvm_cxx_target_triple" >&2
        exit 1
    fi
    printf 'WHP native LLVM system triple: %s\n' "$system_host_triple" >&2
    printf 'WHP native LLVM deployment triple: %s\n' "$llvm_host_triple" >&2
else
    llvm_host_triple="$bootstrap_cc_target_canonical"
fi
llvm_default_target_triple="$llvm_host_triple"
# WHP_NATIVE_LLVM_TRIPLE_SELECTION_END

# The WHP LLVM fork is already a QEMU submodule and is the single source for
# firmware, legacy-target, and native compiler profiles. Keep the native lane
# on that gitlink rather than cloning or pinning a second LLVM lineage.
# Only source reconciliation needs Git; an independent host seed is enough.
llvm_source_git="${GIT:-${WHP_GIT_SEED:-git}}"
whp_git_submodule_prepare "$SOURCE_DIR" "$LLVM_SUBMODULE_PATH" "$llvm_source_git"
[[ -f "$LLVM_SOURCE_DIR/llvm/CMakeLists.txt" &&
   -f "$LLVM_SOURCE_DIR/clang/CMakeLists.txt" ]] || {
    printf 'error: WHP LLVM submodule is incomplete: %s\n' "$LLVM_SOURCE_DIR" >&2
    exit 1
}
llvm_revision="$(
    unset GIT_DIR GIT_WORK_TREE GIT_COMMON_DIR GIT_INDEX_FILE
    unset GIT_OBJECT_DIRECTORY GIT_ALTERNATE_OBJECT_DIRECTORIES GIT_PREFIX GIT_NAMESPACE
    "$llvm_source_git" -C "$LLVM_SOURCE_DIR" rev-parse HEAD
)"
bootstrap_cc_version="$("$bootstrap_cc" --version 2>&1 | sed -n '1p')"
bootstrap_cxx_version="$("$bootstrap_cxx" --version 2>&1 | sed -n '1p')"
# This affects the native LLVM Release graph, not target runtime code.
case "${WHP_CLANG_VERBOSE-0}" in
    0) ;;
    1)
        case "$bootstrap_cc_version" in
            *"clang version "*) llvm_bootstrap_cflags+=' -v' ;;
        esac
        case "$bootstrap_cxx_version" in
            *"clang version "*) llvm_bootstrap_cxxflags+=' -v' ;;
        esac
        ;;
    *)
        printf 'error: WHP_CLANG_VERBOSE must be 0 or 1\n' >&2
        exit 1
        ;;
esac
printf 'WHP native LLVM C flags: %s\n' "$llvm_bootstrap_cflags" >&2
printf 'WHP native LLVM C++ flags: %s\n' "$llvm_bootstrap_cxxflags" >&2
# WHP_NATIVE_LLVM_PCH_POLICY_BEGIN
# This fork has a real LLVMSupport PCH and target reuse. Select PCH only
# after discovering the build compiler and cache launcher. Apple's Clang
# has its own versioning; upstream LLVM Clang needs >=18 for safe defaults.
pch_compiler_usable=0
pch_clang_re='(^|[[:space:]])clang[[:space:]]version[[:space:]]([0-9]+)'
if [[ "$bootstrap_cxx_version" == Apple\ clang\ version\ * ]]; then
    pch_compiler_usable=1
elif [[ "$bootstrap_cxx_version" =~ $pch_clang_re ]] &&
     (( 10#${BASH_REMATCH[2]} >= 18 )); then
    pch_compiler_usable=1
fi

if [[ "$LLVM_PCH" == auto ]]; then
    # Keep non-macOS defaults stable. The launcher gate below uses the
    # managed fork for PCH consumers; a system sccache stays conservative.
    if [[ "$host_os" == macos && "$pch_compiler_usable" == 1 ]]; then
        LLVM_PCH=1
    else
        LLVM_PCH=0
    fi
fi
if [[ "$LLVM_PCH" == 1 &&
      ( "${compiler_cache_cmd##*/}" == sccache ||
        "${compiler_cache_cmd##*/}" == ccache ) ]]; then
    if [[ "${compiler_cache_cmd##*/}" == sccache &&
          "${WHP_MANAGED_SCCACHE:-0}" == 1 ]]; then
        # The pinned fork hashes -include-pch binary contents for C++ object
        # keys. -emit-pch and -x c++-header producers are not cached; sccache
        # forwards those compilations directly to Clang. Do not grant this
        # capability to system sccache or to ccache, whose PCH sloppiness
        # settings can ignore macro and time-dependent inputs.
        printf '%s\n' \
            'WHP native LLVM PCH: managed sccache caches C++ consumers; PCH producers compile directly' >&2
    else
        cmake_compiler_launcher_args[1]=-DCMAKE_CXX_COMPILER_LAUNCHER=
        printf 'WHP native LLVM PCH: %s bypassed for C++; C caching remains enabled\n' \
            "${compiler_cache_cmd##*/}" >&2
    fi
fi
if [[ "$LLVM_PCH" == 1 ]]; then
    cmake_disable_precompile_headers=OFF
    llvm_pch_state=enabled
else
    cmake_disable_precompile_headers=ON
    llvm_pch_state=disabled
fi
printf 'WHP native LLVM precompiled headers: %s\n' "$llvm_pch_state" >&2
# WHP_NATIVE_LLVM_PCH_POLICY_END

llvm_enable_projects='clang;lld'
llvm_distribution_components='clang;clang-resource-headers;lld;llvm-ar;llvm-ranlib;llvm-lib;llvm-dlltool;llvm-rc;llvm-windres;llvm-nm;llvm-objcopy;llvm-objdump;llvm-strip;llvm-readobj;llvm-readelf;llvm-config;llvm-tblgen;llvm-headers;llvm-libraries;cmake-exports'
# WHP_NATIVE_LLVM_CRASH_BACKTRACES_BEGIN
llvm_crash_backtraces=OFF
llvm_crash_marker=
llvm_crash_default=0
if [[ "$host_os" == macos ]]; then
    llvm_crash_default=1
fi
case "${NATIVE_LLVM_CRASH_BACKTRACES:-$llvm_crash_default}" in
    0) ;;
    1)
        llvm_crash_backtraces=ON
        llvm_distribution_components="${llvm_distribution_components};llvm-symbolizer"
        llvm_crash_marker=$'\nNATIVE_LLVM_CRASH_BACKTRACES=1'
        ;;
    *)
        printf 'error: NATIVE_LLVM_CRASH_BACKTRACES must be 0 or 1\n' >&2
        exit 1
        ;;
esac
# WHP_NATIVE_LLVM_CRASH_BACKTRACES_END
llvm_enable_libxml2=OFF
if [[ "$NATIVE_LLVM_ENABLE_LLDB" == 1 ]]; then
    if [[ "$host_os" != macos ]]; then
        printf 'error: fork-built LLDB currently supports macOS only\n' >&2
        exit 1
    fi
    llvm_enable_projects="${llvm_enable_projects};lldb"
    # The lldb executable loads a shared liblldb; install both components.
    llvm_distribution_components="${llvm_distribution_components};lldb;liblldb"
fi
if [[ "$LLVM_WINDOWS_MANIFEST" == 1 ]]; then
    # LLVM's manifest merger is nonfunctional without native libxml2.
    # FORCE_ON rejects missing/incompatible XML libraries at configure.
    llvm_enable_libxml2=FORCE_ON
    llvm_distribution_components="${llvm_distribution_components};llvm-mt"
fi
llvm_enable_runtimes=''
llvm_include_runtimes=OFF
if [[ "$host_os" == macos ]]; then
    # Keep the Darwin linker and archive readers on the same LLVM revision as
    # the compiler that emits LTO bitcode. ld64.lld consumes LLVM IR directly,
    # while libLTO remains available for explicit system-ld64 compatibility.
    # compiler-rt also belongs to the same installed compiler runtime family.
    llvm_enable_runtimes=compiler-rt
    llvm_include_runtimes=ON
    # Include the tools used by LLVM's nested Darwin runtime builds in
    # the installed distribution too. llvm-libtool-darwin and llvm-lipo
    # are produced before builtins/runtimes through USE_TOOLCHAIN; leaving
    # the former out makes the staged toolchain incomplete for later Mach-O
    # archive producers. llvm-otool is llvm-objdump's compatible entry point.
    llvm_distribution_components="${llvm_distribution_components};llvm-otool;llvm-lipo;llvm-libtool-darwin;LTO;builtins;runtimes"
fi
# Link host tools against the aggregate libLLVM/libclang-cpp libraries,
# never build individual LLVM components as separate shared libraries.
llvm_build_shared=OFF
llvm_link_shared=OFF
clang_link_shared=OFF
if [[ "$NATIVE_LLVM_SHARED_TOOLCHAIN" == 1 ]]; then
    case "$host_os" in
        macos|linux|freebsd|netbsd|openbsd|dragonfly|solaris) ;;
        *)
            printf 'error: NATIVE_LLVM_SHARED_TOOLCHAIN=1 is unsupported on %s\n' \
                "$host_os" >&2
            exit 1
            ;;
    esac
    llvm_build_shared=ON
    llvm_link_shared=ON
    clang_link_shared=ON
    llvm_distribution_components="${llvm_distribution_components};LLVM;clang-cpp"
fi
marker="$TOOLCHAIN_DIR/.whp-native-llvm"
expected_marker="$(cat <<EOF
BOOTSTRAP_SCHEMA=15
LLVM_GIT_COMMIT=$llvm_revision
LLVM_APPEND_VC_REV=OFF
LLVM_FORCE_VC_REVISION=
LLVM_FORCE_VC_REPOSITORY=
HOST=$host_id
HOST_OS=$host_os
HOST_KERNEL=$host_kernel
HOST_ARCH=$host_arch
MACOS_BOOTSTRAP_ARCH=$darwin_cmake_arch
LLVM_TARGETS_TO_BUILD=$LLVM_TARGETS_TO_BUILD
LLVM_TARGET_ARCH=host
LLD_ENABLE_BACKENDS=$LLD_ENABLE_BACKENDS
LLVM_HOST_TRIPLE=$llvm_host_triple
LLVM_DEFAULT_TARGET_TRIPLE=$llvm_default_target_triple
CLANG_DEFAULT_LINKER=
C_INCLUDE_DIRS=
LLVM_ENABLE_PROJECTS=$llvm_enable_projects
LLVM_ENABLE_RUNTIMES=$llvm_enable_runtimes
LLVM_CODEGEN_OPTIMIZE_SIZE=$llvm_codegen_optimize_size
LLVM_WHP_LEAN_TOOLS=$llvm_lean_tools
LLVM_HOST_ALLOCATOR=$llvm_host_allocator
LLVM_JEMALLOC_LIBRARY=$llvm_jemalloc_library
LLVM_JEMALLOC_SHA256=$llvm_jemalloc_sha256
LLVM_INCLUDE_RUNTIMES=$llvm_include_runtimes
LLVM_DISTRIBUTION_COMPONENTS=$llvm_distribution_components
CMAKE_C_FLAGS=
CMAKE_CXX_FLAGS=
CMAKE_ASM_FLAGS=
CMAKE_ASM_FLAGS_RELEASE=
CMAKE_C_FLAGS_RELEASE=$llvm_bootstrap_cflags
CMAKE_CXX_FLAGS_RELEASE=$llvm_bootstrap_cxxflags
CMAKE_CXX_STANDARD=$LLVM_CXX_STANDARD
CMAKE_CXX_STANDARD_REQUIRED=ON
CMAKE_DISABLE_PRECOMPILE_HEADERS=$cmake_disable_precompile_headers
LLVM_ENABLE_TELEMETRY=OFF
COMPILER_RT_DARWIN_NATIVE_ARCH_ONLY=$darwin_runtime_native_arch_only
COMPILER_RT_DARWIN_ARM64E_COMPAT_BUILTINS=$darwin_arm64e_compat_builtins
COMPILER_RT_ENABLE_IOS=OFF
COMPILER_RT_ENABLE_MACCATALYST=OFF
COMPILER_RT_ENABLE_WATCHOS=OFF
COMPILER_RT_ENABLE_TVOS=OFF
COMPILER_RT_ENABLE_XROS=OFF
COMPILER_RT_BUILD_XRAY=OFF
COMPILER_RT_BUILD_CTX_PROFILE=OFF
COMPILER_RT_BUILD_MEMPROF=OFF
COMPILER_RT_BUILD_ORC=OFF
COMPILER_RT_BUILD_GWP_ASAN=OFF
COMPILER_RT_INCLUDE_TESTS=OFF
COMPILER_RT_BUILD_SANITIZERS=$llvm_build_sanitizers
COMPILER_RT_TSAN_LIBFFI=$llvm_tsan_libffi
COMPILER_RT_TSAN_OBJCXX=$llvm_tsan_objcxx
COMPILER_RT_TSAN_OBJC=$llvm_tsan_objc
COMPILER_RT_BUILD_LIBFUZZER=ON
COMPILER_RT_BUILD_PROFILE=ON
BOOTSTRAP_CC=$bootstrap_cc
BOOTSTRAP_CC_VERSION=$bootstrap_cc_version
BOOTSTRAP_CC_TARGET_TRIPLE=$bootstrap_cc_target
BOOTSTRAP_CC_TARGET_TRIPLE_CANONICAL=$bootstrap_cc_target_canonical
BOOTSTRAP_CXX=$bootstrap_cxx
BOOTSTRAP_CXX_VERSION=$bootstrap_cxx_version
BOOTSTRAP_CXX_TARGET_TRIPLE=$bootstrap_cxx_target
BOOTSTRAP_CXX_TARGET_TRIPLE_CANONICAL=$bootstrap_cxx_target_canonical
SDKROOT=$sdkroot
SDK_TARGETCONDITIONALS_SHA256=$sdk_header_sha256
MACOSX_DEPLOYMENT_TARGET=$deployment_target
EOF
)"
expected_marker+="$llvm_crash_marker"
if [[ "$NATIVE_LLVM_ENABLE_LLDB" == 1 ]]; then
    expected_marker="$expected_marker"$'\nNATIVE_LLVM_ENABLE_LLDB=1\nLLDB_ENABLE_PYTHON=OFF\nLLDB_USE_SYSTEM_DEBUGSERVER=ON'
fi
if [[ "$NATIVE_LLVM_SHARED_TOOLCHAIN" == 1 ]]; then
    # Keep the schema-13 baseline separate from the opt-in shared profile.
    expected_marker="$expected_marker"$'\nLLVM_SHARED_TOOLCHAIN=1\nLLVM_BUILD_LLVM_DYLIB=ON\nLLVM_LINK_LLVM_DYLIB=ON\nCLANG_LINK_CLANG_DYLIB=ON'
fi

windows_cross_target_usable()
{
    local prefix="$1"
    local smoke_dir
    local headers

    smoke_dir="$(mktemp -d "${TMPDIR:-/tmp}/whp-native-llvm-windows.XXXXXX")" ||
        return 1

    cat >"$smoke_dir/win32.c" <<'SOURCE'
#ifndef _WIN32
#error clang did not select the Windows target family
#endif
#ifndef __i386__
#error clang did not select the i686 Windows target
#endif
_Static_assert(sizeof(void *) == 4, "i686 Windows pointer width mismatch");
int whp_windows_i686_object(void) { return 32; }
SOURCE

    cat >"$smoke_dir/win64.c" <<'SOURCE'
#ifndef _WIN32
#error clang did not select the Windows target family
#endif
#ifndef _WIN64
#error clang did not select the 64-bit Windows ABI
#endif
#ifndef __x86_64__
#error clang did not select the x86_64 Windows target
#endif
_Static_assert(sizeof(void *) == 8, "x86_64 Windows pointer width mismatch");
__attribute__((noreturn)) void whp_windows_entry(void)
{
    for (;;) {
    }
}
SOURCE

    if ! "$prefix/bin/clang" --target=i686-w64-windows-gnu             -ffreestanding -fno-builtin -fno-stack-protector             -c "$smoke_dir/win32.c" -o "$smoke_dir/win32.obj" >/dev/null 2>&1 ||
       ! "$prefix/bin/clang" --target=x86_64-w64-windows-gnu             -ffreestanding -fno-builtin -fno-stack-protector             -c "$smoke_dir/win64.c" -o "$smoke_dir/win64.obj" >/dev/null 2>&1; then
        rm -rf "$smoke_dir"
        return 1
    fi

    headers="$("$prefix/bin/llvm-readobj" --file-headers         "$smoke_dir/win64.obj" 2>/dev/null)" || {
        rm -rf "$smoke_dir"
        return 1
    }
    grep -Eq 'COFF-x86-64|IMAGE_FILE_MACHINE_AMD64' <<< "$headers" || {
        rm -rf "$smoke_dir"
        return 1
    }

    if ! "$prefix/bin/lld-link" /machine:x64 /entry:whp_windows_entry             /subsystem:console /nodefaultlib             /out:"$smoke_dir/coff.exe" "$smoke_dir/win64.obj" >/dev/null 2>&1 ||
       ! "$prefix/bin/ld.lld" -m i386pep --entry=whp_windows_entry             --subsystem=console --no-insert-timestamp             -o "$smoke_dir/mingw.exe" "$smoke_dir/win64.obj" >/dev/null 2>&1; then
        rm -rf "$smoke_dir"
        return 1
    fi

    rm -rf "$smoke_dir"
    return 0
}

windows_manifest_tool_usable()
{
    local prefix="$1"
    local probe_dir
    [[ -x "$prefix/bin/llvm-mt" ]] || return 1
    probe_dir="$(mktemp -d "${TMPDIR:-/tmp}/whp-llvm-mt.XXXXXX")" || return 1
    cat >"$probe_dir/input.manifest" <<'XML'
<?xml version="1.0" encoding="UTF-8"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <assemblyIdentity type="win32" name="WHP.LLVM" version="1.0.0.0"/>
</assembly>
XML
    if ! "$prefix/bin/llvm-mt" -manifest "$probe_dir/input.manifest" \
        "-out:$probe_dir/output.manifest" >/dev/null 2>&1 ||
        ! grep -Fq 'WHP.LLVM' "$probe_dir/output.manifest"; then
        rm -rf "$probe_dir"
        return 1
    fi
    rm -rf "$probe_dir"
}

shared_host_libraries_usable()
{
    local prefix="$1"
    local candidate
    local llvm_found=0
    local clang_found=0
    [[ "$NATIVE_LLVM_SHARED_TOOLCHAIN" == 1 ]] || return 0

    if [[ "$host_os" == macos ]]; then
        for candidate in "$prefix"/lib/libLLVM*.dylib; do
            [[ ! -f "$candidate" ]] || llvm_found=1
        done
        for candidate in "$prefix"/lib/libclang-cpp*.dylib; do
            [[ ! -f "$candidate" ]] || clang_found=1
        done
    else
        for candidate in "$prefix"/lib/libLLVM*.so*; do
            [[ ! -f "$candidate" ]] || llvm_found=1
        done
        for candidate in "$prefix"/lib/libclang-cpp*.so*; do
            [[ ! -f "$candidate" ]] || clang_found=1
        done
    fi
    if [[ "$llvm_found" != 1 || "$clang_found" != 1 ]]; then
        printf 'error: shared native LLVM lacks libLLVM or libclang-cpp\n' >&2
        return 1
    fi
    if [[ "$host_os" == macos ]]; then
        # Both drivers must link the installed shared compiler library.
        # LLVM's own llvm_setup_rpath uses @loader_path/../lib for this.
        local driver dependencies
        if ! command -v otool >/dev/null 2>&1; then
            printf 'error: otool is required to verify shared native LLVM\n' >&2
            return 1
        fi
        for driver in clang clang++; do
            if ! dependencies="$(otool -L "$prefix/bin/$driver" 2>/dev/null)" ||
               ! grep -Eq '^[[:space:]]+.*libclang-cpp[^/[:space:]]*\.dylib([[:space:]]|$)' <<<"$dependencies"; then
                printf 'error: installed %s is not linked to libclang-cpp.dylib\n' "$driver" >&2
                return 1
            fi
        done
    fi
}

native_llvm_validation_error()
{
    printf 'error: staged WHP native LLVM [%s]: %s\n' "$1" "$2" >&2
}

native_neon_headers_usable()
{
    local prefix="$1"
    local resource_dir='' header='' driver='' language=''

    # Check the installed resource tree rather than a source or SDK copy.
    [[ "$host_os" == macos && "$host_tag" == aarch64 ]] || return 0
    resource_dir="$("$prefix/bin/clang" -print-resource-dir 2>/dev/null)" || {
        native_llvm_validation_error resource 'cannot locate Clang resource directory'
        return 1
    }
    # A stale driver config or relocated staging path may still point to a
    # real Clang installation. Require resource headers belonging to this
    # exact prefix, not merely any directory that contains arm_neon.h.
    local prefix_real='' resource_real='' cxx_resource=''
    prefix_real="$(cd -P -- "$prefix" && pwd -P)" || return 1
    [[ -n "$resource_dir" && -d "$resource_dir" ]] || {
        native_llvm_validation_error resource "Clang resource directory is absent: ${resource_dir:-<empty>}"
        return 1
    }
    resource_real="$(cd -P -- "$resource_dir" && pwd -P)" || return 1
    case "$resource_real" in
        "$prefix_real"/*) ;;
        *)
            native_llvm_validation_error resource "Clang resource directory is outside toolchain: $resource_real (expected under $prefix_real)"
            return 1 ;;
    esac
    cxx_resource="$("$prefix/bin/clang++" -print-resource-dir 2>/dev/null)" || {
        native_llvm_validation_error resource 'cannot locate Clang++ resource directory'
        return 1
    }
    [[ -d "$cxx_resource" &&
       "$(cd -P -- "$cxx_resource" && pwd -P)" == "$resource_real" ]] || {
        native_llvm_validation_error resource "Clang and Clang++ disagree on resource directory: $resource_real vs ${cxx_resource:-<empty>}"
        return 1
    }
    for header in arm_neon.h arm_bf16.h arm_vector_types.h; do
        [[ -s "$resource_dir/include/$header" ]] || {
            native_llvm_validation_error resource "missing generated NEON header: $resource_dir/include/$header"
            return 1
        }
    done

    # The same generated header must work in C and C++ with the selected
    # macOS ABI, including arm64e. Never execute the probe on the host.
    for driver in clang clang++; do
        language=c
        [[ "$driver" != clang++ ]] || language=c++
        if ! macos_neon_codegen_usable "$prefix/bin/$driver" "$language" \
                "$prefix/bin/llvm-lipo" -ffreestanding; then
            native_llvm_validation_error resource "$driver cannot emit installed NEON objects for $darwin_cmake_arch"
            return 1
        fi
    done

    # Do not require an A18 Pro-specific CPU model or BF16 intrinsic for
    # generic native Clang admission. This check must also accept older
    # Apple Silicon machines and reusable LLVM installs for other hosts.
    # The A18 Pro BF16 model has a separate macOS CI capability probe.
}

# A compiler's reported default target does not prove the ABI of the
# executable containing it. Inspect the actual installed Mach-O slices.
native_llvm_macos_binary_matches()
{
    local prefix="$1" binary="$2" archs
    archs="$("$prefix/bin/llvm-lipo" -archs "$binary" 2>/dev/null)" || {
        native_llvm_validation_error ABI "cannot inspect Mach-O architecture: $binary"
        return 1
    }
    # llvm-lipo emits whitespace around the architecture list. Require
    # precisely one token, not byte-for-byte formatting or mere membership.
    [[ "$archs" =~ ^[[:space:]]*"$darwin_cmake_arch"[[:space:]]*$ ]] || {
        native_llvm_validation_error ABI "$binary has $archs, expected single $darwin_cmake_arch slice"
        return 1
    }
}

native_llvm_macos_executables_usable()
{
    local prefix="$1" binary target expected
    for binary in clang clang++ ld64.lld llvm-lipo llvm-config llvm-tblgen; do
        native_llvm_macos_binary_matches "$prefix" "$prefix/bin/$binary" || return 1
    done
    if [[ "$NATIVE_LLVM_ENABLE_LLDB" == 1 ]]; then
        native_llvm_macos_binary_matches "$prefix" "$prefix/bin/lldb" || return 1
    fi
    native_llvm_macos_binary_matches "$prefix" "$prefix/lib/libLTO.dylib" || return 1
    if [[ "$NATIVE_LLVM_SHARED_TOOLCHAIN" == 1 ]]; then
        for binary in "$prefix"/lib/libLLVM*.dylib "$prefix"/lib/libclang-cpp*.dylib; do
            [[ -f "$binary" ]] || continue
            native_llvm_macos_binary_matches "$prefix" "$binary" || return 1
        done
    fi
    target="$("$prefix/bin/llvm-config" --host-target 2>/dev/null)" || return 1
    expected="$(native_target_abi_key "$llvm_host_triple")" || return 1
    if ! native_installed_target_matches_host "$target" ||
       [[ "$(native_target_abi_key "$target")" != "$expected" ]]; then
        native_llvm_validation_error ABI "llvm-config host target $target differs from $llvm_host_triple"
        return 1
    fi
}

# Probe the unqualified driver (no -arch or --target), then check the actual
# resulting object. Explicit-arch tests alone can mask a wrong default ABI.
native_llvm_macos_default_objects_usable()
(
    local prefix="$1" work driver language
    work="$(mktemp -d "${TMPDIR:-/tmp}/whp-llvm-default-abi.XXXXXX")" || return 1
    trap 'rm -rf -- "$work"' EXIT
    for driver in clang clang++; do
        language=c
        [[ "$driver" != clang++ ]] || language=c++
        if ! printf 'int whp_native_default(void) { return 0; }\n' |
            "$prefix/bin/$driver" -x "$language" -c - -o "$work/$driver.o" ||
           ! native_llvm_macos_binary_matches "$prefix" "$work/$driver.o"; then
            native_llvm_validation_error ABI "$driver default object does not match $darwin_cmake_arch"
            return 1
        fi
    done
)

usable()
{
    local prefix="$1"
    local target=''
    local target_abi=''
    local expected_target_abi=''
    local ubsan_exe=''
    local ubsan_log=''
    local ubsan_resource_dir=''
    local ubsan_runtime=''
    local sanitizer_name='' sanitizer_runtime='' sanitizer_archs=''
    local objc_exe=''
    local objc_log=''
    # Native macOS usability uses Apple ld for mandatory host/runtime smoke.
    # The fork's ld64.lld is distributed and has a separate capability probe;
    # rejecting Clang because LLD cannot link the current SDK is too strict.
    local clang_link_driver=("$prefix/bin/clang")

    local supported_targets=''
    local required_tool

    for required_tool in clang clang++ ld.lld lld-link llvm-ar llvm-ranlib \
                         llvm-lib llvm-dlltool llvm-rc llvm-windres \
                         llvm-nm llvm-objcopy llvm-objdump llvm-strip \
                         llvm-readobj llvm-readelf llvm-config llvm-tblgen; do
        [[ -x "$prefix/bin/$required_tool" ]] || {
            native_llvm_validation_error tool "missing required tool: $required_tool"
            return 1
        }
    done
    if [[ "$LLVM_WINDOWS_MANIFEST" == 1 ]]; then
        windows_manifest_tool_usable "$prefix" || {
            native_llvm_validation_error tool 'Windows manifest merger llvm-mt failed validation'
            return 1
        }
    fi
    if [[ "$NATIVE_LLVM_ENABLE_LLDB" == 1 ]]; then
        [[ -x "$prefix/bin/lldb" ]] || {
            native_llvm_validation_error tool 'missing required tool: lldb'
            return 1
        }
        "$prefix/bin/lldb" --version >/dev/null 2>&1 || {
            native_llvm_validation_error tool 'lldb --version failed'
            return 1
        }
    fi
    if [[ "$llvm_crash_backtraces" == ON ]] &&
       ! "$prefix/bin/llvm-symbolizer" --version >/dev/null 2>&1; then
        native_llvm_validation_error tool 'llvm-symbolizer missing or failed validation'
        return 1
    fi
    shared_host_libraries_usable "$prefix" || {
        native_llvm_validation_error runtime 'shared host library validation failed'
        return 1
    }
    supported_targets="$("$prefix/bin/clang" --print-targets 2>/dev/null)" || {
        native_llvm_validation_error tool 'clang --print-targets failed'
        return 1
    }
    for target in aarch64 x86 ppc32; do
        grep -Eq "(^|[[:space:]])${target}([[:space:]]|$)" <<< "$supported_targets" || {
            native_llvm_validation_error ABI "missing required LLVM target backend: $target"
            return 1
        }
    done
    windows_cross_target_usable "$prefix" || {
        native_llvm_validation_error ABI 'Windows COFF/MinGW cross-target compilation or linking failed'
        return 1
    }
    if [[ "$host_os" == macos ]]; then
        for required_tool in llvm-otool llvm-lipo llvm-libtool-darwin ld64.lld; do
            [[ -x "$prefix/bin/$required_tool" ]] || {
                native_llvm_validation_error tool "missing required tool: $required_tool"
                return 1
            }
        done
        "$prefix/bin/llvm-otool" --version >/dev/null 2>&1 || {
            native_llvm_validation_error tool 'llvm-otool --version failed'
            return 1
        }
        [[ -f "$prefix/lib/libLTO.dylib" ]] || {
            native_llvm_validation_error runtime 'missing libLTO.dylib for Darwin linking'
            return 1
        }
        native_llvm_macos_executables_usable "$prefix" || return 1
        # LLVM's driver accepts -fsanitize=undefined even if compiler-rt
        # did not install a runtime for the chosen Mach-O ABI. Inspect the
        # *installed Clang's* resource tree rather than using an unrelated
        # Apple Clang runtime or treating a plain arm64 slice as arm64e.
        ubsan_resource_dir="$("$prefix/bin/clang" -print-resource-dir 2>/dev/null)" || {
            native_llvm_validation_error runtime 'Clang cannot resolve its installed compiler-rt resource directory'
            return 1
        }
        # Audit actual installed compiler-rt archive members and FAT metadata.
        # Do not infer the ABI from the outer universal library filename.
        if ! "${PYTHON:-python3}" "$SOURCE_DIR/scripts/tests/compiler_rt_archive_abi.py" \
                --directory "$ubsan_resource_dir/lib/darwin" \
                --required-arch "$darwin_cmake_arch"; then
            native_llvm_validation_error ABI "installed compiler-rt static archives have incompatible or missing $darwin_cmake_arch members"
            return 1
        fi
        if [[ "$darwin_arm64e_compat_builtins" == ON ]]; then
            local compat_archive="$ubsan_resource_dir/lib/darwin/libclang_rt.osx.a"
            local compat_archs compat_dir
            compat_archs="$("$prefix/bin/llvm-lipo" -archs "$compat_archive")" || return 1
            if ! printf '%s\n' "$compat_archs" | tr '[:space:]' '\n' | grep -Fxq arm64; then
                native_llvm_validation_error ABI "compiler-rt builtins lack required arm64 compatibility slice: $compat_archive (available: $compat_archs)"
                return 1
            fi
            compat_dir="$(mktemp -d "${TMPDIR:-/tmp}/whp-arm64-builtins.XXXXXX")" || return 1
            if ! printf 'int main(void) { return 0; }\n' |
                "${clang_link_driver[@]}" -arch arm64 -isysroot "$sdkroot" \
                "-mmacosx-version-min=$deployment_target" -Wl,-fatal_warnings \
                -x c - -o "$compat_dir/probe" >"$compat_dir/link.log" 2>&1; then
                native_llvm_validation_error ABI "installed Clang failed ARM64 compatibility builtins link: $compat_archive"
                cat "$compat_dir/link.log" >&2
                rm -rf -- "$compat_dir"
                return 1
            fi
            rm -rf -- "$compat_dir"
        fi
        if [[ "$llvm_build_sanitizers" == ON ]]; then
            # Building sanitizer runtimes is separate from executing ASan
            # probes. A missing ASan dylib must not pass cached installation
            # admission just because UBSan linked successfully.
            for sanitizer_name in UBSan ASan; do
                case "$sanitizer_name" in
                    UBSan) sanitizer_runtime="$ubsan_resource_dir/lib/darwin/libclang_rt.ubsan_osx_dynamic.dylib"
                           ubsan_runtime="$sanitizer_runtime" ;;
                    ASan) sanitizer_runtime="$ubsan_resource_dir/lib/darwin/libclang_rt.asan_osx_dynamic.dylib" ;;
                esac
                if [[ ! -f "$sanitizer_runtime" ]]; then
                    native_llvm_validation_error runtime "missing installed compiler-rt $sanitizer_name dylib: $sanitizer_runtime (LLVM runtimes distribution)"
                    return 1
                fi
                sanitizer_archs="$("$prefix/bin/llvm-lipo" -archs "$sanitizer_runtime" 2>/dev/null)" || {
                    native_llvm_validation_error ABI "cannot inspect compiler-rt $sanitizer_name Mach-O architectures: $sanitizer_runtime"
                    return 1
                }
                if ! printf '%s\n' "$sanitizer_archs" | tr '[:space:]' '\n' |
                    grep -Fxq "$darwin_cmake_arch"; then
                    native_llvm_validation_error ABI "compiler-rt $sanitizer_name runtime lacks $darwin_cmake_arch slice (available: $sanitizer_archs): $sanitizer_runtime"
                    return 1
                fi
            done
            ubsan_exe="$(mktemp "${TMPDIR:-/tmp}/whp-native-llvm-ubsan.XXXXXX")" ||
                { native_llvm_validation_error runtime 'cannot create UBSan smoke executable'; return 1; }
            ubsan_log="$(mktemp "${TMPDIR:-/tmp}/whp-native-llvm-ubsan-log.XXXXXX")" || {
                rm -f "$ubsan_exe"
                native_llvm_validation_error runtime 'cannot create UBSan smoke log'
                return 1
            }
            # A real signed-overflow expression makes Clang emit UBSan handler
            # references. Merely linking main(){return 0;} is not proof that the
            # selected compiler and compiler-rt agree on sanitizer instrumentation.
            if ! printf '#include <limits.h>\nvolatile int whp_ubsan_value = INT_MAX;\nint main(void) { return whp_ubsan_value + 1; }\n' |
                "${clang_link_driver[@]}" -arch "$darwin_cmake_arch" \
                    -fsanitize=undefined \
                    -isysroot "$sdkroot" \
                    "-mmacosx-version-min=$deployment_target" \
                    -x c - -o "$ubsan_exe" >/dev/null 2>"$ubsan_log"; then
                native_llvm_validation_error runtime "native LLVM UBSan link failed with Apple ld for $darwin_cmake_arch; runtime=$ubsan_runtime; check compiler-rt and SDK"
                cat "$ubsan_log" >&2
                rm -f "$ubsan_exe" "$ubsan_log"
                return 1
            fi
            rm -f "$ubsan_exe" "$ubsan_log"
        fi

        # A Darwin compiler is not usable by QEMU merely because C links. The
        # Cocoa UI is Objective-C, and Clang's runtime link adds -lobjc. Prove
        # that the installed Clang can resolve both libobjc and a system
        # framework from the selected macOS SDK. arm64e deliberately uses
        # Apple ld until WHP Mach-O LLD supports authenticated relocations.
        objc_exe="$(mktemp "${TMPDIR:-/tmp}/whp-native-llvm-objc.XXXXXX")" ||
            { native_llvm_validation_error runtime 'cannot create Objective-C smoke executable'; return 1; }
        objc_log="$(mktemp "${TMPDIR:-/tmp}/whp-native-llvm-objc-log.XXXXXX")" || {
            rm -f "$objc_exe"
            native_llvm_validation_error runtime 'cannot create Objective-C smoke log'
            return 1
        }
        if ! printf 'int main(void) { return 0; }\n' |
            "${clang_link_driver[@]}" -arch "$darwin_cmake_arch" \
                -isysroot "$sdkroot" \
                "-mmacosx-version-min=$deployment_target" \
                -fobjc-link-runtime -x objective-c - -framework Cocoa \
                -o "$objc_exe" >/dev/null 2>"$objc_log"; then
            native_llvm_validation_error runtime "cannot link Objective-C against SDK $sdkroot"
            cat "$objc_log" >&2
            rm -f "$objc_exe" "$objc_log"
            return 1
        fi
        rm -f "$objc_exe" "$objc_log"
    fi
    for required_tool in clang clang++; do
        "$prefix/bin/$required_tool" --version >/dev/null 2>&1 || {
            native_llvm_validation_error tool "$required_tool --version failed"
            return 1
        }
    done
    expected_target_abi="$(native_target_abi_key "$llvm_default_target_triple")" || {
        native_llvm_validation_error ABI "invalid expected target $llvm_default_target_triple"
        return 1
    }
    target="$(query_target_triple "$prefix/bin/clang")" || return $?
    native_installed_target_matches_host "$target" || {
        native_llvm_validation_error ABI "Clang target ${target:-<unknown>} does not match host $host_id (expected $llvm_default_target_triple)"
        return 1
    }
    target="$(canonical_native_target_triple "$target" 2>/dev/null || true)"
    target_abi="$(native_target_abi_key "$target" 2>/dev/null || true)"
    [[ -n "$target_abi" && "$target_abi" == "$expected_target_abi" ]] || {
        native_llvm_validation_error ABI "Clang target ${target:-<unknown>} (ABI ${target_abi:-<invalid>}) differs from expected $llvm_default_target_triple (ABI $expected_target_abi)"
        return 1
    }
    target="$(query_target_triple "$prefix/bin/clang++")" || return $?
    native_installed_target_matches_host "$target" || {
        native_llvm_validation_error ABI "Clang++ target ${target:-<unknown>} does not match host $host_id (expected $llvm_default_target_triple)"
        return 1
    }
    target="$(canonical_native_target_triple "$target" 2>/dev/null || true)"
    target_abi="$(native_target_abi_key "$target" 2>/dev/null || true)"
    [[ -n "$target_abi" && "$target_abi" == "$expected_target_abi" ]] || {
        native_llvm_validation_error ABI "Clang++ target ${target:-<unknown>} (ABI ${target_abi:-<invalid>}) differs from expected $llvm_default_target_triple (ABI $expected_target_abi)"
        return 1
    }
    if [[ "$host_os" == macos ]]; then
        native_llvm_macos_default_objects_usable "$prefix" || return 1
    fi
    native_neon_headers_usable "$prefix" || return 1
    printf 'int whp_native_llvm_usable(void) { return 0; }\n' |
        "$prefix/bin/clang" -x c -c - -o /dev/null >/dev/null 2>&1 || {
            native_llvm_validation_error ABI 'native Clang C object compilation failed'
            return 1
        }
    printf '#include <stddef.h>\n#include <stdarg.h>\nsize_t whp_native_llvm_resource_size(void) { return sizeof(size_t) + sizeof(va_list); }\n' |
        "$prefix/bin/clang" -ffreestanding -x c -c - -o /dev/null \
            >/dev/null 2>&1 || {
            native_llvm_validation_error ABI 'freestanding C resource-header compilation failed'
            return 1
        }
    printf 'int whp_native_llvm_frame_pointer(void) { return 0; }\n' |
        "$prefix/bin/clang" -fno-omit-frame-pointer -momit-leaf-frame-pointer \
            -x c -c - -o /dev/null >/dev/null 2>&1 || {
            native_llvm_validation_error ABI 'frame-pointer C compilation failed'
            return 1
        }
    printf 'int whp_native_llvm_cxx_usable() { return 0; }\n' |
        "$prefix/bin/clang++" -x c++ -c - -o /dev/null >/dev/null 2>&1 || {
            native_llvm_validation_error ABI 'native Clang++ C++ object compilation failed'
            return 1
        }
}

verify_asan_when_requested()
{
    local prefix="$1"
    local asan_args=()

    # A failing optional ASan linker is not evidence that the whole native
    # LLVM cache needs recompilation. Check independently after usable() has
    # accepted the toolchain, and before publishing a newly staged toolchain.
    [[ "$host_os" == macos && "$NATIVE_LLVM_VALIDATE_ASAN" == 1 ]] || return 0
    asan_args=(
        --clang "$prefix/bin/clang"
        --clangxx "$prefix/bin/clang++"
        --readobj "$prefix/bin/llvm-readobj"
        --arch "$darwin_cmake_arch"
        --sdkroot "$sdkroot"
        --deployment-target "$deployment_target"
    )
    # A QEMU ASan build uses Apple ld until Mach-O LLD has passed the
    # instrumented-global link contract. Keep an explicit standalone
    # NATIVE_LLVM_VALIDATE_ASAN=1 test of LLD available with ASan off.
    if [[ "$darwin_cmake_arch" != arm64e &&
          "${QEMU_ASAN:-0}" != 1 && "${QEMU_ASAN:-0}" != y ]]; then
        asan_args+=(--use-lld)
    fi
    # The arm64e Clang/ASan runtime may fail after a successful Mach-O link.
    # Validate real PAC-aware C++ execution and error reporting before reusing
    # or publishing this native toolchain in an explicit ASan validation run.
    if [[ "$darwin_cmake_arch" == arm64e ]]; then
        asan_args+=(--execute)
    fi
    if [[ "$NATIVE_LLVM_ASAN_AUTO_DEBUG" == 1 ]]; then
        asan_args+=(--debug-on-crash --lldb "$prefix/bin/lldb")
    fi
    "${PYTHON:-python3}" "$SOURCE_DIR/scripts/verify-native-asan-darwin.py" \
        "${asan_args[@]}"
}

# Installed binaries no longer depend on the compiler that produced them.
# Keep every other field (including the effective ABI and build flags)
# strict, and leave the original producer provenance in the on-disk marker.
# WHP_NATIVE_LLVM_INSTALLED_IDENTITY_BEGIN
native_llvm_installed_identity()
{
    local line
    while IFS= read -r line; do
        case "$line" in
            BOOTSTRAP_CC=*|BOOTSTRAP_CC_VERSION=*|BOOTSTRAP_CC_TARGET_TRIPLE=*|\
            BOOTSTRAP_CC_TARGET_TRIPLE_CANONICAL=*|BOOTSTRAP_CXX=*|\
            BOOTSTRAP_CXX_VERSION=*|BOOTSTRAP_CXX_TARGET_TRIPLE=*|\
            BOOTSTRAP_CXX_TARGET_TRIPLE_CANONICAL=*) ;;
            *) printf '%s\n' "$line" ;;
        esac
    done <<< "$1"
}

native_llvm_installed_marker_matches()
{
    [[ -f "$marker" && ! -L "$marker" ]] || return 1
    [[ "$(native_llvm_installed_identity "$(cat "$marker")")" == \
       "$(native_llvm_installed_identity "$expected_marker")" ]] || return 1
    # Selecting the managed GCC asks for an LLVM that GCC built. Its version
    # text names the pinned revision, so a new pin also rebuilds LLVM.
    [[ "${NATIVE_LLVM_BOOTSTRAP_COMPILER:-auto}" != gcc ]] ||
        [[ "$(grep -E '^BOOTSTRAP_(CC|CXX)_VERSION=' "$marker")" == \
           "$(grep -E '^BOOTSTRAP_(CC|CXX)_VERSION=' <<< "$expected_marker")" ]]
}
# WHP_NATIVE_LLVM_INSTALLED_IDENTITY_END

if [[ "$TOOLCHAIN_FORCE_REBUILD" == 0 ]] &&
   native_llvm_installed_marker_matches && usable "$TOOLCHAIN_DIR"; then
    verify_asan_when_requested "$TOOLCHAIN_DIR" || exit 1
    printf 'WHP native LLVM is current: %s\n' "$TOOLCHAIN_DIR" >&2
    printf '%s\n' "$TOOLCHAIN_DIR" >&3
    exit 0
else
    cache_probe_status=$?
    if whp_wrapped_failure_signal "$cache_probe_status" >/dev/null; then
        exit "$cache_probe_status"
    fi
fi

# Rebuild-only tools must not become mandatory dependencies of an installed
# and validated LLVM toolchain. Preserve the existing CMake/Ninja build graph.
# WHP_NATIVE_LLVM_STANDALONE_JOB_BUDGET_BEGIN
# Direct macOS invocations bypass build.sh's memory-aware job budget.
# Resolve the same policy only on a cache miss; explicit JOBS still wins.
if [[ "$host_os" == macos && -z "$JOBS" ]]; then
    JOBS=$("${PYTHON:-python3}" "$SOURCE_DIR/scripts/job-budget.py" --print-jobs) || exit 1
    if [[ ! "$JOBS" =~ ^[1-9][0-9]*$ ]]; then
        printf 'error: native LLVM job budget returned an invalid count: %s\n' "$JOBS" >&2
        exit 1
    fi
    cmake_parallel_args=(--parallel "$JOBS")
    printf 'WHP native LLVM standalone macOS budget: %s jobs\n' "$JOBS" >&2
fi
# WHP_NATIVE_LLVM_STANDALONE_JOB_BUDGET_END

# WHP_NATIVE_LLVM_BUILD_PYTHON_BEGIN
# Use QEMU's selected interpreter for host-side LLVM generators. CMake
# otherwise searches independently and may reuse a different cached Python.
llvm_python=$(command -v "${PYTHON:-python3}" 2>/dev/null || true)
if [[ ! -f "$llvm_python" || ! -x "$llvm_python" ]]; then
    printf 'error: native LLVM build Python is not executable: %s\n' "${PYTHON:-python3}" >&2
    exit 1
fi
# Keep the invocation name, including virtualenv symlinks, intact.
if [[ "$llvm_python" != /* ]]; then
    llvm_python="$PWD/$llvm_python"
fi
llvm_python_cmake_arg="-DPython3_EXECUTABLE:FILEPATH=$llvm_python"
# WHP_NATIVE_LLVM_BUILD_PYTHON_END

# Obtain one validated independent CMake executable after the installed-toolchain cache miss.
cmake_cmd=$(whp_run_frontend_posix "$SEEDS_DIR/cmake.sh" --print-cmake) || exit 1
printf 'WHP native LLVM CMake: %s\n' "$cmake_cmd" >&2
cmake_producer_identity="$("$llvm_python" "$SOURCE_DIR/scripts/cmake_producer.py" "$cmake_cmd")" || exit 1
if [[ "$ninja_cmd" == */* ]]; then
    [[ -f "$ninja_cmd" && -x "$ninja_cmd" ]] || {
        printf 'error: native LLVM Ninja is not executable: %s\n' "$ninja_cmd" >&2
        exit 1
    }
else
    resolved_ninja="$(command -v "$ninja_cmd" 2>/dev/null || true)"
    [[ -n "$resolved_ninja" ]] || {
        printf 'error: native LLVM bootstrap dependency not found: %s\n' "$ninja_cmd" >&2
        exit 1
    }
    ninja_cmd="$resolved_ninja"
    unset resolved_ninja
fi
# Freeze relative selections before CMake or Ninja enters the build directory.
if [[ "$ninja_cmd" != /* ]]; then
    ninja_dir="$(CDPATH= cd -P -- "${ninja_cmd%/*}" && pwd -P)" || exit 1
    ninja_cmd="$ninja_dir/${ninja_cmd##*/}"
    unset ninja_dir
fi
if ninja_version="$("$ninja_cmd" --version 2>/dev/null)"; then
    :
else
    ninja_status=$?
    printf 'error: selected native LLVM Ninja does not report a version: %s\n' "$ninja_cmd" >&2
    exit "$ninja_status"
fi
printf 'WHP native LLVM Ninja: %s\n' "$ninja_cmd" >&2

# Native LLVM cannot bootstrap its own archive tools. After a cache miss,
# prefer a coherent *installed* GNU/LLVM pair for the native compiler family
# and retain the validated generic pair when specialization is unavailable.
# Explicit provider selections fail closed instead of silently switching.
bootstrap_archive_args=("$bootstrap_cc")
if [[ "$host_os" == macos && "$darwin_cmake_arch" == arm64e ]]; then
    bootstrap_archive_args+=("$sdkroot" "$deployment_target")
fi
bootstrap_archive_pair=$(
    PYTHON="${PYTHON:-python3}" whp_run_frontend_posix \
        "$SOURCE_DIR/scripts/whp-build/native-archive-pair.sh" "${bootstrap_archive_args[@]}"
) || {
    printf '%s\n' 'error: native LLVM requires a coherent native ar/ranlib seed pair' >&2
    exit 1
}
bootstrap_native_ar=${bootstrap_archive_pair%%$'\n'*}
bootstrap_native_ranlib=${bootstrap_archive_pair#*$'\n'}
unset bootstrap_archive_pair
if [[ -z "$bootstrap_native_ar" || -z "$bootstrap_native_ranlib" ||
      "$bootstrap_native_ar" == "$bootstrap_native_ranlib" ]]; then
    printf '%s\n' 'error: native LLVM archive selector returned an invalid pair' >&2
    exit 1
fi
printf 'WHP native LLVM archive tools: ar=%s; ranlib=%s\n' \
    "$bootstrap_native_ar" "$bootstrap_native_ranlib" >&2

# Keep the CMake/Ninja graph alive across interrupted builds and LLVM source
# revisions. Re-running CMake updates changed rules in place, while Ninja keeps
# object dependency state and rebuilds only affected outputs. A stale or
# partially installed toolchain is not evidence that the generated build graph
# is corrupt, because installation is staged separately below.
mkdir -p "$(dirname "$TOOLCHAIN_DIR")" "$TOOLCHAIN_WORK_DIR"
cmake_lldb_args=()
if [[ "$NATIVE_LLVM_ENABLE_LLDB" == 1 ]]; then
    # Keep disabled LLDB CMake knobs out of the ordinary Clang/LLD cache.
    cmake_lldb_args=(
    -DLLDB_ENABLE_PYTHON=OFF
    -DLLDB_ENABLE_SWIG=OFF
    -DLLDB_ENABLE_LUA=OFF
    -DLLDB_ENABLE_LIBEDIT=OFF
    -DLLDB_ENABLE_CURSES=OFF
    -DLLDB_ENABLE_LZMA=OFF
    -DLLDB_ENABLE_LIBXML2=OFF
    -DLLDB_ENABLE_TREESITTER=OFF
    -DLLDB_ENABLE_PROTOCOL_SERVERS=OFF
    -DLLDB_USE_SYSTEM_DEBUGSERVER=ON
    -DLLDB_ENABLE_LIBCXX_TESTS=OFF
    -DLLDB_INCLUDE_TESTS=OFF
    )
fi

# Bash 3.2 treats empty optional arrays as unset under nounset.
# Expand only populated argument lists, retaining each argument verbatim.
cmake_args=(
    -S "$LLVM_SOURCE_DIR/llvm"
    -B "$LLVM_BUILD_DIR"
    -G Ninja
    -UCMAKE_MAKE_PROGRAM
    "-DCMAKE_MAKE_PROGRAM=$ninja_cmd"
    "$llvm_python_cmake_arg"
    # Do not allow PATH or stale CMake cache entries to switch between
    # host GNU, Apple, LLVM and target-specific archive implementations.
    "-DCMAKE_AR=$bootstrap_native_ar"
    "-DCMAKE_RANLIB=$bootstrap_native_ranlib"
    -DCMAKE_BUILD_TYPE=Release
    # Drop old cross-target cache entries without removing the incremental
    # Ninja graph or its compiled objects and depfiles.
    -UCMAKE_TOOLCHAIN_FILE
    -UCMAKE_SYSROOT
    -UCMAKE_FIND_ROOT_PATH
    -UCMAKE_PROJECT_TOP_LEVEL_INCLUDES
    -UCMAKE_PROJECT_INCLUDE
    -UCMAKE_PROJECT_INCLUDE_BEFORE
    # Cached C/C++ targets and external toolchains must not outlive the host ABI.
    -UCMAKE_C_COMPILER_TARGET
    -UCMAKE_CXX_COMPILER_TARGET
    -UCMAKE_ASM_COMPILER_TARGET
    # A prior CMake compiler argument can still select an old --target.
    -UCMAKE_C_COMPILER_ARG1
    -UCMAKE_CXX_COMPILER_ARG1
    -UCMAKE_ASM_COMPILER_ARG1
    -UCMAKE_C_COMPILER_EXTERNAL_TOOLCHAIN
    -UCMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN
    -UCMAKE_APPLE_SILICON_PROCESSOR
    -UCMAKE_ASM_COMPILER_LAUNCHER
    -UCMAKE_C_LINKER_LAUNCHER
    -UCMAKE_CXX_LINKER_LAUNCHER
    # Explicitly clear persistent CMakeCache global flags from older builds.
    # Assembly flags can retain host-only ISA options (e.g. -msse4.2)
    # across an x86 -> AArch64 build-tree change, independently of C/C++.
    # Only the controlled Release C/C++ options may carry macros.
    -DCMAKE_C_FLAGS=
    -DCMAKE_CXX_FLAGS=
    -DCMAKE_ASM_FLAGS=
    -DCMAKE_ASM_FLAGS_RELEASE=
    "-DCMAKE_C_FLAGS_RELEASE=$llvm_bootstrap_cflags"
    "-DCMAKE_CXX_FLAGS_RELEASE=$llvm_bootstrap_cxxflags"
    "-DCMAKE_CXX_STANDARD=$LLVM_CXX_STANDARD"
    -DCMAKE_CXX_STANDARD_REQUIRED=ON
    # From C++20, CMake scans every source for modules if the compiler can,
    # and GCC then compiles in its experimental modules mode. LLVM has none.
    -DCMAKE_CXX_SCAN_FOR_MODULES=OFF
    "-DCMAKE_DISABLE_PRECOMPILE_HEADERS=$cmake_disable_precompile_headers"
    -DCMAKE_C_COMPILER="$bootstrap_cc"
    -DCMAKE_CXX_COMPILER="$bootstrap_cxx"
    # Never let LLVM's legacy RULE_LAUNCH_COMPILE cache option override
    # the independent C/C++ launchers selected above for PCH safety.
    -DLLVM_CCACHE_BUILD=OFF
    "${cmake_compiler_launcher_args[@]}"
    "${bootstrap_linker_args[@]}"
    -DCMAKE_INSTALL_PREFIX="$TOOLCHAIN_DIR"
    -DCMAKE_EXPORT_COMPILE_COMMANDS=OFF
    -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=OFF
    -DCMAKE_SKIP_INSTALL_ALL_DEPENDENCY=ON
    -DCMAKE_INSTALL_MESSAGE=NEVER
    "-DLLVM_ENABLE_PROJECTS=$llvm_enable_projects"
    "-DLLVM_ENABLE_RUNTIMES=$llvm_enable_runtimes"
    "-DLLVM_CODEGEN_OPTIMIZE_SIZE=$llvm_codegen_optimize_size"
    "-DLLVM_WHP_LEAN_TOOLS=$llvm_lean_tools"
    "-DLLVM_HOST_ALLOCATOR=$llvm_host_allocator"
    "-DLLVM_JEMALLOC_LIBRARY=$llvm_jemalloc_library"
    "-DLLVM_TARGETS_TO_BUILD=$LLVM_TARGETS_TO_BUILD"
    # Prevent a stale CMakeCache from selecting a different native backend.
    # LLVM derives host from the separately validated LLVM_HOST_TRIPLE.
    -DLLVM_TARGET_ARCH=host
    "-DLLD_ENABLE_BACKENDS=$LLD_ENABLE_BACKENDS"
    "-DLLVM_HOST_TRIPLE=$llvm_host_triple"
    "-DLLVM_DEFAULT_TARGET_TRIPLE=$llvm_default_target_triple"
    # Keep the installed driver on the platform default; the QEMU build
    # selects its exact LLD explicitly after ABI/runtime validation.
    -DCLANG_DEFAULT_LINKER=
    # Use the platform's standard SDK include directory, not an old
    # configure-time override that replaces usr/include.
    -DC_INCLUDE_DIRS=
    "-DLLVM_DISTRIBUTION_COMPONENTS=$llvm_distribution_components"
    -DBUILD_SHARED_LIBS=OFF
    -DLLVM_ENABLE_PIC=ON
    "-DLLVM_BUILD_LLVM_DYLIB=$llvm_build_shared"
    "-DLLVM_LINK_LLVM_DYLIB=$llvm_link_shared"
    "-DCLANG_LINK_CLANG_DYLIB=$clang_link_shared"
    -DLLVM_DYLIB_COMPONENTS=all
    -DLLVM_APPEND_VC_REV=OFF
    -DLLVM_FORCE_VC_REVISION=
    -DLLVM_FORCE_VC_REPOSITORY=
    "-DLLVM_PARALLEL_COMPILE_JOBS=$LLVM_COMPILE_JOBS"
    "-DLLVM_PARALLEL_LINK_JOBS=$LLVM_LINK_JOBS"
    "-DLLVM_PARALLEL_TABLEGEN_JOBS=$LLVM_TABLEGEN_JOBS"
    "-DLLVM_EXTERNAL_PROJECT_BUILD_TOOL_ARGS=-j$llvm_external_jobs"
    -DLLVM_ENABLE_LTO=OFF
    -DLLVM_ENABLE_FATLTO=OFF
    -DLLVM_BUILD_INSTRUMENTED=OFF
    -DLLVM_ENABLE_ASSERTIONS=OFF
    -DLLVM_ENABLE_MODULES=OFF
    -DLLVM_ENABLE_PLUGINS=OFF
    "-DLLVM_ENABLE_BACKTRACES=$llvm_crash_backtraces"
    -DLLVM_ENABLE_CRASH_OVERRIDES=OFF
    "-DLLVM_ENABLE_UNWIND_TABLES=$llvm_crash_backtraces"
    -DLLVM_ENABLE_LIBEDIT=OFF
    -DLLVM_ENABLE_LIBPFM=OFF
    -DLLVM_ENABLE_Z3_SOLVER=OFF
    -DLLVM_ENABLE_WARNINGS=OFF
    -DLLVM_ENABLE_PEDANTIC=OFF
    -DLLVM_INCLUDE_TESTS=OFF
    -DLLVM_INCLUDE_EXAMPLES=OFF
    -DLLVM_INCLUDE_BENCHMARKS=OFF
    -DLLVM_INCLUDE_DOCS=OFF
    -DLLVM_INCLUDE_UTILS=OFF
    "-DLLVM_INCLUDE_RUNTIMES=$llvm_include_runtimes"
    -DLLVM_ENABLE_BINDINGS=OFF
    -DLLVM_ENABLE_TELEMETRY=OFF
    -DCLANG_INCLUDE_TESTS=OFF
    -DCLANG_ENABLE_STATIC_ANALYZER=OFF
    -DLLD_INCLUDE_TESTS=OFF
    ${cmake_lldb_args[@]+"${cmake_lldb_args[@]}"}
    -DLLVM_ENABLE_ZLIB=OFF
    -DLLVM_ENABLE_ZSTD=OFF
    "-DLLVM_ENABLE_LIBXML2=$llvm_enable_libxml2"
    ${cmake_darwin_runtime_args[@]+"${cmake_darwin_runtime_args[@]}"}
    ${cmake_host_args[@]+"${cmake_host_args[@]}"}
)

# The linker name and path are not enough for an incremental configure:
# a new SDK or LLVM may replace the executable at the same pathname.
# Ask both Darwin seed drivers which program they would actually invoke.
# This is a dry run, and its digest is only needed on the build/cache-miss path.
native_llvm_bootstrap_linker_identity()
{
    if [[ "$host_os" != macos ]]; then
        printf '%s\n' host-default
        return 0
    fi
    "$llvm_python" - "$bootstrap_cc" "$bootstrap_cxx" "$darwin_cmake_arch" \
        "$sdkroot" "$deployment_target" "$bootstrap_linker_name" <<'PY'
import hashlib
import os
import shlex
import shutil
import subprocess
import sys

cc, cxx, arch, sdk, deployment, selected = sys.argv[1:]
digests = {}
for compiler, language in ((cc, "c"), (cxx, "c++")):
    args = [compiler, "-###", "-arch", arch, "-isysroot", sdk,
            "-mmacosx-version-min=" + deployment]
    if selected != "system":
        args += ["-fuse-ld=lld", "--ld-path=" + selected]
    args += ["-x", language, os.devnull, "-o", os.devnull]
    try:
        trace = subprocess.run(args, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True,
                               check=True, timeout=20).stdout
        matches = []
        for line in trace.splitlines():
            try:
                words = shlex.split(line)
            except ValueError:
                continue
            if not words:
                continue
            if any(words[i:i+2] == ["-o", os.devnull]
                   for i in range(1, len(words)-1)):
                path = shutil.which(words[0])
                if path:
                    matches.append(os.path.realpath(path))
        if len(matches) != 1:
            raise ValueError("could not identify one linker in driver trace")
        path = matches[0]
        if selected != "system" and path != os.path.realpath(selected):
            raise ValueError("driver resolved a different managed linker")
        if path not in digests:
            with open(path, "rb") as stream:
                digest = hashlib.sha256()
                for block in iter(lambda: stream.read(1024 * 1024), b""):
                    digest.update(block)
            digests[path] = digest.hexdigest()
        print(f"{language}|{arch}|{path}|{digests[path]}")
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        sys.exit(f"native LLVM linker identity ({language}): {exc}")
PY
}

bootstrap_linker_cache_ok=1
if ! bootstrap_linker_identity="$(native_llvm_bootstrap_linker_identity)"; then
    # Older seed drivers may not expose a parseable dry run. Do not prevent
    # LLVM from building, but never admit a cached configure on that evidence.
    bootstrap_linker_identity=unresolved
    bootstrap_linker_cache_ok=0
    printf 'warning: native linker identity unresolved; reconfiguring LLVM\n' >&2
fi

# Reuse the generated Ninja graph when the invocation is unchanged.
# Ninja's RERUN_CMAKE rule still regenerates that graph if tracked CMake
# inputs have changed, including CMakeLists.txt updates in the LLVM submodule.
# This avoids paying for a full LLVM CMake configure again on an interrupted
# build or an install-validation retry. Never use the installed-toolchain ABI
# marker for this decision: configuration and installation are distinct states.
cmake_config_marker="$LLVM_BUILD_DIR/.whp-native-llvm-cmake-config"
cmake_config_identity="$(
    printf 'WHP_CMAKE_CONFIG_SCHEMA=3\n'
    # A gitlink revision switch may leave timestamps older than build.ninja.
    # Include the exact source producer, not only compiler options.
    printf 'LLVM_GIT_COMMIT=%q\n' "$llvm_revision"
    printf 'LLVM_SOURCE_DIR=%q\n' "$LLVM_SOURCE_DIR"
    printf 'CMAKE=%q\n' "$cmake_cmd"
    printf 'CMAKE_PRODUCER=%q\n' "${cmake_producer_identity:-}"
    printf 'NINJA_VERSION=%q\n' "$ninja_version"
    "$cmake_cmd" --version | sed -n '1p'
    printf 'CC_VERSION=%q\n' "$bootstrap_cc_version"
    printf 'CXX_VERSION=%q\n' "$bootstrap_cxx_version"
    printf 'BOOTSTRAP_LINKER_IDENTITY=%q\n' "$bootstrap_linker_identity"
    for env_name in PATH AR RANLIB PKG_CONFIG \
                    WHP_BUILD_BASH WHP_BUILD_FRONTEND_KIND WHP_BUILD_FRONTEND_SHELL \
                    CONFIG_SHELL LLVM_CONFIG_GUESS_SHELL CMAKE_WHP_BUILD_SHELL \
                    CMAKE_PREFIX_PATH CMAKE_LIBRARY_PATH CMAKE_INCLUDE_PATH \
                    CMAKE_TOOLCHAIN_FILE CMAKE_FIND_ROOT_PATH \
                    PKG_CONFIG_PATH PKG_CONFIG_LIBDIR PKG_CONFIG_SYSROOT_DIR \
                    SDKROOT MACOSX_DEPLOYMENT_TARGET CLANG_NO_DEFAULT_CONFIG; do
        printf '%s=%q\n' "$env_name" "${!env_name-}"
    done
    printf 'ARG=%q\n' "${cmake_args[@]}"
)"
# WHP_NATIVE_LLVM_CMAKE_CACHE_GUARD_BEGIN
# CMake caches compiler ARG1 both in CMakeCache.txt and in generated
# CMakeFiles/*/CMake{C,CXX,ASM}Compiler.cmake. Unsetting the cache entry alone
# does not clear the generated compiler information on reconfiguration.
native_llvm_cmake_compiler_arg1_poisoned()
{
    local cache="$LLVM_BUILD_DIR/CMakeCache.txt"
    local compiler_info

    if [[ -f "$cache" ]] &&
       grep -Eq '^CMAKE_(C|CXX|ASM)_COMPILER_ARG1:[^=]*=.+$' "$cache"; then
        return 0
    fi
    for compiler_info in "$LLVM_BUILD_DIR"/CMakeFiles/*/CMake{C,CXX,ASM}Compiler.cmake; do
        [[ -f "$compiler_info" ]] || continue
        if grep -Eq '^set\(CMAKE_(C|CXX|ASM)_COMPILER_ARG1 "[^"]+"\)' "$compiler_info"; then
            return 0
        fi
    done
    return 1
}

native_llvm_reset_compiler_arg1_metadata()
{
    local compiler_info

    native_llvm_cmake_compiler_arg1_poisoned || return 0
    printf 'WHP native LLVM: clearing stale CMake compiler ARG1 metadata before reconfigure\n' >&2
    # Only generated compiler identification is replaced. Keep the existing
    # CMake cache, Ninja graph, depfiles, objects and installed LLVM intact.
    for compiler_info in "$LLVM_BUILD_DIR"/CMakeFiles/*/CMake{C,CXX,ASM}Compiler.cmake; do
        [[ -f "$compiler_info" ]] || continue
        rm -f -- "$compiler_info" || return 1
    done
}

native_llvm_cmake_cache_clean()
{
    local cache="$LLVM_BUILD_DIR/CMakeCache.txt"
    local kind recorded
    [[ -f "$cache" ]] || return 1
    if native_llvm_cmake_compiler_arg1_poisoned; then
        printf 'WHP native LLVM: cached compiler ARG1 may override the target triple; reconfiguring\n' >&2
        return 1
    fi
    # An unchanged marker does not guarantee that another producer did not
    # inject foreign target options into the persistent CMake cache.
    if grep -Eq '^(CMAKE_TOOLCHAIN_FILE|CMAKE_SYSROOT|CMAKE_FIND_ROOT_PATH|CMAKE_PROJECT_TOP_LEVEL_INCLUDES|CMAKE_PROJECT_INCLUDE|CMAKE_PROJECT_INCLUDE_BEFORE|CMAKE_C_COMPILER_TARGET|CMAKE_CXX_COMPILER_TARGET|CMAKE_ASM_COMPILER_TARGET|CMAKE_C_COMPILER_EXTERNAL_TOOLCHAIN|CMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN|CMAKE_APPLE_SILICON_PROCESSOR|CMAKE_ASM_COMPILER_LAUNCHER|CMAKE_C_LINKER_LAUNCHER|CMAKE_CXX_LINKER_LAUNCHER):[^=]*=.+$' "$cache"; then
        printf 'WHP native LLVM: stale CMake cross-target variables; reconfiguring in place\n' >&2
        return 1
    fi
    # Per-configuration Release flags are independent of base LDFLAGS and
    # can reintroduce architecture, LTO, runtimes and sysroots silently.
    if grep -Eq '^CMAKE_(EXE|SHARED|MODULE|STATIC)_LINKER_FLAGS_RELEASE:[^=]*=.+$' "$cache"; then
        printf 'WHP native LLVM: stale Release linker flags; reconfiguring in place\n' >&2
        return 1
    fi
    # A cached base link setting must still match the selected native linker.
    for kind in EXE SHARED MODULE STATIC; do
        recorded="$(grep -E "^CMAKE_${kind}_LINKER_FLAGS:[^=]*=" "$cache" || true)"
        if [[ -n "$recorded" ]]; then
            [[ "${recorded#*=}" == "" ]] || return 1
        fi
    done

    # Compare actual cached values using the already admitted native Python.
    # This avoids awk dialect/escaping differences and accepts CMake's
    # equivalent representations without accepting a different ABI.
    if ! WHP_CMAKE_PRODUCER_IDENTITY="${cmake_producer_identity:-}" \
        "$llvm_python" - "$cache" ${cmake_args[@]+"${cmake_args[@]}"} <<'PY'
import json
import os
import re
import sys

protected = set("""
CMAKE_GENERATOR CMAKE_COMMAND CMAKE_ROOT CMAKE_BUILD_TYPE CMAKE_C_COMPILER CMAKE_CXX_COMPILER
CMAKE_C_COMPILER_LAUNCHER CMAKE_CXX_COMPILER_LAUNCHER CMAKE_AR CMAKE_RANLIB
CMAKE_MAKE_PROGRAM Python3_EXECUTABLE CMAKE_OSX_SYSROOT
CMAKE_OSX_ARCHITECTURES LLVM_MACOS_HOST_EXPECTED_TARGETCONDITIONALS_SHA256
CMAKE_OSX_DEPLOYMENT_TARGET CMAKE_INSTALL_PREFIX CMAKE_C_FLAGS
CMAKE_CXX_FLAGS CMAKE_ASM_FLAGS CMAKE_C_FLAGS_RELEASE
CMAKE_CXX_FLAGS_RELEASE CMAKE_ASM_FLAGS_RELEASE CMAKE_CXX_STANDARD
CMAKE_DISABLE_PRECOMPILE_HEADERS CMAKE_EXE_LINKER_FLAGS
CMAKE_SHARED_LINKER_FLAGS CMAKE_MODULE_LINKER_FLAGS
CMAKE_STATIC_LINKER_FLAGS CMAKE_EXE_LINKER_FLAGS_RELEASE
CMAKE_SHARED_LINKER_FLAGS_RELEASE CMAKE_MODULE_LINKER_FLAGS_RELEASE
CMAKE_STATIC_LINKER_FLAGS_RELEASE CMAKE_INTERPROCEDURAL_OPTIMIZATION
LLVM_HOST_TRIPLE LLVM_DEFAULT_TARGET_TRIPLE CLANG_DEFAULT_LINKER
C_INCLUDE_DIRS LLVM_TARGETS_TO_BUILD LLVM_TARGET_ARCH LLVM_ENABLE_PROJECTS
LLVM_ENABLE_RUNTIMES LLVM_HOST_ALLOCATOR LLVM_JEMALLOC_LIBRARY
LLVM_CODEGEN_OPTIMIZE_SIZE LLVM_WHP_LEAN_TOOLS LLVM_INCLUDE_RUNTIMES
LLVM_DISTRIBUTION_COMPONENTS LLVM_ENABLE_LTO LLVM_ENABLE_FATLTO
LLVM_CCACHE_BUILD LLVM_APPEND_VC_REV LLVM_FORCE_VC_REVISION
LLVM_FORCE_VC_REPOSITORY LLVM_ENABLE_LLD LLVM_USE_LINKER
LLVM_USE_LINKER_PATH LLVM_ENABLE_BACKTRACES LLVM_ENABLE_UNWIND_TABLES
LLVM_BUILD_LLVM_DYLIB LLVM_LINK_LLVM_DYLIB CLANG_LINK_CLANG_DYLIB
RUNTIMES_CMAKE_ARGS BUILTINS_CMAKE_ARGS LLVM_EXTERNAL_PROJECT_BUILD_TOOL_ARGS
""".split())
bool_values = {
    "ON": True, "TRUE": True, "YES": True, "Y": True, "1": True,
    "OFF": False, "FALSE": False, "NO": False, "N": False, "0": False,
}
path_keys = {
    "CMAKE_C_COMPILER", "CMAKE_CXX_COMPILER", "CMAKE_AR", "CMAKE_RANLIB",
    "CMAKE_MAKE_PROGRAM", "CMAKE_COMMAND", "CMAKE_ROOT", "Python3_EXECUTABLE", "CMAKE_OSX_SYSROOT",
    "CMAKE_INSTALL_PREFIX", "LLVM_USE_LINKER_PATH",
    "CMAKE_C_COMPILER_LAUNCHER", "CMAKE_CXX_COMPILER_LAUNCHER",
    "LLVM_JEMALLOC_LIBRARY",
}
version_keys = {"CMAKE_OSX_DEPLOYMENT_TARGET"}
triple_keys = {"LLVM_HOST_TRIPLE", "LLVM_DEFAULT_TARGET_TRIPLE"}


def version(value):
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+)*", value):
        return None
    parts = [int(part) for part in value.split(".")]
    while len(parts) > 1 and parts[-1] == 0:
        parts.pop()
    return tuple(parts)


def apple_macos_triple(value):
    # Keep arm64e distinct from arm64/aarch64 and never translate Darwin
    # kernel numbers, iOS, or Classic Mac OS into macOS deployment versions.
    match = re.fullmatch(
        r"(arm64e|arm64|aarch64|x86_64)-apple-macosx?([0-9]+(?:\.[0-9]+)*)",
        value,
    )
    if not match:
        return None
    return (match[1], version(match[2]))


def equivalent(name, kind, actual, expected):
    if actual == expected:
        return True
    if kind == "BOOL":
        a, b = bool_values.get(actual.upper()), bool_values.get(expected.upper())
        return a is not None and b is not None and a == b
    if name in path_keys and os.path.isabs(actual) and os.path.isabs(expected):
        try:
            if not os.path.samefile(actual, expected):
                return False
            if name in {"CMAKE_OSX_SYSROOT", "CMAKE_INSTALL_PREFIX", "CMAKE_ROOT"}:
                return True
            # Executables may dispatch by argv[0] (clang vs clang++, clang-cl)
            # or discover a virtual environment/resources beside their path.
            # Admit spelling/parent aliases, not a different invocation name
            # or installation directory merely pointing at the same inode.
            return (os.path.basename(actual) == os.path.basename(expected) and
                    os.path.samefile(os.path.dirname(actual),
                                     os.path.dirname(expected)))
        except OSError:
            return False
    if name in version_keys:
        a, b = version(actual), version(expected)
        return a is not None and a == b
    if name in triple_keys:
        a, b = apple_macos_triple(actual), apple_macos_triple(expected)
        return a is not None and a == b
    return False


found = {}
duplicates = set()
try:
    with open(sys.argv[1], encoding="utf-8") as cache_file:
        for line in cache_file:
            entry = line.rstrip("\n").partition("=")
            if not entry[1]:
                continue
            name, sep, kind = entry[0].partition(":")
            if not sep or name not in protected:
                continue
            if name in found:
                duplicates.add(name)
            found[name] = (kind, entry[2])
except (OSError, UnicodeError) as exc:
    sys.exit(f"WHP native LLVM: cannot read CMake cache: {exc}")

wanted = {"CMAKE_GENERATOR": "Ninja"}
producer = os.environ.get("WHP_CMAKE_PRODUCER_IDENTITY")
if producer:
    try:
        identity = json.loads(producer)
        for key in ("CMAKE_COMMAND", "CMAKE_ROOT"):
            wanted[key] = identity[key]
    except (ValueError, TypeError, KeyError) as exc:
        sys.exit(f"WHP native LLVM: invalid CMake producer identity: {exc}")
for arg in sys.argv[2:]:
    if not arg.startswith("-D"):
        continue
    lhs, sep, value = arg[2:].partition("=")
    name = lhs.partition(":")[0]
    if not sep or name not in protected:
        continue
    if name in wanted and wanted[name] != value:
        duplicates.add(name)
    wanted[name] = value

invalid = False
for name, expected in sorted(wanted.items()):
    if (name in duplicates or name not in found or
            not equivalent(name, found[name][0], found[name][1], expected)):
        print(f"WHP native LLVM: CMake cache mismatch for {name}", file=sys.stderr)
        invalid = True
sys.exit(1 if invalid else 0)
PY
    then
        printf 'WHP native LLVM: effective CMake cache differs; reconfiguring in place\n' >&2
        return 1
    fi
}
# WHP_NATIVE_LLVM_CMAKE_CACHE_GUARD_END

if [[ "$TOOLCHAIN_FORCE_REBUILD" == 0 &&
      "$bootstrap_linker_cache_ok" == 1 &&
      -f "$LLVM_BUILD_DIR/CMakeCache.txt" &&
      -f "$LLVM_BUILD_DIR/build.ninja" &&
      -f "$cmake_config_marker" &&
      "$(cat "$cmake_config_marker")" == "$cmake_config_identity" ]] &&
   native_llvm_cmake_cache_clean; then
    printf 'WHP native LLVM: reusing existing CMake/Ninja configuration\n' >&2
else
    # A failed configure must not leave behind a valid reuse marker.
    rm -f "$cmake_config_marker"
    native_llvm_reset_compiler_arg1_metadata || {
        printf 'error: cannot remove stale CMake compiler metadata
' >&2
        exit 1
    }
    "$cmake_cmd" "${cmake_args[@]}"
    # A successful CMake process exit alone is not proof that protected
    # flags were applied; validate the generated cache before publishing a
    # reusable identity or executing any Ninja compilation.
    if ! native_llvm_cmake_cache_clean; then
        printf 'error: native LLVM CMake configuration retained conflicting ABI or toolchain settings\n' >&2
        exit 1
    fi
    printf '%s\n' "$cmake_config_identity" > "$cmake_config_marker"
fi

if [[ "$TOOLCHAIN_FORCE_REBUILD" == 1 ]]; then
    "$cmake_cmd" --build "$LLVM_BUILD_DIR" --target clean "${cmake_parallel_args[@]}"
fi

# Keep traversing independent Ninja edges after a compile failure so the
# persistent build tree contains every object that can be built. Ninja still
# returns failure after exhausting the reachable graph, so errors remain fatal
# and installation is never attempted from an incomplete distribution.
NINJA_CRITICAL_PATH_TIMES="$LLVM_NINJA_CRITICAL_PATH_TIMES" \
    "$cmake_cmd" --build "$LLVM_BUILD_DIR" --target distribution "${cmake_parallel_args[@]}" -- -k 0

stage_root="$TOOLCHAIN_WORK_DIR/install-root.$$"
rm -rf "$stage_root"
mkdir -p "$stage_root"
DESTDIR="$stage_root" \
    "$cmake_cmd" --build "$LLVM_BUILD_DIR" --target install-distribution \
        "${cmake_parallel_args[@]}"
staged_toolchain="$stage_root$TOOLCHAIN_DIR"
[[ -x "$staged_toolchain/bin/clang" ]] || {
    printf 'error: WHP native LLVM did not install clang\n' >&2
    exit 1
}
if [[ ! -x "$staged_toolchain/bin/clang++" ]]; then
    ln -s clang "$staged_toolchain/bin/clang++"
fi

smoke_dir="$TOOLCHAIN_WORK_DIR/smoke"
rm -rf "$smoke_dir"
mkdir -p "$smoke_dir"
cat >"$smoke_dir/smoke.c" <<EOF
#ifndef $smoke_macro
#error native LLVM selected the wrong host backend
#endif
int whp_native_llvm_smoke(void) { return 0; }
EOF
cat >"$smoke_dir/smoke.cc" <<'EOF'
static_assert(sizeof(void *) >= 4, "unexpected native pointer width");
int whp_native_llvm_cxx_smoke() { return 0; }
EOF

smoke_arch_args=()
if [[ "$host_os" == macos ]]; then
    smoke_arch_args=(
        -arch "$darwin_cmake_arch"
        -isysroot "$sdkroot"
        "-mmacosx-version-min=$deployment_target"
    )
fi
if [[ "$host_os" == macos && "$darwin_cmake_arch" == arm64e ]]; then
    cat >>"$smoke_dir/smoke.c" <<'EOF'
#ifndef __arm64e__
#error native LLVM lost the arm64e ABI during the installed-toolchain smoke test
#endif
#if !defined(__PTRAUTH__) || !__has_feature(ptrauth_calls)
#error native LLVM lost arm64e indirect-call pointer authentication
#endif
static int whp_arm64e_target(int value) { return value + 1; }
static int (*whp_arm64e_fp)(int) = whp_arm64e_target;
int whp_native_llvm_arm64e_smoke(int value) { return whp_arm64e_fp(value); }
EOF
    cat >>"$smoke_dir/smoke.cc" <<'EOF'
#ifndef __arm64e__
#error native LLVM C++ lost the arm64e ABI
#endif
#if !defined(__PTRAUTH__) || !__has_feature(ptrauth_calls)
#error native LLVM C++ lost arm64e indirect-call pointer authentication
#endif
static int whp_arm64e_cxx_callback(void) { return 0; }
int whp_arm64e_cxx_smoke(void) {
    int (*volatile callback)(void) = whp_arm64e_cxx_callback;
    return callback();
}
EOF
fi
"$staged_toolchain/bin/clang" ${smoke_arch_args[@]+"${smoke_arch_args[@]}"} \
    -c "$smoke_dir/smoke.c" -o "$smoke_dir/smoke.o"
"$staged_toolchain/bin/clang++" ${smoke_arch_args[@]+"${smoke_arch_args[@]}"} \
    -c "$smoke_dir/smoke.cc" -o "$smoke_dir/smoke-cxx.o"

# Do not publish an installation if its SDK changed during compilation.
if [[ "$host_os" == macos ]]; then
    if [[ "$(native_llvm_sdk_header_fingerprint "$sdkroot")" != "$sdk_header_sha256" ]]; then
        printf '%s\n' 'error: TargetConditionals.h changed during native LLVM build; rerun bootstrap' >&2
        exit 1
    fi
fi
printf '%s\n' "$expected_marker" > "$staged_toolchain/.whp-native-llvm"
# Each failed probe now prints its own category and specific reason.
# Keep the old installed toolchain and incremental Ninja graph on failure.
usable "$staged_toolchain" || exit $?
verify_asan_when_requested "$staged_toolchain" || exit 1

old_toolchain="${TOOLCHAIN_DIR}.old.$$"
rm -rf "$old_toolchain"
if [[ -e "$TOOLCHAIN_DIR" ]]; then
    mv "$TOOLCHAIN_DIR" "$old_toolchain"
fi
if ! mv "$staged_toolchain" "$TOOLCHAIN_DIR"; then
    [[ ! -e "$old_toolchain" ]] || mv "$old_toolchain" "$TOOLCHAIN_DIR"
    exit 1
fi
# Recheck *after relocation*. Clang discovers builtin headers relative to
# its executable, so a passing staging probe does not prove the published
# toolchain has the same usable resource directory.
if ! usable "$TOOLCHAIN_DIR"; then
    printf '%s\n' 'error: relocated native LLVM failed final compiler/header validation; restoring previous toolchain' >&2
    rm -rf "$TOOLCHAIN_DIR"
    if [[ -e "$old_toolchain" ]]; then
        mv "$old_toolchain" "$TOOLCHAIN_DIR"
    fi
    exit 1
fi
rm -rf "$old_toolchain" "$stage_root"
stage_root=""

printf 'WHP native LLVM target backends: %s\n' "$LLVM_TARGETS_TO_BUILD" >&2
printf 'WHP native LLVM LLD backends: %s\n' "$LLD_ENABLE_BACKENDS" >&2
printf 'WHP native LLVM Windows manifest merger: %s\n' \
    "$([[ "$LLVM_WINDOWS_MANIFEST" == 1 ]] && printf enabled || printf disabled)" >&2
printf 'WHP native LLVM ready: %s\n' "$TOOLCHAIN_DIR" >&2
printf '%s\n' "$TOOLCHAIN_DIR" >&3
