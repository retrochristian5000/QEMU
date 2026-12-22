#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Require identical CD-ROM boot and INT 13h CD behaviour from the core ATAPI
driver and from the external-IDE core plus the IDE option ROM.

Each test CD boots roms/ide-optionrom/tests/cd-parity-probe.asm through El
Torito: as a no-emulation image, from an emulated floppy beside a real
floppy drive, and from an emulated hard disk beside a real one.  The probe
exercises the CD drive (E0h), the emulated drive, the drives renumbered
around it and AH=4Ah-4Dh.  Both BIOSes boot the same CDs; their outputs must
match.  A fourth boot puts a CD without a boot record first, so the image
boots from E1h.  The CD images are built here; disks are disposable.
"""

import argparse
import difflib
import pathlib
import struct
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
PROBE = ROOT / 'roms' / 'ide-optionrom' / 'tests' / 'cd-parity-probe.asm'
BLOCK = 2048
SECTOR = 512
FLOPPY = 1474560
FLOPPY_LBA = 2000                   # As in the probe.
HD_GEOMETRY = (4, 16, 63)           # Cylinders, heads, sectors per track.


def patterned(size, probe, tag):
    """The probe in its first sectors, then sectors that name themselves."""
    data = bytearray(size)
    for lba in range(len(probe) // SECTOR, size // SECTOR):
        struct.pack_into('<I', data, lba * SECTOR, lba)
        data[lba * SECTOR + 4:lba * SECTOR + 8] = tag
    data[:len(probe)] = probe
    return data


def floppy_image(probe):
    return patterned(FLOPPY, probe, b'FLPY')


def harddisk_image(probe):
    cylinders, heads, sectors = HD_GEOMETRY
    total = cylinders * heads * sectors
    data = patterned(total * SECTOR, probe, b'HDEM')
    # One active FAT16 partition up to the last CHS address.
    entry = struct.pack('<B3sB3sII', 0x80, bytes([1, 1, 0]), 0x06,
                        bytes([heads - 1, sectors | ((cylinders - 1) >> 8 << 6),
                               (cylinders - 1) & 0xff]),
                        sectors, total - sectors)
    data[0x1be:0x1ce] = entry
    return data


def iso_image(media, image, load_count, system_type=0):
    """ISO 9660 descriptors, an El Torito catalog at block 19, the boot image
    at block 20 and a 1.44 MB floppy image at block FLOPPY_LBA."""
    floppy = floppy_image(PROBE_BYTES)
    total = FLOPPY_LBA + FLOPPY // BLOCK + 16
    data = bytearray(total * BLOCK)
    pvd = bytearray(BLOCK)
    pvd[0:7] = b'\x01CD001\x01'
    pvd[40:72] = b'WHP CD PARITY'.ljust(32)
    struct.pack_into('<I', pvd, 80, total)
    struct.pack_into('>I', pvd, 84, total)
    data[16 * BLOCK:17 * BLOCK] = pvd
    brvd = bytearray(BLOCK)
    brvd[0:7] = b'\x00CD001\x01'
    brvd[7:7 + 23] = b'EL TORITO SPECIFICATION'
    struct.pack_into('<I', brvd, 0x47, 19)
    data[17 * BLOCK:18 * BLOCK] = brvd
    data[18 * BLOCK:18 * BLOCK + 7] = b'\xffCD001\x01'
    catalog = bytearray(BLOCK)
    catalog[0:4] = b'\x01\x00\x00\x00'
    catalog[4:28] = b'WHP'.ljust(24, b'\0')
    catalog[30:32] = b'\x55\xaa'
    words = struct.unpack_from('<16H', catalog)
    struct.pack_into('<H', catalog, 28, -sum(words) & 0xffff)
    struct.pack_into('<BBHBBHI', catalog, 32, 0x88, media, 0, system_type, 0,
                     load_count, 20)
    data[19 * BLOCK:20 * BLOCK] = catalog
    assert 20 * BLOCK + len(image) <= FLOPPY_LBA * BLOCK
    data[20 * BLOCK:20 * BLOCK + len(image)] = image
    data[FLOPPY_LBA * BLOCK:FLOPPY_LBA * BLOCK + FLOPPY] = floppy
    return data


def scenarios(probe):
    disk = patterned(4 << 20, b'', b'DISK')
    real_floppy = patterned(FLOPPY, b'', b'REAL')
    return {
        # Boot image: the probe, loaded whole.
        'no-emulation': dict(cd=iso_image(0, probe, len(probe) // SECTOR),
                             disk=disk),
        # Floppy emulation beside a real floppy drive, which becomes B:.
        'floppy': dict(cd=iso_image(2, floppy_image(probe), 1),
                       floppy=real_floppy),
        # Hard disk emulation beside a real disk, which becomes 81h.
        'hard-disk': dict(cd=iso_image(4, harddisk_image(probe), 1, 0x06),
                          disk=disk),
        # A data CD (no boot record) at E0h: the image boots from E1h.
        'two-cds': dict(cd=iso_image(0, probe, len(probe) // SECTOR),
                        datacd=data_cd(), disk=disk),
    }


def data_cd():
    data = bytearray(64 * BLOCK)
    data[16 * BLOCK:16 * BLOCK + 7] = b'\x01CD001\x01'
    data[17 * BLOCK:17 * BLOCK + 7] = b'\xffCD001\x01'
    return data


def run(qemu, bios, rom, work, name, media, label):
    paths = {}
    for kind, data in media.items():
        paths[kind] = work / f'{name}-{label}.{kind}'
        paths[kind].write_bytes(data)
    log = work / f'{name}-{label}.log'
    command = [
        qemu, '-machine', 'isapc', '-m', '16', '-nodefaults', '-display', 'none',
        '-serial', 'none', '-monitor', 'none', '-no-reboot',
        '-boot', 'order=d,menu=off', '-bios', str(bios),
        '-chardev', f'file,id=dbg,path={log}',
        '-device', 'isa-debugcon,iobase=0x402,chardev=dbg',
        '-drive', f'file={paths["cd"]},if=none,id=cd,format=raw,media=cdrom',
        '-device', 'ide-cd,drive=cd,bus=ide.1,unit=0',
    ]
    if rom:
        command += ['-option-rom', str(rom)]
    if 'disk' in paths:
        cylinders = (4 << 20) // (16 * 63 * SECTOR)
        command += ['-drive', f'file={paths["disk"]},if=none,id=hd,format=raw',
                    '-device', f'ide-hd,drive=hd,bus=ide.0,unit=0,'
                               f'cyls={cylinders},heads=16,secs=63']
    if 'datacd' in paths:
        command += ['-drive', f'file={paths["datacd"]},if=none,id=cd0,format=raw,'
                              f'media=cdrom',
                    '-device', 'ide-cd,drive=cd0,bus=ide.0,unit=1']
    if 'floppy' in paths:
        command += ['-drive', f'file={paths["floppy"]},if=floppy,format=raw']
    started = time.monotonic()
    process = subprocess.Popen(command)
    try:
        while time.monotonic() - started < 60:
            if process.poll() is not None:
                break
            if log.exists() and b'PROBE-DONE' in log.read_bytes():
                break
            time.sleep(0.1)
    finally:
        process.kill()
        process.wait()
    text = log.read_text(errors='replace') if log.exists() else ''
    begin = text.find('CD: PROBE boot drive')
    lines = [line for line in text[begin:].splitlines()
             if line.startswith(('|', 'CD:'))] if begin >= 0 else []
    return lines, time.monotonic() - started


PROBE_BYTES = b''


def main():
    global PROBE_BYTES
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--core-bios', type=pathlib.Path, required=True,
                        help='128 KiB BIOS with the core ATA/ATAPI driver')
    parser.add_argument('--external-bios', type=pathlib.Path, required=True,
                        help='128 KiB external-IDE core')
    parser.add_argument('--rom', type=pathlib.Path, required=True,
                        help='sealed IDE option ROM (ide-isa.rom)')
    parser.add_argument('--qemu', default='qemu-system-i386')
    parser.add_argument('--nasm', default='nasm')
    parser.add_argument('--scenario', action='append',
                        help='boot to run (default: all)')
    args = parser.parse_args()
    failed = False
    with tempfile.TemporaryDirectory(prefix='whp-ide-cd-parity-') as directory:
        work = pathlib.Path(directory)
        probe_bin = work / 'probe.bin'
        subprocess.run([args.nasm, '-f', 'bin', '-o', str(probe_bin), str(PROBE)],
                       check=True)
        PROBE_BYTES = probe_bin.read_bytes()
        assert PROBE_BYTES[510:512] == b'\x55\xaa' and len(PROBE_BYTES) % BLOCK == 0
        assert not any(PROBE_BYTES[0x1be:0x1fe]), 'partition table area is not free'
        all_scenarios = scenarios(PROBE_BYTES)
        for name in args.scenario or list(all_scenarios):
            media = all_scenarios[name]
            core, core_time = run(args.qemu, args.core_bios.resolve(), None,
                                  work, name, media, 'core')
            ext, ext_time = run(args.qemu, args.external_bios.resolve(),
                                args.rom.resolve(), work, name, media, 'rom')
            problems = []
            if 'CD: PROBE-DONE' not in core:
                problems.append('probe did not finish under the core BIOS')
            if 'CD: PROBE-DONE' not in ext:
                problems.append('probe did not finish under the external-IDE core')
            diff = list(difflib.unified_diff(core, ext, 'core-atapi', 'external+rom',
                                             lineterm='', n=0))
            status = 'identical' if not diff and not problems else 'DIFFERENT'
            print(f'IDE ROM CD parity {name}: {len(core)} results, {status} '
                  f'(core {core_time:.1f}s, ROM {ext_time:.1f}s)')
            if diff or problems:
                failed = True
                for line in problems + diff[:160]:
                    print('  ' + line)
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
