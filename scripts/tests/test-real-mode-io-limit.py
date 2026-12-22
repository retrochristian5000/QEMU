#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Boot a synthetic real-mode ROM to test INS/OUTS segment faults."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROM = r"""
    .code16
    .text
    .org 0
    .globl start
start:
    cli
    cld
    xorw %ax, %ax
    movw %ax, %ss
    movw $0x7000, %sp
    movw %ax, %ds
    movw $0xf000, 0x36
    movw $gp, 0x34
    movw $0, 0x600
    movw $0x2000, %ax
    movw %ax, %es
    movw $0x3000, %ax
    movw %ax, %fs

    /* Port 80h is a harmless byte/word I/O target. A word at FFFEh
     * fits; the following word uses offset zero, not offset 10000h. */
    movw $0x80, %dx
    movl $0x1234fffe, %edi
    movl $0xabcd0002, %ecx
    rep insw
    cmpl $0x12340002, %edi
    jne fail
    cmpl $0xabcd0000, %ecx
    jne fail
    cmpw $0, 0x600
    jne fail

    /* Zero count must not touch the port, memory, or invalid offset. */
    movw $0xffff, %di
    rep insw
    cmpw $0xffff, %di
    jne fail
    cmpw $0, 0x600
    jne fail

    /* Word crossing the segment boundary must fault before the store
     * or changing the index/count. Both bytes are sentinel values. */
    movb $0x5a, %es:0xffff
    movb $0xa5, %fs:0
    movw $fault_ins, 0x602
    movw $after_ins, 0x604
    movw $2, %cx
fault_ins:
    rep insw
after_ins:
    cmpw $1, 0x600
    jne fail
    cmpl $0x1234ffff, %edi
    jne fail
    cmpl $0xabcd0002, %ecx
    jne fail
    cmpb $0x5a, %es:0xffff
    jne fail
    cmpb $0xa5, %fs:0
    jne fail

    /* A completed iteration must survive the fault in the following
     * repetition: the remaining count and index are restartable. */
    movw $fault_partial, 0x602
    movw $after_partial, 0x604
    movw $0xfffd, %di
    movw $2, %cx
fault_partial:
    rep insw
after_partial:
    cmpw $2, 0x600
    jne fail
    cmpl $0x1234ffff, %edi
    jne fail
    cmpl $0xabcd0001, %ecx
    jne fail
    cmpb $0x5a, %es:0xffff
    jne fail
    cmpb $0xa5, %fs:0
    jne fail

    /* Address override uses EDI; high bits cannot wrap the operand
     * into the 16-bit segment (nor overflow a 32-bit end offset). */
    movw $fault_addr32, 0x602
    movw $after_addr32, 0x604
    movl $0xffffffff, %edi
    movl $1, %ecx
fault_addr32:
    addr32 rep insw
after_addr32:
    cmpw $3, 0x600
    jne fail
    cmpl $0xffffffff, %edi
    jne fail
    cmpl $1, %ecx
    jne fail

    /* OUTSW honors a source segment override and faults before I/O. */
    movw $fault_outs, 0x602
    movw $after_outs, 0x604
    movl $0x5678ffff, %esi
    movw $2, %cx
fault_outs:
    .byte 0x26, 0xf3, 0x6f /* ES: REP OUTSW */
after_outs:
    cmpw $4, 0x600
    jne fail
    cmpl $0x5678ffff, %esi
    jne fail
    cmpw $2, %cx
    jne fail
    movb $0x10, %al
    jmp finish

gp:
    pushw %bp
    movw %sp, %bp
    pushw %ax
    movw 2(%bp), %ax
    cmpw 0x602, %ax
    jne fail
    cmpw $0xf000, 4(%bp)
    jne fail
    movw 0x604, %ax
    movw %ax, 2(%bp)
    incw 0x600
    popw %ax
    popw %bp
    iret
fail:
    movb $0x11, %al
finish:
    outb %al, $0xf4
    hlt
    jmp finish

    .org 0xfff0
    ljmp $0xf000, $start
    .org 0x10000
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--qemu', type=Path, required=True)
    parser.add_argument('--assemble-only', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='qemu-real-io-') as tmp:
        work = Path(tmp)
        asm, obj, rom = (work / name for name in ('test.S', 'test.o', 'test.bin'))
        asm.write_text(ROM)
        subprocess.run(['as', '--32', str(asm), '-o', str(obj)], check=True)
        subprocess.run(['ld', '-m', 'elf_i386', '-Ttext', '0',
                        '--oformat', 'binary', '-e', 'start',
                        str(obj), '-o', str(rom)], check=True)
        assert rom.stat().st_size == 65536
        if args.assemble_only:
            print('Real-mode test ROM assembled')
            return
        for cpu, extra in (('486', []), ('pentium_mmx', []),
                           ('pentium_mmx', ['-icount', 'shift=0,sleep=off'])):
            result = subprocess.run([
                str(args.qemu.resolve()), '-machine', 'pc', '-cpu', cpu,
                '-accel', 'tcg,thread=single', '-nodefaults',
                '-display', 'none', '-monitor', 'none', '-serial', 'none',
                '-no-reboot', '-bios', str(rom),
                '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x4', *extra
            ], timeout=15, capture_output=True, text=True)
            if result.returncode != 33:
                raise RuntimeError(f'{cpu} {extra}: exit={result.returncode}\n'
                                   f'{result.stderr}')
            print(f'{cpu} {extra}: real-mode string I/O passed')


if __name__ == '__main__':
    main()
