#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Boot a synthetic El Torito disc and read another block through INT 13h.

The fixture contains only the records and data required for BIOS boot, not
a mountable ISO filesystem or a proprietary DOS image.
"""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile

BLOCK = 2048
BOOT_LBA = 24
DATA_LBA = 30
MARKER = b"CDOK"
SECOND_LBA = BOOT_LBA + 720
SECOND_LOAD_COUNT = 9

SOURCE = """
.code16
.global _start
_start:
    ljmp $0, $entry
entry:
    cli
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $0x7c00, %sp
    sti
{read}
    jc fail
    cmpw $0x4443, 0x8000
    jne fail
    cmpw $0x4b4f, 0x8002
    jne fail
    movb $0x10, %al
    jmp finish
fail:
    movb $0x11, %al
finish:
    movw $0xf4, %dx
    outb %al, %dx
    cli
1:  hlt
    jmp 1b
{dap}
.org 510
.word 0xaa55
"""

def assemble_sector(root, text):
    source = root / "boot.S"
    obj = root / "boot.o"
    binary = root / "boot.bin"
    source.write_text(text)
    subprocess.run(["as", "--32", "-o", obj, source], check=True)
    subprocess.run(["ld", "-m", "elf_i386", "-Ttext", "0x7c00",
                    "--oformat", "binary", "-o", binary, obj], check=True)
    data = binary.read_bytes()
    assert len(data) == 512 and data[-2:] == b"\x55\xaa"
    return data


def make_boot_sector(root, floppy):
    if floppy:
        read = """
    movw $0x8000, %bx
    movw $0x0201, %ax
    movw $2, %cx
    xorb %dh, %dh
    int $0x13
"""
        dap = ""
    else:
        read = """
    /* A BIOS write to an optical image must fail without transferring data.
       The immediately following read must still retrieve the original bytes. */
    movw $packet, %si
    movw $0x4300, %ax
    int $0x13
    jnc fail
    cmpb $3, %ah
    jne fail
    cmpw $0, packet + 2
    jne fail
    movw $1, packet + 2
    movw $packet, %si
    movb $0x42, %ah
    int $0x13
"""
        dap = f"""
.balign 4
packet:
    .byte 16, 0
    .word 1, 0x8000, 0
    .quad {DATA_LBA}
"""
    return assemble_sector(root, SOURCE.format(read=read, dap=dap))


def make_disc(root, floppy):
    blocks = BOOT_LBA + 720 if floppy else 64
    image = bytearray(blocks * BLOCK)
    pvd = memoryview(image)[16 * BLOCK:17 * BLOCK]
    pvd[:7] = b"\x01CD001\x01"
    struct.pack_into("<I", pvd, 80, blocks)
    struct.pack_into(">I", pvd, 84, blocks)
    struct.pack_into("<H", pvd, 128, BLOCK)
    struct.pack_into(">H", pvd, 130, BLOCK)
    record = memoryview(image)[17 * BLOCK:18 * BLOCK]
    record[:7] = b"\x00CD001\x01"
    record[7:30] = b"EL TORITO SPECIFICATION"
    struct.pack_into("<I", record, 71, 20)
    image[18 * BLOCK:18 * BLOCK + 7] = b"\xffCD001\x01"
    catalog = memoryview(image)[20 * BLOCK:21 * BLOCK]
    catalog[0] = 1
    catalog[30:32] = b"\x55\xaa"
    struct.pack_into("<H", catalog, 28,
                     (-sum(struct.unpack("<16H", catalog[:32]))) & 0xffff)
    assert sum(struct.unpack("<16H", catalog[:32])) & 0xffff == 0
    catalog[32] = 0x88
    catalog[33] = 2 if floppy else 0
    struct.pack_into("<H", catalog, 38, 1 if floppy else 4)
    struct.pack_into("<I", catalog, 40, BOOT_LBA)
    start = BOOT_LBA * BLOCK
    image[start:start + 512] = make_boot_sector(root, floppy)
    marker = start + 512 if floppy else DATA_LBA * BLOCK
    image[marker:marker + len(MARKER)] = MARKER
    path = root / "boot.iso"
    path.write_bytes(image)
    return path


def make_hybrid_disc(root, efi_first):
    """Outer MBR partitions must not replace the optical boot catalog."""
    path = make_disc(root, False)
    image = bytearray(path.read_bytes())
    # A hybrid disc can expose disk-style partitions in its system area.
    # Neither partition's first sector should be treated as the PC boot code.
    image[0] = 0xf4
    struct.pack_into("<B3sB3sII", image, 446,
                     0x80, b"\xfe\xff\xff", 0x17, b"\xfe\xff\xff", 64, 80)
    struct.pack_into("<B3sB3sII", image, 462,
                     0, b"\xfe\xff\xff", 0xef, b"\xfe\xff\xff", 192, 16)
    image[510:512] = b"\x55\xaa"
    if efi_first:
        catalog = memoryview(image)[20 * BLOCK:21 * BLOCK]
        pc_entry = bytes(catalog[32:64])
        catalog[1] = 0xef
        struct.pack_into("<H", catalog, 28, 0)
        struct.pack_into("<H", catalog, 28,
                         (-sum(struct.unpack("<16H", catalog[:32]))) & 0xffff)
        # EFI default points to the second partition, not the PC image.
        struct.pack_into("<I", catalog, 40, 48)
        catalog[64:68] = b"\x91\x00\x01\x00"
        catalog[96:128] = pc_entry
        del catalog
    path.write_bytes(image)
    return path


def both32(value):
    return struct.pack("<I", value) + struct.pack(">I", value)


def directory_record(extent, identifier, system_use=b""):
    # ECMA-119 9.1: System Use follows the identifier and its padding.
    rec = bytearray(33)
    rec[2:10] = both32(extent)
    rec[10:18] = both32(BLOCK)
    rec[18:25] = bytes((96, 1, 1, 0, 0, 0, 0))
    rec[25] = 2  # directory
    rec[28:32] = b"\x01\x00\x00\x01"
    rec[32] = len(identifier)
    rec += identifier
    if len(identifier) % 2 == 0:
        rec += b"\0"
    rec += system_use
    if len(rec) % 2:
        rec += b"\0"
    assert len(rec) <= 255
    rec[0] = len(rec)
    return rec


def make_susp_disc(root, mode):
    """SUSP is filesystem metadata; BIOS should only see opaque sectors."""
    path = make_disc(root, False)
    image = bytearray(path.read_bytes())
    skip = 14 if mode == "susp-xa-skip" else 0
    prefix = b"\0" * 6 + b"XA" + b"\0" * 6 if skip else b""
    sp = b"SP\x07\x01\xbe\xef" + bytes((skip,))
    unknown = b"ZZ\x08\x01ABCD"
    ext_id = b"IEEE_P1282"
    er = b"ER" + bytes((8 + len(ext_id), 1, len(ext_id), 0, 0, 1)) + ext_id
    st = b"ST\x04\x01"
    continuation = er + st
    ce_lba = 0xffffffff if mode == "susp-invalid-ce" else 21
    ce = b"CE\x1c\x01" + both32(ce_lba) + both32(0) + both32(len(continuation))

    root_lba = 19
    pvd = 16 * BLOCK
    image[pvd + 156:pvd + 190] = directory_record(root_lba, b"\0")
    image[pvd + 120:pvd + 128] = b"\x01\x00\x00\x01" * 2
    image[pvd + 132:pvd + 140] = both32(10)
    struct.pack_into("<I", image, pvd + 140, 22)
    struct.pack_into(">I", image, pvd + 148, 23)
    image[pvd + 881] = 1
    for lba, order in ((22, "<"), (23, ">")):
        image[lba * BLOCK:lba * BLOCK + 10] = struct.pack(
            order + "BBIHBB", 1, 0, root_lba, 1, 0, 0)
    if skip:
        # XA-style system-use prefix, not a raw Mode 2 optical track.
        image[pvd + 1024:pvd + 1032] = b"CD-XA001"
    root_dir = (directory_record(root_lba, b"\0", prefix + sp + unknown + ce + st)
                + directory_record(root_lba, b"\x01", prefix + st))
    image[root_lba * BLOCK:root_lba * BLOCK + len(root_dir)] = root_dir
    image[21 * BLOCK:21 * BLOCK + len(continuation)] = continuation

    # Read metadata as bytes. Even an invalid CE must not change BIOS boot
    # or rewrite what an INT 13h client receives.
    sp_offset = 34 + skip
    ce_offset = sp_offset + len(sp) + len(unknown)
    read = f"""
    movw $directory_packet, %si
    movw $0x4200, %ax
    int $0x13
    jc fail
    cmpw $0x5053, {0x8000 + sp_offset}
    jne fail
    cmpb ${skip}, {0x8000 + sp_offset + 6}
    jne fail
    cmpw $0x4543, {0x8000 + ce_offset}
    jne fail
    cmpl ${ce_lba:#x}, {0x8000 + ce_offset + 4}
    jne fail
    movw $packet, %si
    movw $0x4200, %ax
    int $0x13
"""
    dap = f"""
.balign 4
directory_packet:
    .byte 16, 0
    .word 1, 0x8000, 0
    .quad {root_lba}
packet:
    .byte 16, 0
    .word 1, 0x8000, 0
    .quad {DATA_LBA}
"""
    start = BOOT_LBA * BLOCK
    image[start:start + 512] = assemble_sector(root, SOURCE.format(read=read, dap=dap))
    path.write_bytes(image)
    return path


def make_selection_disc(root):
    """First boot image selects a second, multi-block El Torito image."""
    path = make_disc(root, True)
    image = bytearray(path.read_bytes())
    image.extend(bytes(720 * BLOCK))
    blocks = len(image) // BLOCK
    struct.pack_into("<I", image, 16 * BLOCK + 80, blocks)
    struct.pack_into(">I", image, 16 * BLOCK + 84, blocks)
    # Final x86 section header, then the selected floppy image entry.
    off = 20 * BLOCK + 64
    image[off:off + 4] = b"\x91\x00\x01\x00"
    entry = off + 32
    image[entry:entry + 2] = b"\x88\x02"
    struct.pack_into("<H", image, entry + 6, SECOND_LOAD_COUNT)
    struct.pack_into("<I", image, entry + 8, SECOND_LBA)
    first = f"""
    .code16
    .global _start
_start:
    ljmp $0, $entrypoint
entrypoint:
    cli
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $0x7c00, %sp
    sti
    /* Fetch the catalog via the currently emulated floppy drive. */
    movw $catalog, %si
    movw $0x4d00, %ax
    int $0x13
    jc fail
    cmpb $0x91, 0x9000 + 64
    jne fail
    cmpw $0x0288, 0x9000 + 96
    jne fail
    movw 0x9000 + 102, %ax
    movw %ax, packet + 14
    movl 0x9000 + 104, %eax
    movl %eax, packet + 4
    /* Function 4Ch must not return on success. */
    movw $packet, %si
    movw $0x4c00, %ax
    int $0x13
fail:
    movw $0xf4, %dx
    movb $0x12, %al
    outb %al, %dx
1:  hlt
    jmp 1b
catalog:
    .byte 8, 1
    .word 0x9000, 0, 0
packet:
    .byte 19, 2, 0, 1
    .long 0
    .word 0, 0, 0x07c0, 0
    .byte 79, 18, 1
.org 510
.word 0xaa55
"""
    start = BOOT_LBA * BLOCK
    image[start:start + 512] = assemble_sector(root, first)
    second = """
    /* The ninth loaded virtual sector starts at 8c00h. */
    cmpw $0x4c45, 0x8c00
    jne fail
    cmpw $0x3242, 0x8c02
    jne fail
    movw $0x8000, %bx
    movw $0x0201, %ax
    movw $12, %cx
    xorb %dh, %dh
    int $0x13
"""
    start = SECOND_LBA * BLOCK
    image[start:start + 512] = assemble_sector(root, SOURCE.format(read=second, dap=""))
    image[start + 4096:start + 4100] = b"ELB2"
    image[start + 11 * 512:start + 11 * 512 + len(MARKER)] = MARKER
    path.write_bytes(image)
    return path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--qemu", required=True, type=Path)
    args = parser.parse_args()
    qemu = args.qemu.resolve()
    with tempfile.TemporaryDirectory(prefix="eltorito-drive-") as work:
        root = Path(work)
        for mode in ("no-emulation", "floppy-emulation", "second-stage-selection",
                     "ahci-no-emulation", "hybrid-default", "hybrid-efi-first",
                     "susp-plain", "susp-xa-skip", "susp-invalid-ce"):
            if mode == "second-stage-selection":
                path = make_selection_disc(root)
            elif mode.startswith("hybrid-"):
                path = make_hybrid_disc(root, mode == "hybrid-efi-first")
            elif mode.startswith("susp-"):
                path = make_susp_disc(root, mode)
            else:
                path = make_disc(root, mode == "floppy-emulation")
            ahci = mode == "ahci-no-emulation"
            for profile in (("ide-cd",) if ahci else ("ide-cd", "toshiba-xm-6202b")):
                command = [str(qemu), "-M", "q35" if ahci else "pc",
                           "-cpu", "pentium3" if ahci else "486",
                           "-display", "none", "-nodefaults",
                           "-serial", "none", "-monitor", "none",
                           "-device", "VGA", "-device", "isa-debug-exit,iobase=0xf4,iosize=4",
                           "-drive", f"if=none,format=raw,media=cdrom,readonly=on,id=cd,file={path}",
                           "-device", f"{profile},drive=cd,bus=ide.1,unit=0,bootindex=1",
                           "-no-reboot"]
                result = subprocess.run(command, stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT, timeout=20)
                if result.returncode != 33:
                    raise RuntimeError(f"{profile} {mode}: exit {result.returncode}: "
                                       f"{result.stdout.decode(errors='replace')}")
                print(f"{profile}: {mode} boot and subsequent INT 13h read passed",
                      flush=True)
                if mode in ("no-emulation", "ahci-no-emulation",
                            "hybrid-default", "hybrid-efi-first"):
                    print(f"{profile}: {mode} rejected optical write; data preserved",
                          flush=True)


if __name__ == "__main__":
    main()
