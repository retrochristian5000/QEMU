#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Test real-mode INS/OUTS faults and ATAPI packet transfers."""
import argparse
import struct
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
    movw $ss_fault, 0x30
    movw $0xf000, 0x32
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
    /* SS override must raise #SS, not #GP, before any port write. */
    movw $fault_ss, 0x602
    movw $after_ss, 0x604
    movl $0x5678ffff, %esi
    movw $2, %cx
fault_ss:
    .byte 0x36, 0xf3, 0x6f /* SS: REP OUTSW */
after_ss:
    cmpw $5, 0x600
    jne fail
    cmpl $0x5678ffff, %esi
    jne fail
    cmpw $2, %cx
    jne fail
    movb $0x10, %al
    jmp finish

ss_fault:
    cmpw $4, 0x600
    jne fail
    jmp recover
gp:
    cmpw $4, 0x600
    jae fail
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


ATAPI_ROM = r"""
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
    movw $0xf000, 0x32
    movw $ss_fault, 0x30
    movw $0, 0x600

    /* A ROM bypasses BIOS PCI setup. Enable PIIX3 IDE I/O decoding. */
    movw $0xcf8, %dx
    movl $0x80000904, %eax
    outl %eax, %dx
    movw $0xcfc, %dx
    movw $1, %ax
    outw %ax, %dx
    movw $0xcf8, %dx
    movl $0x80000940, %eax
    outl %eax, %dx
    movw $0xcfe, %dx
    movw $0x8000, %ax
    outw %ax, %dx

    /* Secondary master, polled PIO, one 2048-byte READ(10). */
    movw $0x376, %dx
    movb $2, %al
    outb %al, %dx
    movw $0x176, %dx
    movb $0xa0, %al
    outb %al, %dx
    movw $0x171, %dx
    xorb %al, %al
    outb %al, %dx
    movw $0x174, %dx
    outb %al, %dx
    incw %dx
    movb $8, %al
    outb %al, %dx
    movw $0x177, %dx
    movb $0xa0, %al
    outb %al, %dx
    movb $8, %bh
    call wait_status
    movw $0x172, %dx
    inb %dx, %al
    andb $3, %al
    cmpb $1, %al
    jne fail

    /* Fault before the first packet word; controller must still accept
     * the complete CDB afterwards. SS source differs from ordinary DS. */
    movw $0x170, %dx
    movl $0xaaaaFFFF, %esi
    movl $0xbbbb0006, %ecx
fault_packet:
    .byte 0x36, 0xf3, 0x6f
after_fault:
    cmpw $1, 0x600
    jne fail
    cmpl $0xaaaaffff, %esi
    jne fail
    cmpl $0xbbbb0006, %ecx
    jne fail
    movw $0x0028, 0xfff4
    movw $0, 0xfff6
    movw $0, 0xfff8
    movw $0, 0xfffa
    movw $1, 0xfffc
    movw $0, 0xfffe
    movw $0xfff4, %si
    .byte 0x36, 0xf3, 0x6f
    cmpl $0xaaaa0000, %esi
    jne fail
    cmpl $0xbbbb0000, %ecx
    jne fail

    movb $8, %bh
    call wait_status
    movw $0x172, %dx
    inb %dx, %al
    andb $3, %al
    cmpb $2, %al
    jne fail
    movw $0x174, %dx
    inb %dx, %al
    testb %al, %al
    jne fail
    incw %dx
    inb %dx, %al
    cmpb $8, %al
    jne fail

    /* The 16-bit index wraps between complete words. Check every word
     * from the actual optical image, not just the final register values. */
    movw $0x2000, %ax
    movw %ax, %es
    movw $0x170, %dx
    movl $0x1234fc00, %edi
    movl $0xabcd0400, %ecx
    rep insw
    cmpl $0x12340400, %edi
    jne fail
    cmpl $0xabcd0000, %ecx
    jne fail
    xorb %bh, %bh
    call wait_status
    movw $0xfc00, %di
    movw $1024, %cx
    movw $0x1000, %ax
1:
    scasw
    jne fail
    incw %ax
    loop 1b
    movb $0x10, %al
    jmp finish

wait_status:
    movw $0x376, %dx
    movl $1000000, %ebp
2:
    inb %dx, %al
    testb $0x80, %al
    jnz 3f
    testb $0x21, %al
    jnz fail
    andb $8, %al
    cmpb %bh, %al
    je 4f
3:
    decl %ebp
    jnz 2b
    jmp fail
4:
    retw

ss_fault:
    pushw %bp
    movw %sp, %bp
    cmpw $fault_packet, 2(%bp)
    jne fail
    cmpw $0xf000, 4(%bp)
    jne fail
    movw $after_fault, 2(%bp)
    incw 0x600
    popw %bp
    iretw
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

def check_fault_helper(work):
    root = Path(__file__).resolve().parents[2]
    helper = (root / 'target/i386/tcg/excp_helper.c').read_text()
    start = helper.index('G_NORETURN void helper_raise_real_io_limit(')
    body = helper[start:helper.index('\n}', start) + 2]
    stub = r"""
#include <assert.h>
#define G_NORETURN
#define GETPC() 42
#define EXCP0D_GPF 13
#define EXCP0C_STACK 12
enum { R_ES, R_CS, R_SS, R_DS, R_FS, R_GS };
typedef struct { int exception; } CPUX86State;
static void raise_exception_err_ra(CPUX86State *env, int n, int err, int ra)
{ assert(err == 0 && ra == 42); env->exception = n; }
"""
    checks = r"""
int main(void)
{
    for (int seg=R_ES; seg<=R_GS; seg++) {
        CPUX86State env = {0};
        helper_raise_real_io_limit(&env, seg);
        assert(env.exception == (seg == R_SS ? EXCP0C_STACK : EXCP0D_GPF));
    }
}
"""
    c, exe = work / 'limits.c', work / 'limits'
    c.write_text(stub + body + checks)
    subprocess.run(['cc', '-Wall', '-Wextra', '-Werror', str(c), '-o',
                    str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    translate = (root / 'target/i386/tcg/translate-generic.c.inc').read_text()
    assert 'gen_helper_raise_real_io_limit(tcg_env, tcg_constant_i32(seg))' in translate
    print('Real-mode I/O fault vector: six segment cases passed')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--qemu', type=Path, required=True)
    parser.add_argument('--assemble-only', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='qemu-real-io-') as tmp:
        work = Path(tmp)
        check_fault_helper(work)
        asm, obj, rom = (work / name for name in ('test.S', 'test.o', 'test.bin'))
        asm.write_text(ROM)
        subprocess.run(['as', '--32', str(asm), '-o', str(obj)], check=True)
        subprocess.run(['ld', '-m', 'elf_i386', '-Ttext', '0',
                        '--oformat', 'binary', '-e', 'start',
                        str(obj), '-o', str(rom)], check=True)
        assert rom.stat().st_size == 65536
        atapi_asm, atapi_obj, atapi_rom = (work / name for name in
                                           ('atapi.S', 'atapi.o', 'atapi.bin'))
        atapi_asm.write_text(ATAPI_ROM)
        subprocess.run(['as', '--32', str(atapi_asm), '-o', str(atapi_obj)], check=True)
        subprocess.run(['ld', '-m', 'elf_i386', '-Ttext', '0',
                        '--oformat', 'binary', '-e', 'start',
                        str(atapi_obj), '-o', str(atapi_rom)], check=True)
        assert atapi_rom.stat().st_size == 65536
        if args.assemble_only:
            print('Real-mode I/O and ATAPI ROMs assembled')
            return
        for cpu, extra in (('486', []), ('pentium_mmx', []),
                           ('pentium_mmx', ['-icount', 'shift=0,sleep=off']),
                           ('max', []),
                           ('max', ['-icount', 'shift=0,sleep=off']),
                           ('max,vme=off', [])):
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
        # Read a deterministic raw optical sector; no guest image writes.
        cd = work / 'test.iso'
        cd.write_bytes(struct.pack('<1024H', *range(0x1000, 0x1400)) + bytes(31*2048))
        for cpu, extra in (('486', []), ('max', []),
                           ('max', ['-icount', 'shift=0,sleep=off'])):
            result = subprocess.run([
                str(args.qemu.resolve()), '-machine', 'pc', '-cpu', cpu,
                '-accel', 'tcg,thread=single', '-nodefaults',
                '-display', 'none', '-monitor', 'none', '-serial', 'none',
                '-no-reboot', '-bios', str(atapi_rom),
                '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x4',
                '-drive', f'file={cd},if=none,id=optical,media=cdrom,format=raw,readonly=on',
                '-device', 'ide-cd,drive=optical,bus=ide.1,unit=0', *extra,
            ], timeout=15, capture_output=True, text=True)
            if result.returncode != 33:
                raise RuntimeError(f'{cpu} {extra}: ATAPI exit={result.returncode}\n'
                                   f'{result.stderr}')
            print(f'{cpu} {extra}: real-mode ATAPI packet and sector data passed')


if __name__ == '__main__':
    main()
