#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Stage and boot-test the Linux x86-64 CI build without installing it.
set -euo pipefail

if [[ $# -ne 3 ]]; then
    echo "Usage: $0 BUILD_DIR FIRMWARE_DIR OUTPUT_DIR" >&2
    exit 2
fi
build=$(realpath "$1")
firmware=$(realpath "$2")
mkdir -p "$3"
output=$(realpath "$3")
source_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
name=qemu-system-i386-linux-x86_64

if [[ $(uname -s) != Linux || $(uname -m) != x86_64 ]]; then
    echo "The $name package must be built on Linux x86-64." >&2
    exit 1
fi
revision=$(git -C "$source_root" rev-parse HEAD)
seabios=$(git -C "$source_root" rev-parse HEAD:roms/seabios)
test "$seabios" = "$(git -C "$source_root/roms/seabios" rev-parse HEAD)"

work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
stage="$work/$name"
data="$stage/share/qemu"
install -d "$stage/bin" "$data/keymaps" "$stage/licenses/SeaBIOS"
install -m 0755 -s "$build/qemu-system-i386" "$stage/bin/qemu-system-i386"
install -m 0644 "$source_root"/{COPYING,COPYING.LIB,LICENSE} "$stage/licenses"
install -m 0644 "$source_root/roms/seabios"/{COPYING,COPYING.LESSER} \
    "$stage/licenses/SeaBIOS"

for rom in bios-256k.bin ide-isa.rom \
           vgabios.bin vgabios-stdvga.bin vgabios-cirrus.bin vgabios-vmware.bin \
           vgabios-qxl.bin vgabios-virtio.bin vgabios-bochs-display.bin \
           vgabios-ramfb.bin vgabios-ati.bin; do
    test -s "$firmware/$rom"
    install -m 0644 "$firmware/$rom" "$data/$rom"
done
# Include the QEMU-owned x86 helper ROM loaded by the default PC machine.
install -m 0644 "$source_root/pc-bios/kvmvapic.bin" "$data/"
# Match the alias used by the firmware release for pc-i440bx.
install -m 0644 "$firmware/bios-256k.bin" "$data/bios-440bx.bin"
for keymap in "$source_root"/pc-bios/keymaps/*; do
    [[ ${keymap##*/} == meson.build ]] || install -m 0644 "$keymap" "$data/keymaps/"
done

cat > "$stage/README.txt" <<NOTES
WHP QEMU i386 system emulator for Linux x86-64
QEMU source: https://github.com/retrochristian5000/QEMU/tree/$revision
SeaBIOS source: https://github.com/retrochristian5000/X86-Firmware/tree/$seabios

Run from the unpacked directory:
  ./bin/qemu-system-i386 -L ./share/qemu --version
  ./bin/qemu-system-i386 -L ./share/qemu -machine pc -accel tcg -nic none -drive file=guest.qcow2,format=qcow2

This is a dynamically linked CI build for the Ubuntu 24.04 x86-64 runner,
not a standalone installer. Run ldd on the binary to check host libraries.
It includes firmware for the PC, Q35, and i440BX profiles and video ROMs.
It does not include a guest OS, UEFI, network boot ROMs, or other system targets.
NOTES

timestamp=$(git -C "$source_root" show -s --format=%ct HEAD)
# Keep executable permissions inside the tar, independent of Actions ZIP.
tar --sort=name --mtime="@$timestamp" --owner=0 --group=0 --numeric-owner \
    -C "$work" -cf - "$name" | gzip -n > "$work/$name.tar.gz"
mkdir "$work/unpacked test"
tar -xzf "$work/$name.tar.gz" -C "$work/unpacked test"

(
    cd "$work/unpacked test/$name"
    bin=./bin/qemu-system-i386
    "$bin" --version
    "$bin" -machine help >/dev/null
    # A disposable floppy boot sector writes 0x10 to isa-debug-exit. With
    # no -bios override, success requires the packaged PC BIOS to boot it.
    python3 - <<'PY'
from pathlib import Path

code = bytes.fromhex("b0 10 e6 f4 f4")  # MOV AL,10h; OUT F4h,AL; HLT
floppy = (code.ljust(510, b"\0") + b"\x55\xaa").ljust(1440 * 1024, b"\0")
Path("boot-test.img").write_bytes(floppy)
PY
    status=0
    timeout 20s "$bin" -L ./share/qemu -machine pc -accel tcg \
        -display none -serial none -monitor none -nic none -no-reboot \
        -device isa-debug-exit,iobase=0xf4,iosize=4 -boot a \
        -drive if=floppy,format=raw,readonly=on,file=boot-test.img || status=$?
    if [[ $status -ne 33 ]]; then
        echo "Packaged SeaBIOS boot test returned $status (expected 33)." >&2
        exit 1
    fi
)

(cd "$work" && sha256sum "$name.tar.gz" > SHA256SUMS)
install -m 0644 "$work/$name.tar.gz" "$work/SHA256SUMS" "$output"
