#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check shared x87 extension decoding, exceptions and execution."""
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
    movw %ax, %ds
    movw $0x7000, %sp
    movw $ud, 0x18
    movw $0xf000, 0x1a
    movw $nm, 0x1c
    movw $0xf000, 0x1e
    movw $0, 0x600
    movl $1, %eax
    cpuid
    movl %edx, 0x610
    movb $6, 0x614
    andl $0x8001, %edx
    cmpl $0x8001, %edx
    jne 1f
    movb $7, 0x614
1:
    movb $6, 0x615
    testl $1, %ecx
    jz 2f
    movb $7, 0x615
2:
    movl %cr0, %eax
    andl $~12, %eax
    movl %eax, 0x618

    /* In each mode, valid encodings fault with #NM when the FPU is
     * disabled, while unavailable extensions fault with #UD first. */
    movl $8, %edx
test_mode:
    movl 0x618, %eax
    orl %edx, %eax
    movl %eax, %cr0

    .macro trap expected, bytes:vararg
    movb \expected, %al
    movb %al, 0x606
    movw $fault\@, 0x602
    movw $after\@, 0x604
fault\@:
    .byte \bytes
    jmp fail
after\@:
    .endm

    trap 0x614, 0xda, 0xc1       /* FCMOVB ST0, ST1 */
    trap 0x614, 0xdb, 0xf1       /* FCOMI ST0, ST1 */
    trap 0x614, 0xdf, 0xe9       /* FUCOMIP ST0, ST1 */
    trap 0x615, 0xdf, 0x0e, 0x08, 0x06 /* FISTTP word [0608] */
    shrl $1, %edx
    cmpl $4, %edx
    je test_mode
    cmpw $8, 0x600
    jne fail
    movl 0x618, %eax
    movl %eax, %cr0

    /* Opted-in instructions must still operate with the FPU available. */
    cmpb $7, 0x614
    jne compare_done
    fninit
    fld1
    fldz
    stc
    .byte 0xda, 0xc1
    .byte 0xdf, 0x1e, 0x08, 0x06
    cmpw $1, 0x608
    jne fail
    fninit
    fld1
    fldz
    .byte 0xdb, 0xf1
    jnc fail
    .byte 0xdf, 0xe9
    jnc fail
compare_done:
    testl $1, 0x610
    jz done
    cmpb $7, 0x615
    jne done
    fninit
    flds %cs:onehalf
    .byte 0xdf, 0x0e, 0x08, 0x06
    cmpw $1, 0x608
    jne fail
done:
    movb $0x10, %al
    jmp finish

ud:
    cmpb $6, 0x606
    jne fail
    jmp recover
nm:
    cmpb $7, 0x606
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
    iretw
fail:
    movb $0x11, %al
finish:
    outb %al, $0xf4
    hlt
    jmp finish
onehalf:
    .long 0x3fc00000
    .org 0xfff0
    ljmp $0xf000, $start
    .org 0x10000
"""


def check_policy(work):
    root = Path(__file__).resolve().parents[2] / 'target/i386/tcg'
    text = (root / 'translate-x87.c.inc').read_text()
    for variant in ('generic', 'original-x86'):
        translator = (root / f'translate-{variant}.c.inc').read_text()
        assert translator.count('#include "translate-x87.c.inc"') == 1
        assert 'static void gen_x87(' not in translator
    start = text.index('static int x87_decode_exception(')
    body = text[start:text.index('\n}', start)+2]
    # Test the real policy against opcode-byte masks rather than its own
    # internal group numbers. Eight feature and four CR0 combinations.
    stub = r"""
#include <assert.h>
#include <stdint.h>
#define CPUID_FP87 1
#define CPUID_CMOV 0x8000
#define CPUID_EXT_SSE3 1
#define HF_EM_MASK 4
#define HF_TS_MASK 8
#define EXCP06_ILLOP 6
#define EXCP07_PREX 7
"""
    checks = r"""
int main(void)
{
    for (unsigned b=0xd8; b<=0xdf; b++) {
        for (unsigned m=0; m<256; m++) {
            int move = (b==0xda || b==0xdb) && m>=0xc0 && m<=0xdf;
            int compare = (b==0xdb || b==0xdf) && m>=0xe8 && m<=0xf7;
            int trunc = (b==0xdb || b==0xdd || b==0xdf) &&
                        m<0xc0 && (m&0x38)==8;
            for (unsigned f=0; f<8; f++) {
                uint32_t features = (f&1 ? CPUID_FP87 : 0) |
                                    (f&2 ? CPUID_CMOV : 0);
                uint32_t ext = f&4 ? CPUID_EXT_SSE3 : 0;
                for (unsigned cr=0; cr<4; cr++) {
                    uint32_t flags = cr<<2;
                    int unsupported = ((move || compare) && (f&3)!=3) ||
                                      (trunc && !(f&4));
                    int expected = unsupported ? EXCP06_ILLOP :
                                   cr ? EXCP07_PREX : -1;
                    int op = ((b&7)<<3)|((m>>3)&7);
                    assert(x87_decode_exception(m>>6, op, features, ext, flags)
                           == expected);
                }
            }
        }
    }
}
"""
    c, exe = work / 'policy.c', work / 'policy'
    c.write_text(stub + body + checks)
    subprocess.run(['cc', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    print('65536 x87 opcode, feature and CR0 combinations passed')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--qemu', type=Path, required=True)
    parser.add_argument('--assemble-only', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='qemu-x87-policy-') as tmp:
        work = Path(tmp)
        check_policy(work)
        asm, obj, rom = (work / name for name in ('test.S', 'test.o', 'test.bin'))
        asm.write_text(ROM)
        subprocess.run(['as', '--32', str(asm), '-o', str(obj)], check=True)
        subprocess.run(['ld', '-m', 'elf_i386', '-Ttext', '0', '--oformat',
                        'binary', '-e', 'start', str(obj), '-o', str(rom)], check=True)
        assert rom.stat().st_size == 65536
        if args.assemble_only:
            print('x87 feature and exception ROM assembled')
            return
        for cpu in ('pentium', 'max', 'max,cmov=off', 'max,sse3=off',
                    'max,fpu=off'):
            result = subprocess.run([
                str(args.qemu.resolve()), '-machine', 'pc', '-cpu', cpu,
                '-accel', 'tcg,thread=single', '-nodefaults',
                '-display', 'none', '-monitor', 'none', '-serial', 'none',
                '-no-reboot', '-bios', str(rom), '-device',
                'isa-debug-exit,iobase=0xf4,iosize=0x4',
            ], timeout=15, capture_output=True, text=True)
            if result.returncode != 33:
                raise RuntimeError(f'{cpu}: exit={result.returncode}\n{result.stderr}')
            print(f'{cpu}: x87 feature exceptions and execution passed')


if __name__ == '__main__':
    main()
