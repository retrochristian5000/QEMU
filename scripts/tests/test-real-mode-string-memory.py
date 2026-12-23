#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise real-address string memory limits without a guest disk."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROM = r"""
    .code16
    .text
    .org 0
    .globl start

    .macro expect pc, next, vector
        movw $\pc, 0x602
        movw $\next, 0x604
        movw $\vector, 0x606
    .endm

start:
    cli
    cld
    xorw %ax, %ax
    movw %ax, %ss
    movw $0x7000, %sp
    movw %ax, %ds
    movw $gp, 0x34
    movw $0xf000, 0x36
    movw $ss_fault, 0x30
    movw $0xf000, 0x32
    movw $0, 0x600
    movw $0x1000, %ax
    movw %ax, %fs
    movw $0x2000, %ax
    movw %ax, %es
    movw $0x3000, %ax
    movw %ax, %gs

    /* Valid wrap between words. Upper halves of 16-bit indexes survive. */
    movw $0x1234, %fs:0xfffe
    movw $0x5678, %fs:0
    movl $0x1234fffe, %esi
    movl $0xabcdfffe, %edi
    movl $0x43210002, %ecx
    fs rep movsw
    cmpl $0x12340002, %esi
    jne fail
    cmpl $0xabcd0002, %edi
    jne fail
    cmpl $0x43210000, %ecx
    jne fail
    cmpw $0x1234, %es:0xfffe
    jne fail
    cmpw $0x5678, %es:0
    jne fail

    /* A zero-count repetition cannot raise a segment exception. */
    movw $0xffff, %si
    movw $0xffff, %di
    fs rep movsw
    cmpw $0, 0x600
    jne fail

    /* Invalid source: destination must remain intact. */
    movw $0x9876, %es:0x100
    movw $0x100, %di
    movw $2, %cx
    expect src_fault, src_after, 13
src_fault:
    fs rep movsw
src_after:
    cmpw $1, 0x600
    jne fail
    cmpw $0xffff, %si
    jne fail
    cmpw $0x100, %di
    jne fail
    cmpw $2, %cx
    jne fail
    cmpw $0x9876, %es:0x100
    jne fail

    /* First iteration valid, next one invalid: no partial word store. */
    movw $0x1122, %fs:0x100
    movw $0x3344, %fs:0x102
    movb $0x5a, %es:0xffff
    movb $0xa5, %gs:0
    movw $0x100, %si
    movw $0xfffd, %di
    movw $2, %cx
    expect dst_fault, dst_after, 13
dst_fault:
    fs rep movsw
dst_after:
    cmpw $2, 0x600
    jne fail
    cmpw $0x102, %si
    jne fail
    cmpw $0xffff, %di
    jne fail
    cmpw $1, %cx
    jne fail
    cmpw $0x1122, %es:0xfffd
    jne fail
    cmpb $0x5a, %es:0xffff
    jne fail
    cmpb $0xa5, %gs:0
    jne fail

    /* STOS has the same destination rules without a source operand. */
    movw $0x2222, %ax
    expect stos_fault, stos_after, 13
stos_fault:
    stosw
stos_after:
    cmpw $3, 0x600
    jne fail
    cmpw $0xffff, %di
    jne fail
    cmpb $0x5a, %es:0xffff
    jne fail
    cmpb $0xa5, %gs:0
    jne fail

    /* SS override must produce #SS, not #GP; accumulator unchanged. */
    movw $0xffff, %si
    movw $0x7788, %ax
    expect lods_fault, lods_after, 12
lods_fault:
    ss lodsw
lods_after:
    cmpw $4, 0x600
    jne fail
    cmpw $0x7788, %ax
    jne fail
    cmpw $0xffff, %si
    jne fail

    /* Faulting SCAS and CMPS must not replace the condition flags. */
    expect scas_fault, scas_after, 13
    stc
scas_fault:
    scasw
scas_after:
    jnc fail
    cmpw $5, 0x600
    jne fail
    cmpw $0xffff, %di
    jne fail

    movw $0x100, %di
    expect cmps_fault, cmps_after, 13
    stc
cmps_fault:
    fs cmpsw
cmps_after:
    jnc fail
    cmpw $6, 0x600
    jne fail
    cmpw $0xffff, %si
    jne fail
    cmpw $0x100, %di
    jne fail

    /* Address override must not truncate a 32-bit invalid offset. */
    movl $0xffffffff, %edi
    movl $1, %ecx
    expect wide_fault, wide_after, 13
wide_fault:
    addr32 rep stosl
wide_after:
    cmpw $7, 0x600
    jne fail
    cmpl $0xffffffff, %edi
    jne fail
    cmpl $1, %ecx
    jne fail

    /* Backward byte moves remain valid across the 16-bit wrap. */
    movb $0x19, %fs:0
    movb $0x28, %fs:0xffff
    xorw %si, %si
    xorw %di, %di
    movw $2, %cx
    std
    fs rep movsb
    cld
    cmpw $0xfffe, %si
    jne fail
    cmpw $0xfffe, %di
    jne fail
    cmpw $0, %cx
    jne fail
    cmpb $0x19, %es:0
    jne fail
    cmpb $0x28, %es:0xffff
    jne fail
    movb $0x10, %al
    jmp finish

gp:
    cmpw $13, 0x606
    jne fail
    jmp recover
ss_fault:
    cmpw $12, 0x606
    jne fail
recover:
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


def check_dispatch():
    root = Path(__file__).resolve().parents[2]
    text = (root / 'target/i386/tcg/translate-generic.c.inc').read_text()
    for name, regs in (
        ('movs', ('R_ESI', 'R_EDI')), ('stos', ('R_EDI',)),
        ('lods', ('R_ESI',)), ('scas', ('R_EDI',)),
        ('cmps', ('R_ESI', 'R_EDI')),
    ):
        start = text.index(f'static void gen_{name}(')
        body = text[start:text.index('\n}', start)]
        first_access = body.index('gen_string_movl_A0_')
        for reg in regs:
            assert body.index(f'gen_check_real_string_limit(s, ot, {reg}') < first_access
        assert body.count('gen_check_real_string_limit(') == len(regs)
        if 'R_ESI' in regs:
            assert 's->override < 0 ? R_DS : s->override' in body
        if 'R_EDI' in regs:
            assert 'R_EDI, R_ES)' in body
    print('Five real-mode string emitters validate both operands before access')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', type=Path)
    args = parser.parse_args()
    check_dispatch()
    with tempfile.TemporaryDirectory(prefix='real-string-memory-') as tmp:
        root = Path(tmp)
        asm, obj, rom = (root / n for n in ('test.S', 'test.o', 'test.bin'))
        asm.write_text(ROM)
        subprocess.run(['as', '--32', str(asm), '-o', str(obj)], check=True)
        subprocess.run(['ld', '-m', 'elf_i386', '-Ttext', '0', '--oformat',
                        'binary', '-e', 'start', str(obj), '-o', str(rom)],
                       check=True)
        assert rom.stat().st_size == 65536
        print('Real-mode string-memory ROM assembled (64 KiB)')
        if args.qemu is None:
            return
        for cpu, extra in (('486', []), ('pentium_mmx', []), ('max', []),
                           ('max', ['-icount', 'shift=0,sleep=off'])):
            result = subprocess.run([
                str(args.qemu.resolve()), '-machine', 'pc', '-cpu', cpu,
                '-accel', 'tcg,thread=single', '-nodefaults', '-display', 'none',
                '-monitor', 'none', '-serial', 'none', '-no-reboot',
                '-bios', str(rom),
                '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x4', *extra,
            ], timeout=15, capture_output=True, text=True)
            if result.returncode != 33:
                raise RuntimeError(f'{cpu} {extra}: exit={result.returncode}\n'
                                   f'{result.stderr}')
            print(f'{cpu} {extra}: string RAM bounds and restart state passed')


if __name__ == '__main__':
    main()
