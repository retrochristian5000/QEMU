#!/usr/bin/env bash
set -euo pipefail

if (($# < 2)); then
    printf 'usage: %s CONFIG_FILE [--grub | --vgabios | --ct1741 SDCC MAKEBIN] OUTPUT...\n' "$0" >&2
    exit 2
fi
config_file="$1"
shift
[[ -f "$config_file" ]] || { echo "error: SeaBIOS config is missing: $config_file" >&2; exit 1; }
unset SEABIOS_PREBUILT_ARCHIVE BIOS_DEBUG_INFO SEABIOS_MANAGED_GNU
# shellcheck disable=SC1090
source "$config_file"

if [[ -n "${SEABIOS_PREBUILT_ARCHIVE:-}" ]]; then
    source_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
    exec "${PYTHON:-python3}" "$source_dir/scripts/whp-build/seabios-release.py" \
        stage "$SEABIOS_PREBUILT_ARCHIVE" "$@"
fi

# Older configuration files remain usable. Export the saved choices
# before hashing the environment or launching Make.
export SEABIOS_MANAGED_GNU="${SEABIOS_MANAGED_GNU:-0}"
export BIOS_IRQ_ASM="${BIOS_IRQ_ASM:-gas}"
export BIOS_DEBUG_INFO="${BIOS_DEBUG_INFO:-0}"
case "$BIOS_DEBUG_INFO" in
    0|1) ;;
    *) printf 'error: BIOS_DEBUG_INFO must be 0 or 1\n' >&2; exit 1 ;;
esac
export NASM="${NASM:-nasm}"
export NASMFLAGS="${NASMFLAGS:-}"
export SEABIOS_LINKER="${SEABIOS_LINKER:-toolchain}"
export SEABIOS_LINKER_PATH="${SEABIOS_LINKER_PATH:-}"

: "${SEABIOS_DIR:?missing SEABIOS_DIR}"
: "${SEABIOS_BUILD_ROOT:?missing SEABIOS_BUILD_ROOT}"
: "${SEABIOS_CROSS_COMPILE:?missing SEABIOS_CROSS_COMPILE}"
: "${MAKE_CMD:?missing MAKE_CMD}"

mode=bios
if [[ "${1:-}" == --grub ]]; then
    mode=grub
    shift
elif [[ "${1:-}" == --vgabios ]]; then
    mode=vgabios
    shift
elif [[ "${1:-}" == --ct1741 ]]; then
    mode=ct1741
    shift
    if (($# != 3)); then
        printf 'error: CT1741 build requires SDCC, makebin and output path\n' >&2
        exit 2
    fi
    sdcc="$1"
    makebin="$2"
    shift 2
fi

# This is a fresh Make invocation from Meson, not a recursive make.
# Do not inherit host compiler overrides or a stale parent jobserver.
unset MAKEFLAGS MFLAGS GNUMAKEFLAGS MAKEFILES MAKEOVERRIDES MAKELEVEL
unset CC CXX CPP AS LD AR NM OBJCOPY OBJDUMP STRIP
unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS HOSTCFLAGS HOSTCPPFLAGS HOSTLDFLAGS
# Whole-program flags are computed by the firmware compiler probe.
unset CFLAGSWHOLE
unset CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH LIBRARY_PATH COMPILER_PATH GCC_EXEC_PREFIX
unset BASH_ENV ENV

# SeaBIOS already has per-variant incremental caches. If an external
# compiler command still uses sccache, do not reuse or populate its caches.
# Request-local controls leave the shared daemon and QEMU host build alone.
unset SCCACHE_RECACHE
export SCCACHE_BYPASS=1 SCCACHE_NO_CACHE=1 SCCACHE_DIRECT=false

SOURCE_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
SEABIOS_DIR="$(cd -- "$SEABIOS_DIR" && pwd -P)"
[[ -f "$SEABIOS_DIR/Makefile" ]] || {
    printf 'error: SeaBIOS source Makefile is missing: %s\n' "$SEABIOS_DIR" >&2
    exit 1
}
if [[ "$mode" == grub ]]; then
    expected=(seabios-grub.ELF)
elif [[ "$mode" == vgabios ]]; then
    expected=(
        vgabios.bin vgabios-cirrus.bin vgabios-stdvga.bin
        vgabios-vmware.bin vgabios-qxl.bin vgabios-virtio.bin
        vgabios-ramfb.bin vgabios-bochs-display.bin vgabios-ati.bin
    )
elif [[ "$mode" == ct1741 ]]; then
    expected=(seabios-ct1741.bin)
else
    expected=(bios.bin bios-256k.bin bios-microvm.bin ide-isa.rom)
    # Older direct callers may still request only the original four outputs.
    if (($# == 5)); then
        expected+=(bios-440bx.bin)
    fi
fi
if (($# != ${#expected[@]})); then
    printf 'error: incorrect number of SeaBIOS %s output paths\n' "$mode" >&2
    exit 2
fi
output_dir="$(dirname -- "$1")"
case "$output_dir" in
    /*) ;;
    *) output_dir="$PWD/$output_dir" ;;
esac
for name in "${expected[@]}"; do
    if [[ "$(basename -- "$1")" != "$name" ]]; then
        printf 'error: unexpected SeaBIOS output name: %s (expected %s)\n' "$1" "$name" >&2
        exit 2
    fi
    actual_dir="$(dirname -- "$1")"
    [[ "$actual_dir" == /* ]] || actual_dir="$PWD/$actual_dir"
    if [[ "$actual_dir" != "$output_dir" ]]; then
        printf 'error: SeaBIOS outputs must share one directory\n' >&2
        exit 2
    fi
    shift
done
mkdir -p "$output_dir"

if [[ "$mode" == ct1741 ]]; then
    dsp_source="$SEABIOS_DIR/firmware/ct1741"
    [[ -f "$dsp_source/Makefile" ]] || {
        printf 'error: CT1741 firmware source is missing from SeaBIOS: %s\n' "$dsp_source" >&2
        exit 1
    }
    # Keep the separate MCU build, but reuse a validated identical ROM.
    # Hash the precise inputs of the pinned standalone firmware Makefile.
    source "$SOURCE_DIR/scripts/whp-build/openbios-build-cache.bash"
    output="$output_dir/seabios-ct1741.bin"
    cache="$output_dir/.whp-ct1741-output-cache"
    signature="$({
        for file in Makefile command.c command.h main.c; do
            cksum "$dsp_source/$file" || exit 1
        done
        for tool in "$sdcc" "$makebin" "$MAKE_CMD"; do
            tool_path="$(command -v "$tool")" || exit 1
            cksum "$tool_path" || exit 1
        done
        cksum "$SOURCE_DIR/scripts/meson-build-seabios.bash" \
            "$SOURCE_DIR/scripts/whp-build/openbios-build-cache.bash" || exit 1
        printf 'PATH=%s\nSDCC_HOME=%s\nSDCC_INCLUDE=%s\nSDCC_LIB=%s\n' \
            "$PATH" "${SDCC_HOME:-}" "${SDCC_INCLUDE:-}" "${SDCC_LIB:-}"
    } | cksum)" || exit 1
    if [[ -f "$output" && "$(wc -c < "$output")" -eq 8192 ]] &&
       whp_openbios_cache_is_fresh "$cache" "$output" "$signature" \
           "${WHP_CT1741_FORCE_REBUILD:-0}"; then
        printf 'CT1741 unchanged; reusing %s\n' "$output"
        exit 0
    fi

    # On a cache miss use fresh private MCU objects, not x86 build state.
    work="$(mktemp -d "$output_dir/.ct1741.XXXXXX")"
    trap 'rm -rf -- "$work"' EXIT
    "$MAKE_CMD" -C "$dsp_source" "BUILD_DIR=$work" \
        "SDCC=$sdcc" "MAKEBIN=$makebin" all
    [[ "$(wc -c < "$work/ct1741.bin")" -eq 8192 ]] || {
        printf 'error: SeaBIOS CT1741 firmware must be exactly 8192 bytes\n' >&2
        exit 1
    }
    chmod 0644 "$work/ct1741.bin"
    if ! cmp -s "$work/ct1741.bin" "$output"; then
        mv -f "$work/ct1741.bin" "$output"
    fi
    whp_openbios_cache_write "$cache" "$output" "$signature"
    exit 0
fi

# Ninja enters this wrapper even on unchanged builds. Avoid starting
# recursive Make (and its compiler probes) when all inputs and ROMs match.
cache_signature()
{
    python3 "$SOURCE_DIR/roms/seabios-toolchain-id.py" --build-signature \
        "$SEABIOS_DIR" "$config_file" "$mode" "$MAKE_CMD" \
        "$SEABIOS_CROSS_COMPILE" "${SEABIOS_HOSTCC:-cc}" \
        "$SEABIOS_BUILD_ROOT" "$output_dir"
}

cache_record()
{
    local signature="$1" name
    printf 'INPUT=%s\n' "$signature"
    for name in "${expected[@]}"; do
        [[ -s "$output_dir/$name" ]] || return 1
        cksum "$output_dir/$name" || return 1
    done
}

cache="$SEABIOS_BUILD_ROOT/.whp-$mode-output-cache"
# Reject stale managed pins before returning a cached ROM.
if ! python3 "$SOURCE_DIR/roms/seabios-toolchain-id.py" \
        "$SEABIOS_CROSS_COMPILE" "${SEABIOS_HOSTCC:-cc}" >/dev/null; then
    rm -f -- "$cache"
    exit 1
fi
signature="$(cache_signature)" || signature=
if [[ "${WHP_SEABIOS_FORCE_REBUILD:-0}" != 0 ]]; then
    reason='forced rebuild'
elif [[ -z "$signature" ]]; then
    reason='input signature unavailable'
elif [[ ! -f "$cache" ]]; then
    reason='no previous successful cache record'
elif ! record="$(cache_record "$signature")"; then
    reason='missing or unreadable ROM output'
elif [[ "$(cat "$cache")" == "$record" ]]; then
    printf 'SeaBIOS %s unchanged; reusing generated ROMs\n' "$mode"
    exit 0
elif [[ "$(head -n 1 "$cache")" != "INPUT=$signature" ]]; then
    reason='firmware inputs or toolchain changed'
else
    reason='ROM output checksum changed'
fi
printf 'SeaBIOS %s: entering Make (%s)\n' "$mode" "$reason"

# Failed or dirty builds must never leave a reusable success record.
rm -f -- "$cache"

make_args=(
    -C "$SOURCE_DIR/roms"
    "SEABIOS_SOURCE_DIR=$SEABIOS_DIR"
    "SEABIOS_CROSS_PREFIX=$SEABIOS_CROSS_COMPILE"
    "SEABIOS_BUILD_ROOT=$SEABIOS_BUILD_ROOT"
    "SEABIOS_OUTPUT_DIR=$output_dir"
    "SEABIOS_HOSTCC=${SEABIOS_HOSTCC:-cc}"
    "BIOS_IRQ_ASM=$BIOS_IRQ_ASM"
    "BIOS_DEBUG_INFO=$BIOS_DEBUG_INFO"
    "WHP_SEABIOS_FORCE_REBUILD=${WHP_SEABIOS_FORCE_REBUILD:-0}"
    "SEABIOS_LINKER=$SEABIOS_LINKER"
    "SEABIOS_LINKER_PATH=$SEABIOS_LINKER_PATH"
)
if [[ "$mode" == grub ]]; then
    # Publish directly to the Meson output without rewriting a legacy alias.
    "$MAKE_CMD" "${make_args[@]}" "SEABIOS_GRUB_OUTPUT=seabios-grub.ELF" seabios-grub
elif [[ "$mode" == vgabios ]]; then
    "$MAKE_CMD" "${make_args[@]}" vgabios
else
    "$MAKE_CMD" "${make_args[@]}" bios
    if ((${#expected[@]} == 5)); then
        # The pinned SeaBIOS supports 440BX as well as i440FX/Q35.
        # Publish the same 256 KiB build, not a second compilation or
        # a copy of the unrelated prebuilt-only firmware.
        source_rom="$output_dir/bios-256k.bin"
        bx_rom="$output_dir/bios-440bx.bin"
        if [[ ! -f "$source_rom" || "$(wc -c < "$source_rom")" -ne 262144 ]]; then
            printf 'error: 440BX requires a generated 256 KiB SeaBIOS ROM\n' >&2
            exit 1
        fi
        if ! cmp -s "$source_rom" "$bx_rom"; then
            cp "$source_rom" "$bx_rom"
        fi
    fi
fi

for name in "${expected[@]}"; do
    [[ -f "$output_dir/$name" ]] || {
        printf 'error: SeaBIOS did not produce %s\n' "$output_dir/$name" >&2
        exit 1
    }
done

# Do not report success for a build whose known input signature changed.
final_signature="$(cache_signature)" || final_signature=
if [[ -n "$signature" && "$final_signature" != "$signature" ]]; then
    printf 'error: SeaBIOS %s inputs changed during compilation; rebuild with stable inputs\n' "$mode" >&2
    exit 1
fi
if [[ -n "$signature" && "$final_signature" == "$signature" ]] &&
   record="$(cache_record "$signature")"; then
    mkdir -p "$SEABIOS_BUILD_ROOT"
    tmp="$(mktemp "$cache.new.XXXXXX")"
    trap 'rm -f -- "$tmp"' EXIT
    printf '%s\n' "$record" > "$tmp"
    mv -f -- "$tmp" "$cache"
else
    printf 'SeaBIOS %s: output cache not saved (inputs changed or could not be verified)\n' "$mode" >&2
fi
