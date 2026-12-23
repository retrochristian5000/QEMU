#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Test complete real-mode far-pointer operands and precise guest faults."""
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
        movw %sp, 0x608
    .endm
start:
    cli
    cld
    xorw %ax, %ax
    movw %ax, %ss
    movw $0x7000, %sp
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw $gp, 0x34
    movw $0xf000, 0x36
    movw $ss_fault, 0x30
    movw $0xf000, 0x32
    movw $0, 0x600

    /* Last fully valid 16:16 pointer and 16:32 pointer. */
    movw $0x1234, 0xfffc
    movw $0x2000, 0xfffe
    lesw 0xfffc, %bx
    cmpw $0x1234, %bx
    jne fail
    movw %es, %ax
    cmpw $0x2000, %ax
    jne fail
    movl $0x12345678, 0xfffa
    lfs 0xfffa, %ebx
    cmpl $0x12345678, %ebx
    jne fail
    movw %fs, %ax
    cmpw $0x2000, %ax
    jne fail

    /* The offset fits, but the selector runs past the segment end.
     * Neither the destination register nor the segment may change. */
    movl $0xaabbccdd, %ebx
    expect bad_les, after_les, 13
bad_les:
    lesw 0xfffd, %bx
after_les:
    cmpw $1, 0x600
    jne fail
    cmpl $0xaabbccdd, %ebx
    jne fail
    movw %es, %ax
    cmpw $0x2000, %ax
    jne fail

    expect bad_lfs, after_lfs, 13
bad_lfs:
    lfs 0xfffc, %ebx
after_lfs:
    cmpw $2, 0x600
    jne fail
    cmpl $0xaabbccdd, %ebx
    jne fail
    movw %fs, %ax
    cmpw $0x2000, %ax
    jne fail

    /* BP defaults to SS even when the destination is DS. */
    movw $0xfffd, %bp
    expect bad_lds, after_lds, 12
bad_lds:
    ldsw (%bp), %bx
after_lds:
    cmpw $3, 0x600
    jne fail
    cmpl $0xaabbccdd, %ebx
    jne fail
    movw %ds, %ax
    testw %ax, %ax
    jne fail

    /* Override the BP default to DS; the vector must now be #GP. */
    expect bad_lgs, after_lgs, 13
bad_lgs:
    ds lgs (%bp), %bx
after_lgs:
    cmpw $4, 0x600
    jne fail
    cmpl $0xaabbccdd, %ebx
    jne fail
    movw %gs, %ax
    testw %ax, %ax
    jne fail

    /* Failed LSS must leave the stack and interrupt state untouched. */
    expect bad_lss, after_lss, 13
bad_lss:
    lss 0xfffd, %bx
after_lss:
    cmpw $5, 0x600
    jne fail
    cmpl $0xaabbccdd, %ebx
    jne fail
    cmpw $0x7000, %sp
    jne fail
    movw %ss, %ax
    testw %ax, %ax
    jne fail

    /* A 32-bit address override must not wrap the end of the operand. */
    movl $0xffffffff, %esi
    expect bad_addr32, after_addr32, 13
bad_addr32:
    addr32 lesw (%esi), %bx
after_addr32:
    cmpw $6, 0x600
    jne fail
    cmpl $0xaabbccdd, %ebx
    jne fail

    /* A 16-bit effective address wraps before checking its span. */
    movw $0x2468, 0x100
    movw $0x2000, 0x102
    movw $0xfffc, %si
    lesw 0x104(%si), %bx
    cmpw $0x2468, %bx
    jne fail
    movw %es, %ax
    cmpw $0x2000, %ax
    jne fail
    xorw %ax, %ax
    movw %ax, %es

    /* Real far call and far jump in the final complete pointer slot. */
    movw $sub16, 0xfffc
    movw $0xf000, 0xfffe
    lcallw *0xfffc
    cmpw $0x7000, %sp
    jne fail
    movw $valid_jmp, 0xfffc
    ljmpw *0xfffc
    jmp fail
sub16:
    lretw
valid_jmp:
    /* Far CALL and JMP must fault before consuming a partial pointer.
     * CALL must not push a return address on failure. */
    expect bad_call, after_call, 13
bad_call:
    lcallw *0xfffd
after_call:
    cmpw $7, 0x600
    jne fail
    cmpw $0x7000, %sp
    jne fail

    expect bad_jmp, after_jmp, 12
bad_jmp:
    ljmpl *(%bp)
after_jmp:
    cmpw $8, 0x600
    jne fail
    cmpw $0x7000, %sp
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
    leaw 8(%bp), %ax
    cmpw 0x608, %ax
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
    path = Path(__file__).resolve().parents[2] / 'target/i386/tcg'
    emit = (path / 'emit-generic.c.inc').read_text()
    start = emit.index('static void gen_lea_modrm(')
    body = emit[start:emit.index('\n}', start)]
    assert 'decode->e.s1 == X86_SIZE_p' in body
    assert 'decode->op[1].has_ea' in body
    assert body.index('gen_check_real_memory_limit(') < body.index('gen_lea_v_seg(')
    assert '(1 << decode->op[1].ot) + 2' in body
    orig = (path / 'emit-original-x86.c.inc').read_text()
    assert 'gen_check_real_memory_limit(' not in orig
    print('Far pointers are checked before address linearization and either load')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='real-far-pointer-') as tmp:
        root = Path(tmp)
        asm, obj, rom = (root / n for n in ('test.S', 'test.o', 'test.bin'))
        asm.write_text(ROM)
        subprocess.run(['as', '--32', '--fatal-warnings', str(asm),
                        '-o', str(obj)], check=True)
        subprocess.run(['ld', '-m', 'elf_i386', '-Ttext', '0', '--oformat',
                        'binary', '-e', 'start', str(obj), '-o', str(rom)],
                       check=True)
        assert rom.stat().st_size == 65536
        print('Real-mode far-pointer ROM assembled (64 KiB)')
        check_dispatch()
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
            print(f'{cpu} {extra}: eight precise far-pointer faults passed')


if __name__ == '__main__':
    main()
