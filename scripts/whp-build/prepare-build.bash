# WHP host, toolchain, and build-policy preparation stage.
# SPDX-License-Identifier: GPL-2.0-or-later

source "$SOURCE_DIR/scripts/whp-build/shell-functions.sh"
whp_select_seed_directory "$SOURCE_DIR" || return 1
source "$SOURCE_DIR/scripts/whp-build/gnu-make.sh"

flag_string_has_lto()
{
    local value="$1"
    local token
    local tokens=()

    read -r -a tokens <<< "$value"
    for token in ${tokens[@]+"${tokens[@]}"}; do
        case "$token" in
            -flto|-flto=*|-fno-lto|-Wl,*lto*|-Wl,*LTO*|\
            -object_path_lto*|-lto_library*|-cache_path_lto*|\
            -Xlinker=*lto*|-Xlinker=*LTO*) return 0 ;;
        esac
    done
    return 1
}

# A global -std is not a transferable optimization flag; the actual C
# language dialect belongs to QEMU Meson or a dependency's own configure.
flag_string_has_language_standard()
{
    local value="$1"
    local token
    local tokens=()
    read -r -a tokens <<< "$value"
    for token in ${tokens[@]+"${tokens[@]}"}; do
        case "$token" in
            -std|-std=*|-ansi|/std:*) return 0 ;;
        esac
    done
    return 1
}

reject_global_language_standard_flags()
{
    local variable value
    for variable in CFLAGS CPPFLAGS OBJCFLAGS CXXFLAGS; do
        value="${!variable:-}"
        if [[ -n "$value" ]] && flag_string_has_language_standard "$value"; then
            printf '%s\n' \
                "error: $variable contains a global language-standard flag: $value" \
                'Use QEMU_C_STANDARD/QEMU_CXX_STANDARD for QEMU or configure' \
                'a different C language standard locally for each dependency.' >&2
            exit 1
        fi
    done
}

reject_global_lto_flags()
{
    local variable value

    for variable in CFLAGS CXXFLAGS OBJCFLAGS CPPFLAGS LDFLAGS; do
        value="${!variable:-}"
        if [[ -n "$value" ]] && flag_string_has_lto "$value"; then
            printf '%s\n' \
                "error: $variable contains an LTO option: $value" \
                'LTO must be selected with QEMU_HOST_LTO so it remains inside' \
                "QEMU's Meson host build and cannot leak into firmware or" \
                'build-machine toolchains.' >&2
            exit 1
        fi
    done
}

whp_prepare_host_identity()
{
    # Reuse the public build entry's single host reading. Direct invocation
    # alone falls back to uname; don't redetect halfway through bootstrap.
    HOST_OS="${WHP_HOST_KERNEL:-$(uname -s)}"
    PROCESS_ARCH="${WHP_HOST_ARCH:-$(uname -m)}"
    HOST_ARCH="$PROCESS_ARCH"
    PHYSICAL_ARCH="$PROCESS_ARCH"
    ROSETTA_TRANSLATED=0
    APPLE_SILICON_HOST=0
    APPLE_SILICON_NATIVE=0

    if [[ "$HOST_OS" == Darwin ]]; then
        if [[ "$(sysctl -in hw.optional.arm64 2>/dev/null || printf '0')" == 1 ]]; then
            PHYSICAL_ARCH=arm64
            APPLE_SILICON_HOST=1
        fi
        if [[ "$(sysctl -in sysctl.proc_translated 2>/dev/null || printf '0')" == 1 ]]; then
            ROSETTA_TRANSLATED=1
        fi

        HOST_ARCH="$(whp_canonical_macos_arch "$PROCESS_ARCH")" || {
            printf 'error: unsupported macOS process architecture: %s\n' \
                "$PROCESS_ARCH" >&2
            exit 1
        }
        PHYSICAL_ARCH="$(whp_canonical_macos_arch "$PHYSICAL_ARCH")" || {
            printf 'error: unsupported macOS physical architecture: %s\n' \
                "$PHYSICAL_ARCH" >&2
            exit 1
        }
        if [[ "$PHYSICAL_ARCH" == arm64 && "$HOST_ARCH" == arm64 ]]; then
            APPLE_SILICON_NATIVE=1
        fi
    fi

    MACOS_ALLOW_ROSETTA="${MACOS_ALLOW_ROSETTA:-0}"
    MACOS_ALLOW_MIXED_HOMEBREW="${MACOS_ALLOW_MIXED_HOMEBREW:-0}"
    MACOS_ARCH_FLAGS="${MACOS_ARCH_FLAGS:-1}"
    MACOS_VERIFY_TOOLCHAIN="${MACOS_VERIFY_TOOLCHAIN:-1}"
    MACOS_ALLOW_NONCLANG="${MACOS_ALLOW_NONCLANG:-0}"
    MACOS_ALLOW_COMPILER_CONFIG="${MACOS_ALLOW_COMPILER_CONFIG:-0}"

    whp_require_boolean_values \
        MACOS_ALLOW_ROSETTA MACOS_ALLOW_MIXED_HOMEBREW MACOS_ARCH_FLAGS \
        MACOS_VERIFY_TOOLCHAIN MACOS_ALLOW_NONCLANG MACOS_ALLOW_COMPILER_CONFIG || exit 1

    if [[ "$HOST_OS" == Darwin && "$ROSETTA_TRANSLATED" == 1 &&
          "$MACOS_ALLOW_ROSETTA" != 1 ]]; then
        printf '%s\n' \
            'error: the build is running under Rosetta translation.' \
            'rerun natively with: arch -arm64 ./build.sh' \
            'or explicitly allow an x86_64 build with:' \
            '  MACOS_ALLOW_ROSETTA=1 ./build.sh' >&2
        exit 1
    fi
}

whp_validate_qemu_language_standards()
{
    case "$QEMU_C_STANDARD" in
        gnu11|gnu17|gnu23) ;;
        *)
            printf 'error: QEMU_C_STANDARD must be gnu11, gnu17, or gnu23: %s\n' \
                "$QEMU_C_STANDARD" >&2
            return 1
            ;;
    esac
    case "$QEMU_CXX_STANDARD" in
        gnu++17|gnu++20|gnu++23|c++26) ;;
        *)
            printf 'error: QEMU_CXX_STANDARD must be gnu++17, gnu++20, gnu++23, or c++26: %s\n' \
                "$QEMU_CXX_STANDARD" >&2
            return 1
            ;;
    esac
}

whp_prepare_build_defaults()
{
    if [[ -z "${BUILD_DIR:-}" ]]; then
        BUILD_DIR=$(WHP_HOST_KERNEL="${WHP_HOST_KERNEL:-$HOST_OS}" \
            WHP_HOST_ARCH="${WHP_HOST_ARCH:-$HOST_ARCH}" \
            "${PYTHON:-python3}" "$SOURCE_DIR/scripts/whp-build/portable-build.py" \
            --print-build-dir) || return 1
    fi
    if [[ -n "${HOME:-}" && -d "$HOME" && -w "$HOME" ]]; then
        DEFAULT_PREFIX="$HOME/.local/whp-qemu"
    else
        DEFAULT_PREFIX="$BUILD_DIR/install"
    fi
    PREFIX="${PREFIX:-$DEFAULT_PREFIX}"
    BUILD_QEMU_IMG="${BUILD_QEMU_IMG:-1}"
    BUILD_QEMU_SYSTEM_ALL="${BUILD_QEMU_SYSTEM_ALL:-0}"
    BUILD_QEMU_SYSTEM_I386="${BUILD_QEMU_SYSTEM_I386:-auto}"
    BUILD_QEMU_SYSTEM_PPC="${BUILD_QEMU_SYSTEM_PPC:-auto}"
    BUILD_QEMU_SYSTEM_SPARC="${BUILD_QEMU_SYSTEM_SPARC:-auto}"
    BUILD_QEMU_SYSTEM_MIPS="${BUILD_QEMU_SYSTEM_MIPS:-auto}"
    BUILD_QEMU_SYSTEM_MIPSEL="${BUILD_QEMU_SYSTEM_MIPSEL:-auto}"
    BUILD_QEMU_SYSTEM_MIPS64="${BUILD_QEMU_SYSTEM_MIPS64:-auto}"
    BUILD_QEMU_SYSTEM_MIPS64EL="${BUILD_QEMU_SYSTEM_MIPS64EL:-auto}"
    whp_require_tristate_values BUILD_QEMU_SYSTEM_I386 \
        BUILD_QEMU_SYSTEM_PPC BUILD_QEMU_SYSTEM_SPARC \
        BUILD_QEMU_SYSTEM_MIPS BUILD_QEMU_SYSTEM_MIPSEL \
        BUILD_QEMU_SYSTEM_MIPS64 BUILD_QEMU_SYSTEM_MIPS64EL || return 1
    case "$BUILD_QEMU_SYSTEM_ALL" in
        0|1) ;;
        *)
            printf 'error: BUILD_QEMU_SYSTEM_ALL must be 0 or 1: %s\n' \
                "$BUILD_QEMU_SYSTEM_ALL" >&2
            return 1 ;;
    esac
    QEMU_X86_FAMILY_LINK="${QEMU_X86_FAMILY_LINK:-0}"
    case "$QEMU_X86_FAMILY_LINK" in
        0) ;;
        1)
            case "$HOST_OS" in
                Windows|MINGW*|MSYS*|CYGWIN*)
                    printf 'error: QEMU_X86_FAMILY_LINK requires a POSIX symlink host\n' >&2
                    return 1 ;;
            esac
            # An x86_64 PC can expose the same ISA/PCI device models as
            # i386. The configure stage applies explicit x86-family audio
            # selections to x86_64-softmmu when this alias is selected.
            # Never drop a requested device merely to reduce binary count.
            ;;
        *) printf 'error: QEMU_X86_FAMILY_LINK must be 0 or 1\n' >&2; return 1 ;;
    esac
    # Auto uses the established guest defaults only for a general build.
    # Named outputs are added separately by whp_apply_requested_build_targets.
    local auto_defaults=0 target
    local requested_targets=()
    if (( $# > 0 )); then
        requested_targets=("$@")
    else
        read -r -a requested_targets <<< "${BUILD_TARGETS:-all}"
    fi
    for target in "${requested_targets[@]}"; do
        if [[ "$target" == all ]]; then
            auto_defaults=1
            break
        fi
    done

    QEMU_TARGET_LIST=
    if [[ "$BUILD_QEMU_SYSTEM_ALL" == 1 ||
          "$BUILD_QEMU_SYSTEM_PPC" == 1 ||
          ( "$BUILD_QEMU_SYSTEM_PPC" == auto && "$auto_defaults" == 1 ) ]]; then
        QEMU_TARGET_LIST=ppc-softmmu
    fi
    if [[ "$BUILD_QEMU_SYSTEM_ALL" == 1 ||
          "$BUILD_QEMU_SYSTEM_I386" == 1 ||
          ( "$BUILD_QEMU_SYSTEM_I386" == auto && "$auto_defaults" == 1 ) ]]; then
        if [[ "$QEMU_X86_FAMILY_LINK" == 1 ]]; then
            QEMU_TARGET_LIST="${QEMU_TARGET_LIST:+$QEMU_TARGET_LIST,}x86_64-softmmu"
        else
            QEMU_TARGET_LIST="${QEMU_TARGET_LIST:+$QEMU_TARGET_LIST,}i386-softmmu"
        fi
    fi
    if [[ "$BUILD_QEMU_SYSTEM_ALL" == 1 || "$BUILD_QEMU_SYSTEM_SPARC" == 1 ]]; then
        whp_qemu_target_list_add sparc-softmmu
    fi
    if [[ "$BUILD_QEMU_SYSTEM_ALL" == 1 || "$BUILD_QEMU_SYSTEM_MIPS" == 1 ]]; then
        whp_qemu_target_list_add mips-softmmu
    fi
    if [[ "$BUILD_QEMU_SYSTEM_ALL" == 1 || "$BUILD_QEMU_SYSTEM_MIPSEL" == 1 ]]; then
        whp_qemu_target_list_add mipsel-softmmu
    fi
    if [[ "$BUILD_QEMU_SYSTEM_ALL" == 1 || "$BUILD_QEMU_SYSTEM_MIPS64" == 1 ]]; then
        whp_qemu_target_list_add mips64-softmmu
    fi
    if [[ "$BUILD_QEMU_SYSTEM_ALL" == 1 || "$BUILD_QEMU_SYSTEM_MIPS64EL" == 1 ]]; then
        whp_qemu_target_list_add mips64el-softmmu
    fi
    BUILD_TARGETS="${BUILD_TARGETS:-all}"
    BUILD_QEMU_TESTS="${BUILD_QEMU_TESTS:-1}"
    RUN_TESTS="${RUN_TESTS:-1}"
    INSTALL_AFTER_BUILD="${INSTALL_AFTER_BUILD:-0}"
    INSTALL_RUNTIME_BASH="${INSTALL_RUNTIME_BASH:-0}"
    MACOS_ENABLE_COCOA="${MACOS_ENABLE_COCOA:-auto}"
    MACOS_ENABLE_COREAUDIO="${MACOS_ENABLE_COREAUDIO:-auto}"
    MACOS_ENABLE_GTK="${MACOS_ENABLE_GTK:-auto}"
    MACOS_ENABLE_PA="${MACOS_ENABLE_PA:-auto}"
    QEMU_HOST_LTO="${QEMU_HOST_LTO:-auto}"
    QEMU_HOST_LTO_MODE="${QEMU_HOST_LTO_MODE:-auto}"
    case "$QEMU_HOST_LTO_MODE" in
        auto|thin|full) ;;
        *)
            printf 'error: QEMU_HOST_LTO_MODE must be auto, thin, or full: %s\n' "$QEMU_HOST_LTO_MODE" >&2
            exit 1
            ;;
    esac
    if [[ "$QEMU_HOST_LTO_MODE" != auto ]]; then
        if [[ "$QEMU_HOST_LTO" == 0 ]]; then
            printf 'error: QEMU_HOST_LTO_MODE=%s conflicts with disabled QEMU_HOST_LTO\n' "$QEMU_HOST_LTO_MODE" >&2
            exit 1
        fi
        [[ "$QEMU_HOST_LTO" != auto ]] || QEMU_HOST_LTO=1
    fi
    export QEMU_HOST_LTO QEMU_HOST_LTO_MODE
    # PGO belongs to QEMU's Meson host build, never firmware or LLVM bootstrap.
    QEMU_HOST_PGO="${QEMU_HOST_PGO:-off}"
    case "$QEMU_HOST_PGO" in
        on) QEMU_HOST_PGO=use ;;
        off|generate|use) ;;
        *)
            printf 'error: QEMU_HOST_PGO must be off or on (legacy generate/use also accepted): %s\n' "$QEMU_HOST_PGO" >&2
            exit 1
            ;;
    esac
    export QEMU_HOST_PGO
    QEMU_HOST_MODULES="${QEMU_HOST_MODULES:-auto}"
    QEMU_FDT_MODE="${QEMU_FDT_MODE:-auto}"
    case "$QEMU_FDT_MODE" in
        auto|system|internal|enabled|disabled) ;;
        *)
            printf 'error: QEMU_FDT_MODE must be auto, system, internal, enabled, or disabled: %s\n' "$QEMU_FDT_MODE" >&2
            exit 1
            ;;
    esac
    WHP_MESON_PROVIDER="${WHP_MESON_PROVIDER:-fork}"
    case "$WHP_MESON_PROVIDER" in
        venv|fork) ;;
        *)
            printf 'error: WHP_MESON_PROVIDER must be venv or fork: %s\n' "$WHP_MESON_PROVIDER" >&2
            exit 1
            ;;
    esac
    WHP_DTC_FETCH_MISSING="${WHP_DTC_FETCH_MISSING:-0}"
    export WHP_MESON_PROVIDER WHP_DTC_FETCH_MISSING
    printf 'WHP Meson provider selection: %s\n' "$WHP_MESON_PROVIDER" >&2
    QEMU_C_STANDARD="${QEMU_C_STANDARD:-gnu11}"
    QEMU_CXX_STANDARD="${QEMU_CXX_STANDARD:-gnu++23}"
    BUILD_OPENBIOS="${BUILD_OPENBIOS:-auto}"
    OPENBIOS_CROSS_COMPILE="${OPENBIOS_CROSS_COMPILE:-}"
    OPENBIOS_FORCE_RECONFIGURE="${OPENBIOS_FORCE_RECONFIGURE:-0}"
    BOOTSTRAP_POWERPC_TOOLCHAIN="${BOOTSTRAP_POWERPC_TOOLCHAIN:-auto}"
    POWERPC_TOOLCHAIN_FORCE_REBUILD="${POWERPC_TOOLCHAIN_FORCE_REBUILD:-0}"
    POWERPC_TOOLCHAIN_COMPILER="${POWERPC_TOOLCHAIN_COMPILER:-gcc}"
    POWERPC_TOOLCHAIN_SOURCE_MODE="${POWERPC_TOOLCHAIN_SOURCE_MODE:-fork}"
    if [[ "${POWERPC_TOOLCHAIN_COMPILER:-gcc}" == clang ]]; then
        POWERPC_TOOLCHAIN_TARGET="${POWERPC_TOOLCHAIN_TARGET:-powerpc-elf}"
    else
        POWERPC_TOOLCHAIN_TARGET="${POWERPC_TOOLCHAIN_TARGET:-powerpc-none-elf}"
    fi
    case "${POWERPC_TOOLCHAIN_COMPILER:-gcc}:$POWERPC_TOOLCHAIN_TARGET" in
        gcc:powerpc-none-elf|gcc:powerpc-elf|clang:powerpc-elf) ;;
        *)
            printf 'error: unsupported PowerPC compiler/target pair: %s/%s\n' \
                "${POWERPC_TOOLCHAIN_COMPILER:-gcc}" "$POWERPC_TOOLCHAIN_TARGET" >&2
            exit 1
            ;;
    esac
    POWERPC_TOOLCHAIN_DIR="${POWERPC_TOOLCHAIN_DIR:-$BUILD_DIR/firmware-tools/${POWERPC_TOOLCHAIN_TARGET}}"
    POWERPC_TOOLCHAIN_ROOT="$(dirname "$POWERPC_TOOLCHAIN_DIR")"
    POWERPC_TOOLCHAIN_WORK_DIR="$POWERPC_TOOLCHAIN_ROOT/toolchain-work/${POWERPC_TOOLCHAIN_TARGET}"
    POWERPC_TOOLCHAIN_DOWNLOAD_DIR="$POWERPC_TOOLCHAIN_ROOT/toolchain-downloads"
    CONFIG_MAC_NEWWORLD="${CONFIG_MAC_NEWWORLD:-y}"
    CONFIG_MAC_OLDWORLD="${CONFIG_MAC_OLDWORLD:-y}"

    whp_require_boolean_values \
        BUILD_QEMU_IMG BUILD_QEMU_SYSTEM_ALL \
        BUILD_QEMU_TESTS RUN_TESTS INSTALL_AFTER_BUILD INSTALL_RUNTIME_BASH OPENBIOS_FORCE_RECONFIGURE \
        POWERPC_TOOLCHAIN_FORCE_REBUILD WHP_DTC_FETCH_MISSING || exit 1
    whp_require_tristate_values \
        MACOS_ENABLE_COCOA MACOS_ENABLE_COREAUDIO MACOS_ENABLE_GTK \
        MACOS_ENABLE_PA QEMU_HOST_LTO QEMU_HOST_MODULES BUILD_OPENBIOS \
        BOOTSTRAP_POWERPC_TOOLCHAIN || exit 1
    whp_validate_qemu_language_standards || exit 1
    case "$CONFIG_MAC_NEWWORLD:$CONFIG_MAC_OLDWORLD" in
        y:y|y:n|n:y|n:n) ;;
        *)
            printf 'error: CONFIG_MAC_NEWWORLD and CONFIG_MAC_OLDWORLD must be y or n\n' >&2
            exit 1
            ;;
    esac

    for build_path in "$SOURCE_DIR" "$BUILD_DIR"; do
        case "$build_path" in
            *[' ':]*)
                printf 'error: QEMU source and build paths cannot contain spaces or colons\n' >&2
                exit 1
                ;;
        esac
    done

    CFLAGS="${CFLAGS:-}"
    reject_global_language_standard_flags
    reject_global_lto_flags
}

whp_qemu_target_list_add()
{
    local target="$1"

    [[ -n "$target" ]] || return 0
    case ",${QEMU_TARGET_LIST:-}," in
        *",$target,"*) return 0 ;;
    esac
    QEMU_TARGET_LIST="${QEMU_TARGET_LIST:+$QEMU_TARGET_LIST,}$target"
}

whp_apply_requested_build_targets()
{
    local target
    local arch
    local requested_targets=()

    if (( $# > 0 )); then
        requested_targets=("$@")
    else
        read -r -a requested_targets <<< "${BUILD_TARGETS:-all}"
    fi

    for target in "${requested_targets[@]}"; do
        case "$target" in
            qemu-img)
                BUILD_QEMU_IMG=1
                ;;
            qemu-system-*)
                arch="${target#qemu-system-}"
                if [[ "$arch" == i386 && "${QEMU_X86_FAMILY_LINK:-0}" == 1 ]]; then
                    arch=x86_64
                fi
                [[ -n "$arch" ]] && whp_qemu_target_list_add "${arch}-softmmu"
                ;;
        esac
    done
}

# Homebrew's default prefix is a convention, not a host ABI check.
# Only the opposite architecture's conventional prefix is suspect.
# An alternate custom prefix is permitted; tool/SDK and dependency ABI
# capability checks remain the responsibility of their existing owners.
whp_validate_homebrew_prefix_for_arch()
{
    local prefix="$1"
    local arch="$2"
    local allow_mixed="$3"
    local opposite_prefix

    case "$arch" in
        arm64) opposite_prefix=/usr/local ;;
        x86_64) opposite_prefix=/opt/homebrew ;;
        *)
            printf 'error: unsupported Homebrew host architecture: %s\n' "$arch" >&2
            return 1 ;;
    esac
    case "$prefix" in
        /*) ;;
        *)
            printf 'error: Homebrew prefix must be absolute: %s\n' "$prefix" >&2
            return 1 ;;
    esac
    if [[ "$prefix" == "$opposite_prefix" && "$allow_mixed" != 1 ]]; then
        printf '%s\n' \
            "error: Homebrew prefix $prefix is the conventional $([[ "$arch" == arm64 ]] && printf 'Intel' || printf 'Apple Silicon') prefix, not the native $arch default." \
            'Set MACOS_ALLOW_MIXED_HOMEBREW=1 only for an intentional cross-architecture provider.' >&2
        return 1
    fi
}

# pkg-config is used both here and from the separate QEMU build directory.
# Anchor caller-relative entries, but retain order, empty fields and aliases.
whp_anchor_pkg_config_paths()
{
    local remaining="$1" base="$2" result="" entry
    while :; do
        entry="${remaining%%:*}"
        case "$entry" in
            ""|/*) ;;
            *) entry="${base%/}/$entry" ;;
        esac
        case "$remaining" in
            *:*) result+="$entry:"; remaining="${remaining#*:}" ;;
            *) printf '%s\n' "$result$entry"; return ;;
        esac
    done
}

whp_prepare_host_tools()
{
    local selected_brew="" pkg_config_cwd
    if [[ "$HOST_OS" == Darwin ]]; then
        # The macOS wrapper owns SDK and compiler-family selection when it is
        # active. Keep those strict checks inside the macOS adapter instead of
        # imposing Homebrew or SDK policy on unrelated hosts.
        : "${DEVELOPER_DIR:?macOS wrapper did not set DEVELOPER_DIR}"
        : "${SDKROOT:?macOS wrapper did not set SDKROOT}"
        : "${MACOS_SDK_VERSION:?macOS wrapper did not set MACOS_SDK_VERSION}"
        : "${CC:?macOS wrapper did not set CC}"
        : "${CXX:?macOS wrapper did not set CXX}"
        : "${OBJC:?macOS wrapper did not set OBJC}"
        : "${CC_FOR_BUILD:?macOS wrapper did not set CC_FOR_BUILD}"
        : "${CXX_FOR_BUILD:?macOS wrapper did not set CXX_FOR_BUILD}"
        : "${OBJC_FOR_BUILD:?macOS wrapper did not set OBJC_FOR_BUILD}"

        if [[ -z "${STRIP_FOR_BUILD:-}" ]]; then
            source "$SOURCE_DIR/scripts/whp-build/macos-developer-tools.sh"
            STRIP_FOR_BUILD="$(whp_apple_find_tool strip system)" || return 1
            export STRIP_FOR_BUILD
        fi

        if [[ "$MACOS_ARCH_FLAGS" == 1 ]]; then
            whp_append_flag CFLAGS "-arch $HOST_ARCH"
            whp_append_flag CXXFLAGS "-arch $HOST_ARCH"
            whp_append_flag OBJCFLAGS "-arch $HOST_ARCH"
            whp_append_flag LDFLAGS "-arch $HOST_ARCH"
        fi

        # Meson's host discovery uses one selected package-manager prefix.
        # Firmware and compiler bootstraps keep their own tools/ABI settings.
        WHP_MACOS_DEPENDENCY_PROVIDER="${WHP_MACOS_DEPENDENCY_PROVIDER:-auto}"
        case "$WHP_MACOS_DEPENDENCY_PROVIDER" in
            auto|homebrew|macports|system) ;;
            *)
                printf 'error: invalid WHP_MACOS_DEPENDENCY_PROVIDER: %s\n' \
                    "$WHP_MACOS_DEPENDENCY_PROVIDER" >&2
                return 1
                ;;
        esac
        if [[ "$WHP_MACOS_DEPENDENCY_PROVIDER" == auto ]]; then
            if [[ -n "${WHP_BREW_SEED:-}" || -n "${WHP_HOMEBREW_BREW:-}" ||
                  -n "${HOMEBREW_PREFIX:-}" ]]; then
                # An explicit Homebrew selection must not fall back to MacPorts.
                selected_brew="$(whp_run_posix "$SEEDS_DIR/brew.sh" --print-seed)" || return 1
                WHP_MACOS_DEPENDENCY_PROVIDER=homebrew
            elif selected_brew="$(whp_run_posix "$SEEDS_DIR/brew.sh" --print-seed 2>/dev/null)"; then
                WHP_MACOS_DEPENDENCY_PROVIDER=homebrew
            elif [[ -x "${MACPORTS_PREFIX:-/opt/local}/bin/port" ]]; then
                WHP_MACOS_DEPENDENCY_PROVIDER=macports
            else
                WHP_MACOS_DEPENDENCY_PROVIDER=system
            fi
        fi

        case "$WHP_MACOS_DEPENDENCY_PROVIDER" in
            homebrew)
                if [[ -z "$selected_brew" ]]; then
                    selected_brew="$(whp_run_posix "$SEEDS_DIR/brew.sh" --print-seed)" || return 1
                fi
                WHP_HOMEBREW_BREW="$selected_brew"
                HOMEBREW_PREFIX="$("$selected_brew" --prefix)" || return 1
                export WHP_HOMEBREW_BREW HOMEBREW_PREFIX
                whp_validate_homebrew_prefix_for_arch "$HOMEBREW_PREFIX" \
                    "$HOST_ARCH" "$MACOS_ALLOW_MIXED_HOMEBREW" || return 1
                whp_publish_tool_path "$HOMEBREW_PREFIX/bin" || return 1
                homebrew_pc="$HOMEBREW_PREFIX/lib/pkgconfig:$HOMEBREW_PREFIX/share/pkgconfig"
                PKG_CONFIG_PATH="$(whp_append_dependency_paths "${PKG_CONFIG_PATH:-}" "$homebrew_pc")" || return 1
                export PKG_CONFIG_PATH
                export PKG_CONFIG_PATH_FOR_BUILD="${PKG_CONFIG_PATH_FOR_BUILD-$PKG_CONFIG_PATH}"
                CMAKE_PREFIX_PATH="$(whp_append_dependency_paths "${CMAKE_PREFIX_PATH:-}" "$HOMEBREW_PREFIX")" || return 1
                export CMAKE_PREFIX_PATH
                ;;
            macports)
                MACPORTS_PREFIX="${MACPORTS_PREFIX:-/opt/local}"
                if [[ ! -x "$MACPORTS_PREFIX/bin/port" ]]; then
                    printf 'error: MacPorts selected but %s/bin/port is unavailable\n' \
                        "$MACPORTS_PREFIX" >&2
                    return 1
                fi
                if [[ -x "$MACPORTS_PREFIX/bin/pkg-config" ]]; then
                    macports_pc_tool="$MACPORTS_PREFIX/bin/pkg-config"
                elif [[ -x "$MACPORTS_PREFIX/bin/pkgconf" ]]; then
                    macports_pc_tool="$MACPORTS_PREFIX/bin/pkgconf"
                else
                    printf 'error: MacPorts needs pkg-config or pkgconf under %s/bin\n' \
                        "$MACPORTS_PREFIX" >&2
                    return 1
                fi
                export MACPORTS_PREFIX
                whp_publish_tool_path "$MACPORTS_PREFIX/bin" || return 1
                # Prevent fallback to another manager's built-in pkg-config
                # directories while allowing deliberate custom overlays.
                export PKG_CONFIG="$macports_pc_tool"
                # A caller-selected build-machine tool is independent of the host provider.
                export PKG_CONFIG_FOR_BUILD="${PKG_CONFIG_FOR_BUILD:-$macports_pc_tool}"
                macports_pc="$MACPORTS_PREFIX/lib/pkgconfig:$MACPORTS_PREFIX/share/pkgconfig"
                export PKG_CONFIG_LIBDIR="${PKG_CONFIG_LIBDIR:-$macports_pc}"
                PKG_CONFIG_PATH="$(whp_append_dependency_paths "${PKG_CONFIG_PATH:-}" "$macports_pc")" || return 1
                export PKG_CONFIG_PATH
                export PKG_CONFIG_PATH_FOR_BUILD="${PKG_CONFIG_PATH_FOR_BUILD-$PKG_CONFIG_PATH}"
                CMAKE_PREFIX_PATH="$(whp_append_dependency_paths "${CMAKE_PREFIX_PATH:-}" "$MACPORTS_PREFIX")" || return 1
                export CMAKE_PREFIX_PATH
                ;;
            system) ;;
        esac
        export WHP_MACOS_DEPENDENCY_PROVIDER

        # Freeze the host-role override independently of the build-machine
        # seed. Otherwise the bootstrap can probe one tool/metadata tree
        # and configure can look up the same relative spelling elsewhere.
        pkg_config_cwd="$(pwd -P)" || return 1
        case "${PKG_CONFIG:-}" in
            /*) ;;
            */*)
                PKG_CONFIG="$(WHP_PKG_CONFIG_SEED= PKG_CONFIG_FOR_BUILD= \
                    PKG_CONFIG="$PKG_CONFIG" whp_run_posix "$SEEDS_DIR/pkg-config.sh" --print-seed)" || return 1
                export PKG_CONFIG
                ;;
        esac
        if [[ ${PKG_CONFIG_PATH+x} ]]; then
            PKG_CONFIG_PATH="$(whp_anchor_pkg_config_paths "$PKG_CONFIG_PATH" "$pkg_config_cwd")" || return 1
            export PKG_CONFIG_PATH
        fi
        if [[ ${PKG_CONFIG_LIBDIR+x} ]]; then
            PKG_CONFIG_LIBDIR="$(whp_anchor_pkg_config_paths "$PKG_CONFIG_LIBDIR" "$pkg_config_cwd")" || return 1
            export PKG_CONFIG_LIBDIR
        fi
    else
        # Build-machine programs execute on this machine, even when the
        # configured QEMU CC/CXX/OBJC build for a different host architecture
        # or carry a compiler-cache wrapper. Never derive *_FOR_BUILD from
        # those artifact compiler variables.
        export CC_FOR_BUILD="${CC_FOR_BUILD:-cc}"
        export CXX_FOR_BUILD="${CXX_FOR_BUILD:-c++}"
        export OBJC_FOR_BUILD="${OBJC_FOR_BUILD:-$CC_FOR_BUILD}"
        export STRIP_FOR_BUILD="${STRIP_FOR_BUILD:-strip}"
    fi

    # Resolve build-machine metadata once after Homebrew/MacPorts selection.
    # Do not replace PKG_CONFIG, whose provider wrapper and target role are
    # resolved separately. Missing optional pkg-config retains the old
    # fallback; an invalid explicit override fails closed.
    if [[ -n "${WHP_PKG_CONFIG_SEED:-}" || -n "${PKG_CONFIG_FOR_BUILD:-}" ||
          -n "${PKG_CONFIG:-}" ]] ||
       command -v pkg-config >/dev/null 2>&1 ||
       command -v pkgconf >/dev/null 2>&1; then
        PKG_CONFIG_FOR_BUILD="$(whp_run_posix "$SEEDS_DIR/pkg-config.sh" --print-seed)" || return 1
    else
        PKG_CONFIG_FOR_BUILD=pkg-config
    fi
    export PKG_CONFIG_FOR_BUILD

    # Compiler cache wrapping belongs to builder.sh after COMPILER_CACHE is
    # resolved. Host-tool discovery must not enable caching implicitly.
}

whp_prepare_build_tools()
{
    # MAKE_CMD and MAKE are two spellings of the same host-tool selection.
    # Honor either one so early bootstraps and the later QEMU/firmware graph
    # cannot silently switch to a different GNU Make executable.
    local requested_make="${MAKE_CMD:-${MAKE:-}}"

    if command -v nproc >/dev/null 2>&1; then
        DEFAULT_JOBS="$(nproc)"
    elif command -v sysctl >/dev/null 2>&1; then
        DEFAULT_JOBS="$(sysctl -n hw.ncpu 2>/dev/null || printf '1')"
    elif command -v getconf >/dev/null 2>&1; then
        DEFAULT_JOBS="$(getconf _NPROCESSORS_ONLN 2>/dev/null || printf '1')"
    else
        DEFAULT_JOBS=1
    fi
    case "$DEFAULT_JOBS" in
        ''|*[!0-9]*|0) DEFAULT_JOBS=1 ;;
    esac
    JOBS="${JOBS:-$DEFAULT_JOBS}"

    if [[ -n "$requested_make" ]]; then
        MAKE_CMD="$(whp_resolve_gnu_make "$requested_make" || true)"
        if [[ -z "$MAKE_CMD" ]]; then
            printf '%s\n' \
                "error: MAKE_CMD does not identify GNU Make: $requested_make" \
                'Set MAKE_CMD to a GNU Make executable (often gmake on BSD hosts).' >&2
            return 1
        fi
    else
        MAKE_CMD="$(whp_find_gnu_make || true)"
    fi

    if [[ -z "${NINJA_CMD:-}" ]]; then
        if command -v ninja >/dev/null 2>&1; then
            NINJA_CMD="$(command -v ninja)"
        elif command -v ninja-build >/dev/null 2>&1; then
            NINJA_CMD="$(command -v ninja-build)"
        else
            NINJA_CMD=""
        fi
    fi

    if [[ -n "$MAKE_CMD" ]]; then
        export MAKE="$MAKE_CMD"
    fi
}

whp_add_optional_configure_switch()
{
    local state="$1"
    local feature="$2"

    case "$state" in
        1) configure_args+=("--enable-$feature") ;;
        0) configure_args+=("--disable-$feature") ;;
        auto) ;;
    esac
}

# Keep native QEMU capability choices separate from dependency bootstraps.
# Pass auto explicitly so reconfigure can reset a prior forced selection.
whp_add_qemu_feature_args()
{
    local pair variable feature state
    for pair in \
        QEMU_ENABLE_SDL:sdl \
        QEMU_ENABLE_GETTEXT:gettext \
        QEMU_ENABLE_CURSES:curses \
        QEMU_ENABLE_OPENGL:opengl \
        QEMU_ENABLE_SDL_AUDIO:sdl_audio \
        QEMU_ENABLE_JACK:jack \
        QEMU_ENABLE_SLIRP:slirp \
        QEMU_ENABLE_LIBUSB:libusb \
        QEMU_ENABLE_CURL:curl \
        QEMU_ENABLE_VMDK:vmdk \
        QEMU_ENABLE_VHDX:vhdx \
        QEMU_ENABLE_DMG:dmg; do
        variable="${pair%%:*}"
        feature="${pair#*:}"
        if [[ "$variable" == QEMU_ENABLE_GETTEXT ]]; then
            state="${!variable:-0}"
        else
            state="${!variable:-auto}"
        fi
        whp_normalize_tristate_variable state || {
            printf 'error: invalid %s: %s\n' "$variable" "${!variable:-}" >&2
            return 1
        }
        case "$state" in
            1) state=enabled ;;
            0) state=disabled ;;
        esac
        configure_args+=("-D$feature=$state")
    done
}

whp_prepare_configure_args()
{
    configure_args=(
        --cc="${CC:-cc}"
        --host-cc="$CC_FOR_BUILD"
        --cxx="${CXX:-c++}"
        --prefix="$PREFIX"
        -Dc_std="$QEMU_C_STANDARD"
        -Dcpp_std="$QEMU_CXX_STANDARD"
    )

    case "${BUILD_QEMU_TESTS:-1}" in
        1) configure_args+=(--enable-tests) ;;
        0) configure_args+=(--disable-tests) ;;
        *) printf 'error: BUILD_QEMU_TESTS must be 0 or 1\n' >&2; return 1 ;;
    esac

    case "${QEMU_DOWNLOAD_DEPENDENCIES:-1}" in
        1) configure_args+=(--enable-download) ;;
        0) configure_args+=(--disable-download) ;;
        *)
            printf 'error: QEMU_DOWNLOAD_DEPENDENCIES must be 0 or 1\n' >&2
            return 1
            ;;
    esac

    if [[ -n "$QEMU_TARGET_LIST" ]]; then
        configure_args+=(--target-list="$QEMU_TARGET_LIST")
    else
        configure_args+=(--disable-system)
    fi

    if [[ "$BUILD_QEMU_IMG" == 1 ]]; then
        configure_args+=(--enable-tools)
    else
        configure_args+=(--disable-tools)
    fi

    case "${WHP_QOM_SHARED:-0}" in
        0) configure_args+=(-Dqom_shared=false) ;;
        1)
            if [[ "$HOST_OS" != Darwin ]]; then
                printf '%s\n' 'error: WHP_QOM_SHARED=1 requires a Darwin host' >&2
                return 1
            fi
            configure_args+=(-Dqom_shared=true)
            ;;
        *)
            printf '%s\n' 'error: WHP_QOM_SHARED must be 0 or 1' >&2
            return 1
            ;;
    esac

    configure_args+=("-Db_pgo=$QEMU_HOST_PGO")
    if [[ "$QEMU_FDT_MODE" != auto ]]; then
        configure_args+=("-Dfdt=$QEMU_FDT_MODE")
    fi
    whp_add_optional_configure_switch "$QEMU_HOST_LTO" lto
    case "$QEMU_HOST_LTO_MODE" in
        thin) configure_args+=(-Db_lto_mode=thin) ;;
        full) configure_args+=(-Db_lto_mode=default -Db_thinlto_cache=false) ;;
    esac
    if [[ "$HOST_OS" == Darwin ]]; then
        # WHP macOS builds are intentionally TCG-only. KVM is Linux-only, and
        # auto-detected HVF would otherwise add host-hypervisor code and signing
        # entitlements to native-architecture emulators.
        configure_args+=(--disable-kvm --disable-hvf)
    fi
    if [[ "$HOST_OS" == Darwin && "$QEMU_HOST_MODULES" == auto ]]; then
        # QEMU already isolates optional host backends/devices as DSOs.
        # Prefer dyld-backed modules on macOS instead of folding them into
        # every emulator executable when static linking was not requested.
        configure_args+=(--enable-modules)
    else
        whp_add_optional_configure_switch "$QEMU_HOST_MODULES" modules
    fi
    whp_add_optional_configure_switch "$MACOS_ENABLE_GTK" gtk
    whp_add_optional_configure_switch "$MACOS_ENABLE_PA" pa
    whp_add_qemu_feature_args || return 1

    if [[ "$HOST_OS" == Darwin ]]; then
        # Keep ThinLTO inside the same macOS power budget as normal
        # compilation so the backend cannot silently expand to every CPU.
        configure_args+=("-Db_lto_threads=$JOBS")
        # Mach-O links can consume substantial memory even without LTO.
        # Keep the link pool separate from the compilation worker budget.
        configure_args+=(-Dbackend_max_links=1)
        configure_args+=(--objcc="$OBJC")
        whp_add_optional_configure_switch "$MACOS_ENABLE_COCOA" cocoa
        case "$MACOS_ENABLE_COREAUDIO" in
            0|1) whp_add_optional_configure_switch "$MACOS_ENABLE_COREAUDIO" coreaudio ;;
            auto) configure_args+=(-Dcoreaudio=auto) ;;
            *)
                printf 'error: MACOS_ENABLE_COREAUDIO must be auto, 0, or 1: %s\n' \
                    "$MACOS_ENABLE_COREAUDIO" >&2
                exit 1
                ;;
        esac

        # The backend feature flags above control discovery, not fallback
        # priority. Keep Meson's available-driver list (including SDL3)
        # instead of restricting it when CoreAudio or PulseAudio is enabled.
    fi
}

# The Darwin wrapper has validated the final compiler, SDK, and deployment
# target. Host-tool preparation must also select the package provider before
# auto mode decides whether to reuse its libisofs or build the pinned fork.
whp_prepare_libisofs()
{
    if [[ "$HOST_OS" != Darwin || "${WHP_SHELL_PROBE_ONLY:-0}" == 1 ||
          "${WHP_PORTABLE_PROBE_ONLY:-0}" == 1 || "${BOOTSTRAP_LIBISOFS:-auto}" == 0 ]]; then
        return 0
    fi
    local LIBISOFS_BOOTSTRAP_MODE=auto runtime_prefix=""
    local WHP_LIBISOFS_PC_PATH= WHP_LIBISOFS_PC_DIR
    if [[ "${BOOTSTRAP_LIBISOFS:-auto}" == 1 ]]; then
        LIBISOFS_BOOTSTRAP_MODE=force
    fi
    if [[ "${WHP_BOOTSTRAP_RUNTIME_PREFIX:-0}" == 1 ]]; then
        runtime_prefix="${PREFIX:-}"
    fi
    WHP_LIBISOFS_PREFIX=$(
        "$PYTHON" "$SOURCE_DIR/scripts/ensure-libisofs.py" \
            --build-dir "$BUILD_DIR" --install-prefix="$runtime_prefix" --mode "$LIBISOFS_BOOTSTRAP_MODE"
    ) || return 1

    if [ -n "$WHP_LIBISOFS_PREFIX" ]; then
        for WHP_LIBISOFS_PC_DIR in \
            "$WHP_LIBISOFS_PREFIX/lib/pkgconfig" \
            "$WHP_LIBISOFS_PREFIX/lib64/pkgconfig" \
            "$WHP_LIBISOFS_PREFIX/libdata/pkgconfig" \
            "$WHP_LIBISOFS_PREFIX/share/pkgconfig"; do
            if [ -f "$WHP_LIBISOFS_PC_DIR/libisofs-1.pc" ]; then
                WHP_LIBISOFS_PC_PATH="${WHP_LIBISOFS_PC_PATH:+$WHP_LIBISOFS_PC_PATH:}$WHP_LIBISOFS_PC_DIR"
            fi
        done
        if [ -n "$WHP_LIBISOFS_PC_PATH" ]; then
            PKG_CONFIG_PATH="$WHP_LIBISOFS_PC_PATH${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
            export PKG_CONFIG_PATH
        else
            printf 'error: managed libisofs handoff has no libisofs-1.pc: %s\n' "$WHP_LIBISOFS_PREFIX" >&2
            return 1
        fi
        export WHP_LIBISOFS_PREFIX
    fi
}

whp_prepare_build()
{
    whp_prepare_host_identity
    whp_prepare_build_defaults "$@" || return 1
    whp_apply_requested_build_targets "$@"
    whp_prepare_host_tools
    whp_prepare_build_tools
    whp_prepare_libisofs || return 1
    whp_prepare_configure_args
}
