#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Require identical INT 13h hard-disk behaviour from the core ATA driver and
from the external-IDE core plus the IDE option ROM.

The probe in roms/ide-optionrom/tests/parity-probe.asm boots from the first
disk, exercises every reported hard disk (geometry, FDPT, EDD tables, CHS and
EDD reads, writes, verify, error codes, LBA48) and prints its results.  Each
disk layout runs under both BIOSes on fresh disposable disks; the outputs and
the host disk contents afterwards must match.
"""

import argparse
import difflib
import hashlib
import pathlib
import re
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
PROBE = ROOT / 'roms' / 'ide-optionrom' / 'tests' / 'parity-probe.asm'
MiB = 1 << 20

# (name, size, extra ide-hd properties) per IDE position; None leaves the
# position empty, 'cd' attaches an ATAPI CD-ROM.  The first disk boots.
LAYOUTS = {
    # No translation, auto LBA translation, and a >128 GiB LBA48 disk.
    'auto': [('a', 4 * MiB, ''), ('b', 200 * MiB, ''),
             ('c', 600 * MiB, ''), ('d', 140 << 30, '')],
    'large': [('a', 4 * MiB, ''), ('b', 600 * MiB, ',bios-chs-trans=large'),
              ('c', 2000 * MiB, ',bios-chs-trans=large')],
    'rechs': [('a', 4 * MiB, ''), ('b', 600 * MiB, ',bios-chs-trans=rechs'),
              ('c', 9000 * MiB, ',bios-chs-trans=rechs')],
    'single': [('a', 40 * MiB, '')],
    'cd-shared': [('a', 40 * MiB, ''), None, ('cd', 0, ''), ('b', 300 * MiB, '')],
}
OUTPUT = re.compile(r'(PROBE|disks=|BDA476|FDPT4|D[0-9A-F]{2} )')
# Regions hashed after a run: everything the probe writes lies within them.
HASHED = ((0, 32 * MiB), (0x10000000 * 512, MiB), (-MiB, MiB))


def make_disks(work, layout, probe):
    disks = []
    for index, spec in enumerate(LAYOUTS[layout]):
        if spec is None:
            disks.append(None)
            continue
        name, size, extra = spec
        path = work / f'{layout}-{name}.raw'
        if name == 'cd':
            path.write_bytes(bytes(2048 * 64))
            disks.append((path, None))
            continue
        pattern = hashlib.sha256(f'{layout}/{name}'.encode()).digest() * (MiB // 32)
        with open(path, 'wb') as f:
            f.truncate(size)              # Sparse: only patterned regions exist.
            for offset in (0, MiB, 2 * MiB, 3 * MiB, size // 2, size - MiB,
                           0x10000000 * 512):
                if 0 <= offset <= size - MiB:
                    f.seek(offset)
                    f.write(pattern)
            if index == 0:
                f.seek(0)
                f.write(probe)
        disks.append((path, extra))
    return disks


def host_digests(disks):
    digests = []
    for item in disks:
        if item is None or item[1] is None:
            continue
        path = item[0]
        size = path.stat().st_size
        digest = hashlib.sha256()
        with open(path, 'rb') as f:
            for offset, length in HASHED:
                offset = offset % size if offset < 0 else offset
                if offset + length <= size:
                    f.seek(offset)
                    digest.update(f.read(length))
        digests.append(digest.hexdigest()[:16])
    return 'host-disks ' + ' '.join(digests)


def run(qemu, bios, rom, work, layout, probe, label):
    disks = make_disks(work, layout, probe)
    log = work / f'{layout}-{label}.log'
    command = [
        qemu, '-machine', 'isapc', '-m', '16', '-nodefaults', '-display', 'none',
        '-serial', 'none', '-monitor', 'none', '-no-reboot',
        '-boot', 'order=c,menu=off', '-bios', str(bios),
        '-chardev', f'file,id=dbg,path={log}',
        '-device', 'isa-debugcon,iobase=0x402,chardev=dbg',
    ]
    if rom:
        command += ['-option-rom', str(rom)]
    for index, item in enumerate(disks):
        if item is None:
            continue
        path, extra = item
        bus, unit = divmod(index, 2)
        if extra is None:
            command += ['-drive', f'file={path},if=none,id=d{index},format=raw,media=cdrom',
                        '-device', f'ide-cd,drive=d{index},bus=ide.{bus},unit={unit}']
        else:
            command += ['-drive', f'file={path},if=none,id=d{index},format=raw',
                        '-device', f'ide-hd,drive=d{index},bus=ide.{bus},unit={unit}{extra}']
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
    lines = [line for line in text.splitlines() if OUTPUT.match(line)]
    lines.append(host_digests(disks))
    return lines, time.monotonic() - started


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--core-bios', type=pathlib.Path, required=True,
                        help='128 KiB BIOS with the core ATA driver')
    parser.add_argument('--external-bios', type=pathlib.Path, required=True,
                        help='128 KiB external-IDE core')
    parser.add_argument('--rom', type=pathlib.Path, required=True,
                        help='sealed IDE option ROM (ide-isa.rom)')
    parser.add_argument('--qemu', default='qemu-system-i386')
    parser.add_argument('--nasm', default='nasm')
    parser.add_argument('--layout', action='append', choices=sorted(LAYOUTS),
                        help='disk layout to run (default: all)')
    args = parser.parse_args()
    failed = False
    with tempfile.TemporaryDirectory(prefix='whp-ide-parity-') as directory:
        work = pathlib.Path(directory)
        probe_bin = work / 'probe.bin'
        subprocess.run([args.nasm, '-f', 'bin', '-o', str(probe_bin), str(PROBE)],
                       check=True)
        probe = probe_bin.read_bytes()
        assert probe[510:512] == b'\x55\xaa' and len(probe) % 512 == 0
        for layout in args.layout or list(LAYOUTS):
            core, core_time = run(args.qemu, args.core_bios.resolve(), None,
                                  work, layout, probe, 'core')
            ext, ext_time = run(args.qemu, args.external_bios.resolve(),
                                args.rom.resolve(), work, layout, probe, 'rom')
            problems = []
            if 'PROBE-DONE' not in core:
                problems.append('probe did not finish under the core BIOS')
            if 'PROBE-DONE' not in ext:
                problems.append('probe did not finish under the external-IDE core')
            diff = list(difflib.unified_diff(core, ext, 'core-ata', 'external+rom',
                                             lineterm='', n=0))
            status = 'identical' if not diff and not problems else 'DIFFERENT'
            print(f'IDE ROM parity {layout}: {len(core) - 1} results, {status} '
                  f'(core {core_time:.1f}s, ROM {ext_time:.1f}s)')
            if diff or problems:
                failed = True
                for line in problems + diff[:120]:
                    print('  ' + line)
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
