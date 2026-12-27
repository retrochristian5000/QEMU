#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
SOURCE_DIR="$(cd -- "$SCRIPT_DIR/.." && pwd)"
source "$SOURCE_DIR/scripts/whp-build/gnu-make.bash"
OPENBIOS_DIR="${OPENBIOS_DIR:-$SOURCE_DIR/roms/openbios}"
OPENBIOS_PPC_PROFILE="${OPENBIOS_PPC_PROFILE:-pan}"
OPENBIOS_PPC_TUNE="${OPENBIOS_PPC_TUNE:-generic}"
case "$OPENBIOS_PPC_TUNE" in
    generic) tune_suffix="" ;;
    604|750|7400|7450|970) tune_suffix="-tuned-$OPENBIOS_PPC_TUNE" ;;
    *)
        printf 'error: unknown OpenBIOS PPC tune: %s\n' "$OPENBIOS_PPC_TUNE" >&2
        exit 1
        ;;
esac
case "$OPENBIOS_PPC_PROFILE" in
    pan)
        profile_suffix=""
        OPENBIOS_OUTPUT="${OPENBIOS_OUTPUT:-$SOURCE_DIR/build/pc-bios/openbios-ppc$tune_suffix}"
        ;;
    ppc32-be)
        profile_suffix="-ppc32-be"
        OPENBIOS_OUTPUT="${OPENBIOS_OUTPUT:-$SOURCE_DIR/build/pc-bios/openbios-ppc32-be$tune_suffix}"
        ;;
    *)
        printf 'error: unknown OpenBIOS PPC profile: %s\n' "$OPENBIOS_PPC_PROFILE" >&2
        exit 1
        ;;
esac
OPENBIOS_BUILD_DIR="${OPENBIOS_BUILD_DIR:-$SOURCE_DIR/build/openbios$profile_suffix$tune_suffix}"
OPENBIOS_TOOLS_DIR="${OPENBIOS_TOOLS_DIR:-$SOURCE_DIR/build/firmware-tools}"
OPENBIOS_CROSS_COMPILE="${OPENBIOS_CROSS_COMPILE:-}"
OPENBIOS_HOSTCC="${OPENBIOS_HOSTCC:-${CC_FOR_BUILD:-cc}}"
OPENBIOS_HOSTCXX="${OPENBIOS_HOSTCXX:-${CXX_FOR_BUILD:-c++}}"
OPENBIOS_HOSTSTRIP="${OPENBIOS_HOSTSTRIP:-${STRIP_FOR_BUILD:-strip}}"
OPENBIOS_READELF="${OPENBIOS_READELF:-}"
OPENBIOS_TOKE="${OPENBIOS_TOKE:-}"
OPENBIOS_FORCE_RECONFIGURE="${OPENBIOS_FORCE_RECONFIGURE:-0}"
BOOTSTRAP_POWERPC_TOOLCHAIN="${BOOTSTRAP_POWERPC_TOOLCHAIN:-1}"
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
POWERPC_TOOLCHAIN_DIR="${POWERPC_TOOLCHAIN_DIR:-$OPENBIOS_TOOLS_DIR/${POWERPC_TOOLCHAIN_TARGET}}"
POWERPC_TOOLCHAIN_WORK_DIR="${POWERPC_TOOLCHAIN_WORK_DIR:-$OPENBIOS_TOOLS_DIR/toolchain-work/${POWERPC_TOOLCHAIN_TARGET}}"
POWERPC_TOOLCHAIN_DOWNLOAD_DIR="${POWERPC_TOOLCHAIN_DOWNLOAD_DIR:-$OPENBIOS_TOOLS_DIR/toolchain-downloads}"
POWERPC_TOOLCHAIN_FORCE_REBUILD="${POWERPC_TOOLCHAIN_FORCE_REBUILD:-0}"
POWERPC_TOOLCHAIN_COMPILER="${POWERPC_TOOLCHAIN_COMPILER:-gcc}"
POWERPC_TOOLCHAIN_SOURCE_MODE="${POWERPC_TOOLCHAIN_SOURCE_MODE:-fork}"
POWERPC_LLVM_SUBMODULE_PATH="${POWERPC_LLVM_SUBMODULE_PATH:-}"
if [[ -z "$POWERPC_LLVM_SUBMODULE_PATH" ]]; then
    POWERPC_LLVM_SUBMODULE_PATH=toolchains/llvm-project
fi
OPENBIOS_FIRMWARE_VALIDATION="${OPENBIOS_FIRMWARE_VALIDATION:-compatible}"
FCODE_UTILS_REPOSITORY="${FCODE_UTILS_REPOSITORY:-https://github.com/retrochristian5000/fcode-utils.git}"
FCODE_UTILS_REV="${FCODE_UTILS_REV:-a70bc7db7a53faa8d4e026c714984dedd65d4006}"
FCODE_UTILS_DIR="${FCODE_UTILS_DIR:-$OPENBIOS_TOOLS_DIR/fcode-utils-retrochristian5000}"
MAKE_CMD_REQUESTED="${MAKE_CMD:-${MAKE:-}}"
if [[ -n "$MAKE_CMD_REQUESTED" ]]; then
    MAKE_CMD="$(whp_resolve_gnu_make "$MAKE_CMD_REQUESTED" || true)"
else
    MAKE_CMD="$(whp_find_gnu_make || true)"
fi
if [[ -z "$MAKE_CMD" ]]; then
    printf '%s\n' \
        'error: OpenBIOS requires GNU Make.' \
        'Install GNU Make (often gmake on BSD hosts) or set MAKE_CMD explicitly.' >&2
    exit 1
fi
config_candidate=""
temporary_output=""
probe_object=""

cleanup()
{
    [[ -z "$config_candidate" ]] || rm -f "$config_candidate"
    [[ -z "$temporary_output" ]] || rm -f "$temporary_output"
    [[ -z "$probe_object" ]] || rm -f "$probe_object"
}
trap cleanup EXIT

case "$OPENBIOS_FORCE_RECONFIGURE" in
    0|1) ;;
    *)
        printf 'error: OPENBIOS_FORCE_RECONFIGURE must be 0 or 1\n' >&2
        exit 1
        ;;
esac
case "$BOOTSTRAP_POWERPC_TOOLCHAIN" in
    0|1) ;;
    *)
        printf 'error: BOOTSTRAP_POWERPC_TOOLCHAIN must be 0 or 1\n' >&2
        exit 1
        ;;
esac
case "$POWERPC_TOOLCHAIN_FORCE_REBUILD" in
    0|1) ;;
    *)
        printf 'error: POWERPC_TOOLCHAIN_FORCE_REBUILD must be 0 or 1\n' >&2
        exit 1
        ;;
esac
case "$POWERPC_TOOLCHAIN_COMPILER" in
    clang|gcc) ;;
    *)
        printf 'error: POWERPC_TOOLCHAIN_COMPILER must be clang or gcc\n' >&2
        exit 1
        ;;
esac
case "$POWERPC_TOOLCHAIN_SOURCE_MODE" in
    fork|release|git) ;;
    *)
        printf '%s\n' \
            'error: POWERPC_TOOLCHAIN_SOURCE_MODE must be fork, release or git' >&2
        exit 1
        ;;
esac
case "$OPENBIOS_FIRMWARE_VALIDATION" in
    compatible|strict) ;;
    *)
        printf '%s\n' \
            'error: OPENBIOS_FIRMWARE_VALIDATION must be compatible or strict' >&2
        exit 1
        ;;
esac

for required in git xsltproc install cksum awk grep; do
    if ! command -v "$required" >/dev/null 2>&1; then
        printf 'error: OpenBIOS build dependency not found: %s\n' "$required" >&2
        exit 1
    fi
done

if [[ ! -f "$OPENBIOS_DIR/config/scripts/switch-arch" ]]; then
    printf 'error: OpenBIOS source is missing at %s\n' "$OPENBIOS_DIR" >&2
    printf 'run: git submodule update --init roms/openbios\n' >&2
    exit 1
fi

mkdir -p "$OPENBIOS_BUILD_DIR"
OPENBIOS_BUILD_DIR="$(cd -- "$OPENBIOS_BUILD_DIR" && pwd)"
OPENBIOS_DIR="$(cd -- "$OPENBIOS_DIR" && pwd)"
case "$OPENBIOS_BUILD_DIR" in
    /|'')
        printf 'error: unsafe OpenBIOS build directory: %s\n' \
            "$OPENBIOS_BUILD_DIR" >&2
        exit 1
        ;;
esac
if [[ "$OPENBIOS_BUILD_DIR" == "$OPENBIOS_DIR" ]]; then
    printf '%s\n' \
        'error: OpenBIOS must use an out-of-tree build directory.' \
        "source: $OPENBIOS_DIR" \
        "build:  $OPENBIOS_BUILD_DIR" >&2
    exit 1
fi

# Firmware tokenisation is part of the produced ROM, so never select an
# ambient PATH copy implicitly.  An explicit OPENBIOS_TOKE remains an
# intentional escape hatch; otherwise build/use the pinned WHP fcode-utils.
if [[ -z "$OPENBIOS_TOKE" ]]; then
    cached_toke="$FCODE_UTILS_DIR/toke/toke"
    cached_revision=""
    if [[ -d "$FCODE_UTILS_DIR/.git" ]]; then
        cached_revision="$(git -C "$FCODE_UTILS_DIR" rev-parse HEAD 2>/dev/null || true)"
    fi

    if [[ -x "$cached_toke" && "$cached_revision" == "$FCODE_UTILS_REV" ]]; then
        OPENBIOS_TOKE="$cached_toke"
    else
        mkdir -p "$OPENBIOS_TOOLS_DIR"
        if [[ ! -d "$FCODE_UTILS_DIR/.git" ]]; then
            rm -rf "$FCODE_UTILS_DIR"
            git clone --filter=blob:none --no-checkout \
                "$FCODE_UTILS_REPOSITORY" "$FCODE_UTILS_DIR"
        fi

        git -C "$FCODE_UTILS_DIR" fetch --depth=1 origin "$FCODE_UTILS_REV"
        git -C "$FCODE_UTILS_DIR" checkout --detach --force FETCH_HEAD
        git -C "$FCODE_UTILS_DIR" clean -fdx

        # The tokenizer runs on the build host, never on the firmware CPU.
        # GNU Make command-line variables can be inherited from a parent build.
        env -u MAKEFLAGS -u MFLAGS -u GNUMAKEFLAGS -u MAKEFILES -u MAKEOVERRIDES \
            -u MAKELEVEL -u CC -u CXX -u STRIP \
            -u CFLAGS -u CXXFLAGS -u CPPFLAGS -u LDFLAGS -u LDLIBS \
            -u HOSTCFLAGS -u HOSTCPPFLAGS -u HOSTLDFLAGS -u HOSTLDLIBS \
            -u CPATH -u C_INCLUDE_PATH -u CPLUS_INCLUDE_PATH \
            -u COMPILER_PATH -u GCC_EXEC_PREFIX -u LIBRARY_PATH \
            "$MAKE_CMD" -C "$FCODE_UTILS_DIR/toke" \
            HOSTCC="$OPENBIOS_HOSTCC" HOSTSTRIP="$OPENBIOS_HOSTSTRIP"
        OPENBIOS_TOKE="$cached_toke"
    fi
elif [[ "$OPENBIOS_TOKE" != */* ]]; then
    OPENBIOS_TOKE="$(command -v "$OPENBIOS_TOKE" 2>/dev/null || true)"
fi

if [[ ! -x "$OPENBIOS_TOKE" ]]; then
    printf 'error: toke was not built or is not executable: %s\n' \
        "${OPENBIOS_TOKE:-missing}" >&2
    exit 1
fi
printf 'OpenBIOS toke: %s\n' "$OPENBIOS_TOKE"

# FCode is big-endian even when the tokenizer runs on a little-endian host.
# Validate the actual executable, including an explicitly supplied override.
if ! (
    set -e
    probe_dir="$(mktemp -d "${TMPDIR:-/tmp}/whp-toke-endian.XXXXXXXX")" || exit 1
    trap 'rm -rf "$probe_dir"' EXIT
    printf 'fcode-version2\nh# 89abcdef\nend0\n' > "$probe_dir/probe.fth" || exit 1
    "$OPENBIOS_TOKE" -o "$probe_dir/probe.fc" "$probe_dir/probe.fth" || exit 1
    # start1, format 8, checksum 0x0300, length 14, b(lit), BE32, end0.
    expected=f10803000000000e1089abcdef00
    actual="$(LC_ALL=C od -An -v -tx1 "$probe_dir/probe.fc" | tr -d '[:space:]')" || exit 1
    if [[ "$actual" != "$expected" ]]; then
        printf 'error: toke FCode byte order/header mismatch (expected %s, got %s)\n' \
            "$expected" "$actual" >&2
        exit 1
    fi
); then
    printf 'error: OpenBIOS tokenizer failed big-endian FCode validation: %s\n' \
        "$OPENBIOS_TOKE" >&2
    exit 1
fi
printf 'OpenBIOS toke: big-endian FCode header and literal verified\n'


# readelf is intentionally separate from the cross-prefix requirement. The
# GNU lane uses the target-prefixed ELF reader; the optional Clang
# lane can use its pinned LLVM reader.
powerpc_tools=(gcc as ar ld nm strip ranlib)

prefix_is_usable()
{
    local prefix="$1"
    local tool
    local executable

    [[ -n "$prefix" ]] || return 1
    for tool in "${powerpc_tools[@]}"; do
        executable="${prefix}${tool}"
        if [[ "$executable" == */* ]]; then
            [[ -x "$executable" ]] || return 1
        else
            command -v "$executable" >/dev/null 2>&1 || return 1
        fi
    done
}

if [[ -n "$OPENBIOS_CROSS_COMPILE" ]]; then
    if ! prefix_is_usable "$OPENBIOS_CROSS_COMPILE"; then
        printf 'error: incomplete PowerPC toolchain prefix: %s\n' \
            "$OPENBIOS_CROSS_COMPILE" >&2
        printf 'required tools: %s\n' "${powerpc_tools[*]}" >&2
        exit 1
    fi
elif [[ "$BOOTSTRAP_POWERPC_TOOLCHAIN" == "1" ]]; then
    case "$POWERPC_TOOLCHAIN_COMPILER" in
        clang)
            llvm_submodule_dir="$SOURCE_DIR/$POWERPC_LLVM_SUBMODULE_PATH"
            if [[ ! -f "$llvm_submodule_dir/llvm/CMakeLists.txt" &&
                  -e "$SOURCE_DIR/.git" ]]; then
                git -C "$SOURCE_DIR" submodule update --init \
                    "$POWERPC_LLVM_SUBMODULE_PATH"
            fi
            bootstrap_name=bootstrap-powerpc-clang.sh
            bootstrap_script="$SCRIPT_DIR/$bootstrap_name"
            ;;
        gcc)
            case "$POWERPC_TOOLCHAIN_SOURCE_MODE" in
                fork|release)
                    bootstrap_name=bootstrap-powerpc-toolchain-host.sh
                    ;;
                git)
                    bootstrap_name=bootstrap-powerpc-toolchain-git.sh
                    ;;
            esac
            bootstrap_script="$SCRIPT_DIR/$bootstrap_name"
            ;;
    esac
    POWERPC_TOOLCHAIN_SOURCE_MODE="$POWERPC_TOOLCHAIN_SOURCE_MODE" \
    POWERPC_TOOLCHAIN_TARGET="$POWERPC_TOOLCHAIN_TARGET" \
    POWERPC_TOOLCHAIN_DIR="$POWERPC_TOOLCHAIN_DIR" \
    POWERPC_TOOLCHAIN_WORK_DIR="$POWERPC_TOOLCHAIN_WORK_DIR" \
    POWERPC_TOOLCHAIN_DOWNLOAD_DIR="$POWERPC_TOOLCHAIN_DOWNLOAD_DIR" \
    POWERPC_TOOLCHAIN_FORCE_REBUILD="$POWERPC_TOOLCHAIN_FORCE_REBUILD" \
    CC_FOR_BUILD="$OPENBIOS_HOSTCC" \
    CXX_FOR_BUILD="$OPENBIOS_HOSTCXX" \
    TOOLCHAIN_HOST_CC="$OPENBIOS_HOSTCC" \
    TOOLCHAIN_HOST_CXX="$OPENBIOS_HOSTCXX" \
    POWERPC_LLVM_SUBMODULE_PATH="$POWERPC_LLVM_SUBMODULE_PATH" \
    MAKE_CMD="$MAKE_CMD" \
    JOBS="${JOBS:-1}" \
        bash "$bootstrap_script"
    bootstrapped_prefix="$POWERPC_TOOLCHAIN_DIR/bin/${POWERPC_TOOLCHAIN_TARGET}-"
    if ! prefix_is_usable "$bootstrapped_prefix"; then
        printf 'error: bootstrapped PowerPC toolchain is incomplete: %s\n' \
            "$bootstrapped_prefix" >&2
        exit 1
    fi
    OPENBIOS_CROSS_COMPILE="$bootstrapped_prefix"
else
    printf '%s\n' \
        'error: no PowerPC cross-toolchain was explicitly selected.' \
        'Enable WHP bootstrapping with BOOTSTRAP_POWERPC_TOOLCHAIN=1 or set:' \
        '  OPENBIOS_CROSS_COMPILE=/absolute/path/to/powerpc-none-elf-' >&2
    exit 1
fi
printf 'OpenBIOS PowerPC toolchain: %s\n' "$OPENBIOS_CROSS_COMPILE"

if [[ -z "$OPENBIOS_READELF" ]]; then
    llvm_readelf="$POWERPC_TOOLCHAIN_DIR/llvm/bin/llvm-readelf"
    if command -v "${OPENBIOS_CROSS_COMPILE}readelf" >/dev/null 2>&1; then
        OPENBIOS_READELF="${OPENBIOS_CROSS_COMPILE}readelf"
    elif [[ "$POWERPC_TOOLCHAIN_COMPILER" == clang && -x "$llvm_readelf" ]]; then
        OPENBIOS_READELF="$llvm_readelf"
    else
        OPENBIOS_READELF="${OPENBIOS_CROSS_COMPILE}readelf"
    fi
fi
if [[ "$OPENBIOS_READELF" == */* ]]; then
    if [[ -x "$OPENBIOS_READELF" ]]; then
        readelf_cmd="$OPENBIOS_READELF"
    else
        readelf_cmd=""
    fi
else
    readelf_cmd="$(command -v "$OPENBIOS_READELF" 2>/dev/null || true)"
fi
if [[ -z "$readelf_cmd" ]]; then
    printf 'error: OpenBIOS ELF reader is not executable: %s\n' \
        "$OPENBIOS_READELF" >&2
    exit 1
fi
printf 'OpenBIOS ELF reader: %s\n' "$readelf_cmd"

# Prove that the explicitly supplied or project-controlled compiler actually
# emits the format consumed by qemu-system-ppc before spending time on firmware.
probe_object="${OPENBIOS_BUILD_DIR}.toolchain-probe.$$"
printf 'int openbios_toolchain_probe;\n' |
    "${OPENBIOS_CROSS_COMPILE}gcc" -m32 -mbig-endian -mcpu=604 -msoft-float \
        -mcall-sysv-noeabi -msdata=none -G0 -ffreestanding -fno-pic -fno-pie \
        -x c -c -o "$probe_object" -
probe_header="$(LC_ALL=C "$readelf_cmd" -hW "$probe_object")"
if ! grep -Eq 'Class:[[:space:]]+ELF32' <<< "$probe_header" ||
   ! grep -Eq "Data:[[:space:]]+2's complement, big endian" <<< "$probe_header" ||
   ! grep -Eq 'Machine:[[:space:]]+PowerPC' <<< "$probe_header"; then
    printf '%s\n' \
        "error: $OPENBIOS_CROSS_COMPILE does not emit 32-bit big-endian PowerPC objects." >&2
    exit 1
fi
if [[ "$POWERPC_TOOLCHAIN_COMPILER" == gcc ]]; then
    # Exercise GCC's GAS path with the mixed-width startup instructions.
    printf '%s\n' '.text' '.machine "ppc64bridge"' \
        'mtmsrd 0' 'std 3,0(4)' 'lis 3,(openbios_probe)@ha' \
        'addi 3,3,(openbios_probe)@l' 'openbios_probe:' 'blr' |
        "${OPENBIOS_CROSS_COMPILE}gcc" -m32 -mbig-endian -mcpu=604 \
            -Wa,-a32 -x assembler-with-cpp -c -o "$probe_object" -
    probe_header="$(LC_ALL=C "$readelf_cmd" -hW "$probe_object")"
    if ! grep -Eq 'Class:[[:space:]]+ELF32' <<< "$probe_header" ||
       ! grep -Eq "Data:[[:space:]]+2's complement, big endian" <<< "$probe_header" ||
       ! grep -Eq 'Machine:[[:space:]]+PowerPC' <<< "$probe_header"; then
        printf '%s\n' 'error: OpenBIOS GAS probe changed the PPC32 object ABI.' >&2
        exit 1
    fi
fi
rm -f "$probe_object"
probe_object=""

openbios_revision="$(git -C "$OPENBIOS_DIR" rev-parse HEAD)"
toke_signature="$(cksum "$OPENBIOS_TOKE" | awk '{print $1 ":" $2}')"
config_stamp="$OPENBIOS_BUILD_DIR/obj-ppc/.whp-openbios-config"
config_candidate="${OPENBIOS_BUILD_DIR}.config.new.$$"

{
    printf 'OPENBIOS_REVISION=%s\n' "$openbios_revision"
    printf 'OPENBIOS_PPC_PROFILE=%s\n' "$OPENBIOS_PPC_PROFILE"
    printf 'OPENBIOS_PPC_TUNE=%s\n' "$OPENBIOS_PPC_TUNE"
    printf 'OPENBIOS_SOURCE_DIR=%s\n' "$OPENBIOS_DIR"
    printf 'OPENBIOS_BUILD_DIR=%s\n' "$OPENBIOS_BUILD_DIR"
    printf 'OPENBIOS_CROSS_COMPILE=%s\n' "$OPENBIOS_CROSS_COMPILE"
    printf 'POWERPC_TOOLCHAIN_COMPILER=%s\n' "$POWERPC_TOOLCHAIN_COMPILER"
    printf 'POWERPC_TOOLCHAIN_TARGET=%s\n' "$POWERPC_TOOLCHAIN_TARGET"
    printf 'POWERPC_TOOLCHAIN_SOURCE_MODE=%s\n' "$POWERPC_TOOLCHAIN_SOURCE_MODE"
    # Identical GCC version banners may represent different fork revisions.
    if [[ "$OPENBIOS_CROSS_COMPILE" == "$POWERPC_TOOLCHAIN_DIR/bin/${POWERPC_TOOLCHAIN_TARGET}-" &&
          -f "$POWERPC_TOOLCHAIN_DIR/.whp-powerpc-toolchain" ]]; then
        printf 'OPENBIOS_TOOLCHAIN_MARKER=%s\n' "$(cksum < "$POWERPC_TOOLCHAIN_DIR/.whp-powerpc-toolchain")"
    fi
    printf 'OPENBIOS_TARGET_CC_VERSION=%s\n' "$("${OPENBIOS_CROSS_COMPILE}gcc" --version)"
    printf 'OPENBIOS_TARGET_AS_VERSION=%s\n' "$("${OPENBIOS_CROSS_COMPILE}as" --version)"
    printf 'OPENBIOS_TARGET_LD_VERSION=%s\n' "$("${OPENBIOS_CROSS_COMPILE}ld" --version)"
    printf 'OPENBIOS_READELF=%s\n' "$readelf_cmd"
    printf 'OPENBIOS_HOSTCC=%s\n' "$OPENBIOS_HOSTCC"
    printf 'OPENBIOS_HOSTCXX=%s\n' "$OPENBIOS_HOSTCXX"
    printf 'OPENBIOS_HOSTSTRIP=%s\n' "$OPENBIOS_HOSTSTRIP"
    printf 'OPENBIOS_TOKE=%s\n' "$OPENBIOS_TOKE"
    printf 'OPENBIOS_TOKE_SIGNATURE=%s\n' "$toke_signature"
    printf 'OPENBIOS_FIRMWARE_VALIDATION=%s\n' "$OPENBIOS_FIRMWARE_VALIDATION"
} > "$config_candidate"

if [[ "$OPENBIOS_FORCE_RECONFIGURE" == "1" ]] ||
   [[ ! -f "$OPENBIOS_BUILD_DIR/config-host.mak" ]] ||
   [[ ! -f "$config_stamp" ]] ||
   ! cmp -s "$config_candidate" "$config_stamp"; then
    rm -rf "$OPENBIOS_BUILD_DIR"
    mkdir -p "$OPENBIOS_BUILD_DIR"
    (
        cd "$OPENBIOS_BUILD_DIR"
        HOSTARCH= \
        TOKE="$OPENBIOS_TOKE" \
        PATH="$(dirname "$OPENBIOS_TOKE"):$PATH" \
        CROSS_COMPILE="$OPENBIOS_CROSS_COMPILE" \
        OPENBIOS_PPC_PROFILE="$OPENBIOS_PPC_PROFILE" \
        OPENBIOS_PPC_TUNE="$OPENBIOS_PPC_TUNE" \
            "$OPENBIOS_DIR/config/scripts/switch-arch" qemu-ppc
    )
    if [[ ! -f "$OPENBIOS_BUILD_DIR/config-host.mak" ||
          ! -f "$OPENBIOS_BUILD_DIR/obj-ppc/rules.mak" ||
          ! -f "$OPENBIOS_BUILD_DIR/obj-ppc/target/include/autoconf.h" ]]; then
        printf '%s\n' \
            'error: OpenBIOS configuration did not generate a complete obj-ppc build tree.' >&2
        exit 1
    fi
    mkdir -p "$(dirname "$config_stamp")"
    mv "$config_candidate" "$config_stamp"
    config_candidate=""
else
    rm -f "$config_candidate"
    config_candidate=""
fi

# Check the generated configuration even on a configuration-cache hit.
tune_config="$OPENBIOS_BUILD_DIR/obj-ppc/config.mak"
if [[ "$OPENBIOS_PPC_TUNE" == generic ]]; then
    if grep -E '^override OPENBIOS_CONFIG_CFLAGS :=' "$tune_config" | grep -q -- '-mtune='; then
        printf 'error: generic OpenBIOS configuration contains a CPU tune\n' >&2
        exit 1
    fi
elif ! grep -E '^override OPENBIOS_CONFIG_CFLAGS :=' "$tune_config" |
         grep -Eq -- "(^|[[:space:]])-mtune=$OPENBIOS_PPC_TUNE([[:space:]]|$)"; then
    printf 'error: OpenBIOS configuration did not apply -mtune=%s\n' \
        "$OPENBIOS_PPC_TUNE" >&2
    exit 1
fi
profile_header="$OPENBIOS_BUILD_DIR/obj-ppc/target/include/autoconf.h"
if [[ "$OPENBIOS_PPC_PROFILE" == ppc32-be ]]; then
    if ! grep -Eq '^#define[[:space:]]+CONFIG_PPC32_BE[[:space:]]+1$' "$profile_header" ||
       grep -Eq '^#define[[:space:]]+CONFIG_PPC_64BITSUPPORT([[:space:]]|$)' "$profile_header"; then
        printf 'error: OpenBIOS ppc32-be configuration contains mixed-width support or lacks its profile marker\n' >&2
        exit 1
    fi
else
    if ! grep -Eq '^#define[[:space:]]+CONFIG_PPC_64BITSUPPORT[[:space:]]+1$' "$profile_header" ||
       grep -Eq '^#define[[:space:]]+CONFIG_PPC32_BE([[:space:]]|$)' "$profile_header"; then
        printf 'error: OpenBIOS pan configuration does not match the selected profile\n' >&2
        exit 1
    fi
fi

# Direct invocations need the same target isolation as the Meson wrapper.
# Preserve the selected native host compiler, but drop inherited make
# command-line assignments and host compilation flags.
env -u MAKEFLAGS -u MFLAGS -u GNUMAKEFLAGS -u MAKEFILES -u MAKEOVERRIDES \
    -u MAKELEVEL -u CC -u CXX -u AR -u LD -u NM -u STRIP -u RANLIB \
    -u CFLAGS -u CXXFLAGS -u CPPFLAGS -u LDFLAGS \
    -u HOSTCFLAGS -u HOSTCPPFLAGS -u HOSTLDFLAGS \
    -u CPATH -u C_INCLUDE_PATH -u CPLUS_INCLUDE_PATH \
    -u COMPILER_PATH -u GCC_EXEC_PREFIX -u LIBRARY_PATH \
    MAKEFLAGS=-rR PATH="$(dirname "$OPENBIOS_TOKE"):$PATH" \
    "$MAKE_CMD" -C "$OPENBIOS_BUILD_DIR" -j"${JOBS:-1}" \
    build-verbose HOSTCC="$OPENBIOS_HOSTCC"

firmware="$OPENBIOS_BUILD_DIR/obj-ppc/openbios-qemu.elf"
symbols="$OPENBIOS_BUILD_DIR/obj-ppc/openbios-qemu.syms"
if [[ ! -s "$firmware" ]]; then
    printf 'error: OpenBIOS build did not produce %s\n' "$firmware" >&2
    exit 1
fi
if [[ ! -s "$symbols" ]]; then
    printf 'error: OpenBIOS build did not produce %s\n' "$symbols" >&2
    exit 1
fi
# The ROM embeds this tokenized driver, so a damaged image would only show up
# when the guest probes its display.
vga_fcode="$OPENBIOS_BUILD_DIR/obj-ppc/QEMU,VGA.bin"
if [[ ! -s "$vga_fcode" ]]; then
    printf 'error: OpenBIOS build did not produce %s\n' "$vga_fcode" >&2
    exit 1
fi
"${PYTHON:-python3}" "$SOURCE_DIR/scripts/validate-openbios-fcode.py" "$vga_fcode"

# The dedicated reset-vector marker must agree with the selected profile.
if [[ "$OPENBIOS_PPC_PROFILE" == ppc32-be ]]; then
    if ! awk '$3 == "__openbios_ppc32_be" && tolower($1) ~ /^(0x)?0*fff00100$/ {found=1} END {exit !found}' "$symbols"; then
        printf 'error: ppc32-be reset-vector marker is missing or misplaced\n' >&2
        exit 1
    fi
elif grep -Eq '[[:space:]]__openbios_ppc32_be$' "$symbols"; then
    printf 'error: dedicated ppc32-be ROM cannot be published as the pan ROM\n' >&2
    exit 1
fi

elf_header="$(LC_ALL=C "$readelf_cmd" -hW "$firmware")"
program_headers="$(LC_ALL=C "$readelf_cmd" -lW "$firmware")"

if ! grep -Eq 'Class:[[:space:]]+ELF32' <<< "$elf_header" ||
   ! grep -Eq "Data:[[:space:]]+2's complement, big endian" <<< "$elf_header" ||
   ! grep -Eq 'Type:[[:space:]]+EXEC' <<< "$elf_header" ||
   ! grep -Eq 'Machine:[[:space:]]+PowerPC' <<< "$elf_header"; then
    printf '%s\n' \
        'error: OpenBIOS output is not a 32-bit big-endian PowerPC executable.' >&2
    printf '%s\n' "$elf_header" >&2
    exit 1
fi

if grep -Eq '^[[:space:]]*(INTERP|DYNAMIC)[[:space:]]' <<< "$program_headers"; then
    printf '%s\n' \
        'error: OpenBIOS contains a dynamic-loader program header.' >&2
    exit 1
fi

start_address="$(awk '$3 == "_start" {print tolower($1); exit}' "$symbols")"
if [[ -n "$start_address" && "$start_address" != 0x* ]]; then
    start_address="0x$start_address"
fi
if [[ ! "$start_address" =~ ^0x[0-9a-f]+$ ]]; then
    printf 'error: OpenBIOS _start symbol is missing or malformed: %s\n' \
        "${start_address:-missing}" >&2
    exit 1
fi
start_value=$((start_address))
if ((start_value < 0xfff00000 || start_value >= 0x100000000)); then
    printf 'error: OpenBIOS _start is outside the Mac99 PROM: %s\n' \
        "$start_address" >&2
    exit 1
fi

elf_entry_address="$(awk -F: '/Entry point address:/ {
    gsub(/[[:space:]]/, "", $2); print tolower($2); exit
}' <<< "$elf_header")"
if [[ "$elf_entry_address" =~ ^0x[0-9a-f]+$ ]]; then
    elf_entry_value=$((elf_entry_address))
else
    elf_entry_value=0
fi

load_count=0
rom_capacity=$((0x100000))
rom_base=$((0xfff00000))
rom_file_bytes=0
rom_memory_bytes=0
rom_payload_end=$rom_base
rom_segment_count=0
rom_segment_starts=()
rom_segment_ends=()
start_loaded=0
elf_entry_loaded=0
legacy_entry_loaded=0
hard_reset_loaded=0
while IFS='|' read -r vaddr paddr filesz memsz segment_flags; do
    [[ -n "$vaddr" && -n "$paddr" && -n "$filesz" && -n "$memsz" ]] || continue
    ((load_count += 1))
    vaddr_value=$((vaddr))
    paddr_value=$((paddr))
    filesz_value=$((filesz))
    memsz_value=$((memsz))
    end_value=$((vaddr_value + memsz_value))
    file_end=$((vaddr_value + filesz_value))
    if ((paddr_value != vaddr_value || filesz_value > memsz_value)); then
        printf 'error: OpenBIOS LOAD segment has inconsistent physical address or file size: %s / %s\n' \
            "$vaddr" "$paddr" >&2
        exit 1
    fi
    if [[ "$segment_flags" == *W* && "$segment_flags" == *E* ]]; then
        printf 'error: OpenBIOS LOAD segment is both writable and executable: %s\n' \
            "$segment_flags" >&2
        exit 1
    fi
    if ((vaddr_value < 0xfff00000 || end_value > 0x100000000)); then
        printf 'error: OpenBIOS LOAD segment escapes the 1 MiB PROM window: %s + %s\n' \
            "$vaddr" "$memsz" >&2
        exit 1
    fi
    if ((memsz_value > 0)); then
        for ((i = 0; i < rom_segment_count; i++)); do
            if ((vaddr_value < rom_segment_ends[i] &&
                 end_value > rom_segment_starts[i])); then
                printf 'error: overlapping OpenBIOS LOAD ranges at %s\n' "$vaddr" >&2
                exit 1
            fi
        done
        rom_segment_starts+=("$vaddr_value")
        rom_segment_ends+=("$end_value")
        ((rom_segment_count += 1))
    fi
    ((rom_file_bytes += filesz_value)) || true
    ((rom_memory_bytes += memsz_value)) || true
    # The detached final reset instruction is not part of the growing payload.
    if ((vaddr_value != 0xfffffffc || memsz_value != 4)); then
        if ((end_value > rom_payload_end)); then
            rom_payload_end=$end_value
        fi
    fi
    printf 'OpenBIOS LOAD %s: file=%u memory=%u bytes (%s)\n' \
        "$vaddr" "$filesz_value" "$memsz_value" "$segment_flags"
    # A reset instruction must be executable and backed by four file bytes,
    # not merely located in a zero-filled portion of a LOAD segment.
    if [[ "$segment_flags" == *E* ]]; then
        if ((vaddr_value <= start_value && file_end >= start_value + 4)); then
            start_loaded=1
        fi
        if ((elf_entry_value >= 0xfff00000 && elf_entry_value < 0x100000000 &&
             vaddr_value <= elf_entry_value && file_end >= elf_entry_value + 4)); then
            elf_entry_loaded=1
        fi
        if ((vaddr_value <= 0xfff00100 && file_end >= 0xfff00104)); then
            legacy_entry_loaded=1
        fi
        if ((vaddr_value <= 0xfffffffc && file_end >= 0x100000000)); then
            hard_reset_loaded=1
        fi
    fi
done < <(awk '$1 == "LOAD" { flags=""; for (i=7; i<NF; i++) flags=flags $i; print $3 "|" $4 "|" $5 "|" $6 "|" flags }' <<< "$program_headers")

if ((load_count == 0)); then
    printf 'error: OpenBIOS ELF has no loadable segments\n' >&2
    exit 1
fi
if ((rom_memory_bytes > rom_capacity)); then
    printf 'error: OpenBIOS requires %u mapped bytes; PROM capacity is %u\n' \
        "$rom_memory_bytes" "$rom_capacity" >&2
    exit 1
fi
printf 'OpenBIOS ROM budget: file-backed=%u, mapped=%u, capacity=%u, unmapped=%u bytes\n' \
    "$rom_file_bytes" "$rom_memory_bytes" "$rom_capacity" \
    "$((rom_capacity - rom_memory_bytes))"
printf 'OpenBIOS payload end=0x%x, tail before reset=%u bytes (includes any alignment reserve)\n' \
    "$rom_payload_end" "$((rom_payload_end <= 0xfffffffc ? 0xfffffffc - rom_payload_end : 0))"

if ((start_loaded == 0)); then
    printf 'error: OpenBIOS _start %s is not backed by an executable LOAD segment\n' \
        "$start_address" >&2
    exit 1
fi

# Mac99 always starts at the reset vector unless the user explicitly
# overrides it. Do not publish a default ROM that cannot execute there.
if ((legacy_entry_loaded == 0)); then
    printf '%s\n' \
        'error: OpenBIOS does not contain a file-backed executable instruction at the Mac99 reset vector 0xfff00100.' >&2
    exit 1
fi

if [[ "$OPENBIOS_FIRMWARE_VALIDATION" == strict ]]; then
    if [[ "$start_address" != "0xfff00100" ]]; then
        printf 'error: OpenBIOS _start is %s, expected 0xfff00100\n' \
            "$start_address" >&2
        exit 1
    fi
    if ((legacy_entry_loaded == 0 || hard_reset_loaded == 0)); then
        printf '%s\n' \
            'error: strict validation requires both the 0xfff00100 entry vector' \
            'and the 0xfffffffc hard-reset vector in the Power Mac PROM.' >&2
        exit 1
    fi
else
    if ((elf_entry_loaded == 0)); then
        printf '%s\n' \
            "warning: ELF entry $elf_entry_address is not executable; Mac99 uses reset vector 0xfff00100." >&2
    fi
    if ((hard_reset_loaded == 0)); then
        printf '%s\n' \
            'warning: firmware does not map the architectural hard-reset vector' \
            '         at 0xfffffffc; Mac99 still uses its default reset vector 0xfff00100.' >&2
    fi
fi

mkdir -p "$(dirname "$OPENBIOS_OUTPUT")"
temporary_output="${OPENBIOS_OUTPUT}.tmp.$$"
install -m 0644 "$firmware" "$temporary_output"

if [[ -f "$OPENBIOS_OUTPUT" ]] && cmp -s "$temporary_output" "$OPENBIOS_OUTPUT"; then
    rm -f "$temporary_output"
else
    mv -f "$temporary_output" "$OPENBIOS_OUTPUT"
fi
temporary_output=""

if command -v shasum >/dev/null 2>&1; then
    firmware_digest="$(shasum -a 256 "$OPENBIOS_OUTPUT" | awk '{print $1}')"
elif command -v sha256sum >/dev/null 2>&1; then
    firmware_digest="$(sha256sum "$OPENBIOS_OUTPUT" | awk '{print $1}')"
else
    firmware_digest="unavailable"
fi

printf 'OpenBIOS %s -> %s (sha256 %s, validation %s)\n' \
    "$openbios_revision" "$OPENBIOS_OUTPUT" "$firmware_digest" \
    "$OPENBIOS_FIRMWARE_VALIDATION"
