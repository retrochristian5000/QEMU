#!/usr/bin/env bash
set -euo pipefail

: "${SOURCE_DIR:?SOURCE_DIR is required}"
: "${BUILD_DIR:?BUILD_DIR is required}"
: "${MAKE_CMD:?GNU Make is required for SeaBIOS}"

SEABIOS_DIR="${SEABIOS_DIR:-$SOURCE_DIR/roms/seabios}"
SEABIOS_CONFIG_FILE="$BUILD_DIR/.whp-seabios-meson.env"
SEABIOS_HOSTCC="${SEABIOS_HOSTCC:-${CC_FOR_BUILD:-cc}}"
SEABIOS_BUILD_ROOT="${SEABIOS_BUILD_ROOT:-$BUILD_DIR/firmware-build/seabios}"
I386_TOOLCHAIN_DIR="${I386_TOOLCHAIN_DIR:-$BUILD_DIR/firmware-tools/i386-none-elf}"
BOOTSTRAP_I386_TOOLCHAIN="${BOOTSTRAP_I386_TOOLCHAIN:-auto}"
BOOTSTRAP_I386_GNU_TOOLCHAIN="${BOOTSTRAP_I386_GNU_TOOLCHAIN:-0}"
I386_GNU_TOOLCHAIN_TARGET="${I386_GNU_TOOLCHAIN_TARGET:-i386-none-elf}"
I386_GNU_TOOLCHAIN_DIR="${I386_GNU_TOOLCHAIN_DIR:-$BUILD_DIR/firmware-tools/gnu-$I386_GNU_TOOLCHAIN_TARGET}"
case "$BOOTSTRAP_I386_GNU_TOOLCHAIN" in
    0|1) ;;
    *) printf 'error: BOOTSTRAP_I386_GNU_TOOLCHAIN must be 0 or 1\n' >&2; exit 1 ;;
esac
if [[ "$BOOTSTRAP_I386_GNU_TOOLCHAIN" == 1 ]]; then
    case "$I386_GNU_TOOLCHAIN_TARGET" in
        i[3456]86-none-elf) ;;
        *) printf 'error: invalid i386 GNU firmware target: %s\n' "$I386_GNU_TOOLCHAIN_TARGET" >&2; exit 1 ;;
    esac
    if [[ "$BOOTSTRAP_I386_TOOLCHAIN" == 1 || -n "${SEABIOS_CROSS_COMPILE:-}" ]]; then
        printf 'error: choose only one SeaBIOS toolchain (GNU bootstrap, LLVM bootstrap or external prefix)\n' >&2
        exit 1
    fi
fi
I386_TOOLCHAIN_FORCE_REBUILD="${I386_TOOLCHAIN_FORCE_REBUILD:-0}"
I386_LLVM_SUBMODULE_PATH="${I386_LLVM_SUBMODULE_PATH:-toolchains/llvm-project}"
BIOS_IRQ_ASM="${BIOS_IRQ_ASM:-gas}"
BIOS_DEBUG_INFO="${BIOS_DEBUG_INFO:-0}"
case "$BIOS_DEBUG_INFO" in
    0|1) ;;
    *) printf 'error: BIOS_DEBUG_INFO must be 0 or 1\n' >&2; exit 1 ;;
esac
SEABIOS_LINKER="${SEABIOS_LINKER:-toolchain}"
NASM="${NASM:-nasm}"
NASMFLAGS="${NASMFLAGS:-}"
case "$BIOS_IRQ_ASM" in
    gas) ;;
    nasm)
        NASM="$(command -v "$NASM")" && [[ -x "$NASM" ]] || {
            printf '%s\n' 'error: NASM selected for SeaBIOS but not executable; install NASM or select gas.' >&2
            exit 1
        }
        ;;
    *) printf 'error: BIOS_IRQ_ASM must be gas or nasm\n' >&2; exit 1 ;;
esac
case "$SEABIOS_LINKER" in
    toolchain|lld|gnu) ;;
    *) printf 'error: SEABIOS_LINKER must be toolchain, lld, or gnu\n' >&2; exit 1 ;;
esac

if [[ ! -f "$SEABIOS_DIR/Makefile" ]]; then
    printf 'error: SeaBIOS source is not initialized: %s\n' "$SEABIOS_DIR" >&2
    exit 1
fi

case "$SEABIOS_BUILD_ROOT/" in
    "$SEABIOS_DIR/"*)
        printf 'error: SeaBIOS build root must remain outside the submodule: %s\n' \
            "$SEABIOS_BUILD_ROOT" >&2
        exit 1
        ;;
esac

case "$BOOTSTRAP_I386_TOOLCHAIN" in
    auto)
        BOOTSTRAP_I386_TOOLCHAIN=0
        ;;
    0|1) ;;
    *) printf 'error: BOOTSTRAP_I386_TOOLCHAIN must be auto, 0, or 1\n' >&2; exit 1 ;;
esac

bootstrap_i386_toolchain()
{
    local force_rebuild="$1"

    I386_TOOLCHAIN_DIR="$I386_TOOLCHAIN_DIR" \
    I386_TOOLCHAIN_WORK_DIR="${I386_TOOLCHAIN_WORK_DIR:-$BUILD_DIR/firmware-tools/toolchain-work/i386-none-elf}" \
    I386_TOOLCHAIN_FORCE_REBUILD="$force_rebuild" \
    I386_LLVM_SUBMODULE_PATH="$I386_LLVM_SUBMODULE_PATH" \
    JOBS="${JOBS:-}" \
        bash "$SOURCE_DIR/scripts/bootstrap-i386-clang.sh"
}

if [[ "$BOOTSTRAP_I386_GNU_TOOLCHAIN" == 1 ]]; then
    I386_GNU_TOOLCHAIN_TARGET="$I386_GNU_TOOLCHAIN_TARGET" \
    I386_GNU_TOOLCHAIN_DIR="$I386_GNU_TOOLCHAIN_DIR" \
    I386_TOOLCHAIN_FORCE_REBUILD="$I386_TOOLCHAIN_FORCE_REBUILD" \
    JOBS="${JOBS:-1}" \
        bash "$SOURCE_DIR/scripts/bootstrap-i386-gnu.sh"
    SEABIOS_CROSS_COMPILE="$(bash "$SOURCE_DIR/scripts/whp-build/find-seabios-gnu.bash" \
        "$I386_GNU_TOOLCHAIN_DIR/bin/$I386_GNU_TOOLCHAIN_TARGET-")"
elif [[ "$BOOTSTRAP_I386_TOOLCHAIN" == 1 ]]; then
    bootstrap_i386_toolchain "$I386_TOOLCHAIN_FORCE_REBUILD"

    # A matching marker plus a plain compile cannot detect a mixed LLVM cache
    # whose frontend knows the modern non-leaf frame-pointer mode while its
    # verifier does not. Exercise the exact producer path before SeaBIOS uses
    # the compiler; a failure forces the bootstrap's existing clean rebuild.
    i386_clang="$I386_TOOLCHAIN_DIR/llvm/bin/clang"
    if ! printf 'int whp_i386_frame_pointer(void) { return 0; }\n' |
         "$i386_clang" --target=i386-none-elf -m32 -march=i386 \
             -fno-omit-frame-pointer -momit-leaf-frame-pointer \
             -ffreestanding -x c -c - -o /dev/null >/dev/null 2>&1; then
        printf '%s\n' \
            'i386 LLVM cache failed the frame-pointer verifier probe; rebuilding.' >&2
        bootstrap_i386_toolchain 1
    fi

    SEABIOS_CROSS_COMPILE="$I386_TOOLCHAIN_DIR/bin/i386-none-elf-"
elif [[ -z "${SEABIOS_CROSS_COMPILE:-}" ]]; then
    SEABIOS_CROSS_COMPILE="$(bash "$SOURCE_DIR/scripts/whp-build/find-seabios-gnu.bash")"
fi
printf 'SeaBIOS firmware toolchain: %s\n' "$SEABIOS_CROSS_COMPILE" >&2

: "${SEABIOS_CROSS_COMPILE:?SeaBIOS needs a GNU ELF suite or explicit LLVM bootstrap}"
for tool in gcc cpp as ld objcopy objdump strip; do
    tool_path="$(command -v "${SEABIOS_CROSS_COMPILE}${tool}")" && [[ -x "$tool_path" ]] || {
        printf 'error: SeaBIOS cross tool is missing: %s%s\n' "$SEABIOS_CROSS_COMPILE" "$tool" >&2
        exit 1
    }
done

# Select the actual ELF linker after the cross-toolchain is available.
# An explicit provider is never silently replaced by the host linker.
if [[ "$SEABIOS_LINKER" == toolchain ]]; then
    SEABIOS_LINKER_PATH=
else
    SEABIOS_LINKER_PATH="$(bash "$SOURCE_DIR/scripts/whp-build/seabios-linker.bash" \
        "$SEABIOS_LINKER" "$SEABIOS_CROSS_COMPILE" "${SEABIOS_LINKER_PATH:-}")"
fi

mkdir -p "$BUILD_DIR"
umask 077
tmp="$(mktemp "$SEABIOS_CONFIG_FILE.new.XXXXXX")"
trap 'rm -f "$tmp"' EXIT
{
    printf 'SEABIOS_DIR=%q\n' "$SEABIOS_DIR"
    printf 'SEABIOS_BUILD_ROOT=%q\n' "$SEABIOS_BUILD_ROOT"
    printf 'SEABIOS_CROSS_COMPILE=%q\n' "$SEABIOS_CROSS_COMPILE"
    printf 'SEABIOS_MANAGED_GNU=%q\n' "$BOOTSTRAP_I386_GNU_TOOLCHAIN"
    printf 'SEABIOS_HOSTCC=%q\n' "$SEABIOS_HOSTCC"
    printf 'BIOS_IRQ_ASM=%q\n' "$BIOS_IRQ_ASM"
    printf 'BIOS_DEBUG_INFO=%q\n' "$BIOS_DEBUG_INFO"
    printf 'NASM=%q\n' "$NASM"
    printf 'NASMFLAGS=%q\n' "$NASMFLAGS"
    printf 'SEABIOS_LINKER=%q\n' "$SEABIOS_LINKER"
    printf 'SEABIOS_LINKER_PATH=%q\n' "$SEABIOS_LINKER_PATH"
    printf 'MAKE_CMD=%q\n' "$MAKE_CMD"
} > "$tmp"
if [[ -f "$SEABIOS_CONFIG_FILE" ]] && cmp -s "$tmp" "$SEABIOS_CONFIG_FILE"; then
    rm -f "$tmp"
else
    mv "$tmp" "$SEABIOS_CONFIG_FILE"
fi
