# WHP source, toolchain-probe, and firmware preparation stage.
# SPDX-License-Identifier: GPL-2.0-or-later

whp_prepare_submodules()
{
    local whp_module
    for whp_module in "$@"; do
        whp_git_submodule_prepare "$SOURCE_DIR" "$whp_module" "${GIT:-git}" || return 1
    done
}

whp_prepare_sources()
{
    local openbios_mode="${BUILD_OPENBIOS:-auto}"
    local bootstrap_mode="${BOOTSTRAP_POWERPC_TOOLCHAIN:-auto}"
    local seabios_mode="${BUILD_SEABIOS:-auto}"
    local i386_bootstrap_mode="${BOOTSTRAP_I386_TOOLCHAIN:-auto}"
    local i386_gnu_bootstrap="${BOOTSTRAP_I386_GNU_TOOLCHAIN:-0}"
    local win9x_bootstrap_mode="${BOOTSTRAP_WIN9X_TOOLCHAIN:-0}"
    local powerpcle_bootstrap_mode="${BOOTSTRAP_POWERPCLE_TOOLCHAIN:-0}"
    local powerpc_toolchain_compiler="${POWERPC_TOOLCHAIN_COMPILER:-gcc}"
    local llvm_submodule_path="${POWERPC_LLVM_SUBMODULE_PATH:-toolchains/llvm-project}"
    local i386_llvm_submodule_path="${I386_LLVM_SUBMODULE_PATH:-toolchains/llvm-project}"
    local openbios_auto=0
    local seabios_auto=0
    local seabios_provider="${SEABIOS_PROVIDER:-auto}"
    local seabios_prebuilt=0
    local seabios_old_mode=disabled
    local seabios_new_mode=disabled
    local seabios_archive=
    local seabios_source_override=0
    local seabios_config="$BUILD_DIR/.whp-seabios-meson.env"
    local seabios_marker="$BUILD_DIR/.whp-seabios-prebuilt"
    if [[ -f "$seabios_config" ]]; then
        seabios_old_mode=source
        [[ ! -f "$seabios_marker" ]] || seabios_old_mode=github
    fi
    local source_prepare_failed=0

    case "$openbios_mode" in
        auto)
            openbios_auto=1
            case ",${QEMU_TARGET_LIST:-}," in
                *,ppc-softmmu,*|*,ppc64-softmmu,*) BUILD_OPENBIOS=1 ;;
                *) BUILD_OPENBIOS=0 ;;
            esac
            ;;
        0|1) BUILD_OPENBIOS="$openbios_mode" ;;
        *)
            printf 'error: BUILD_OPENBIOS must be auto, 0, or 1\n' >&2
            return 1
            ;;
    esac

    case "$seabios_mode" in
        auto)
            seabios_auto=1
            # SeaBIOS is one legacy PC firmware for both 32-bit and 64-bit
            # x86 system targets. The original 8086/8088 x86-softmmu target
            # cannot execute SeaBIOS's 80386-era POST code.
            case ",${QEMU_TARGET_LIST:-}," in
                *,i386-softmmu,*|*,x86_64-softmmu,*) BUILD_SEABIOS=1 ;;
                *) BUILD_SEABIOS=0 ;;
            esac
            ;;
        0|1) BUILD_SEABIOS="$seabios_mode" ;;
        *)
            printf 'error: BUILD_SEABIOS must be auto, 0, or 1\n' >&2
            return 1
            ;;
    esac

    if [[ "$i386_gnu_bootstrap" == 1 && "$BUILD_SEABIOS" != 1 ]]; then
        printf '%s\n' 'error: GNU SeaBIOS bootstrap requires BUILD_SEABIOS=1 or an enabled i386/x86_64 system target' >&2
        return 1
    fi
    if [[ "$BUILD_SEABIOS" == 1 ]]; then
        case "$i386_gnu_bootstrap" in
            0|1) ;;
            *) printf 'error: BOOTSTRAP_I386_GNU_TOOLCHAIN must be 0 or 1\n' >&2; return 1 ;;
        esac
        if [[ "$i386_gnu_bootstrap" == 1 ]]; then
            case "${I386_GNU_TOOLCHAIN_TARGET:-i386-none-elf}" in
                i[3456]86-none-elf) ;;
                *) printf 'error: invalid i386 GNU firmware target\n' >&2; return 1 ;;
            esac
            if [[ "$i386_bootstrap_mode" == 1 || -n "${SEABIOS_CROSS_COMPILE:-}" ]]; then
                printf 'error: choose only one SeaBIOS toolchain\n' >&2; return 1
            fi
        fi
        case "${BIOS_DEBUG_INFO:-0}" in
            0|1) ;;
            *) printf 'error: BIOS_DEBUG_INFO must be 0 or 1\n' >&2; return 1 ;;
        esac
    fi

    # An explicit firmware tool choice must not silently fall back to
    # the shipped ROM when preparing a selected SeaBIOS build fails.
    if [[ "$BUILD_SEABIOS" == 1 &&
          ( "${BIOS_IRQ_ASM:-gas}" != gas || "${BIOS_DEBUG_INFO:-0}" != 0 ||
            "${SEABIOS_LINKER:-toolchain}" != toolchain ||
            "$i386_bootstrap_mode" == 1 || "$i386_gnu_bootstrap" == 1 || -n "${SEABIOS_CROSS_COMPILE:-}" ) ]]; then
        seabios_auto=0
    fi

    case "$seabios_provider" in
        auto|github|source) ;;
        *) printf 'error: SEABIOS_PROVIDER must be auto, github, or source\n' >&2; return 1 ;;
    esac
    if [[ "$BUILD_SEABIOS" == 1 ]]; then
        if [[ "${BUILD_SEABIOS_GRUB:-0}" == 1 ||
              "${BUILD_SEABIOS_HYBRID_ISO:-0}" == 1 ||
              "${BIOS_IRQ_ASM:-gas}" != gas ||
              "${BIOS_DEBUG_INFO:-0}" != 0 ||
              "${SEABIOS_LINKER:-toolchain}" != toolchain ||
              "$i386_bootstrap_mode" == 1 || "$i386_gnu_bootstrap" == 1 ||
              -n "${SEABIOS_CROSS_COMPILE:-}${SEABIOS_DIR:-}${SEABIOS_HOSTCC:-}" ||
              -n "${SEABIOS_CLANG_SIZE_OPT:-}${SEABIOS_CLANG_INLINE_PROFILE:-}${SEABIOS_CLANG_ELF_SPLIT:-}${SEABIOS_CLANG_PADDING_PROFILE:-}" ||
              "${WHP_SEABIOS_FORCE_REBUILD:-0}" != 0 ||
              "${SEABIOS_LAYOUT_PACK:-0}" != 0 ||
              "${I386_TOOLCHAIN_FORCE_REBUILD:-0}" != 0 ||
              "${WHP_CT1741_FORCE_REBUILD:-0}" != 0 ||
              -n "${SEABIOS_LINKER_PATH:-}" ]]; then
            seabios_source_override=1
        fi
        if [[ "$seabios_provider" == github && "$seabios_source_override" == 1 ]]; then
            printf 'error: GitHub SeaBIOS provider conflicts with local firmware build options\n' >&2
            return 1
        fi
        if [[ "$seabios_provider" == source || "$seabios_provider" == github ]]; then
            seabios_auto=0
        fi
        if [[ "$seabios_provider" != source && "$seabios_source_override" == 0 ]]; then
            if seabios_archive="$( "${PYTHON:-python3}" "$SOURCE_DIR/scripts/whp-build/seabios-release.py" \
                    fetch "$BUILD_DIR/firmware-cache" "${QEMU_DOWNLOAD_DEPENDENCIES:-1}" )"; then
                seabios_prebuilt=1
                printf 'SeaBIOS: using verified GitHub ROM bundle %s\n' "$seabios_archive"
            elif [[ "$seabios_provider" == github ]]; then
                printf 'error: required GitHub SeaBIOS bundle is unavailable\n' >&2
                return 1
            else
                printf 'SeaBIOS: GitHub bundle unavailable; trying the local source path\n' >&2
            fi
        fi
    fi

    case "$win9x_bootstrap_mode" in
        0|1) BOOTSTRAP_WIN9X_TOOLCHAIN="$win9x_bootstrap_mode" ;;
        *)
            printf 'error: BOOTSTRAP_WIN9X_TOOLCHAIN must be 0 or 1\n' >&2
            return 1
            ;;
    esac

    case "$powerpcle_bootstrap_mode" in
        0|1) ;;
        *) printf 'error: BOOTSTRAP_POWERPCLE_TOOLCHAIN must be 0 or 1\n' >&2; return 1 ;;
    esac

    if [[ "$BUILD_OPENBIOS" == 1 ]]; then
        case "$powerpc_toolchain_compiler" in
            clang|gcc) ;;
            *)
                if [[ "$openbios_auto" == 1 ]]; then
                    printf 'OpenBIOS auto: unsupported compiler lane %s; continuing without WHP firmware build\n' \
                        "$powerpc_toolchain_compiler" >&2
                    BUILD_OPENBIOS=0
                else
                    printf 'error: POWERPC_TOOLCHAIN_COMPILER must be clang or gcc\n' >&2
                    return 1
                fi
                ;;
        esac
    fi

    if [[ "$BUILD_OPENBIOS" == 1 ]]; then
        case "$bootstrap_mode" in
            auto)
                if [[ -n "${OPENBIOS_CROSS_COMPILE:-}" ]]; then
                    BOOTSTRAP_POWERPC_TOOLCHAIN=0
                else
                    BOOTSTRAP_POWERPC_TOOLCHAIN=1
                fi
                ;;
            0|1) BOOTSTRAP_POWERPC_TOOLCHAIN="$bootstrap_mode" ;;
            *)
                printf 'error: BOOTSTRAP_POWERPC_TOOLCHAIN must be auto, 0, or 1\n' >&2
                return 1
                ;;
        esac
    else
        BOOTSTRAP_POWERPC_TOOLCHAIN=0
    fi

    if [[ "$BUILD_SEABIOS" == 1 ]]; then
        case "$i386_bootstrap_mode" in
            auto) BOOTSTRAP_I386_TOOLCHAIN=0 ;;
            0|1) BOOTSTRAP_I386_TOOLCHAIN="$i386_bootstrap_mode" ;;
            *)
                printf 'error: BOOTSTRAP_I386_TOOLCHAIN must be auto, 0, or 1\n' >&2
                return 1
                ;;
        esac
    else
        BOOTSTRAP_I386_TOOLCHAIN=0
    fi

    if [[ "$BUILD_OPENBIOS" == 1 && -z "${MAKE_CMD:-}" ]]; then
        if [[ "$openbios_auto" == 1 ]]; then
            printf '%s\n' 'OpenBIOS auto: GNU Make is unavailable; continuing with the core QEMU build.' >&2
            BUILD_OPENBIOS=0
            BOOTSTRAP_POWERPC_TOOLCHAIN=0
        else
            printf '%s\n' \
                'error: OpenBIOS was explicitly requested but GNU Make is unavailable.' \
                'Install GNU Make (often gmake on BSD hosts) or set MAKE_CMD explicitly.' >&2
            return 1
        fi
    fi

    if [[ "$BUILD_SEABIOS" == 1 && "$seabios_prebuilt" == 0 && -z "${MAKE_CMD:-}" ]]; then
        if [[ "$seabios_auto" == 1 ]]; then
            printf '%s\n' 'SeaBIOS auto: GNU Make is unavailable; continuing with the core QEMU build.' >&2
            BUILD_SEABIOS=0
            BOOTSTRAP_I386_TOOLCHAIN=0
        else
            printf '%s\n' \
                'error: SeaBIOS was explicitly requested but GNU Make is unavailable.' \
                'Install GNU Make (often gmake on BSD hosts) or set MAKE_CMD explicitly.' >&2
            return 1
        fi
    fi

    if [[ "$BUILD_OPENBIOS" == 1 && -e "$SOURCE_DIR/.git" ]]; then
        if ! "${GIT:-git}" --version >/dev/null 2>&1; then
            if [[ "$openbios_auto" == 1 ]]; then
                printf '%s\n' 'OpenBIOS auto: git is unavailable; continuing without WHP firmware build.' >&2
                BUILD_OPENBIOS=0
                BOOTSTRAP_POWERPC_TOOLCHAIN=0
            else
                printf 'error: git is required to prepare OpenBIOS/toolchain sources\n' >&2
                return 1
            fi
        else
            powerpc_source_submodules=(roms/openbios)
            if [[ "$powerpc_toolchain_compiler" == clang ]]; then
                powerpc_source_submodules+=("$llvm_submodule_path")
            elif [[ "${POWERPC_TOOLCHAIN_SOURCE_MODE:-fork}" == fork &&
                    "$BOOTSTRAP_POWERPC_TOOLCHAIN" == 1 &&
                    -z "${OPENBIOS_CROSS_COMPILE:-}" ]]; then
                powerpc_source_submodules+=(toolchains/binutils-gdb toolchains/gcc)
            fi
            source_prepare_failed=0
            if ! "${GIT:-git}" -C "$SOURCE_DIR" submodule sync -- "${powerpc_source_submodules[@]}" ||
               ! whp_prepare_submodules "${powerpc_source_submodules[@]}"; then
                source_prepare_failed=1
            fi
            if [[ "$source_prepare_failed" == 1 ]]; then
                if [[ "$openbios_auto" == 1 ]]; then
                    printf '%s\n' 'OpenBIOS auto: firmware/toolchain sources could not be prepared; continuing with core QEMU.' >&2
                    BUILD_OPENBIOS=0
                    BOOTSTRAP_POWERPC_TOOLCHAIN=0
                else
                    printf 'error: failed to prepare OpenBIOS/toolchain submodules\n' >&2
                    return 1
                fi
            fi
        fi
    fi

    if [[ "$BUILD_SEABIOS" == 1 && "$seabios_prebuilt" == 0 && -e "$SOURCE_DIR/.git" ]]; then
        if ! "${GIT:-git}" --version >/dev/null 2>&1; then
            if [[ "$seabios_auto" == 1 ]]; then
                printf '%s\n' 'SeaBIOS auto: git is unavailable; continuing without WHP firmware build.' >&2
                BUILD_SEABIOS=0
                BOOTSTRAP_I386_TOOLCHAIN=0
            else
                printf 'error: git is required to prepare SeaBIOS/toolchain sources\n' >&2
                return 1
            fi
        else
            i386_source_submodules=(roms/seabios)
            if [[ "$BOOTSTRAP_I386_TOOLCHAIN" == 1 ]]; then
                i386_source_submodules+=("$i386_llvm_submodule_path")
            elif [[ "$i386_gnu_bootstrap" == 1 ]]; then
                i386_source_submodules+=(toolchains/binutils-gdb toolchains/gcc)
            fi
            source_prepare_failed=0
            if ! "${GIT:-git}" -C "$SOURCE_DIR" submodule sync -- "${i386_source_submodules[@]}" ||
               ! whp_prepare_submodules "${i386_source_submodules[@]}"; then
                source_prepare_failed=1
            fi
            if [[ "$source_prepare_failed" == 1 ]]; then
                if [[ "$seabios_auto" == 1 ]]; then
                    printf '%s\n' 'SeaBIOS auto: firmware/toolchain sources could not be prepared; continuing with core QEMU.' >&2
                    BUILD_SEABIOS=0
                    BOOTSTRAP_I386_TOOLCHAIN=0
                else
                    printf 'error: failed to prepare SeaBIOS/toolchain submodules\n' >&2
                    return 1
                fi
            fi
        fi
    fi

    if [[ "$BOOTSTRAP_WIN9X_TOOLCHAIN" == 1 && -e "$SOURCE_DIR/.git" ]]; then
        if ! "${GIT:-git}" --version >/dev/null 2>&1; then
            printf 'error: git is required to prepare Windows 9x cross-tools\n' >&2
            return 1
        fi
        if ! "${GIT:-git}" -C "$SOURCE_DIR" submodule sync -- "$i386_llvm_submodule_path" ||
           ! whp_prepare_submodules "$i386_llvm_submodule_path"; then
            printf 'error: failed to prepare LLVM for Windows 9x cross-tools\n' >&2
            return 1
        fi
    fi

    mkdir -p "$BUILD_DIR"

    if [[ "$BOOTSTRAP_WIN9X_TOOLCHAIN" == 1 ]]; then
        I386_LLVM_SUBMODULE_PATH="$i386_llvm_submodule_path" \
        I386_TOOLCHAIN_DIR="${I386_TOOLCHAIN_DIR:-$BUILD_DIR/firmware-tools/i386-none-elf}" \
        I386_TOOLCHAIN_WORK_DIR="${I386_TOOLCHAIN_WORK_DIR:-$BUILD_DIR/toolchain-work/i386-none-elf-clang}" \
        WIN9X_TOOLCHAIN_DIR="${WIN9X_TOOLCHAIN_DIR:-$BUILD_DIR/cross-tools/i386-pc-win9x}" \
        JOBS="$JOBS" \
            "$WHP_BUILD_BASH" --noprofile --norc \
                "$SOURCE_DIR/scripts/bootstrap-win9x-clang.sh"
    fi

    if [[ "$powerpcle_bootstrap_mode" == 1 ]]; then
        # Separate prefix and target identity: never feed LE tools into OpenBIOS.
        local powerpcle_dir="${POWERPCLE_TOOLCHAIN_DIR:-$(dirname "${POWERPC_TOOLCHAIN_DIR:-$BUILD_DIR/firmware-tools/powerpc-none-elf}")/powerpcle-none-elf}"
        if [[ "$powerpcle_dir" == "${POWERPC_TOOLCHAIN_DIR:-$BUILD_DIR/firmware-tools/powerpc-none-elf}" ]]; then
            printf 'error: little-endian toolchain must have a distinct prefix\n' >&2
            return 1
        fi
        if [[ -e "$SOURCE_DIR/.git" ]]; then
            "${GIT:-git}" -C "$SOURCE_DIR" submodule sync -- toolchains/binutils-gdb toolchains/gcc &&
                whp_prepare_submodules toolchains/binutils-gdb toolchains/gcc || return 1
        fi
        POWERPC_TOOLCHAIN_COMPILER=gcc \
        POWERPC_TOOLCHAIN_SOURCE_MODE=fork \
        POWERPC_TOOLCHAIN_TARGET=powerpcle-none-elf \
        POWERPC_TOOLCHAIN_DIR="$powerpcle_dir" \
        POWERPC_TOOLCHAIN_FORCE_REBUILD="${POWERPCLE_TOOLCHAIN_FORCE_REBUILD:-0}" \
        CC_FOR_BUILD="$CC_FOR_BUILD" CXX_FOR_BUILD="$CXX_FOR_BUILD" \
        MAKE_CMD="$MAKE_CMD" JOBS="$JOBS" \
            "$WHP_BUILD_BASH" --noprofile --norc \
                "$SOURCE_DIR/scripts/bootstrap-powerpc-toolchain-host.sh" || return 1
    fi

    MACOS_COMPILER_MANIFEST=disabled
    MACOS_COMPILER_MANIFEST_SIGNATURE=disabled
    if [[ "$HOST_OS" == Darwin && "$MACOS_VERIFY_TOOLCHAIN" == 1 ]]; then
        MACOS_COMPILER_MANIFEST="$BUILD_DIR/.whp-macos-toolchain"
        MACOS_COMPILER_MANIFEST="$MACOS_COMPILER_MANIFEST" \
        MACOS_COMPILER_PROBE_DIR="$BUILD_DIR/.whp-macos-toolchain.d" \
            "$WHP_BUILD_BASH" --noprofile --norc \
                "$SOURCE_DIR/scripts/verify-macos-toolchain.sh"
        MACOS_COMPILER_MANIFEST_SIGNATURE="$(cksum "$MACOS_COMPILER_MANIFEST" | awk '{print $1 ":" $2}')"
    fi

    MACOS_LTO_MANIFEST=disabled
    MACOS_LTO_MANIFEST_SIGNATURE=disabled
    if [[ "$HOST_OS" == Darwin && "$QEMU_HOST_LTO" == 1 ]]; then
        MACOS_LTO_MANIFEST="$BUILD_DIR/.whp-macos-lto"
        MACOS_LTO_MANIFEST="$MACOS_LTO_MANIFEST" \
        MACOS_LTO_PROBE_DIR="$BUILD_DIR/.whp-macos-lto.d" \
            "$WHP_BUILD_BASH" --noprofile --norc \
                "$SOURCE_DIR/scripts/verify-macos-lto.sh"
        MACOS_LTO_MANIFEST_SIGNATURE="$(cksum "$MACOS_LTO_MANIFEST" | awk '{print $1 ":" $2}')"
    fi

    OPENBIOS_CONFIG_FILE="$BUILD_DIR/.whp-openbios-meson.env"
    if [[ "$BUILD_OPENBIOS" == 1 ]]; then
        if ! BUILD_DIR="$BUILD_DIR" \
        OPENBIOS_DIR="${OPENBIOS_DIR:-$SOURCE_DIR/roms/openbios}" \
        OPENBIOS_TOOLS_DIR="${OPENBIOS_TOOLS_DIR:-$BUILD_DIR/firmware-tools}" \
        OPENBIOS_CROSS_COMPILE="${OPENBIOS_CROSS_COMPILE:-}" \
        OPENBIOS_FORCE_RECONFIGURE="${OPENBIOS_FORCE_RECONFIGURE:-0}" \
        BOOTSTRAP_POWERPC_TOOLCHAIN="$BOOTSTRAP_POWERPC_TOOLCHAIN" \
        POWERPC_TOOLCHAIN_FORCE_REBUILD="${POWERPC_TOOLCHAIN_FORCE_REBUILD:-0}" \
        POWERPC_TOOLCHAIN_SOURCE_MODE="${POWERPC_TOOLCHAIN_SOURCE_MODE:-fork}" \
        POWERPC_TOOLCHAIN_COMPILER="$powerpc_toolchain_compiler" \
        POWERPC_TOOLCHAIN_TARGET="${POWERPC_TOOLCHAIN_TARGET:-}" \
        POWERPC_LLVM_SUBMODULE_PATH="$llvm_submodule_path" \
        POWERPC_TOOLCHAIN_DIR="$POWERPC_TOOLCHAIN_DIR" \
        CC_FOR_BUILD="$CC_FOR_BUILD" \
        CXX_FOR_BUILD="$CXX_FOR_BUILD" \
        STRIP_FOR_BUILD="$STRIP_FOR_BUILD" \
        PKG_CONFIG_FOR_BUILD="$PKG_CONFIG_FOR_BUILD" \
        MAKE_CMD="$MAKE_CMD" JOBS="$JOBS" \
            "$WHP_BUILD_BASH" --noprofile --norc "$SOURCE_DIR/scripts/whp-build/configure-openbios.bash"; then
            if [[ "$openbios_auto" == 1 ]]; then
                printf '%s\n' 'OpenBIOS auto: firmware preparation failed; continuing with the core QEMU build.' >&2
                BUILD_OPENBIOS=0
                BOOTSTRAP_POWERPC_TOOLCHAIN=0
                rm -f "$OPENBIOS_CONFIG_FILE"
            else
                printf 'error: explicitly requested OpenBIOS preparation failed\n' >&2
                return 1
            fi
        fi
    else
        rm -f "$OPENBIOS_CONFIG_FILE"
    fi

    SEABIOS_CONFIG_FILE="$BUILD_DIR/.whp-seabios-meson.env"
    if [[ "$BUILD_SEABIOS" == 1 && "$seabios_prebuilt" == 1 ]]; then
        local seabios_tmp
        seabios_tmp="$(mktemp "$SEABIOS_CONFIG_FILE.new.XXXXXX")" || return 1
        printf 'SEABIOS_PREBUILT_ARCHIVE=%q\n' "$seabios_archive" > "$seabios_tmp" || return 1
        if ! cmp -s "$seabios_tmp" "$SEABIOS_CONFIG_FILE"; then
            mv -f "$seabios_tmp" "$SEABIOS_CONFIG_FILE" || return 1
        else
            rm -f "$seabios_tmp"
        fi
        : > "$seabios_marker"
    elif [[ "$BUILD_SEABIOS" == 1 ]]; then
        rm -f "$seabios_marker"
        if ! SOURCE_DIR="$SOURCE_DIR" BUILD_DIR="$BUILD_DIR" \
        SEABIOS_DIR="${SEABIOS_DIR:-$SOURCE_DIR/roms/seabios}" \
        SEABIOS_CROSS_COMPILE="${SEABIOS_CROSS_COMPILE:-}" \
        BOOTSTRAP_I386_TOOLCHAIN="$BOOTSTRAP_I386_TOOLCHAIN" \
        BOOTSTRAP_I386_GNU_TOOLCHAIN="$i386_gnu_bootstrap" \
        I386_TOOLCHAIN_DIR="${I386_TOOLCHAIN_DIR:-$BUILD_DIR/firmware-tools/i386-none-elf}" \
        I386_TOOLCHAIN_FORCE_REBUILD="${I386_TOOLCHAIN_FORCE_REBUILD:-0}" \
        I386_LLVM_SUBMODULE_PATH="$i386_llvm_submodule_path" \
        BIOS_DEBUG_INFO="${BIOS_DEBUG_INFO:-0}" \
        MAKE_CMD="$MAKE_CMD" JOBS="$JOBS" \
            "$WHP_BUILD_BASH" --noprofile --norc "$SOURCE_DIR/scripts/whp-build/configure-seabios.bash"; then
            if [[ "$seabios_auto" == 1 ]]; then
                printf '%s\n' 'SeaBIOS auto: firmware preparation failed; continuing with the core QEMU build.' >&2
                BUILD_SEABIOS=0
                BOOTSTRAP_I386_TOOLCHAIN=0
                rm -f "$SEABIOS_CONFIG_FILE"
            else
                printf 'error: explicitly requested SeaBIOS build or firmware tool selection failed\n' >&2
                return 1
            fi
        fi
    else
        rm -f "$SEABIOS_CONFIG_FILE" "$seabios_marker"
    fi
    if [[ -f "$SEABIOS_CONFIG_FILE" ]]; then
        seabios_new_mode=source
        [[ ! -f "$seabios_marker" ]] || seabios_new_mode=github
    fi
    if [[ "$seabios_new_mode" != "$seabios_old_mode" ]]; then
        rm -f "$BUILD_DIR/.whp-config"
    fi

    export BUILD_OPENBIOS BOOTSTRAP_POWERPC_TOOLCHAIN
    export BUILD_SEABIOS BOOTSTRAP_I386_TOOLCHAIN
    export BOOTSTRAP_WIN9X_TOOLCHAIN
}
