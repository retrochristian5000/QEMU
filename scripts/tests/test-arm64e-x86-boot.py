#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Boot an x86 guest through SeaBIOS and check TCG's host-address paths.

scripts/tests/arm64e-x86-boot.S is booted from an IDE disk by the real
SeaBIOS (SMM, PAM shadowing, option ROM scan, INT 13h disk reads).  It then
takes faults raised inside TCG helpers and from JIT memory accesses,
patches the translation block it is executing, and switches between real,
protected and paged mode.  Each check needs TCG to map a host return address
back to the guest instruction: the paths that pointer authentication on
arm64e hosts (signed return addresses and function pointers) can break.
The test is host independent; on an arm64e QEMU it is the boot evidence.
Runs cover split W^X off and on, icount, and multi-threaded TCG.
"""

import argparse
from pathlib import Path
import subprocess
import tempfile

CHECKS = {
    1: 'real mode #DE from the DIV helper',
    2: 'real mode #BR from the BOUND helper',
    3: 'real mode store into the executing block',
    4: 'real mode REP MOVSB over a subroutine',
    8: 'entering protected mode',
    9: '#GP from the segment-load helper',
    10: '#GP from the far-jump helper',
    11: 'enabling paging',
    12: '#PF from a JIT load',
    13: '#PF from inside the FXSAVE helper',
    14: 'protected mode store into the executing block',
    15: 'returning to real mode',
    0x0f: 'loading stage 2 through INT 13h',
}
MARKERS = ('X86BOOT: stage 2', 'X86BOOT: protected mode', 'X86BOOT: paging',
           'X86BOOT: real mode again', 'X86BOOT: done')
RUNS = (
    ('single', 'off', False),
    ('single', 'on', False),
    ('single', 'off', True),
    ('single', 'on', True),
    ('multi', 'on', False),
)

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--qemu', required=True)
parser.add_argument('--clang', default='clang')
parser.add_argument('--objcopy', default='llvm-objcopy')
parser.add_argument('--bios', help='SeaBIOS image (default: QEMU\'s own)')
parser.add_argument('--rom-path', action='append', default=[],
                    help='extra firmware directory (-L)')
args = parser.parse_args()
source = Path(__file__).with_name('arm64e-x86-boot.S')

with tempfile.TemporaryDirectory(prefix='tcg-x86-boot-') as tmp:
    root = Path(tmp)
    obj, image, disk = (root / name for name in ('boot.o', 'boot.bin', 'disk.img'))
    subprocess.run([args.clang, '-target', 'i386-unknown-none-elf', '-c',
                    str(source), '-o', str(obj)], check=True)
    subprocess.run([args.objcopy, '-O', 'binary', '-j', '.text',
                    str(obj), str(image)], check=True)
    data = image.read_bytes()
    assert len(data) == 6 * 512 and data[510:512] == b'\x55\xaa', len(data)
    disk.write_bytes(data.ljust(4 << 20, b'\0'))
    failed = False
    for thread, split_wx, icount in RUNS:
        label = f'thread={thread} split-wx={split_wx} icount={"on" if icount else "off"}'
        log = root / 'debugcon.log'
        log.unlink(missing_ok=True)
        cmd = [args.qemu] + [a for d in args.rom_path for a in ('-L', d)] + [
            '-machine', 'pc', '-accel', f'tcg,thread={thread},split-wx={split_wx}',
            '-cpu', 'pentium3', '-m', '16M', '-nodefaults', '-display', 'none',
            '-monitor', 'none', '-serial', 'none', '-no-reboot',
            '-boot', 'order=c,menu=off',
            '-drive', f'if=ide,index=0,format=raw,snapshot=on,file={disk}',
            '-device', 'isa-debug-exit,iobase=0xf4,iosize=4',
            '-chardev', f'file,id=dbg,path={log}',
            '-device', 'isa-debugcon,iobase=0x402,chardev=dbg']
        if args.bios:
            cmd += ['-bios', args.bios]
        if icount:
            cmd += ['-icount', 'shift=0,sleep=off']
        try:
            result = subprocess.run(cmd, timeout=60, capture_output=True, text=True)
            code = result.returncode
        except subprocess.TimeoutExpired:
            code = None
        text = log.read_text(errors='replace') if log.exists() else ''
        missing = [m for m in MARKERS if m not in text]
        if code == 33 and not missing:
            print(f'x86 boot paths {label}: passed')
            continue
        failed = True
        if code is None:
            reason = 'timed out'
        elif code & 1 and (code >> 1) >= 0x20:
            number = (code >> 1) - 0x20
            reason = f'check {number} failed: {CHECKS.get(number, "unknown")}'
        elif code == 0:
            reason = 'the guest reset (-no-reboot), e.g. a triple fault'
        elif code == 1:
            reason = 'QEMU exited with an error'
        elif code < 0:
            reason = f'QEMU was killed by signal {-code}'
        else:
            reason = f'exit {code} (33 is success)'
        print(f'x86 boot paths {label}: FAILED, {reason}')
        if missing:
            print(f'  missing markers: {", ".join(missing)}')
        if code is not None and result.stderr.strip():
            print('  ' + result.stderr.strip().replace('\n', '\n  ')[:2000])
        print('  last debugcon output:')
        for line in text.splitlines()[-12:]:
            print(f'    {line}')
    raise SystemExit(1 if failed else 0)
