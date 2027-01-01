#!/usr/bin/env bash
set -euo pipefail

root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
config_tool="$root/scripts/whp-config/config.py"
prepare="$root/scripts/whp-build/prepare-seabios-grub.bash"
targets="$root/scripts/whp-build/build-targets.bash"
meson="$root/pc-bios/meson.build"
iso_builder="$root/scripts/build-seabios-hybrid-iso.sh"
iso_implementation="$root/scripts/build-seabios-hybrid-iso.bash"
bootstrap_test="$root/scripts/tests/test-i386-efi-grub-bootstrap.bash"

menu_dump="$(python3 "$config_tool" --dump-menu)"
grep -Fq 'BUILD_SEABIOS_HYBRID_ISO=n' <<<"$menu_dump"
grep -Fq "Option('BUILD_SEABIOS_HYBRID_ISO', 'Firmware', 'Build hybrid x86 UEFI SeaBIOS ISO', 'bool', 'n')" "$config_tool"
grep -Fq 'BUILD_SEABIOS_HYBRID_ISO' "$prepare"
grep -Fq '.whp-seabios-hybrid-iso.env' "$prepare"
grep -Fq "printf 'SEABIOS_BUILD_ROOT=%q" "$prepare"
grep -Fq 'GRUB_I386_MKIMAGE' "$prepare"
grep -Fq 'GRUB_X86_64_MKIMAGE' "$prepare"
grep -Fq 'GRUB_I386_MODULE_DIR' "$prepare"
grep -Fq 'GRUB_X86_64_MODULE_DIR' "$prepare"
grep -Fq 'GRUB_I386_INSTALL_PREFIX' "$prepare"
grep -Fq 'GRUB_X86_64_INSTALL_PREFIX' "$prepare"
grep -Fq 'GRUB_I386_BOOTSTRAP' "$prepare"
grep -Fq 'bootstrap-i386-efi-grub.sh' "$prepare"
grep -Fq 'HOMEBREW_PREFIX' "$prepare"
grep -Fq 'BUILD_SEABIOS_HYBRID_ISO' "$targets"
grep -Fq 'whp-seabios-hybrid-iso' "$meson"
[[ -f "$iso_builder" ]] || {
    printf 'hybrid SeaBIOS ISO builder is missing: %s\n' "$iso_builder" >&2
    exit 1
}
[[ -f "$bootstrap_test" ]] || {
    printf 'IA32 EFI GRUB bootstrap test is missing: %s\n' "$bootstrap_test" >&2
    exit 1
}
# The dedicated GRUB workflow runs the separate bootstrap test. Keep this
# ISO test independent of host compilers and Make selection.

grep -Fq 'i386-efi-grub-mkimage' "$iso_implementation"
grep -Fq 'x86_64-elf-grub-mkimage' "$iso_implementation"
grep -Fq 'GRUB_I386_MODULE_DIR' "$iso_implementation"
grep -Fq 'GRUB_X86_64_MODULE_DIR' "$iso_implementation"
grep -Fq 'GRUB_I386_INSTALL_PREFIX' "$iso_implementation"
grep -Fq 'GRUB_X86_64_INSTALL_PREFIX' "$iso_implementation"
grep -Fq 'brew --prefix "$formula"' "$iso_implementation"
grep -Fq 'moddep.lst' "$iso_implementation"
grep -Fq 'i386-none-elf i386-efi' "$iso_implementation"
grep -Fq 'x86_64-efi' "$iso_implementation"
grep -Fq 'BOOTIA32.EFI' "$iso_implementation"
grep -Fq 'BOOTX64.EFI' "$iso_implementation"
grep -Fq 'verify_seabios_payload' "$iso_implementation"
grep -Fq 'verify_efi_image' "$iso_implementation"
grep -Fq '0x014c 0x010b BOOTIA32.EFI' "$iso_implementation"
grep -Fq '0x8664 0x020b BOOTX64.EFI' "$iso_implementation"
grep -Fq 'EFI/efiboot.img' "$iso_implementation"
grep -Fq 'seabios-grub/vgabios.bin' "$iso_implementation"
grep -Fq 'set gfxpayload=keep' "$iso_implementation"
grep -Fq 'name=vgaroms/whp-grub-framebuffer.rom' "$iso_implementation"
grep -Fq -- '-efi-boot-part' "$iso_implementation"
grep -Fq -- '--efi-boot-image' "$iso_implementation"
if grep -Fq 'lib/i686-elf/grub/i386-efi' "$prepare"; then
    printf 'preparation still records the obsolete Homebrew i686 module path\n' >&2
    exit 1
fi

scratch="$(mktemp -d "${TMPDIR:-/tmp}/seabios-hybrid-iso.XXXXXX")"
trap 'rm -rf "$scratch"' EXIT
seabios_build_root="$scratch/firmware-build/seabios"
homebrew_prefix="$scratch/homebrew"
i386_modules="$scratch/grub-i386/lib/grub/i386-efi"
x86_64_formula_prefix="$homebrew_prefix/opt/x86_64-elf-grub"
x86_64_modules="$x86_64_formula_prefix/lib/x86_64-elf/grub/x86_64-efi"
mkdir -p "$scratch/bin" "$scratch/build" "$seabios_build_root/seabios-grub" \
    "$i386_modules" "$x86_64_modules"
python3 - "$scratch/seabios-grub.elf" <<'PY'
import pathlib
import struct
import sys

path = pathlib.Path(sys.argv[1])
data = bytearray(4096)
data[:4] = b'\x7fELF'
data[4] = 1
data[5] = 1
data[6] = 1
struct.pack_into('<H', data, 16, 2)
struct.pack_into('<H', data, 18, 3)
struct.pack_into('<I', data, 20, 1)
struct.pack_into('<I', data, 24, 0x00100000)
struct.pack_into('<H', data, 40, 52)
magic = 0x1BADB002
flags = 0
checksum = (-magic - flags) & 0xffffffff
struct.pack_into('<III', data, 64, magic, flags, checksum)
path.write_bytes(data)
PY
printf '\x55\xaaGRUB-framebuffer-vgabios\n' > "$seabios_build_root/seabios-grub/vgabios.bin"
: > "$i386_modules/moddep.lst"
: > "$x86_64_modules/moddep.lst"

cat > "$scratch/bin/grub-mkimage" <<'SCRIPT'
#!/usr/bin/env bash
set -euo pipefail
printf '%s\n' "$*" >> "$WHP_ISO_TEST_MKIMAGE_LOG"
out=
format=
while (( $# )); do
    case "$1" in
        -o) out="$2"; shift 2 ;;
        -O) format="$2"; shift 2 ;;
        -c) cp "$2" "$WHP_ISO_TEST_MKIMAGE_LOG.early"; shift 2 ;;
        *) shift ;;
    esac
done
[[ -n "$out" && -n "$format" ]]
python3 - "$out" "$format" <<'PY'
import pathlib
import struct
import sys

path = pathlib.Path(sys.argv[1])
fmt = sys.argv[2]
try:
    machine, magic, opt_size = {
        'i386-efi': (0x014c, 0x010b, 0x00e0),
        'x86_64-efi': (0x8664, 0x020b, 0x00f0),
    }[fmt]
except KeyError:
    raise SystemExit(f'unsupported test EFI format: {fmt}')

data = bytearray(512)
data[:2] = b'MZ'
peoff = 0x80
struct.pack_into('<I', data, 0x3c, peoff)
data[peoff:peoff + 4] = b'PE\0\0'
struct.pack_into('<HHIIIHH', data, peoff + 4,
                 machine, 0, 0, 0, 0, opt_size, 0x0202)
optional = peoff + 24
struct.pack_into('<H', data, optional, magic)
struct.pack_into('<H', data, optional + 68, 10)
path.write_bytes(data)
PY
SCRIPT

cat > "$scratch/bin/brew" <<'SCRIPT'
#!/usr/bin/env bash
set -euo pipefail
[[ "${1:-}" == --prefix ]] || exit 2
case "${2:-}" in
    '') printf '%s\n' "$WHP_TEST_HOMEBREW_PREFIX" ;;
    x86_64-elf-grub) printf '%s\n' "$WHP_TEST_X86_64_GRUB_PREFIX" ;;
    i686-elf-grub) printf '%s\n' "$WHP_TEST_I686_GRUB_PREFIX" ;;
    *) exit 1 ;;
esac
SCRIPT

cat > "$scratch/bin/mformat" <<'SCRIPT'
#!/usr/bin/env bash
set -euo pipefail
printf 'mformat %s\n' "$*" >> "$WHP_ISO_TEST_MTOOLS_LOG"
SCRIPT

cat > "$scratch/bin/mmd" <<'SCRIPT'
#!/usr/bin/env bash
set -euo pipefail
printf 'mmd %s\n' "$*" >> "$WHP_ISO_TEST_MTOOLS_LOG"
SCRIPT

cat > "$scratch/bin/mcopy" <<'SCRIPT'
#!/usr/bin/env bash
set -euo pipefail
printf 'mcopy %s\n' "$*" >> "$WHP_ISO_TEST_MTOOLS_LOG"
[[ "$1" == -i ]]
store="$WHP_ISO_TEST_MTOOLS_LOG.files"
if [[ "$3" == ::/* ]]; then
    cp "$store/${3#::/}" "$4"
else
    dest="$store/${4#::/}"
    mkdir -p "$(dirname "$dest")"
    cp "$3" "$dest"
fi
SCRIPT

cat > "$scratch/bin/xorriso" <<'SCRIPT'
#!/usr/bin/env bash
set -euo pipefail
printf '%s\n' "$*" > "$WHP_ISO_TEST_XORRISO_LOG"
out=
for (( i=1; i <= $#; i++ )); do
    if [[ "${!i}" == -o ]]; then
        j=$((i + 1))
        out="${!j}"
        break
    fi
done
[[ -n "$out" ]]
root="${!#}"
find "$root" -type f -print | sort > "$WHP_ISO_TEST_TREE_LOG"
cat "$root/boot/grub/grub.cfg" > "$WHP_ISO_TEST_GRUB_CFG_LOG"
if [[ ${WHP_TEST_BAD_ISO:-0} == 1 ]]; then
    printf 'broken ISO also returns success\n' > "$out"
    exit 0
fi
python3 - "$out" "$root/EFI/efiboot.img" <<'PY'
import pathlib
import struct
import sys
import uuid
import zlib
out, esp = map(pathlib.Path, sys.argv[1:])
data = bytearray(20 * 2048)
for lba, kind in ((16, 1), (17, 0), (18, 255)):
    at = lba * 2048
    data[at:at+7] = bytes((kind,)) + b'CD001\x01'
at = 17 * 2048
data[at+7:at+30] = b'EL TORITO SPECIFICATION'
struct.pack_into('<I', data, at+71, 19)
at = 19 * 2048
data[at:at+2] = b'\x01\xef'
data[at+30:at+32] = b'\x55\xaa'
struct.pack_into('<H', data, at+28, -sum(struct.unpack_from('<16H', data, at)) & 0xffff)
data[at+32:at+34] = b'\x88\x00'
struct.pack_into('<HI', data, at+38, esp.stat().st_size // 512, 20)
# Minimal primary GPT entry referencing precisely the same 512-byte extent.
table = bytearray(128)
table[:16] = uuid.UUID("c12a7328-f81f-11d2-ba4b-00a0c93ec93b").bytes_le
struct.pack_into("<QQ", table, 32, 80, 80 + esp.stat().st_size // 512 - 1)
data[1024:1152] = table
header = bytearray(92)
header[:8] = b"EFI PART"
struct.pack_into("<II", header, 8, 0x10000, 92)
struct.pack_into("<QIII", header, 72, 2, 1, 128, zlib.crc32(table))
struct.pack_into("<I", header, 16, zlib.crc32(header))
data[512:604] = header
out.write_bytes(data + esp.read_bytes())
PY
SCRIPT
chmod +x "$scratch/bin/"*

cat > "$scratch/tools.env" <<EOF
GRUB_MKIMAGE=$scratch/bin/grub-mkimage
GRUB_I386_MODULE_DIR=$i386_modules
HOMEBREW_PREFIX=$homebrew_prefix
XORRISO=$scratch/bin/xorriso
MFORMAT=$scratch/bin/mformat
MMD=$scratch/bin/mmd
MCOPY=$scratch/bin/mcopy
SEABIOS_BUILD_ROOT=$seabios_build_root
EOF

run_iso() {
PATH="$scratch/bin:$PATH" \
WHP_TEST_HOMEBREW_PREFIX="$homebrew_prefix" \
WHP_TEST_X86_64_GRUB_PREFIX="$x86_64_formula_prefix" \
WHP_TEST_I686_GRUB_PREFIX="$homebrew_prefix/opt/i686-elf-grub" \
WHP_ISO_TEST_MKIMAGE_LOG="$scratch/mkimage.log" \
WHP_ISO_TEST_MTOOLS_LOG="$scratch/mtools.log" \
WHP_ISO_TEST_XORRISO_LOG="$scratch/xorriso.log" \
WHP_ISO_TEST_TREE_LOG="$scratch/tree.log" \
WHP_ISO_TEST_GRUB_CFG_LOG="$scratch/grub.cfg.log" \
bash "$iso_builder" "$scratch/tools.env" \
    "$scratch/seabios-grub.elf" "$scratch/build/whp-seabios-hybrid.iso"
}
run_iso

[[ -f "$scratch/build/whp-seabios-hybrid.iso" ]]
grep -F -- '-O i386-efi' "$scratch/mkimage.log" | grep -Fq -- "-d $i386_modules"
grep -F -- '-O x86_64-efi' "$scratch/mkimage.log" | grep -Fq -- "-d $x86_64_modules"
grep -Fq 'BOOTIA32.EFI' "$scratch/mkimage.log"
grep -Fq 'BOOTX64.EFI' "$scratch/mkimage.log"
grep -Fq 'multiboot' "$scratch/mkimage.log"
grep -Fq 'iso9660' "$scratch/mkimage.log"
grep -Fq 'search_fs_file' "$scratch/mkimage.log"
grep -Fq 'EFI/efiboot.img' "$scratch/xorriso.log"
grep -Fq -- '-efi-boot-part --efi-boot-image' "$scratch/xorriso.log"
grep -Fq '/boot/seabios/seabios-grub.elf' "$scratch/grub.cfg.log"
grep -Fq 'set gfxpayload=keep' "$scratch/grub.cfg.log"
grep -Fq 'multiboot /boot/seabios/seabios-grub.elf' "$scratch/grub.cfg.log"
grep -Fq 'module /boot/seabios/seabios-grub-vgabios.bin name=vgaroms/whp-grub-framebuffer.rom' "$scratch/grub.cfg.log"
grep -Fq 'seabios-grub.elf' "$scratch/tree.log"
grep -Fq 'seabios-grub-vgabios.bin' "$scratch/tree.log"

# Both firmware paths must see the exact same config, payload and VGA module.
fat="$scratch/mtools.log.files"
cmp "$scratch/seabios-grub.elf" "$fat/boot/seabios/seabios-grub.elf"
cmp "$seabios_build_root/seabios-grub/vgabios.bin" "$fat/boot/seabios/seabios-grub-vgabios.bin"
cmp "$scratch/grub.cfg.log" "$fat/boot/grub/grub.cfg"
marker="$(basename "$(find "$fat/boot/seabios" -name 'whp-*.id' -print)")"
[[ "$marker" == whp-*.id ]]
grep -Fq "/boot/seabios/$marker" "$scratch/mkimage.log.early"
grep -Fq 'set prefix=($root)/boot/grub' "$scratch/mkimage.log.early"
cp "$scratch/build/whp-seabios-hybrid.iso" "$scratch/prior.iso"
if WHP_TEST_BAD_ISO=1 run_iso >"$scratch/bad.log" 2>&1; then
    printf 'accepted invalid ISO after writer exited zero\n' >&2
    exit 1
fi
grep -Fq 'hybrid ISO:' "$scratch/bad.log"
cmp "$scratch/prior.iso" "$scratch/build/whp-seabios-hybrid.iso"

cat > "$scratch/bin/ninja" <<'SCRIPT'
#!/bin/sh
printf '%s\n' "$@" > "$WHP_ISO_TEST_TARGET_LOG"
SCRIPT
chmod +x "$scratch/bin/ninja"

BUILD_DIR="$scratch/qemu-build" \
BUILD_TARGETS=qemu-img \
BUILD_OPENBIOS=0 \
BUILD_SEABIOS=0 \
BUILD_SEABIOS_GRUB=0 \
BUILD_SEABIOS_HYBRID_ISO=1 \
INSTALL=0 JOBS=1 RUN_TESTS=0 \
NINJA_CMD="$scratch/bin/ninja" MAKE_CMD= \
WHP_ISO_TEST_TARGET_LOG="$scratch/target.log" \
bash -c 'set -euo pipefail; source "$1"; whp_build_targets' _ "$targets"
grep -Fxq 'whp-seabios-hybrid-iso' "$scratch/target.log"

# An opt-in integration test exercises the real FAT/ISO tools while keeping
# the EFI images synthetic; this does not claim that GRUB or SeaBIOS boot.
if [[ ${WHP_ISO_TEST_REAL_TOOLS:-0} == 1 ]]; then
    real_xorriso="$(command -v xorriso)"
    real_mformat="$(command -v mformat)"
    real_mmd="$(command -v mmd)"
    real_mcopy="$(command -v mcopy)"
    {
        printf 'XORRISO=%q\n' "$real_xorriso"
        printf 'MFORMAT=%q\n' "$real_mformat"
        printf 'MMD=%q\n' "$real_mmd"
        printf 'MCOPY=%q\n' "$real_mcopy"
    } >> "$scratch/tools.env"
    run_iso
    "$real_xorriso" -indev "$scratch/build/whp-seabios-hybrid.iso" \
        -report_el_torito plain -report_system_area plain
fi

printf 'hybrid x86 UEFI SeaBIOS stable GRUB module wiring: verified\n'
