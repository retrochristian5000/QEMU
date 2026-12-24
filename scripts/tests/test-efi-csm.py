#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Boot a disposable EFI app and a legacy MBR under the same CSM image."""
import argparse
import pathlib
import subprocess
import tempfile

p = argparse.ArgumentParser()
p.add_argument("--firmware", type=pathlib.Path, required=True)
p.add_argument("--qemu", default="qemu-system-i386")
args = p.parse_args()
firmware = args.firmware.resolve() / "edk2-ia32-csm.fd"
assert firmware.stat().st_size == 4 * 1024 * 1024

with tempfile.TemporaryDirectory(prefix="efi-csm-test-") as tmp:
    work = pathlib.Path(tmp)
    boot = work / "efi/EFI/BOOT"
    boot.mkdir(parents=True)
    c = work / "boot.c"
    c.write_text("""
unsigned int efi_main(void *image, void *system)
{
    __asm__ volatile ("outb %0, %1" : : "a"((unsigned char)0x10), "d"((unsigned short)0xf4));
    return 0;
}
""")
    obj = work / "boot.obj"
    subprocess.run(["clang", "--target=i686-pc-windows-msvc", "-ffreestanding",
                    "-fno-stack-protector", "-c", str(c), "-o", str(obj)], check=True)
    subprocess.run(["lld-link", "/machine:x86", "/subsystem:efi_application",
                    "/entry:efi_main", "/nodefaultlib", "/out:" + str(boot / "BOOTIA32.EFI"),
                    str(obj)], check=True)
    # Use a disposable formatted FAT disk, not the user's disk image or a
    # read-only vvfat backend that a legacy IDE controller may reject.
    efi_disk = work / "efi.img"
    with efi_disk.open("wb") as f:
        f.truncate(32 * 1024 * 1024)
    subprocess.run(["mformat", "-i", str(efi_disk), "::"], check=True)
    subprocess.run(["mmd", "-i", str(efi_disk), "::/EFI", "::/EFI/BOOT"], check=True)
    subprocess.run(["mcopy", "-i", str(efi_disk), str(boot / "BOOTIA32.EFI"),
                    "::/EFI/BOOT/BOOTIA32.EFI"], check=True)
    legacy = work / "legacy.img"
    # mov dx,f4h; mov al,11h; out dx,al; hlt; jmp $-1
    image = bytearray(1024 * 1024)
    image[:9] = bytes.fromhex("ba f4 00 b0 11 ee f4 eb fd")
    image[510:512] = b"\x55\xaa"
    legacy.write_bytes(image)

    for name, disk, code in (
        ("EFI application", str(efi_disk), 33),
        ("legacy MBR", str(legacy), 35),
    ):
        command = [args.qemu, "-M", "q35", "-m", "128",
                   "-bios", str(firmware), "-display", "none", "-serial", "none",
                   "-monitor", "none", "-net", "none", "-no-reboot",
                   "-device", "isa-debug-exit,iobase=0xf4,iosize=4",
                   "-drive", f"file={disk},format=raw,if=ide",
                   "-boot", "c"]
        result = subprocess.run(command, capture_output=True, text=True, timeout=60)
        assert result.returncode == code, (name, result.returncode, result.stderr)
        print(f"{name}: booted through the shared IA32 firmware")
