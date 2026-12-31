#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(CDPATH= cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
SOURCE_DIR="$(CDPATH= cd -P -- "$SCRIPT_DIR/.." && pwd -P)"

clear_inherited_libtool_environment()
{
    local name
    # The managed Bash has no Readline or compgen. Expand only the Libtool
    # namespaces, leaving WHP seed identities and unrelated variables intact.
    unset -v LTCC LTCFLAGS LIBTOOL LIBTOOLIZE LIBTOOLIZE_OPTIONS
    for name in "${!LT_@}" "${!_lt_@}" "${!lt_cv_@}"; do
        unset -v "$name"
    done
    # Recursive make flags can otherwise reintroduce LIBTOOL= overrides.
    # This bootstrap controls its own make parallelism and tool arguments.
    unset MAKEFLAGS MFLAGS GNUMAKEFLAGS MAKEOVERRIDES MAKEFILES MAKELEVEL
}

clear_inherited_libtool_environment

clear_inherited_terminal_environment()
{
    # Terminal launch metadata is not a toolchain input. The Binutils
    # configure key includes its effective environment and feeds the GCC
    # key, so inheriting a fresh terminal session ID would restart both.
    unset TERM_SESSION_ID TERM_PROGRAM TERM_PROGRAM_VERSION
    unset ITERM_SESSION_ID ITERM_PROFILE WINDOWID
}

clear_inherited_terminal_environment

TOOLCHAIN_TARGET="${POWERPC_TOOLCHAIN_TARGET:-powerpc-none-elf}"
target_family=powerpc
target_label=PowerPC
target_machine=PowerPC
toolchain_marker=.whp-powerpc-toolchain
gcc_target_config=(--with-cpu=604)
case "$TOOLCHAIN_TARGET" in
    powerpc-none-elf|powerpc-elf)
        target_endian=big
        target_byte_order=__ORDER_BIG_ENDIAN__
        ;;
    powerpcle-none-elf)
        target_endian=little
        target_byte_order=__ORDER_LITTLE_ENDIAN__
        ;;
    i[3456]86-none-elf)
        target_family=x86
        target_label='GNU x86'
        target_machine='Intel 80386'
        target_endian=little
        target_byte_order=__ORDER_LITTLE_ENDIAN__
        toolchain_marker=.whp-i386-gnu-toolchain
        gcc_target_config=(--with-arch="${TOOLCHAIN_TARGET%%-*}")
        ;;
    *) printf 'error: unsupported GNU firmware target: %s\n' "$TOOLCHAIN_TARGET" >&2; exit 1 ;;
esac
export POWERPC_TOOLCHAIN_TARGET="$TOOLCHAIN_TARGET"
TOOLCHAIN_DIR="${POWERPC_TOOLCHAIN_DIR:-$SOURCE_DIR/build/toolchains/$TOOLCHAIN_TARGET}"
toolchain_root="$(dirname "$TOOLCHAIN_DIR")"
TOOLCHAIN_WORK_DIR="$toolchain_root/toolchain-work/$TOOLCHAIN_TARGET"
TOOLCHAIN_DOWNLOAD_DIR="$toolchain_root/toolchain-downloads"
TOOLCHAIN_FORCE_REBUILD="${POWERPC_TOOLCHAIN_FORCE_REBUILD:-0}"
# Host-tool compilers must not silently inherit a target QEMU artifact CC/CXX.
# Explicit GNU-toolchain overrides win, followed by admitted build-machine
# drivers, then native host defaults.
TOOLCHAIN_HOST_CC="${TOOLCHAIN_HOST_CC:-${CC_FOR_BUILD:-cc}}"
TOOLCHAIN_HOST_CXX="${TOOLCHAIN_HOST_CXX:-${CXX_FOR_BUILD:-c++}}"
TOOLCHAIN_HOST_AR="${TOOLCHAIN_HOST_AR:-}"
TOOLCHAIN_HOST_NM="${TOOLCHAIN_HOST_NM:-}"
TOOLCHAIN_HOST_RANLIB="${TOOLCHAIN_HOST_RANLIB:-}"
TOOLCHAIN_HOST_STRIP="${TOOLCHAIN_HOST_STRIP:-}"
TOOLCHAIN_PKG_CONFIG="${TOOLCHAIN_PKG_CONFIG:-false}"
config_shell="${CONFIG_SHELL:-/bin/bash}"
TOOLCHAIN_BUILD_TRIPLET="${POWERPC_TOOLCHAIN_BUILD:-}"
TOOLCHAIN_HOST_TRIPLET="${POWERPC_TOOLCHAIN_HOST:-}"
TOOLCHAIN_HOST_CFLAGS="${TOOLCHAIN_HOST_CFLAGS:-}"
TOOLCHAIN_HOST_CXXFLAGS="${TOOLCHAIN_HOST_CXXFLAGS:-}"
TOOLCHAIN_HOST_CPPFLAGS="${TOOLCHAIN_HOST_CPPFLAGS:-}"
TOOLCHAIN_HOST_LDFLAGS="${TOOLCHAIN_HOST_LDFLAGS:-}"
toolchain_cc_for_build="$TOOLCHAIN_HOST_CC"
toolchain_cxx_for_build="$TOOLCHAIN_HOST_CXX"
MAKE_CMD="${MAKE_CMD:-${MAKE:-make}}"
JOBS="${JOBS:-1}"
stage_root=""
temporary_download=""
bootstrap_stage="initialization"
host_configure_args=()
host_zlib=bundled

BINUTILS_VERSION="${POWERPC_BINUTILS_VERSION:-2.44}"
GCC_VERSION="${POWERPC_GCC_VERSION:-14.2.0}"
BINUTILS_ARCHIVE="binutils-${BINUTILS_VERSION}.tar.xz"
GCC_ARCHIVE="gcc-${GCC_VERSION}.tar.xz"
BINUTILS_URL="${POWERPC_BINUTILS_URL:-https://sourceware.org/pub/binutils/releases/$BINUTILS_ARCHIVE}"
GCC_URL="${POWERPC_GCC_URL:-https://gcc.gnu.org/pub/gcc/releases/gcc-$GCC_VERSION/$GCC_ARCHIVE}"
BINUTILS_SHA256="${POWERPC_BINUTILS_SHA256:-ce2017e059d63e67ddb9240e9d4ec49c2893605035cd60e92ad53177f4377237}"
GCC_SHA256="${POWERPC_GCC_SHA256:-a7b39bc69cbf9e25826c5a60ab26477001f7c08d85cec04bc0e29cabed6f3cc9}"

# Firmware orchestration selects fork mode explicitly. Direct legacy
# bootstrap callers retain the release default.
gcc_source_mode="${POWERPC_TOOLCHAIN_SOURCE_MODE:-release}"
gcc_revision=
binutils_revision=
binutils_submodule="$SOURCE_DIR/toolchains/binutils-gdb"
gcc_submodule="$SOURCE_DIR/toolchains/gcc"
case "$gcc_source_mode" in
    fork)
        gcc_gitlink="$(git -C "$SOURCE_DIR" ls-tree HEAD -- toolchains/gcc)"
        gcc_gitlink_re='^160000[[:space:]]commit[[:space:]]([0-9a-f]{40})[[:space:]]toolchains/gcc$'
        if [[ ! "$gcc_gitlink" =~ $gcc_gitlink_re ]]; then
            printf 'error: missing pinned GCC gitlink at toolchains/gcc\n' >&2
            exit 1
        fi
        gcc_revision="${BASH_REMATCH[1]}"
        if ! git -C "$gcc_submodule" cat-file -e "$gcc_revision^{commit}" 2>/dev/null; then
            if [[ ! -e "$gcc_submodule/.git" ]]; then
                git -C "$SOURCE_DIR" submodule update --init -- toolchains/gcc
            fi
        fi
        if ! git -C "$gcc_submodule" cat-file -e "$gcc_revision:gcc/BASE-VER" 2>/dev/null; then
            printf 'error: GCC submodule lacks pinned revision %s; initialize/fetch the gitlink\n' "$gcc_revision" >&2
            exit 1
        fi
        binutils_gitlink="$(git -C "$SOURCE_DIR" ls-tree HEAD -- toolchains/binutils-gdb)"
        binutils_gitlink_re='^160000[[:space:]]commit[[:space:]]([0-9a-f]{40})[[:space:]]toolchains/binutils-gdb$'
        if [[ ! "$binutils_gitlink" =~ $binutils_gitlink_re ]]; then
            printf 'error: missing pinned Binutils-GDB gitlink\n' >&2
            exit 1
        fi
        binutils_revision="${BASH_REMATCH[1]}"
        if [[ ! -e "$binutils_submodule/.git" ]]; then
            git -C "$SOURCE_DIR" submodule update --init -- toolchains/binutils-gdb
        fi
        if ! git -C "$binutils_submodule" cat-file -e "$binutils_revision:bfd/version.m4" 2>/dev/null; then
            printf 'error: Binutils-GDB submodule lacks pinned revision %s\n' "$binutils_revision" >&2
            exit 1
        fi
        BINUTILS_VERSION="fork-$binutils_revision"
        BINUTILS_SHA256=not-an-archive
        printf '%s Binutils-GDB fork: %s (%s)\n' "$target_label" "$binutils_revision" \
            "$(git -C "$binutils_submodule" show "$binutils_revision:bfd/version.m4")"
        GCC_VERSION="fork-$gcc_revision"
        GCC_SHA256=not-an-archive
        printf '%s GCC fork: %s (%s)\n' "$target_label" "$gcc_revision" \
            "$(git -C "$gcc_submodule" show "$gcc_revision:gcc/BASE-VER")"
        ;;
    release|git) ;;
    *) printf 'error: unsupported GCC source mode: %s\n' "$gcc_source_mode" >&2; exit 1 ;;
esac

case "$TOOLCHAIN_FORCE_REBUILD" in
    0|1) ;;
    *)
        printf 'error: POWERPC_TOOLCHAIN_FORCE_REBUILD must be 0 or 1\n' >&2
        exit 1
        ;;
esac

for build_path in "$SOURCE_DIR" "$TOOLCHAIN_DIR" "$TOOLCHAIN_WORK_DIR"; do
    case "$build_path" in
        *[' ':]*)
            printf 'error: toolchain source and build paths cannot contain spaces or colons\n' >&2
            exit 1
            ;;
    esac
done

if [[ ! -x "$config_shell" ]]; then
    printf 'error: toolchain CONFIG_SHELL is not executable: %s\n' \
        "$config_shell" >&2
    exit 1
fi

# Only tools used by host identity/probes are required before cache reuse.
for required in sed grep awk mkdir cksum; do
    if ! command -v "$required" >/dev/null 2>&1; then
        printf 'error: PowerPC toolchain bootstrap dependency not found: %s\n' \
            "$required" >&2
        exit 1
    fi
done

set_command()
{
    local command_string="$1"

    case "$command_string" in
        ''|*';'*|*'|'*|*'&'*|*'<'*|*'>')
            printf 'error: command may not contain shell operators: %s\n' \
                "$command_string" >&2
            return 1
            ;;
    esac

    COMMAND_ARRAY=()
    read -r -a COMMAND_ARRAY <<< "$command_string"
    if [[ "${#COMMAND_ARRAY[@]}" -eq 0 ]] ||
       ! command -v "${COMMAND_ARRAY[0]}" >/dev/null 2>&1; then
        printf 'error: command is not executable: %s\n' "$command_string" >&2
        return 1
    fi
}

compiler_dumpmachine()
{
    local command_string="$1"
    local result

    set_command "$command_string"
    result="$("${COMMAND_ARRAY[@]}" -dumpmachine 2>/dev/null || true)"
    printf '%s\n' "$result" | sed -n '1p'
}

compiler_cache_identity()
{
    local command_string="$1" executable version target
    set_command "$command_string" || return 1
    executable=$(command -v "${COMMAND_ARRAY[0]}") || return 1
    version=$("${COMMAND_ARRAY[@]}" --version 2>/dev/null) || return 1
    target=$("${COMMAND_ARRAY[@]}" -dumpmachine 2>/dev/null) || return 1
    [[ -n "$version" && -n "$target" ]] || return 1
    printf '%s\n%s\n%s\n' "$executable" "$version" "$target"
}

compiler_family()
{
    local command_string="$1"
    local macros

    set_command "$command_string"
    macros="$("${COMMAND_ARRAY[@]}" -dM -E -x c /dev/null 2>/dev/null || true)"
    if grep -q '^#define __clang__ ' <<< "$macros"; then
        printf 'clang\n'
    elif grep -q '^#define __GNUC__ ' <<< "$macros"; then
        printf 'gcc\n'
    else
        printf 'unknown\n'
    fi
}

normalize_apple_silicon_triplet()
{
    case "$1" in
        arm64-apple-darwin*) printf 'aarch64-apple-darwin%s\n' "${1#arm64-apple-darwin}" ;;
        *) printf '%s\n' "$1" ;;
    esac
}

resolve_host_tool()
{
    local variable="$1"
    local program="$2"
    local value="${!variable:-}"

    # For GNU Binutils/GCC source configure, a native archive seed is an
    # already-selected build-machine tool, not a hint to rediscover ar on PATH.
    # TOOLCHAIN_HOST_* remains the explicit override. Never inherit QEMU's
    # artifact AR/RANLIB or the PowerPC target's AR_FOR_TARGET.
    if [[ -z "$value" ]]; then
        case "$variable" in
            TOOLCHAIN_HOST_AR)
                value="${WHP_AR_SEED:-${AR_FOR_BUILD:-}}" ;;
            TOOLCHAIN_HOST_RANLIB)
                value="${WHP_RANLIB_SEED:-${RANLIB_FOR_BUILD:-}}" ;;
        esac
    fi
    if [[ -z "$value" ]]; then
        if [[ "$(uname -s)" == Darwin ]]; then
            value="$(xcrun --sdk macosx --find "$program" 2>/dev/null || true)"
        else
            value="$(command -v "$program" 2>/dev/null || true)"
        fi
    fi
    if [[ -z "$value" ]]; then
        printf 'error: host %s tool could not be found\n' "$program" >&2
        return 1
    fi
    set_command "$value"

    # Archive tools are single executables. Freeze an absolute invoked path
    # before nested configure changes directory or prepends another toolchain.
    # Preserve the symlink basename: llvm-ranlib can depend on argv[0].
    if [[ "$program" == ar || "$program" == ranlib ]]; then
        if (( ${#COMMAND_ARRAY[@]} != 1 )); then
            printf 'error: host %s must name one executable: %s\n' "$program" "$value" >&2
            return 1
        fi
        local resolved
        resolved="$(command -v "${COMMAND_ARRAY[0]}")" || return 1
        case "$resolved" in
            /*) ;;
            */*) resolved="$(CDPATH= cd -P -- "${resolved%/*}" && pwd -P)/${resolved##*/}" || return 1 ;;
            *) printf 'error: host %s is not an executable path: %s\n' "$program" "$resolved" >&2
               return 1 ;;
        esac
        [[ -f "$resolved" && -x "$resolved" ]] || return 1
        value="$resolved"
    fi
    printf -v "$variable" '%s' "$value"
    export "$variable"
}

# Compare *only* Apple macOS build/host ABIs. A native compiler can report
# a Darwin kernel triple while an explicit GNU host choice uses the macOS
# product spelling. Neither spelling should become a forced target rewrite.
# Other vendors and real cross-host differences remain separate toolchains.
toolchain_build_host_triplets_match()
{
    local build_triple="$1" host_triple="$2" build_system="$3"
    local build_abi host_abi

    [[ "$build_triple" == "$host_triple" ]] && return 0
    [[ "$build_system" == Darwin ]] || return 1
    build_abi="$(macos_target_abi_key "$build_triple")" || return 1
    host_abi="$(macos_target_abi_key "$host_triple")" || return 1
    [[ "$build_abi" == "$host_abi" ]]
}

toolchain_darwin_build_matches_process()
{
    local build_abi
    build_abi="$(macos_target_abi_key "$1")" || return 1
    case "$2:$build_abi" in
        arm64:aarch64-apple-macosx*|aarch64:aarch64-apple-macosx*|\
        arm64e:aarch64-apple-macosx*|arm64:arm64e-apple-macosx*|\
        aarch64:arm64e-apple-macosx*|arm64e:arm64e-apple-macosx*|\
        x86_64:x86_64-apple-macosx*) return 0 ;;
        *) return 1 ;;
    esac
}

# GNU config.sub cannot name Apple's arm64e output ABI. Use the running
# Darwin kernel for the AArch64 host dispatch, never the deployment minimum
# from an LLVM macOS triple. The requested ABI stays in the marker and flags.
toolchain_darwin_arm64e_gnu_host()
{
    local abi kernel="$2" kernel_re='^[0-9]+(\.[0-9]+){0,2}$'
    abi="$(macos_target_abi_key "$1")" || return 1
    [[ "$abi" == arm64e-apple-macosx* &&
       "$kernel" =~ $kernel_re ]] || return 1
    printf 'aarch64-apple-darwin%s\n' "$kernel"
}

if [[ -z "$TOOLCHAIN_BUILD_TRIPLET" ]]; then
    TOOLCHAIN_BUILD_TRIPLET="$(compiler_dumpmachine "$TOOLCHAIN_HOST_CC")"
fi
if [[ -z "$TOOLCHAIN_BUILD_TRIPLET" ]]; then
    printf 'error: could not determine the build-machine triplet\n' >&2
    exit 1
fi
TOOLCHAIN_BUILD_TRIPLET="$(normalize_apple_silicon_triplet "$TOOLCHAIN_BUILD_TRIPLET")"
TOOLCHAIN_HOST_TRIPLET="${TOOLCHAIN_HOST_TRIPLET:-$TOOLCHAIN_BUILD_TRIPLET}"
TOOLCHAIN_HOST_TRIPLET="$(normalize_apple_silicon_triplet "$TOOLCHAIN_HOST_TRIPLET")"

# This bootstrap builds tools that run on the current machine. A genuine
# build/host ABI mismatch is a Canadian cross, not a firmware cross target.
# Only the Apple SDK host role can equate Darwin and macOS spellings. Keep
# requested triples for cache identity and diagnostics; GNU gets one native ABI.
if [[ "$(uname -s)" == Darwin ]]; then
    source "$SOURCE_DIR/scripts/whp-build/macos-target-abi.bash"
fi
if ! toolchain_build_host_triplets_match \
        "$TOOLCHAIN_BUILD_TRIPLET" "$TOOLCHAIN_HOST_TRIPLET" "$(uname -s)"; then
    printf '%s\n' \
        'error: Canadian-cross build/host combinations are not supported here.' \
        "build: $TOOLCHAIN_BUILD_TRIPLET" \
        "host:  $TOOLCHAIN_HOST_TRIPLET" \
        'Build the host compiler separately, then add an explicit Canadian-cross stage.' >&2
    exit 1
fi

# GNU configure compares --build/--host literally to determine cross mode.
# The validated build compiler is already native, so equivalent Apple spelling
# aliases must share *one* GNU configure host identity. Keep the requested
# triples unchanged in the marker; this does not retarget PowerPC firmware.
TOOLCHAIN_CONFIGURE_BUILD_TRIPLET="$TOOLCHAIN_BUILD_TRIPLET"
TOOLCHAIN_CONFIGURE_HOST_TRIPLET="$TOOLCHAIN_HOST_TRIPLET"
if [[ "$(uname -s)" == Darwin &&
      "$TOOLCHAIN_BUILD_TRIPLET" != "$TOOLCHAIN_HOST_TRIPLET" ]]; then
    TOOLCHAIN_CONFIGURE_HOST_TRIPLET="$TOOLCHAIN_CONFIGURE_BUILD_TRIPLET"
    printf 'PowerPC GNU native configure host: %s (requested alias: %s)\n' \
        "$TOOLCHAIN_CONFIGURE_HOST_TRIPLET" "$TOOLCHAIN_HOST_TRIPLET" >&2
fi

if [[ "$(uname -s)" == Darwin ]]; then
    for required in xcrun; do
        if ! command -v "$required" >/dev/null 2>&1; then
            printf 'error: required Apple tool is missing: %s\n' "$required" >&2
            exit 1
        fi
    done

    if ! toolchain_darwin_build_matches_process \
            "$TOOLCHAIN_BUILD_TRIPLET" "$(uname -m)"; then
        printf '%s\n' \
            'error: Darwin build triplet does not match the running process.' \
            "process: $(uname -m)" \
            "build:   $TOOLCHAIN_BUILD_TRIPLET" >&2
        exit 1
    fi

    # Keep the caller's SDKROOT intact. Standalone operation resolves
    # a native SDK only when none was supplied; both paths are validated.
    source "$SOURCE_DIR/scripts/whp-build/macos-developer-tools.sh"
    selected_sdkroot="$(whp_apple_select_sdk)" || exit 1
    if [[ "${SDKROOT:-}" != "$selected_sdkroot" ]]; then
        SDKROOT="$selected_sdkroot"
        export SDKROOT
    fi
    unset selected_sdkroot
    case "$SDKROOT" in
        *' '*)
            printf 'error: macOS SDK path contains spaces: %s\n' "$SDKROOT" >&2
            exit 1
            ;;
    esac

    if [[ -z "${MACOSX_DEPLOYMENT_TARGET:-}" ]]; then
        source "$SOURCE_DIR/scripts/whp-build/macos-target-abi.bash"
        host_product_version="$(macos_system_product_version)" || exit 1
        MACOSX_DEPLOYMENT_TARGET="$(macos_default_deployment_version "$host_product_version")" || exit 1
    else
        MACOSX_DEPLOYMENT_TARGET="$MACOSX_DEPLOYMENT_TARGET"
    fi
    toolchain_host_cc_family="$(compiler_family "$TOOLCHAIN_HOST_CC")"
    toolchain_host_cxx_family="$(compiler_family "$TOOLCHAIN_HOST_CXX")"
    if [[ "$toolchain_host_cc_family" == unknown ||
          "$toolchain_host_cxx_family" == unknown ||
          "$toolchain_host_cc_family" != "$toolchain_host_cxx_family" ]]; then
        printf '%s\n' \
            'error: Darwin host C and C++ compilers must be a matching GCC or Clang pair.' \
            "CC:  $TOOLCHAIN_HOST_CC ($toolchain_host_cc_family)" \
            "CXX: $TOOLCHAIN_HOST_CXX ($toolchain_host_cxx_family)" >&2
        exit 1
    fi
    case "$TOOLCHAIN_BUILD_TRIPLET" in
        arm64e-apple-*)
            if [[ "$toolchain_host_cc_family" != clang ]]; then
                printf 'error: the arm64e GCC host build requires a Clang C/C++ pair\n' >&2
                exit 1
            fi
            toolchain_darwin_arch=arm64e
            TOOLCHAIN_CONFIGURE_BUILD_TRIPLET="$(toolchain_darwin_arm64e_gnu_host \
                "$TOOLCHAIN_BUILD_TRIPLET" "$(uname -r)")" || exit 1
            TOOLCHAIN_CONFIGURE_HOST_TRIPLET="$TOOLCHAIN_CONFIGURE_BUILD_TRIPLET"
            printf 'PowerPC GNU configure uses %s for the arm64e Clang host build\n' \
                "$TOOLCHAIN_CONFIGURE_HOST_TRIPLET" >&2
            ;;
        *)
            case "$(uname -m)" in
                arm64|aarch64|arm64e) toolchain_darwin_arch=arm64 ;;
                x86_64) toolchain_darwin_arch=x86_64 ;;
            esac
            ;;
    esac
    toolchain_darwin_flags="-isysroot $SDKROOT -mmacosx-version-min=$MACOSX_DEPLOYMENT_TARGET"
    if [[ "$toolchain_host_cc_family" == clang ]]; then
        toolchain_darwin_flags="-arch $toolchain_darwin_arch $toolchain_darwin_flags"
    fi
    TOOLCHAIN_HOST_CFLAGS="${TOOLCHAIN_HOST_CFLAGS:-$toolchain_darwin_flags}"
    TOOLCHAIN_HOST_CXXFLAGS="${TOOLCHAIN_HOST_CXXFLAGS:-$toolchain_darwin_flags}"
    TOOLCHAIN_HOST_CPPFLAGS="${TOOLCHAIN_HOST_CPPFLAGS:-$toolchain_darwin_flags}"
    TOOLCHAIN_HOST_LDFLAGS="${TOOLCHAIN_HOST_LDFLAGS:-$toolchain_darwin_flags}"
    # GCC prerequisites such as GMP probe CC_FOR_BUILD without adding CFLAGS
    # or LDFLAGS.  Keep the SDK policy on the command for those nested probes.
    toolchain_cc_for_build="$TOOLCHAIN_HOST_CC $toolchain_darwin_flags"
    toolchain_cxx_for_build="$TOOLCHAIN_HOST_CXX $toolchain_darwin_flags"

    # Binutils 2.44 and GCC 14.2 bundle zlib 1.1.4, whose legacy TARGET_OS_MAC
    # handling defines fdopen before current Apple SDK headers declare it.  Link
    # the host tools to the SDK's libz instead of patching release source code.
    host_configure_args+=(--with-system-zlib)
    host_zlib=system
fi

resolve_host_tool TOOLCHAIN_HOST_AR ar
resolve_host_tool TOOLCHAIN_HOST_NM nm
resolve_host_tool TOOLCHAIN_HOST_RANLIB ranlib
resolve_host_tool TOOLCHAIN_HOST_STRIP strip

binutils_tools=(as ar ld nm objcopy objdump readelf strip ranlib)
firmware_tools=(gcc "${binutils_tools[@]}")
if [[ "$target_family" == x86 ]]; then
    firmware_tools+=(cpp)
fi

binutils_is_usable()
{
    local prefix_dir="$1"
    local tool

    for tool in "${binutils_tools[@]}"; do
        [[ -x "$prefix_dir/bin/${TOOLCHAIN_TARGET}-${tool}" ]] || return 1
        [[ "$prefix_dir/$TOOLCHAIN_TARGET/bin/$tool" -ef \
           "$prefix_dir/bin/${TOOLCHAIN_TARGET}-${tool}" ]] || return 1
        if [[ "${toolchain_darwin_arch:-}" == arm64e ]]; then
            validate_darwin_host_executable \
                "$prefix_dir/bin/${TOOLCHAIN_TARGET}-${tool}" arm64e --version || return 1
        fi
    done
}

# An arm64e host tool must really contain that slice and be runnable
# here. A fat binary containing plain arm64 could mask an arm64e failure.
validate_darwin_host_executable()
{
    local output="$1" expected_arch="$2" arches
    shift 2
    arches="$(xcrun lipo -archs "$output" 2>/dev/null || true)"
    if [[ " $arches " != *" $expected_arch "* ||
          ( "$expected_arch" == arm64e && "$arches" != arm64e ) ]]; then
        printf 'error: host compiler produced %s, expected %s: %s\n' \
            "${arches:-unknown architecture}" "$expected_arch" "$output" >&2
        return 1
    fi
    if [[ "$expected_arch" == arm64e ]] && ! "$output" "$@" >/dev/null 2>&1; then
        printf '%s\n' \
            "error: compiled arm64e host probe cannot run on this macOS installation: $output" \
            'Use a plain arm64 host compiler, or a host that can run arm64e tools.' >&2
        return 1
    fi
}

toolchain_is_usable()
{
    local prefix_dir="$1"
    local tool

    binutils_is_usable "$prefix_dir" || return 1
    for tool in "${firmware_tools[@]}"; do
        [[ -x "$prefix_dir/bin/${TOOLCHAIN_TARGET}-${tool}" ]] || return 1
    done

    # This bootstrap installs a target C compiler, not C++.
    [[ ! -e "$prefix_dir/bin/${TOOLCHAIN_TARGET}-g++" &&
       ! -e "$prefix_dir/bin/${TOOLCHAIN_TARGET}-c++" ]] || return 1

    if [[ "${toolchain_darwin_arch:-}" == arm64e ]] &&
       ! validate_darwin_host_executable \
           "$prefix_dir/bin/${TOOLCHAIN_TARGET}-gcc" arm64e -dumpmachine; then
        return 1
    fi
    case "$("$prefix_dir/bin/${TOOLCHAIN_TARGET}-gcc" -dumpmachine)" in
        "$TOOLCHAIN_TARGET") return 0 ;;
        powerpc-unknown-elf)
            [[ "$TOOLCHAIN_TARGET" == powerpc-elf ]] && return 0 ;;

        *) return 1 ;;
    esac
}

source "$SCRIPT_DIR/whp-build/gcc-host-math.bash"
whp_gcc_math_select
printf 'GCC source mode: %s\nGCC host math: %s\n' "$gcc_source_mode" "$gcc_math_identity"

# A compiler can change in place or through PATH without a command change.
host_cc_identity=$(compiler_cache_identity "$TOOLCHAIN_HOST_CC") || {
    printf 'error: cannot identify native C compiler: %s\n' "$TOOLCHAIN_HOST_CC" >&2
    exit 1
}
host_cxx_identity=$(compiler_cache_identity "$TOOLCHAIN_HOST_CXX") || {
    printf 'error: cannot identify native C++ compiler: %s\n' "$TOOLCHAIN_HOST_CXX" >&2
    exit 1
}
sdk_settings_identity=
if [[ -n "${SDKROOT:-}" ]]; then
    # Apple's deployment resolver can fall back to the plist even when
    # the JSON file exists (for example, if a specific key is missing).
    for sdk_settings_file in SDKSettings.json SDKSettings.plist; do
        sdk_settings_checksum=missing
        if [[ -f "$SDKROOT/$sdk_settings_file" ]]; then
            sdk_settings_checksum=$(cksum < "$SDKROOT/$sdk_settings_file")
        fi
        sdk_settings_identity="${sdk_settings_identity:+$sdk_settings_identity;}$sdk_settings_file:$sdk_settings_checksum"
    done
fi
marker="$TOOLCHAIN_DIR/$toolchain_marker"
expected_marker="$(cat <<MARKER
BOOTSTRAP_SCHEMA=20
GCC_HOST_MATH=$gcc_math_identity
GCC_FIRMWARE_PROFILE=c-only-no-fixincludes-no-gcov-no-plugins
BUILD_SYSTEM=$(uname -srm)
BUILD_PROCESS_ARCH=$(uname -m)
ROSETTA_TRANSLATED=$(sysctl -in sysctl.proc_translated 2>/dev/null || printf '0')
BUILD_TRIPLET=$TOOLCHAIN_BUILD_TRIPLET
HOST_TRIPLET=$TOOLCHAIN_HOST_TRIPLET
GNU_CONFIGURE_BUILD_TRIPLET=$TOOLCHAIN_CONFIGURE_BUILD_TRIPLET
GNU_CONFIGURE_HOST_TRIPLET=$TOOLCHAIN_CONFIGURE_HOST_TRIPLET
TARGET=$TOOLCHAIN_TARGET
TARGET_ENDIAN=$target_endian
BINUTILS_VERSION=$BINUTILS_VERSION
BINUTILS_SOURCE_REVISION=$binutils_revision
BINUTILS_SHA256=$BINUTILS_SHA256
HOST_ZLIB=$host_zlib
GCC_VERSION=$GCC_VERSION
GCC_SOURCE_MODE=$gcc_source_mode
GCC_SOURCE_REVISION=$gcc_revision
GCC_SHA256=$GCC_SHA256
HOST_CC=$TOOLCHAIN_HOST_CC
HOST_CXX=$TOOLCHAIN_HOST_CXX
HOST_CC_IDENTITY=$host_cc_identity
HOST_CXX_IDENTITY=$host_cxx_identity
SDKROOT=${SDKROOT:-}
SDK_SETTINGS_IDENTITY=$sdk_settings_identity
MACOSX_DEPLOYMENT_TARGET=${MACOSX_DEPLOYMENT_TARGET:-}
HOST_AR=$TOOLCHAIN_HOST_AR
HOST_NM=$TOOLCHAIN_HOST_NM
HOST_RANLIB=$TOOLCHAIN_HOST_RANLIB
HOST_STRIP=$TOOLCHAIN_HOST_STRIP
HOST_CFLAGS=$TOOLCHAIN_HOST_CFLAGS
HOST_CXXFLAGS=$TOOLCHAIN_HOST_CXXFLAGS
HOST_CPPFLAGS=$TOOLCHAIN_HOST_CPPFLAGS
HOST_LDFLAGS=$TOOLCHAIN_HOST_LDFLAGS
CONFIG_SHELL=$config_shell
PKG_CONFIG=$TOOLCHAIN_PKG_CONFIG
TARGET_TOOL_LAYOUT=$TOOLCHAIN_TARGET/bin
TARGET_SYSROOT=$TOOLCHAIN_TARGET/sys-root
MARKER
)"

# Require the selected 32-bit ELF machine and byte order.
validate_target_elf()
{
    local reader="$1"
    local object="$2"
    local header

    header="$(LC_ALL=C "$reader" -h "$object")" || return 1
    if ! grep -Eq 'Class:[[:space:]]+ELF32[[:space:]]*$' <<< "$header" ||
       ! grep -Eq "Machine:[[:space:]]+$target_machine[[:space:]]*$" <<< "$header" ||
       ! grep -Eq "Data:.*$target_endian endian" <<< "$header"; then
        printf 'error: expected ELF32 %s-endian %s: %s\n' \
            "$target_endian" "$target_machine" "$object" >&2
        return 1
    fi
}

validate_firmware_compiler_output()
{
    local prefix_dir="$1"
    local smoke_dir="$2"
    local gcc="$prefix_dir/bin/${TOOLCHAIN_TARGET}-gcc"
    local readelf="$prefix_dir/bin/${TOOLCHAIN_TARGET}-readelf"
    local safe_path=/usr/bin:/bin
    local sysroot

    cat > "$smoke_dir/smoke.c" <<'SOURCE'
#if !defined(__STDC_HOSTED__) || __STDC_HOSTED__ != 0
#error compiler did not honor -ffreestanding
#endif
#ifdef WHP_X86
#ifndef __i386__
#error compiler is not targeting 32-bit x86
#endif
#else
#if !defined(__powerpc__) && !defined(__POWERPC__) && !defined(__PPC__)
#error compiler is not targeting PowerPC
#endif
#endif
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != WHP_TARGET_BYTE_ORDER
#error compiler default byte order does not match target
#endif
#if !defined(__SIZEOF_POINTER__) || __SIZEOF_POINTER__ != 4
#error compiler is not producing 32-bit pointers
#endif
int whp_firmware_toolchain_smoke(void) { return 0; }
SOURCE

    local compile_flags=(-m32 -mcpu=604 -msoft-float)
    local link_flags=(-m32 -mcpu=604 -msoft-float)
    if [[ "$target_family" == x86 ]]; then
        # SeaBIOS needs a genuine i386 baseline even with an i586/i686 driver.
        compile_flags=(-m16 -march=i386 -fno-pie -fno-stack-protector -DWHP_X86)
        link_flags=(-m32 -march=i386 -no-pie)
    fi
    env -u GCC_EXEC_PREFIX -u COMPILER_PATH -u LIBRARY_PATH \
        -u CPATH -u C_INCLUDE_PATH -u CPLUS_INCLUDE_PATH \
        PATH="$safe_path" \
        "$gcc" "${compile_flags[@]}" -ffreestanding \
        -DWHP_TARGET_BYTE_ORDER="$target_byte_order" \
        -c "$smoke_dir/smoke.c" -o "$smoke_dir/smoke.o" || return 1

    env -u GCC_EXEC_PREFIX -u COMPILER_PATH -u LIBRARY_PATH \
        PATH="$safe_path" \
        "$gcc" "${link_flags[@]}" -nostdlib -Wl,-r \
        "$smoke_dir/smoke.o" -o "$smoke_dir/linked.o" || return 1

    validate_target_elf "$readelf" "$smoke_dir/smoke.o" || return 1
    validate_target_elf "$readelf" "$smoke_dir/linked.o" || return 1

    sysroot="$(env -u GCC_EXEC_PREFIX -u COMPILER_PATH -u LIBRARY_PATH \
        PATH="$safe_path" "$gcc" -print-sysroot)" || return 1
    case "$sysroot" in
        "$prefix_dir/$TOOLCHAIN_TARGET/sys-root"|\
        "$prefix_dir/$TOOLCHAIN_TARGET/sys-root/")
            if [[ ! -d "$sysroot" ]]; then
                printf 'error: installed cross GCC sysroot is missing: %s\n' \
                    "$sysroot" >&2
                return 1
            fi
            ;;
        *)
            printf '%s\n' \
                'error: installed cross GCC reports an unexpected sysroot.' \
                "reported: ${sysroot:-<empty>}" \
                "expected: $prefix_dir/$TOOLCHAIN_TARGET/sys-root" >&2
            return 1
            ;;
    esac
}

# The marker proves which inputs built the install, not that every tool is
# still present and routed correctly. Probe in scratch, outside the install
# and build trees, so a cache hit still needs neither sources nor Make.
validate_cached_toolchain()
{
    local scratch
    toolchain_is_usable "$1" || return 1
    scratch="$(mktemp -d "${TMPDIR:-/tmp}/whp-gnu-firmware.XXXXXX")" || return 1
    (
        trap 'rm -rf -- "$scratch"' EXIT
        validate_firmware_compiler_output "$1" "$scratch"
    )
}

if [[ "$TOOLCHAIN_FORCE_REBUILD" == 0 ]] &&
   [[ -f "$marker" ]] &&
   [[ "$(cat "$marker")" == "$expected_marker" ]]; then
    if validate_cached_toolchain "$TOOLCHAIN_DIR"; then
        printf '%s bootstrap toolchain is current: %s/bin/%s-\n' \
            "$target_label" "$TOOLCHAIN_DIR" "$TOOLCHAIN_TARGET"
        exit 0
    fi
    printf '%s cached toolchain failed validation; refreshing the installation.\n' \
        "$target_label" >&2
fi

# GNU Make is necessary only when materializing a cross-toolchain. Reuse
# of an already validated installed toolchain does not invoke Make.
make_banner=$("$MAKE_CMD" --version 2>/dev/null) || make_banner=
case "$make_banner" in
    'GNU Make '* ) ;;
    *)
        printf 'error: PowerPC toolchain bootstrap requires GNU Make\n' >&2
        printf 'set MAKE_CMD to gmake or another GNU Make executable\n' >&2
        exit 1 ;;
esac
unset make_banner

# Source extraction, GCC prerequisite fetching, and staged installation are
# conditional on rebuilding; none is needed to reuse an installed toolchain.
# The main archives are XZ. GCC's prerequisite helper invokes gzip only when
# an unextracted .tar.gz package is needed; do not require it at entry.
for required in tar bzip2 perl ln mv rm; do
    if ! command -v "$required" >/dev/null 2>&1; then
        printf 'error: PowerPC source-build dependency not found: %s\n' \
            "$required" >&2
        exit 1
    fi
done

# Download and integrity utilities are required only for a cache miss.
# A validated existing cross-toolchain must not depend on network tooling.
if command -v curl >/dev/null 2>&1; then
    download_cmd=curl
elif command -v wget >/dev/null 2>&1; then
    download_cmd=wget
else
    printf 'error: curl or wget is required to download the toolchain sources\n' >&2
    exit 1
fi

if command -v shasum >/dev/null 2>&1; then
    hash_cmd=(shasum -a 256)
elif command -v sha256sum >/dev/null 2>&1; then
    hash_cmd=(sha256sum)
else
    printf 'error: shasum or sha256sum is required to verify downloads\n' >&2
    exit 1
fi

binutils_src="$TOOLCHAIN_WORK_DIR/binutils-$BINUTILS_VERSION"
gcc_src="$TOOLCHAIN_WORK_DIR/gcc-$GCC_VERSION"
binutils_build="$TOOLCHAIN_WORK_DIR/build-binutils-$BINUTILS_VERSION"
gcc_build="$TOOLCHAIN_WORK_DIR/build-gcc-$GCC_VERSION"
fork_work_dir="$TOOLCHAIN_WORK_DIR/fork-current"
if [[ "$gcc_source_mode" == fork ]]; then
    binutils_src="$fork_work_dir/binutils"
    gcc_src="$fork_work_dir/gcc"
    binutils_build="$fork_work_dir/build-binutils"
    gcc_build="$fork_work_dir/build-gcc"
fi

mkdir -p "$TOOLCHAIN_DOWNLOAD_DIR" "$TOOLCHAIN_WORK_DIR"
lock_dir="$TOOLCHAIN_WORK_DIR/.bootstrap-lock"
if ! mkdir "$lock_dir" 2>/dev/null; then
    printf 'error: another PowerPC toolchain bootstrap is using %s\n' \
        "$TOOLCHAIN_WORK_DIR" >&2
    exit 1
fi

cleanup()
{
    [[ -z "$temporary_download" ]] || rm -f "$temporary_download"
    [[ -z "$stage_root" ]] || rm -rf "$stage_root"
    rmdir "$lock_dir" 2>/dev/null || true
}

report_failure()
{
    local status=$?

    printf 'error: PowerPC toolchain bootstrap failed during %s (status %s)\n' \
        "$bootstrap_stage" "$status" >&2
    case "$bootstrap_stage" in
        *host*|*Darwin*)
            printf '%s\n' \
                "build triplet: $TOOLCHAIN_BUILD_TRIPLET" \
                "host triplet:  $TOOLCHAIN_HOST_TRIPLET" \
                "host CC:       $TOOLCHAIN_HOST_CC" \
                "host CXX:      $TOOLCHAIN_HOST_CXX" >&2
            ;;
        *binutils*)
            printf 'inspect binutils logs under: %s\n' \
                "$binutils_build" >&2
            ;;
        *GCC*|*gcc*)
            printf 'inspect GCC logs under: %s\n' \
                "$gcc_build" >&2
            ;;
    esac
    return "$status"
}
trap report_failure ERR
trap cleanup EXIT

if [[ "$gcc_source_mode" == fork ]]; then
    source "$SCRIPT_DIR/whp-build/gnu-fork-work.bash"
    whp_gnu_fork_work_init "$fork_work_dir" || exit 1
fi

split_flags()
{
    FLAG_ARRAY=()
    if [[ -n "$1" ]]; then
        read -r -a FLAG_ARRAY <<< "$1"
    fi
}

# Bash 3.2 treats an empty array as unset when nounset is active.  Keep every
# optional flag-array copy and expansion guarded with the parameter + form.

validate_host_compilers()
{
    local probe_dir="$TOOLCHAIN_WORK_DIR/host-probe"
    local output

    rm -rf "$probe_dir"
    mkdir -p "$probe_dir"
    cat > "$probe_dir/host.c" <<'SOURCE'
int main(void) { return 0; }
SOURCE
    if [[ "$gcc_source_mode" == fork ]]; then
        cat > "$probe_dir/host.cc" <<'SOURCE'
static_assert(__cplusplus >= 201402L, "GCC fork requires C++14");
int main() { return 0; }
SOURCE
    else
        cat > "$probe_dir/host.cc" <<'SOURCE'
static_assert(__cplusplus >= 201103L, "GCC requires C++11");
int main() { return 0; }
SOURCE
    fi

    split_flags "$TOOLCHAIN_HOST_CPPFLAGS"
    local cpp_flags=(${FLAG_ARRAY[@]+"${FLAG_ARRAY[@]}"})
    split_flags "$TOOLCHAIN_HOST_CFLAGS"
    local c_flags=(${FLAG_ARRAY[@]+"${FLAG_ARRAY[@]}"})
    split_flags "$TOOLCHAIN_HOST_CXXFLAGS"
    local cxx_flags=(${FLAG_ARRAY[@]+"${FLAG_ARRAY[@]}"})
    if [[ "$gcc_source_mode" == fork ]]; then
        cxx_flags+=(-std=c++14)
    fi
    split_flags "$TOOLCHAIN_HOST_LDFLAGS"
    local ld_flags=(${FLAG_ARRAY[@]+"${FLAG_ARRAY[@]}"})

    set_command "$TOOLCHAIN_HOST_CC"
    local cc_command=("${COMMAND_ARRAY[@]}")
    "${cc_command[@]}" \
        ${cpp_flags[@]+"${cpp_flags[@]}"} \
        ${c_flags[@]+"${c_flags[@]}"} \
        "$probe_dir/host.c" -o "$probe_dir/host-c" \
        ${ld_flags[@]+"${ld_flags[@]}"}

    set_command "$TOOLCHAIN_HOST_CXX"
    local cxx_command=("${COMMAND_ARRAY[@]}")
    "${cxx_command[@]}" \
        ${cpp_flags[@]+"${cpp_flags[@]}"} \
        ${cxx_flags[@]+"${cxx_flags[@]}"} \
        "$probe_dir/host.cc" -o "$probe_dir/host-cxx" \
        ${ld_flags[@]+"${ld_flags[@]}"}

    if [[ "$(uname -s)" == Darwin ]]; then
        for output in "$probe_dir/host-c" "$probe_dir/host-cxx"; do
            validate_darwin_host_executable "$output" "$toolchain_darwin_arch" || return 1
        done
    fi
}

download_and_verify()
{
    local url="$1"
    local output="$2"
    local expected="$3"
    local actual

    if [[ ! -f "$output" ]]; then
        temporary_download="${output}.tmp.$$"
        rm -f "$temporary_download"
        if [[ "$download_cmd" == curl ]]; then
            curl --fail --location --retry 3 --output "$temporary_download" "$url"
        else
            wget --tries=3 --output-document="$temporary_download" "$url"
        fi
        mv -f "$temporary_download" "$output"
        temporary_download=""
    fi

    actual="$("${hash_cmd[@]}" "$output" | awk '{print $1}')"
    if [[ "$actual" != "$expected" ]]; then
        rm -f "$output"
        printf 'error: checksum mismatch for %s\n' "$output" >&2
        printf 'expected: %s\nactual:   %s\n' "$expected" "$actual" >&2
        exit 1
    fi
}

extract_archive()
{
    local archive="$1"
    local source_dir="$2"
    local expected="$3"
    local stamp="$source_dir/.whp-extracted"

    if [[ -f "$stamp" && "$(cat "$stamp")" == "$expected" ]]; then
        return 0
    fi
    rm -rf "$source_dir" || return 1
    tar -xf "$archive" -C "$TOOLCHAIN_WORK_DIR" || return 1
    [[ -d "$source_dir" ]] || return 1
    printf '%s\n' "$expected" > "$stamp"
}

validate_source_triplets()
{
    local source_dir="$1"
    local project="$2"
    local build_canonical
    local host_canonical
    local target_canonical

    build_canonical="$("$source_dir/config.sub" "$TOOLCHAIN_CONFIGURE_BUILD_TRIPLET")" || return 1
    host_canonical="$("$source_dir/config.sub" "$TOOLCHAIN_CONFIGURE_HOST_TRIPLET")" || return 1
    target_canonical="$("$source_dir/config.sub" "$TOOLCHAIN_TARGET")" || return 1
    if [[ "$build_canonical" != "$TOOLCHAIN_CONFIGURE_BUILD_TRIPLET" ||
          "$host_canonical" != "$TOOLCHAIN_CONFIGURE_HOST_TRIPLET" ]]; then
        local system requested linux_target_re='^([^-]+)-(linux-[^-].*)$'
        system="$(uname -s)"
        requested="$TOOLCHAIN_CONFIGURE_BUILD_TRIPLET"
        if [[ "$system" == Darwin ]] &&
           toolchain_build_host_triplets_match "$build_canonical" "$requested" Darwin &&
           toolchain_build_host_triplets_match \
               "$host_canonical" "$TOOLCHAIN_CONFIGURE_HOST_TRIPLET" Darwin; then
            : # Already validated Apple host ABI alias.
        elif [[ "$system" == Linux && "$requested" == "$TOOLCHAIN_CONFIGURE_HOST_TRIPLET" &&
                "$requested" =~ $linux_target_re ]] &&
             [[ "$build_canonical" == "${BASH_REMATCH[1]}-pc-${BASH_REMATCH[2]}" ||
                "$build_canonical" == "${BASH_REMATCH[1]}-unknown-${BASH_REMATCH[2]}" ]]; then
            # A native compiler may omit the vendor in -dumpmachine. Admit
            # only insertion of the default vendor (no CPU or ABI rewrite).
            # The equality check below still requires the same canonical host.
            :
        else
            printf '%s\n' \
                "error: $project canonicalized GNU build/host identities incompatibly." \
                "GNU build:       $TOOLCHAIN_CONFIGURE_BUILD_TRIPLET -> $build_canonical" \
                "GNU host:        $TOOLCHAIN_CONFIGURE_HOST_TRIPLET -> $host_canonical" \
                "requested build: $TOOLCHAIN_BUILD_TRIPLET" \
                "requested host:  $TOOLCHAIN_HOST_TRIPLET" >&2
            return 1
        fi
    fi
    if [[ "$build_canonical" != "$host_canonical" ]]; then
        printf 'error: %s GNU configure would enter cross mode (build=%s; host=%s)\n' \
            "$project" "$build_canonical" "$host_canonical" >&2
        return 1
    fi

    # GNU config.sub inserts an omitted vendor into short target aliases; for
    # example, powerpc-elf becomes powerpc-unknown-elf.  Configure deliberately
    # retains the original target alias for the installed powerpc-elf-* program
    # prefix, so successful target canonicalization is the validation here.
    printf '%s target: %s (canonical %s)\n' \
        "$project" "$TOOLCHAIN_TARGET" "$target_canonical"
}

common_host_env=(
    -u CC_FOR_TARGET -u CXX_FOR_TARGET -u GCC_FOR_TARGET -u GXX_FOR_TARGET
    -u AR_FOR_TARGET -u AS_FOR_TARGET -u LD_FOR_TARGET -u NM_FOR_TARGET
    -u OBJCOPY_FOR_TARGET -u OBJDUMP_FOR_TARGET -u RANLIB_FOR_TARGET
    -u READELF_FOR_TARGET -u STRIP_FOR_TARGET
    -u CFLAGS_FOR_TARGET -u CXXFLAGS_FOR_TARGET
    -u CPPFLAGS_FOR_TARGET -u LDFLAGS_FOR_TARGET
    -u CPATH -u C_INCLUDE_PATH -u CPLUS_INCLUDE_PATH -u OBJC_INCLUDE_PATH
    -u COMPILER_PATH -u GCC_EXEC_PREFIX -u LIBRARY_PATH
    -u DYLD_LIBRARY_PATH -u DYLD_FALLBACK_LIBRARY_PATH
    -u PKG_CONFIG_PATH -u PKG_CONFIG_LIBDIR -u PKG_CONFIG_SYSROOT_DIR
    "CONFIG_SHELL=$config_shell"
    "SHELL=$config_shell"
    "PKG_CONFIG=$TOOLCHAIN_PKG_CONFIG"
    "CC=$TOOLCHAIN_HOST_CC"
    "CXX=$TOOLCHAIN_HOST_CXX"
    "CC_FOR_BUILD=$toolchain_cc_for_build"
    "CXX_FOR_BUILD=$toolchain_cxx_for_build"
    "AR=$TOOLCHAIN_HOST_AR"
    "NM=$TOOLCHAIN_HOST_NM"
    "RANLIB=$TOOLCHAIN_HOST_RANLIB"
    "STRIP=$TOOLCHAIN_HOST_STRIP"
    "AR_FOR_BUILD=$TOOLCHAIN_HOST_AR"
    "NM_FOR_BUILD=$TOOLCHAIN_HOST_NM"
    "RANLIB_FOR_BUILD=$TOOLCHAIN_HOST_RANLIB"
    "STRIP_FOR_BUILD=$TOOLCHAIN_HOST_STRIP"
    "CFLAGS=$TOOLCHAIN_HOST_CFLAGS"
    "CXXFLAGS=$TOOLCHAIN_HOST_CXXFLAGS"
    "CPPFLAGS=$TOOLCHAIN_HOST_CPPFLAGS"
    "LDFLAGS=$TOOLCHAIN_HOST_LDFLAGS"
)

configure_gnu_incremental()
{
    local project="$1" stamp_name="$2" build="$3" identity="$4" force="$5"
    shift 5
    local stamp="$build/$stamp_name"
    if [[ "$force" == 0 && ! -L "$build" && -s "$build/Makefile" &&
          -s "$build/config.status" && -f "$stamp" && ! -L "$stamp" &&
          "$(cat "$stamp")" == "$identity" ]]; then
        printf 'GNU firmware %s configuration unchanged; reusing %s\n' "$project" "$build"
        return 0
    fi
    if [[ "$project" == GCC && "$force" == 0 && -n "${gcc_host_math_identity:-}" ]] &&
       gcc_host_math_cache_matches "$build" "$gcc_host_math_identity"; then
        gcc_clean_except_host_math "$build" || return 1
        # Top-level GCC configure otherwise removes existing subdirectory
        # Makefiles to force their reconfiguration. We already discarded
        # all unrelated build state; keep the validated math Makefiles.
        set -- "$@" --no-recursion
    else
        rm -rf -- "$build" || return 1
    fi
    mkdir -p "$build" || return 1
    (cd "$build" && "$@") || return 1
    [[ -s "$build/Makefile" && -s "$build/config.status" ]] || return 1
    if [[ "$project" == GCC && -n "${gcc_host_math_identity:-}" ]] &&
       grep -Fxq 'HOST_SUBDIR = .' "$build/Makefile"; then
        printf '%s\n' "$gcc_host_math_identity" > "$build/.whp-gcc-host-math" || return 1
    fi
    printf '%s\n' "$identity" > "$stamp"
}

gcc_host_math_cache_matches()
{
    local build="$1" identity="$2" stamp="$1/.whp-gcc-host-math"
    [[ ! -L "$build" && ! -L "$stamp" && -s "$stamp" &&
       "$(cat "$stamp")" == "$identity" ]]
}

gcc_clean_except_host_math()
{
    local build="$1" library path
    # Keep only the configured prefix of GMP -> MPFR -> MPC. If a
    # prerequisite's configure was interrupted, discard it and its users.
    local keep=' ' ready=1
    for library in gmp mpfr mpc; do
        path="$build/$library"
        if [[ "$ready" == 1 && ! -L "$path" && -s "$path/Makefile" &&
              -s "$path/config.status" ]]; then
            keep="$keep$library "
        else
            ready=0
        fi
    done
    for path in "$build"/* "$build"/.[!.]* "$build"/..?*; do
        [[ -e "$path" || -L "$path" ]] || continue
        case "$keep" in
            *" ${path##*/} "*) ;;
            *) rm -rf -- "$path" || return 1 ;;
        esac
    done
    if [[ "$keep" != ' ' ]]; then
        printf 'GNU firmware GCC configuration changed; retaining host math:%s\n' "$keep"
    fi
}

gcc_host_math_build_identity()
{
    local library digest site
    local site_files=("$TOOLCHAIN_DIR/share/config.site" "$TOOLCHAIN_DIR/etc/config.site")
    [[ "$gcc_math_kind" == fork ]] || return 1
    if [[ -n "${CONFIG_SITE:-}" ]]; then
        read -r -a site_files <<< "$CONFIG_SITE"
    fi
    {
        # GMP, MPFR and MPC are compiled for the native host, not by the
        # firmware target's Binutils. The full GCC configuration still
        # depends on that target toolchain; the host math cache must not.
        # Keep host ABI/compiler/SDK identity and the actual environment,
        # plus top-level GCC build rules and math source inputs below.
        printf 'GCC_HOST_MATH_BUILD_SCHEMA=2\n%s\n' "$gcc_math_identity"
        printf '%s\n' "$expected_marker" |
            sed '/^GCC_/d; /^BINUTILS_/d' || return 1
        env "${common_host_env[@]}" env | LC_ALL=C sort |
            sed '/^PWD=/d; /^OLDPWD=/d; /^SHLVL=/d; /^_=/d; /^JOBS=/d; /^POWERPC_TOOLCHAIN_FORCE_REBUILD=/d; /^I386_TOOLCHAIN_FORCE_REBUILD=/d; /^POWERPC_BINUTILS_VERSION=/d; /^POWERPC_BINUTILS_URL=/d; /^POWERPC_BINUTILS_SHA256=/d' || return 1
        printf '%q\n' "$MAKE_CMD" "${gcc_configure_args[@]}" "${common_host_env[@]}" "${target_tool_env[@]}"
        "${hash_cmd[@]}" "$gcc_src/configure" "$gcc_src/Makefile.in" "$gcc_src/config.sub" || return 1
        for library in gmp mpfr mpc; do
            [[ -x "$gcc_src/$library/configure" ]] || return 1
            digest=$(whp_gcc_math_generated_digest "$gcc_src/$library") || return 1
            printf '%s=%s\n' "$library" "$digest" || return 1
        done
        for site in ${site_files[@]+"${site_files[@]}"}; do
            if [[ "$site" != /* ]]; then
                site="$gcc_build/$site"
            fi
            if [[ -f "$site" ]]; then
                "${hash_cmd[@]}" "$site" || return 1
            fi
        done
    } | "${hash_cmd[@]}"
}

gcc_incremental_identity()
{
    local tool site library file
    local site_files=("$TOOLCHAIN_DIR/share/config.site" "$TOOLCHAIN_DIR/etc/config.site")
    if [[ -n "${CONFIG_SITE:-}" ]]; then
        read -r -a site_files <<< "$CONFIG_SITE"
    fi

    {
        printf 'GCC_CONFIG_SCHEMA=1\n%s\n%s\n' "$expected_marker" "$binutils_config_identity"
        if [[ -n "${gcc_host_math_identity:-}" ]]; then
            printf 'GCC_HOST_MATH_BUILD=%s\n' "$gcc_host_math_identity"
        fi
        printf '%q\n' "$MAKE_CMD" "${gcc_configure_args[@]}" "${gcc_make_args[@]}" \
            "${common_host_env[@]}" "${target_tool_env[@]}"
        "${hash_cmd[@]}" "$gcc_src/configure" "$gcc_src/config.sub" || return 1
        # A retried Binutils install can have fresh mtimes but identical
        # binaries. Hash the tool bytes rather than the install timestamps.
        for tool in "${binutils_tools[@]}"; do
            "${hash_cmd[@]}" "$staged_toolchain/bin/${TOOLCHAIN_TARGET}-$tool" || return 1
        done
        for library in gmp mpfr mpc; do
            file="$gcc_src/$library/configure"
            if [[ -f "$file" ]]; then
                "${hash_cmd[@]}" "$file" || return 1
            fi
        done
        for site in ${site_files[@]+"${site_files[@]}"}; do
            if [[ "$site" != /* ]]; then
                site="$gcc_build/$site"
            fi
            if [[ -f "$site" ]]; then
                "${hash_cmd[@]}" "$site" || return 1
            fi
        done
    } | "${hash_cmd[@]}"
}

prepare_target_tool_layout()
{
    local prefix_dir="$1"
    local target_bin="$prefix_dir/$TOOLCHAIN_TARGET/bin"
    local tool

    mkdir -p "$target_bin" "$prefix_dir/$TOOLCHAIN_TARGET/sys-root"
    for tool in "${binutils_tools[@]}"; do
        rm -f "$target_bin/$tool"
        ln -s "../../bin/${TOOLCHAIN_TARGET}-${tool}" "$target_bin/$tool"
    done
}

validate_binutils_output()
{
    local prefix_dir="$1"
    local smoke_dir="$TOOLCHAIN_WORK_DIR/binutils-smoke"
    local object="$smoke_dir/smoke.o"
    local linked="$smoke_dir/linked.o"
    local archive="$smoke_dir/libsmoke.a"

    rm -rf "$smoke_dir"
    mkdir -p "$smoke_dir"
    cat > "$smoke_dir/smoke.s" <<'ASSEMBLY'
.text
.globl whp_binutils_smoke
whp_binutils_smoke:
    nop
ASSEMBLY

    "$prefix_dir/bin/${TOOLCHAIN_TARGET}-as" -o "$object" "$smoke_dir/smoke.s"
    "$prefix_dir/bin/${TOOLCHAIN_TARGET}-ld" -r -o "$linked" "$object"
    "$prefix_dir/bin/${TOOLCHAIN_TARGET}-ar" rc "$archive" "$object"
    "$prefix_dir/bin/${TOOLCHAIN_TARGET}-ranlib" "$archive"
    "$prefix_dir/bin/${TOOLCHAIN_TARGET}-nm" "$archive" >/dev/null

    validate_target_elf "$prefix_dir/bin/${TOOLCHAIN_TARGET}-readelf" "$object" || return 1
    validate_target_elf "$prefix_dir/bin/${TOOLCHAIN_TARGET}-readelf" "$linked" || return 1
}

validate_final_toolchain()
{
    local prefix_dir="$1"
    local smoke_dir="$TOOLCHAIN_WORK_DIR/final-smoke"
    local gcc="$prefix_dir/bin/${TOOLCHAIN_TARGET}-gcc"
    local readelf="$prefix_dir/bin/${TOOLCHAIN_TARGET}-readelf"
    local safe_path=/usr/bin:/bin

    rm -rf "$smoke_dir"
    mkdir -p "$smoke_dir"
    validate_firmware_compiler_output "$prefix_dir" "$smoke_dir" || return 1

    if [[ "$target_family" == x86 ]]; then
        local default_macros default_cpu
        default_cpu="${TOOLCHAIN_TARGET%%-*}"
        # Test the selected default CPU, not just the explicitly forced i386
        # code path. All four generations share the ELF EM_386 machine value.
        default_macros="$(env -u GCC_EXEC_PREFIX -u COMPILER_PATH -u LIBRARY_PATH \
            -u CPATH -u C_INCLUDE_PATH -u CPLUS_INCLUDE_PATH \
            PATH="$safe_path" "$gcc" -dM -E -x c /dev/null)" || return 1
        if ! grep -Eq "^#define __${default_cpu}__ 1$" <<< "$default_macros" ||
           { [[ "$default_cpu" == i386 ]] &&
             grep -Eq '^#define __i[456]86__ 1$' <<< "$default_macros"; }; then
            printf 'error: GCC default CPU does not match %s\n' "$default_cpu" >&2
            return 1
        fi
        env -u GCC_EXEC_PREFIX -u COMPILER_PATH -u LIBRARY_PATH \
            -u CPATH -u C_INCLUDE_PATH -u CPLUS_INCLUDE_PATH \
            PATH="$safe_path" "$gcc" -m32 -fno-pie -fno-stack-protector \
            -ffreestanding -DWHP_X86 -DWHP_TARGET_BYTE_ORDER="$target_byte_order" \
            -c "$smoke_dir/smoke.c" -o "$smoke_dir/default32.o" || return 1
        validate_target_elf "$readelf" "$smoke_dir/default32.o" || return 1
        local fold_test mode
        if [[ "$gcc_source_mode" == fork ]]; then
            # Compile the pinned contract with both equivalent options and
            # the actual x86 firmware ABI.  The test deliberately leaves
            # strlen undefined to detect accidental hosted builtin folding.
            local contract="$gcc_src/gcc/testsuite/gcc.dg/whp-freestanding-contract.c"
            local nm="$prefix_dir/bin/${TOOLCHAIN_TARGET}-nm"
            local opt dialect symbols macros
            if [[ ! -f "$contract" ]]; then
                printf 'error: pinned GCC lacks the freestanding contract test\n' >&2
                return 1
            fi
            for mode in -m16 -m32; do
                for opt in -Os -O2; do
                    for dialect in -ffreestanding -fno-hosted; do
                        env -u GCC_EXEC_PREFIX -u COMPILER_PATH -u LIBRARY_PATH \
                            -u CPATH -u C_INCLUDE_PATH -u CPLUS_INCLUDE_PATH \
                            PATH="$safe_path" "$gcc" "$mode" -march=i386 "$opt" \
                            "$dialect" -std=gnu11 -Wall -Wextra -Werror \
                            -fno-pie -fno-stack-protector \
                            -c "$contract" -o "$smoke_dir/freestanding.o" || return 1
                        validate_target_elf "$readelf" "$smoke_dir/freestanding.o" || return 1
                        symbols="$("$nm" -u "$smoke_dir/freestanding.o")" || return 1
                        if [[ "$(awk 'NF {print $NF}' <<< "$symbols")" != strlen ]]; then
                            printf 'error: unexpected freestanding symbols (%s %s %s)\n%s\n' \
                                "$mode" "$opt" "$dialect" "$symbols" >&2
                            return 1
                        fi
                    done
                done
                # The final dialect option must restore hosted semantics.
                macros="$(env -u GCC_EXEC_PREFIX -u COMPILER_PATH -u LIBRARY_PATH \
                    -u CPATH -u C_INCLUDE_PATH -u CPLUS_INCLUDE_PATH \
                    PATH="$safe_path" "$gcc" "$mode" -march=i386 \
                    -ffreestanding -fhosted -dM -E -x c /dev/null)" || return 1
                if ! grep -Fxq '#define __STDC_HOSTED__ 1' <<< "$macros"; then
                    printf 'error: GCC did not restore hosted mode after -fhosted\n' >&2
                    return 1
                fi
            done

            for fold_test in whp-fold-string-initializer whp-fold-missing-component; do
                local source="$gcc_src/gcc/testsuite/gcc.dg/$fold_test.c"
                [[ -f "$source" ]] || continue
                for mode in -m16 -m32; do
                    env -u GCC_EXEC_PREFIX -u COMPILER_PATH -u LIBRARY_PATH \
                        -u CPATH -u C_INCLUDE_PATH -u CPLUS_INCLUDE_PATH \
                        PATH="$safe_path" "$gcc" "$mode" -march=i386 \
                        -std=gnu11 -Os -ffreestanding -fno-pie -fno-stack-protector \
                        -c "$source" -o "$smoke_dir/$fold_test${mode}.o" || return 1
                    validate_target_elf "$readelf" "$smoke_dir/$fold_test${mode}.o" || return 1
                done
            done
        fi
    fi
}

bootstrap_stage="validating host compiler and SDK"
validate_host_compilers

binutils_tar="$TOOLCHAIN_DOWNLOAD_DIR/$BINUTILS_ARCHIVE"
gcc_tar="$TOOLCHAIN_DOWNLOAD_DIR/$GCC_ARCHIVE"

if [[ "$gcc_source_mode" == fork ]]; then
    bootstrap_stage="checking GNU fork parser generators"
    source "$SOURCE_DIR/scripts/whp-build/shell-functions.sh"
    whp_select_seed_directory "$SOURCE_DIR"
    BISON="$(/bin/sh "$SEEDS_DIR/yacc.sh" --print-seed)" || exit 1
    YACC="$BISON -y"
    export YACC BISON
    FLEX="$(/bin/sh "$SEEDS_DIR/flex.sh" --print-seed)" || exit 1
    LEX="$FLEX"
    export FLEX LEX
    bootstrap_stage="exporting pinned Binutils-GDB fork"
    if [[ ! -f "$binutils_src/.whp-extracted" ||
          -L "$binutils_src/.whp-extracted" ||
          "$(cat "$binutils_src/.whp-extracted")" != "$binutils_revision" ]]; then
        rm -f "$binutils_build/.whp-binutils-config"
    fi
    whp_gnu_fork_export "$binutils_src" "$binutils_submodule" "$binutils_revision" || exit 1
else
    bootstrap_stage="downloading and verifying binutils"
    download_and_verify "$BINUTILS_URL" "$binutils_tar" "$BINUTILS_SHA256"
    bootstrap_stage="extracting binutils"
    if [[ ! -f "$binutils_src/.whp-extracted" ||
          "$(cat "$binutils_src/.whp-extracted")" != "$BINUTILS_SHA256" ]]; then
        rm -f "$binutils_build/.whp-binutils-config"
    fi
    extract_archive "$binutils_tar" "$binutils_src" "$BINUTILS_SHA256"
fi
validate_source_triplets "$binutils_src" binutils
# Check the pinned fork's target configuration before compiling host tools.
if [[ "$target_family" == x86 && -f "$binutils_src/bfd/test-x86-elf-targets.sh" ]]; then
    bootstrap_stage="validating bare-metal x86 BFD target configurations"
    sh "$binutils_src/bfd/test-x86-elf-targets.sh"
fi

# GCC records target-tool paths in its Makefiles. The work directory is
# locked above, so retries can stage in the same location without publishing
# partially built tools. The stage is still cleaned and repopulated each run.
stage_root="$TOOLCHAIN_WORK_DIR/install-root"
staged_toolchain="$stage_root$TOOLCHAIN_DIR"
rm -rf "$stage_root"
mkdir -p "$stage_root" "$(dirname "$TOOLCHAIN_DIR")"

bootstrap_stage="configuring and building binutils"
binutils_configure_args=(
    "$binutils_src/configure"
    --build="$TOOLCHAIN_CONFIGURE_BUILD_TRIPLET"
    --host="$TOOLCHAIN_CONFIGURE_HOST_TRIPLET"
    --target="$TOOLCHAIN_TARGET"
    --prefix="$TOOLCHAIN_DIR"
    --with-sysroot
    --disable-gdb
    --disable-gdbserver
    --disable-gprofng
    --disable-gold
    --disable-nls
    --disable-shared
    --disable-sim
    --disable-werror
    --enable-static
    ${host_configure_args[@]+"${host_configure_args[@]}"}
    --without-zstd
)
# Keep the configured host-tool build independently of the staged install.
# A later GCC failure must not discard Binutils objects. Use the existing
# compiler/SDK/target identity, exact configure arguments, and the effective
# environment, excluding invocation-only controls. Store only the digest.
binutils_config_identity="$(
    {
        printf 'BINUTILS_CONFIG_SCHEMA=1\n'
        printf '%s\n' "$expected_marker" | sed '/^GCC_/d' || exit 1
        printf '%q\n' "${binutils_configure_args[@]}" "${common_host_env[@]}"
        env "${common_host_env[@]}" env | LC_ALL=C sort |
            sed '/^PWD=/d; /^OLDPWD=/d; /^SHLVL=/d; /^_=/d; /^JOBS=/d; /^POWERPC_TOOLCHAIN_FORCE_REBUILD=/d; /^I386_TOOLCHAIN_FORCE_REBUILD=/d' || exit 1
        for generator in "${BISON:-}" "${FLEX:-}"; do
            if [[ -n "$generator" && -f "$generator" ]]; then
                "${hash_cmd[@]}" "$generator" || exit 1
            fi
        done
        "${hash_cmd[@]}" "$binutils_src/configure" || exit 1
        # Autoconf may read a site file even without an explicit CONFIG_SITE.
        site_files=("$TOOLCHAIN_DIR/share/config.site" "$TOOLCHAIN_DIR/etc/config.site")
        if [[ -n "${CONFIG_SITE:-}" ]]; then
            read -r -a site_files <<< "$CONFIG_SITE"
        fi
        for site in ${site_files[@]+"${site_files[@]}"}; do
            if [[ "$site" != /* ]]; then
                site="$binutils_build/$site"
            fi
            if [[ -f "$site" ]]; then
                "${hash_cmd[@]}" "$site" || exit 1
            fi
        done
    } | "${hash_cmd[@]}"
)" || exit 1
configure_gnu_incremental Binutils .whp-binutils-config \
    "$binutils_build" "$binutils_config_identity" "$TOOLCHAIN_FORCE_REBUILD" env "${common_host_env[@]}" \
    "${binutils_configure_args[@]}"
(
    cd "$binutils_build"
    # Build only the cross-tool graph and its upstream dependencies.
    # MAKEINFO=true alone still permits Texinfo prerequisite and man-page
    # generation. Clear the Automake documentation lists in this stage,
    # not generated headers, linker scripts, or library dependencies.
    binutils_make_args=(MAKEINFO=true INFO_DEPS= MANS= man_MANS=)
    env "${common_host_env[@]}" \
        "$MAKE_CMD" -j"$JOBS" "${binutils_make_args[@]}" \
        all-gas all-binutils all-ld
    # Use the normal component install rules: LD's install-data-local
    # installs ldscripts and plugin data, which install-exec would omit.
    env "${common_host_env[@]}" \
        "$MAKE_CMD" "${binutils_make_args[@]}" DESTDIR="$stage_root" \
        install-gas install-binutils install-ld
)

prepare_target_tool_layout "$staged_toolchain"

bootstrap_stage="validating staged binutils"
if ! binutils_is_usable "$staged_toolchain"; then
    printf 'error: staged PowerPC binutils installation is incomplete\n' >&2
    exit 1
fi
validate_binutils_output "$staged_toolchain"

if [[ "$gcc_source_mode" == fork ]]; then
    bootstrap_stage="exporting pinned GCC fork"
    # Export committed files, not the potentially dirty submodule checkout.
    # GCC prerequisite downloads and generated files remain in the work tree.
    if [[ ! -f "$gcc_src/.whp-extracted" || -L "$gcc_src/.whp-extracted" ||
          "$(cat "$gcc_src/.whp-extracted")" != "$gcc_revision" ]]; then
        rm -f "$gcc_build/.whp-gcc-config"
    fi
    whp_gnu_fork_export "$gcc_src" "$gcc_submodule" "$gcc_revision" \
        ./contrib/gcc_update --touch || exit 1

else
    bootstrap_stage="downloading and verifying GCC"
    download_and_verify "$GCC_URL" "$gcc_tar" "$GCC_SHA256"
    bootstrap_stage="extracting GCC"
    if [[ ! -f "$gcc_src/.whp-extracted" ||
          "$(cat "$gcc_src/.whp-extracted")" != "$GCC_SHA256" ]]; then
        rm -f "$gcc_build/.whp-gcc-config"
    fi
    extract_archive "$gcc_tar" "$gcc_src" "$GCC_SHA256"
fi
validate_source_triplets "$gcc_src" GCC
# Exercise the pinned downloader with synthetic archives and no network.
if [[ "$gcc_source_mode" == fork && -f "$gcc_src/contrib/test-download-prerequisites.sh" ]]; then
    bootstrap_stage="validating GCC prerequisite cache handling"
    if ! prerequisite_test_log=$(sh "$gcc_src/contrib/test-download-prerequisites.sh" 2>&1); then
        printf '%s\n' "$prerequisite_test_log" >&2
        printf 'error: GCC offline prerequisite regression failed\n' >&2
        exit 1
    fi
    printf 'GCC offline prerequisite regression passed (no network downloads)\n'
fi

bootstrap_stage="preparing GCC prerequisites"
gcc_prereq_args=(--no-isl)
gcc_make_args=(MAKEINFO=true)
if [[ "$gcc_source_mode" == fork ]]; then
    gcc_prereq_args+=(--no-gettext)
    gcc_make_args+=(WHP_GCC_DOCS=no)
else
    sed -i.bak \
        "s|base_url='http://gcc.gnu.org/pub/gcc/infrastructure/'|base_url='https://gcc.gnu.org/pub/gcc/infrastructure/'|" \
        "$gcc_src/contrib/download_prerequisites"
    rm -f "$gcc_src/contrib/download_prerequisites.bak"
    sed -i.bak '/^[[:space:]]*echo "${gettext}"[[:space:]]*$/d' \
        "$gcc_src/contrib/download_prerequisites"
    rm -f "$gcc_src/contrib/download_prerequisites.bak"
fi
if [[ "$gcc_math_kind" == fork ]]; then
    bootstrap_stage="generating pinned MPFR fork build inputs"
    whp_gcc_math_prepare mpfr "$mpfr_revision"
    bootstrap_stage="generating pinned MPC fork build inputs"
    whp_gcc_math_prepare mpc "$mpc_revision"
    gcc_prereq_args+=(--no-mpfr --no-mpc)
    bootstrap_stage="preparing GCC prerequisites (GMP archive only)"
    printf 'GCC prerequisite policy: pinned MPFR/MPC forks; download GMP only if missing\n'
elif [[ "$gcc_math_kind" == bundled ]]; then
    # The downloader must install its own archive links in bundled mode.
    for library in mpfr mpc; do
        if [[ -L "$gcc_src/$library" ]]; then
            rm -f "$gcc_src/$library"
        fi
    done
fi
if [[ "$gcc_math_kind" == system ]]; then
    # Only remove downloader-created links in the private exported tree.
    for library in gmp mpfr mpc; do
        if [[ -L "$gcc_src/$library" ]]; then
            rm -f "$gcc_src/$library"
        elif [[ -e "$gcc_src/$library" ]]; then
            printf 'error: unexpected in-tree GCC math source: %s\n' "$gcc_src/$library" >&2
            exit 1
        fi
    done
else
    printf 'GCC prerequisite downloader arguments:'; printf ' %s' "${gcc_prereq_args[@]}"; printf '\n'
(
    cd "$gcc_src"
    if CONFIG_SHELL="$config_shell" SHELL="$config_shell" \
        ./contrib/download_prerequisites "${gcc_prereq_args[@]}"; then
        :
    else
        status=$?
        if ! command -v gzip >/dev/null 2>&1; then
            printf '%s\n' \
                'note: gzip is needed if GCC must extract a missing .tar.gz prerequisite (such as MPC).' \
                'Inspect the prerequisite error above; an already extracted package does not require gzip.' >&2
        fi
        exit "$status"
    fi
)
fi
if [[ "$gcc_math_kind" == fork ]]; then
    # The downloader must not replace either pinned source.
    for library in mpfr mpc; do
        if [[ ! -L "$gcc_src/$library" ||
              ! -x "$gcc_src/$library/configure" ||
              ! "$gcc_src/$library/configure" -ef "$fork_work_dir/$library/configure" ]]; then
            printf 'error: GCC prerequisite downloader did not preserve the pinned %s source\n' "$library" >&2
            exit 1
        fi
    done
fi

target_tool_env=(
    "PATH=$staged_toolchain/bin:$PATH"
    "AR_FOR_TARGET=$staged_toolchain/bin/${TOOLCHAIN_TARGET}-ar"
    "AS_FOR_TARGET=$staged_toolchain/bin/${TOOLCHAIN_TARGET}-as"
    "LD_FOR_TARGET=$staged_toolchain/bin/${TOOLCHAIN_TARGET}-ld"
    "NM_FOR_TARGET=$staged_toolchain/bin/${TOOLCHAIN_TARGET}-nm"
    "OBJCOPY_FOR_TARGET=$staged_toolchain/bin/${TOOLCHAIN_TARGET}-objcopy"
    "OBJDUMP_FOR_TARGET=$staged_toolchain/bin/${TOOLCHAIN_TARGET}-objdump"
    "RANLIB_FOR_TARGET=$staged_toolchain/bin/${TOOLCHAIN_TARGET}-ranlib"
    "READELF_FOR_TARGET=$staged_toolchain/bin/${TOOLCHAIN_TARGET}-readelf"
    "STRIP_FOR_TARGET=$staged_toolchain/bin/${TOOLCHAIN_TARGET}-strip"
)

bootstrap_stage="configuring and building GCC"
gcc_configure_args=(
    "$gcc_src/configure"
    --build="$TOOLCHAIN_CONFIGURE_BUILD_TRIPLET"
    --host="$TOOLCHAIN_CONFIGURE_HOST_TRIPLET"
    --target="$TOOLCHAIN_TARGET"
    --prefix="$TOOLCHAIN_DIR"
    --with-build-time-tools="$staged_toolchain/$TOOLCHAIN_TARGET/bin"
    --with-sysroot
    ${host_configure_args[@]+"${host_configure_args[@]}"}
    ${gcc_math_args[@]+"${gcc_math_args[@]}"}
    "${gcc_target_config[@]}"
    --with-newlib
    --without-headers
    --disable-fixincludes
    --without-isl
    --without-zstd
    --disable-bootstrap
    --disable-decimal-float
    --disable-libatomic
    --disable-libgomp
    --disable-libquadmath
    --disable-libsanitizer
    --disable-libssp
    --disable-libstdcxx
    # Firmware does not use profile coverage tools or load compiler plugins.
    --disable-gcov
    --disable-plugin
    --disable-lto
    --disable-multilib
    --disable-nls
    --disable-shared
    --disable-threads
    --disable-werror
    --enable-languages=c
)
gcc_host_math_identity="$(gcc_host_math_build_identity)" || gcc_host_math_identity=
gcc_config_identity="$(gcc_incremental_identity)" || exit 1
configure_gnu_incremental GCC .whp-gcc-config \
    "$gcc_build" "$gcc_config_identity" "$TOOLCHAIN_FORCE_REBUILD" \
    env "${common_host_env[@]}" "${target_tool_env[@]}" "${gcc_configure_args[@]}"
(
    cd "$gcc_build"
    env "${common_host_env[@]}" "${target_tool_env[@]}" \
        STAGE1_CFLAGS="$TOOLCHAIN_HOST_CFLAGS" \
        "$MAKE_CMD" -j"$JOBS" "${gcc_make_args[@]}" \
        "CC_FOR_BUILD=$toolchain_cc_for_build" \
        "CXX_FOR_BUILD=$toolchain_cxx_for_build" all-gcc
    env "${common_host_env[@]}" "${target_tool_env[@]}" \
        "$MAKE_CMD" "${gcc_make_args[@]}" \
        "CC_FOR_BUILD=$toolchain_cc_for_build" \
        "CXX_FOR_BUILD=$toolchain_cxx_for_build" \
        DESTDIR="$stage_root" install-gcc
)

bootstrap_stage="validating complete staged PowerPC toolchain"
if ! toolchain_is_usable "$staged_toolchain"; then
    printf 'error: bootstrapped PowerPC toolchain is incomplete\n' >&2
    exit 1
fi

printf '%s\n' "$expected_marker" > "$staged_toolchain/$toolchain_marker"
old_toolchain="${TOOLCHAIN_DIR}.old.$$"
rm -rf "$old_toolchain"
if [[ -e "$TOOLCHAIN_DIR" ]]; then
    mv "$TOOLCHAIN_DIR" "$old_toolchain"
fi
if ! mv "$staged_toolchain" "$TOOLCHAIN_DIR"; then
    [[ ! -e "$old_toolchain" ]] || mv "$old_toolchain" "$TOOLCHAIN_DIR"
    exit 1
fi

bootstrap_stage="validating installed PowerPC toolchain routing"
if ! validate_final_toolchain "$TOOLCHAIN_DIR"; then
    rm -rf "$TOOLCHAIN_DIR"
    [[ ! -e "$old_toolchain" ]] || mv "$old_toolchain" "$TOOLCHAIN_DIR"
    exit 1
fi

rm -rf "$old_toolchain" "$stage_root"
stage_root=""
bootstrap_stage="completed"
printf 'Bootstrapped %s toolchain: %s/bin/%s-\n' \
    "$target_label" "$TOOLCHAIN_DIR" "$TOOLCHAIN_TARGET"
