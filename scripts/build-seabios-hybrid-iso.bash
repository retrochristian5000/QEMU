#!/usr/bin/env bash
set -euo pipefail

if (( $# != 3 )); then
    printf 'usage: %s TOOL_CONFIG SEABIOS_GRUB_ELF OUTPUT_ISO\n' "$0" >&2
    exit 2
fi

tool_config="$1"
payload="$2"
output="$3"

[[ -f "$tool_config" ]] || {
    printf 'error: hybrid ISO tool configuration is missing: %s\n' "$tool_config" >&2
    exit 1
}
[[ -f "$payload" ]] || {
    printf 'error: GRUB-loadable SeaBIOS payload is missing: %s\n' "$payload" >&2
    exit 1
}

# shellcheck disable=SC1090
source "$tool_config"

legacy_grub_mkimage="${GRUB_MKIMAGE:-}"
GRUB_I386_MKIMAGE="${GRUB_I386_MKIMAGE:-${legacy_grub_mkimage:-i386-efi-grub-mkimage}}"
GRUB_X86_64_MKIMAGE="${GRUB_X86_64_MKIMAGE:-${legacy_grub_mkimage:-x86_64-elf-grub-mkimage}}"
GRUB_I386_MODULE_DIR="${GRUB_I386_MODULE_DIR:-${GRUB_I386_EFI_DIR:-}}"
GRUB_X86_64_MODULE_DIR="${GRUB_X86_64_MODULE_DIR:-${GRUB_X86_64_EFI_DIR:-}}"
GRUB_I386_INSTALL_PREFIX="${GRUB_I386_INSTALL_PREFIX:-${GRUB_I386_PREFIX:-}}"
GRUB_X86_64_INSTALL_PREFIX="${GRUB_X86_64_INSTALL_PREFIX:-${GRUB_X86_64_PREFIX:-}}"
XORRISO="${XORRISO:-xorriso}"
MFORMAT="${MFORMAT:-mformat}"
MMD="${MMD:-mmd}"
MCOPY="${MCOPY:-mcopy}"
: "${SEABIOS_BUILD_ROOT:?missing SEABIOS_BUILD_ROOT}"

vgabios="$SEABIOS_BUILD_ROOT/seabios-grub/vgabios.bin"
[[ -f "$vgabios" ]] || {
    printf 'error: GRUB framebuffer VGA BIOS is missing: %s\n' "$vgabios" >&2
    exit 1
}

require_tool()
{
    local name="$1"
    local value="$2"

    command -v "$value" >/dev/null 2>&1 || {
        printf 'error: %s tool was not found: %s\n' "$name" "$value" >&2
        return 1
    }
}

require_tool GRUB_I386_MKIMAGE "$GRUB_I386_MKIMAGE"
require_tool GRUB_X86_64_MKIMAGE "$GRUB_X86_64_MKIMAGE"
require_tool XORRISO "$XORRISO"
require_tool MFORMAT "$MFORMAT"
require_tool MMD "$MMD"
require_tool MCOPY "$MCOPY"
require_tool PYTHON "${PYTHON:-python3}"

verify_seabios_payload()
{
    local image="$1"

    "${PYTHON:-python3}" - "$image" <<'PY'
import pathlib
import struct
import sys

path = pathlib.Path(sys.argv[1])
data = path.read_bytes()
if len(data) < 52 or data[:4] != b'\x7fELF':
    raise SystemExit(f'{path}: SeaBIOS payload is not ELF')
if data[4] != 1 or data[5] != 1:
    raise SystemExit(f'{path}: SeaBIOS payload must be little-endian ELF32')
if struct.unpack_from('<H', data, 18)[0] != 3:
    raise SystemExit(f'{path}: SeaBIOS payload must target EM_386')
entry = struct.unpack_from('<I', data, 24)[0]
if entry == 0:
    raise SystemExit(f'{path}: SeaBIOS payload has no ELF entry point')

magic = 0x1BADB002
window = data[:8192]
for offset in range(0, max(0, len(window) - 11), 4):
    got_magic, flags, checksum = struct.unpack_from('<III', window, offset)
    if got_magic == magic and ((got_magic + flags + checksum) & 0xffffffff) == 0:
        break
else:
    raise SystemExit(f'{path}: SeaBIOS payload has no valid Multiboot-1 header')

print(f'SeaBIOS handoff ABI: ELF32/i386 entry=0x{entry:08x} multiboot@0x{offset:x}')
PY
}

verify_efi_image()
{
    local image="$1"
    local expected_machine="$2"
    local expected_magic="$3"
    local label="$4"

    "${PYTHON:-python3}" - "$image" "$expected_machine" "$expected_magic" "$label" <<'PY'
import pathlib
import struct
import sys

path = pathlib.Path(sys.argv[1])
expected_machine = int(sys.argv[2], 0)
expected_magic = int(sys.argv[3], 0)
label = sys.argv[4]
data = path.read_bytes()

if len(data) < 0x40 or data[:2] != b'MZ':
    raise SystemExit(f'{label}: missing DOS MZ header')
peoff = struct.unpack_from('<I', data, 0x3c)[0]
if peoff > len(data) - 24 or data[peoff:peoff + 4] != b'PE\0\0':
    raise SystemExit(f'{label}: missing PE/COFF signature')
machine = struct.unpack_from('<H', data, peoff + 4)[0]
size_optional = struct.unpack_from('<H', data, peoff + 20)[0]
optional = peoff + 24
if size_optional < 70 or optional > len(data) - size_optional:
    raise SystemExit(f'{label}: truncated PE optional header')
magic = struct.unpack_from('<H', data, optional)[0]
subsystem = struct.unpack_from('<H', data, optional + 68)[0]

if machine != expected_machine:
    raise SystemExit(
        f'{label}: PE machine 0x{machine:04x} != expected 0x{expected_machine:04x}'
    )
if magic != expected_magic:
    raise SystemExit(
        f'{label}: optional-header magic 0x{magic:04x} != expected 0x{expected_magic:04x}'
    )
if subsystem != 10:
    raise SystemExit(f'{label}: PE subsystem {subsystem} is not EFI application (10)')

print(
    f'{label} ABI: machine=0x{machine:04x} optional=0x{magic:04x} subsystem=EFI_APPLICATION'
)
PY
}

verify_seabios_payload "$payload"

homebrew_prefix="${HOMEBREW_PREFIX:-}"
if [[ -z "$homebrew_prefix" ]] && command -v brew >/dev/null 2>&1; then
    homebrew_prefix="$(brew --prefix 2>/dev/null || true)"
fi

find_grub_module_dir_under_prefix()
{
    local prefix="$1"
    local target_triple="$2"
    local format="$3"
    local dir

    [[ -n "$prefix" ]] || return 1

    for dir in \
        "$prefix/lib/$target_triple/grub/$format" \
        "$prefix/$target_triple/lib/grub/$format" \
        "$prefix/lib/grub/$format"; do
        if [[ -f "$dir/moddep.lst" ]]; then
            printf '%s\n' "$dir"
            return 0
        fi
    done

    return 1
}

resolve_grub_module_dir()
{
    local configured="$1"
    local configured_install_prefix="$2"
    local target_triple="$3"
    local format="$4"
    local formula="$5"
    local formula_prefix=
    local dir=

    if [[ -n "$configured" ]]; then
        [[ -f "$configured/moddep.lst" ]] || {
            printf 'error: GRUB %s module directory has no moddep.lst: %s\n' \
                "$format" "$configured" >&2
            return 1
        }
        printf '%s\n' "$configured"
        return 0
    fi

    if [[ -n "$configured_install_prefix" ]]; then
        dir="$(find_grub_module_dir_under_prefix \
            "$configured_install_prefix" "$target_triple" "$format" || true)"
        if [[ -n "$dir" ]]; then
            printf '%s\n' "$dir"
            return 0
        fi
        printf 'error: GRUB %s install prefix has no matching module tree: %s\n' \
            "$format" "$configured_install_prefix" >&2
        return 1
    fi

    # Ask Homebrew for the formula's stable opt prefix first. This avoids the
    # versioned Cellar path compiled into a particular bottle and survives
    # formula upgrades without retaining an obsolete GRUB module directory.
    if command -v brew >/dev/null 2>&1; then
        formula_prefix="$(brew --prefix "$formula" 2>/dev/null || true)"
        if [[ -n "$formula_prefix" ]]; then
            dir="$(find_grub_module_dir_under_prefix \
                "$formula_prefix" "$target_triple" "$format" || true)"
            if [[ -n "$dir" ]]; then
                printf '%s\n' "$dir"
                return 0
            fi
        fi
    fi

    if [[ -n "$homebrew_prefix" ]]; then
        for formula_prefix in \
            "$homebrew_prefix/opt/$formula" \
            "$homebrew_prefix"; do
            dir="$(find_grub_module_dir_under_prefix \
                "$formula_prefix" "$target_triple" "$format" || true)"
            if [[ -n "$dir" ]]; then
                printf '%s\n' "$dir"
                return 0
            fi
        done
    fi

    return 0
}

i386_module_dir="$(resolve_grub_module_dir \
    "$GRUB_I386_MODULE_DIR" "$GRUB_I386_INSTALL_PREFIX" \
    i386-none-elf i386-efi i686-elf-grub)"
x86_64_module_dir="$(resolve_grub_module_dir \
    "$GRUB_X86_64_MODULE_DIR" "$GRUB_X86_64_INSTALL_PREFIX" \
    x86_64-elf x86_64-efi x86_64-elf-grub)"

if [[ -z "$i386_module_dir" &&
      "$(basename "$GRUB_I386_MKIMAGE")" == i686-elf-grub-mkimage ]]; then
    printf '%s\n' \
        'error: i686-elf-grub is a PC-platform GRUB build and has no i386-efi module tree.' \
        'Use the WHP IA32 EFI bootstrap or set GRUB_I386_MKIMAGE plus GRUB_I386_MODULE_DIR.' >&2
    exit 1
fi

if [[ -z "$x86_64_module_dir" &&
      "$(basename "$GRUB_X86_64_MKIMAGE")" == x86_64-elf-grub-mkimage ]]; then
    printf '%s\n' \
        'error: x86_64-elf-grub was selected but its x86_64-efi module tree could not be located.' \
        'Set GRUB_X86_64_MODULE_DIR or GRUB_X86_64_INSTALL_PREFIX to the active GRUB installation.' >&2
    exit 1
fi

work="$(mktemp -d "${TMPDIR:-/tmp}/whp-seabios-iso.XXXXXX")"
output_work=
trap 'rm -rf "$work"; if [[ -n "$output_work" ]]; then rm -rf "$output_work"; fi' EXIT

iso_root="$work/iso"
esp="$iso_root/EFI/efiboot.img"
efi_dir="$iso_root/EFI/BOOT"
grub_dir="$iso_root/boot/grub"
seabios_dir="$iso_root/boot/seabios"
early_cfg="$work/early.cfg"

mkdir -p "$efi_dir" "$grub_dir" "$seabios_dir" "$(dirname "$output")"
cp "$payload" "$seabios_dir/seabios-grub.elf"
cp "$vgabios" "$seabios_dir/seabios-grub-vgabios.bin"

cat > "$grub_dir/grub.cfg" <<'EOF'
set default=0
set timeout=5

menuentry "SeaBIOS legacy environment" {
    # EFI GRUB already owns a working GOP framebuffer. Preserve that mode so
    # Multiboot reports its address, pitch, dimensions, bpp, and RGB masks.
    set gfxpayload=keep
    if multiboot /boot/seabios/seabios-grub.elf; then
        if module /boot/seabios/seabios-grub-vgabios.bin name=vgaroms/whp-grub-framebuffer.rom; then
            boot
        else
            echo "SeaBIOS VGA module could not be loaded"
        fi
    else
        echo "SeaBIOS Multiboot payload could not be loaded"
    fi
}
EOF

# Search for this exact handoff, not an unrelated disk's grub.cfg.
marker="$("${PYTHON:-python3}" - "$seabios_dir/seabios-grub.elf" \
    "$seabios_dir/seabios-grub-vgabios.bin" "$grub_dir/grub.cfg" <<'PYHASH'
import hashlib
import pathlib
import sys

digest = hashlib.sha256()
for name in sys.argv[1:]:
    data = pathlib.Path(name).read_bytes()
    digest.update(len(data).to_bytes(8, "little"))
    digest.update(data)
print("whp-" + digest.hexdigest()[:32] + ".id")
PYHASH
)"
printf '%s\n' "$marker" > "$seabios_dir/$marker"

cat > "$early_cfg" <<EOF
if search --no-floppy --file --set=whp_root /boot/seabios/$marker; then
    set root=\$whp_root
    set prefix=(\$root)/boot/grub
    configfile /boot/grub/grub.cfg
else
    echo "WHP SeaBIOS handoff files not found"
fi
EOF

modules=(
    part_gpt part_msdos fat iso9660
    search search_fs_file
    normal configfile echo
    multiboot multiboot2
    reboot halt
)

build_efi()
{
    local mkimage="$1"
    local format="$2"
    local target="$3"
    local module_dir="$4"
    local args=(-O "$format" -o "$target" -p /boot/grub -c "$early_cfg")

    if [[ -n "$module_dir" ]]; then
        args+=(-d "$module_dir")
    fi
    "$mkimage" "${args[@]}" "${modules[@]}"
}

build_efi "$GRUB_I386_MKIMAGE" i386-efi "$efi_dir/BOOTIA32.EFI" \
    "$i386_module_dir"
build_efi "$GRUB_X86_64_MKIMAGE" x86_64-efi "$efi_dir/BOOTX64.EFI" \
    "$x86_64_module_dir"

# Keep each firmware-facing ABI explicit. SeaBIOS remains a 32-bit Multiboot
# payload even when the platform firmware and GRUB frontend are x86-64 UEFI.
verify_efi_image "$efi_dir/BOOTIA32.EFI" 0x014c 0x010b BOOTIA32.EFI
verify_efi_image "$efi_dir/BOOTX64.EFI" 0x8664 0x020b BOOTX64.EFI

"${PYTHON:-python3}" - "$esp" "$efi_dir/BOOTIA32.EFI" \
    "$efi_dir/BOOTX64.EFI" "$grub_dir/grub.cfg" \
    "$seabios_dir/seabios-grub.elf" "$seabios_dir/seabios-grub-vgabios.bin" \
    "$seabios_dir/$marker" <<'PY'
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
mib = 1024 * 1024
files = sum(pathlib.Path(name).stat().st_size for name in sys.argv[2:])
size = max(8 * mib, ((files + 2 * mib + mib - 1) // mib) * mib)
if size > 31 * mib:
    raise SystemExit("SeaBIOS EFI partition exceeds the supported El Torito size")
with path.open('wb') as stream:
    stream.truncate(size)
PY

"$MFORMAT" -i "$esp" -v WHPSEABIOS ::
"$MMD" -i "$esp" ::/EFI
"$MMD" -i "$esp" ::/EFI/BOOT
# USB firmware may expose the FAT partition but not the optical filesystem.
# Both boot paths need the complete handoff, not only the EFI applications.
"$MMD" -i "$esp" ::/boot
"$MMD" -i "$esp" ::/boot/grub
"$MMD" -i "$esp" ::/boot/seabios

copy_to_esp()
{
    local relative="$1"
    "$MCOPY" -i "$esp" "$iso_root/$relative" "::/$relative"
    "$MCOPY" -i "$esp" "::/$relative" "$work/readback"
    cmp "$iso_root/$relative" "$work/readback" || {
        printf 'error: incomplete EFI partition file: %s\n' "$relative" >&2
        return 1
    }
    rm -f "$work/readback"
}

for relative in EFI/BOOT/BOOTIA32.EFI EFI/BOOT/BOOTX64.EFI \
    boot/grub/grub.cfg boot/seabios/seabios-grub.elf \
    boot/seabios/seabios-grub-vgabios.bin "boot/seabios/$marker"; do
    copy_to_esp "$relative"
done

# Stage on the output filesystem so faults preserve the last valid image.
output_work="$(mktemp -d "$(dirname "$output")/.whp-seabios-iso.XXXXXX")"
staged="$output_work/hybrid.iso"
"$XORRISO" -as mkisofs \
    -R -J -V WHP_SEABIOS \
    -o "$staged" \
    -e EFI/efiboot.img \
    -no-emul-boot \
    -efi-boot-part --efi-boot-image \
    "$iso_root"

# Independently confirm that the catalog points at the complete FAT image.
"${PYTHON:-python3}" - "$staged" "$esp" <<'PYVERIFY'
import pathlib
import struct
import sys
import uuid
import zlib

iso_path, esp_path = map(pathlib.Path, sys.argv[1:])
esp = esp_path.read_bytes()
sector = 2048
size = iso_path.stat().st_size

def fail(message):
    raise SystemExit("hybrid ISO: " + message)

with iso_path.open("rb") as f:
    def read_lba(lba):
        if lba < 0 or (lba + 1) * sector > size:
            fail("LBA outside image")
        f.seek(lba * sector)
        return f.read(sector)

    catalog = None
    primary = terminated = False
    for lba in range(16, min(size // sector, 16 + 128)):
        block = read_lba(lba)
        if block[1:6] != b"CD001" or block[6] != 1:
            fail("invalid ISO volume descriptor")
        if block[0] == 1:
            primary = True
        if block[0] == 0 and block[7:39].rstrip(b" \0") == b"EL TORITO SPECIFICATION":
            catalog = struct.unpack_from("<I", block, 71)[0]
        if block[0] == 255:
            terminated = True
            break
    if not primary or not terminated or not catalog:
        fail("missing primary/terminator/El Torito descriptors")
    c = read_lba(catalog)
    if c[0] != 1 or c[30:32] != b"\x55\xaa" or sum(struct.unpack_from("<16H", c)) & 0xffff:
        fail("invalid boot catalog validation entry")
    entries = [(c[1], c[32:64])]
    offset = 64
    while offset + 32 <= len(c) and c[offset] in (0x90, 0x91):
        platform, count = c[offset + 1], struct.unpack_from("<H", c, offset + 2)[0]
        final = c[offset] == 0x91
        offset += 32
        if offset + count * 32 > len(c):
            fail("boot catalog entries exceed checked sector")
        for _ in range(count):
            entries.append((platform, c[offset:offset + 32]))
            offset += 32
        if final:
            break
    candidates = []
    for platform, entry in entries:
        if platform == 0xef and entry[:2] == b"\x88\x00":
            count, lba = struct.unpack_from("<HI", entry, 6)
            if count not in (0, 1, len(esp) // 512):
                fail("EFI boot image size disagrees with FAT partition")
            candidates.append(lba)
    if not candidates:
        fail("missing bootable no-emulation EFI entry")
    for lba in candidates:
        if lba and lba * sector + len(esp) <= size:
            f.seek(lba * sector)
            if f.read(len(esp)) == esp:
                break
    else:
        fail("no EFI catalog entry points at the complete FAT partition")

    # The USB route uses the same bytes as a 512-byte-sector GPT ESP.
    # Confirm it aliases the optical boot image rather than a stale copy.
    f.seek(512)
    gpt = f.read(512)
    if gpt[:8] != b"EFI PART":
        fail("missing GPT header for USB boot")
    header_size, header_crc = struct.unpack_from("<II", gpt, 12)
    if not 92 <= header_size <= 512:
        fail("invalid GPT header size")
    checked = bytearray(gpt[:header_size])
    checked[16:20] = b"\0" * 4
    if zlib.crc32(checked) != header_crc:
        fail("invalid GPT header checksum")
    table_lba, count, entry_size, table_crc = struct.unpack_from("<QIII", gpt, 72)
    table_bytes = count * entry_size
    if (not count or entry_size < 128 or table_lba < 2 or
            table_bytes > 1024 * 1024 or table_lba * 512 + table_bytes > size):
        fail("invalid GPT partition table bounds")
    f.seek(table_lba * 512)
    table = f.read(table_bytes)
    if zlib.crc32(table) != table_crc:
        fail("invalid GPT partition table checksum")
    efi_guid = uuid.UUID("c12a7328-f81f-11d2-ba4b-00a0c93ec93b").bytes_le
    for pos in range(0, len(table), entry_size):
        if table[pos:pos + 16] == efi_guid:
            first, last = struct.unpack_from("<QQ", table, pos + 32)
            if first == lba * 4 and last == first + len(esp) // 512 - 1:
                break
    else:
        fail("GPT EFI partition does not match the optical boot image")
print("Verified El Torito and GPT EFI entries point at the complete FAT image")
PYVERIFY

mv -f "$staged" "$output"
printf 'Hybrid x86 UEFI SeaBIOS ISO: %s\n' "$output"
