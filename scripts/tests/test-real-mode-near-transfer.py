#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify precise real-mode near CALL/JMP/RET exceptions and stack state."""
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

    /* Valid 16-bit and operand-overridden 32-bit near transfers. */
    movw $sub16, %ax
    callw *%ax
    movl $sub32, %eax
    calll *%eax
    cmpw $0x7000, %sp
    jne fail
    movl $valid_jmp, %eax
    jmpl *%eax
    jmp fail
sub16:
    retw
sub32:
    retl
valid_jmp:
    /* Invalid 32-bit destination: the instruction itself faults,
     * and CALL must not push its return address before the fault. */
    movw $fault_call, 0x602
    movw $after_call, 0x604
    movw %sp, 0x606
    movl $0x10000, %eax
fault_call:
    .byte 0x66, 0xff, 0xd0
after_call:
    cmpw $1, 0x600
    jne fail
    cmpw $0x7000, %sp
    jne fail

    movw $fault_jmp, 0x602
    movw $after_jmp, 0x604
    movw %sp, 0x606
    movl $0x10000, %eax
fault_jmp:
    .byte 0x66, 0xff, 0xe0
after_jmp:
    cmpw $2, 0x600
    jne fail
    cmpw $0x7000, %sp
    jne fail

    /* RET with an immediate adjustment must leave the entire return
     * pointer and parameter area untouched on the fault. */
    pushw $0x2468
    pushl $0x10000
    movw $fault_ret, 0x602
    movw $after_ret, 0x604
    movw %sp, 0x606
fault_ret:
    .byte 0x66, 0xc2, 0x02, 0x00
after_ret:
    cmpw $3, 0x600
    jne fail
    cmpw $0x6ffa, %sp
    jne fail
    popl %eax
    cmpl $0x10000, %eax
    jne fail
    popw %ax
    cmpw $0x2468, %ax
    jne fail
    cmpw $0x7000, %sp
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
    leaw 8(%bp), %ax
    cmpw 0x606, %ax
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


def check_emitters(work):
    """Check the actual emitter ordering without building full QEMU."""
    root = Path(__file__).resolve().parents[2]
    source = (root / 'target/i386/tcg/emit-generic.c.inc').read_text()
    def function(name):
        start = source.index('static void ' + name + '(DisasContext *s,')
        while source.index(';', start) < source.index('\n{', start):
            start = source.index('static void ' + name + '(DisasContext *s,',
                                 start + 1)
        return source[start:source.index('\n}', start) + 2]
    # The next EIP push, pop update and jump commit are mocked separately.
    # A check must precede each architectural mutation.
    stub = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef unsigned MemOp;
typedef struct { int is_jmp; } Base;
typedef struct { int pe, vm86; unsigned T0; Base base; } DisasContext;
typedef struct { struct { int op1; } e; int immediate; } X86DecodedInsn;
#define PE(s) ((s)->pe)
#define VM86(s) ((s)->vm86)
#define X86_TYPE_I 1
#define DISAS_JUMP 1
static char trace[16];
static unsigned n;
static void event(char c) { trace[n++] = c; }
static unsigned eip_next_tl(DisasContext *s) { (void)s; return 0; }
static void gen_check_real_cs_limit(DisasContext *s, unsigned offset)
{ assert(offset == s->T0); event('C'); }
static void gen_push_v(DisasContext *s, unsigned v)
{ (void)s; (void)v; event('P'); }
static MemOp gen_pop_T0(DisasContext *s) { (void)s; event('L'); return 2; }
static void gen_stack_update(DisasContext *s, int n)
{ (void)s; assert(n == 6); event('U'); }
static void gen_op_jmp_v(DisasContext *s, unsigned v)
{ assert(v == s->T0); event('J'); }
static void gen_bnd_jmp(DisasContext *s) { (void)s; event('B'); }
static void gen_JMP_m(DisasContext *, X86DecodedInsn *);
"""
    checks = r"""
static void check(void (*fn)(DisasContext *, X86DecodedInsn *),
                  int pe, int vm86, const char *expected)
{
    DisasContext s = { .pe=pe, .vm86=vm86, .T0=0x10000 };
    X86DecodedInsn d = { .e.op1=X86_TYPE_I, .immediate=2 };
    memset(trace, 0, sizeof(trace)); n=0;
    fn(&s, &d);
    assert(!strcmp(trace, expected) && s.base.is_jmp == DISAS_JUMP);
}
int main(void)
{
    for (int pe=0; pe<2; pe++) {
        for (int vm=0; vm<2; vm++) {
            int check_limit = !pe || vm;
            check(gen_CALL_m, pe, vm, check_limit ? "CPJB" : "PJB");
            check(gen_JMP_m, pe, vm, check_limit ? "CJB" : "JB");
            check(gen_RET, pe, vm, check_limit ? "LCUJB" : "LUJB");
        }
    }
}
"""
    c = work / 'emit.c'
    exe = work / 'emit'
    c.write_text(stub + function('gen_JMP_m') + function('gen_CALL_m') +
                 function('gen_RET') + checks)
    subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                    '-Wno-unused-parameter', '-Wno-unused-function',
                    str(c), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    print('12 near-transfer emitter ordering cases passed')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--qemu', type=Path, required=True)
    parser.add_argument('--assemble-only', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='qemu-real-near-') as tmp:
        work = Path(tmp)
        check_emitters(work)
        asm, obj, rom = (work / name for name in ('test.S', 'test.o', 'test.bin'))
        asm.write_text(ROM)
        subprocess.run(['as', '--32', str(asm), '-o', str(obj)], check=True)
        subprocess.run(['ld', '-m', 'elf_i386', '-Ttext', '0',
                        '--oformat', 'binary', '-e', 'start',
                        str(obj), '-o', str(rom)], check=True)
        assert rom.stat().st_size == 65536
        if args.assemble_only:
            print('Real-mode near transfer ROM assembled')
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
            print(f'{cpu} {extra}: real-mode near transfer checks passed')


if __name__ == '__main__':
    main()
