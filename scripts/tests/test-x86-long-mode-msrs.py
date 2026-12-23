#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check common TCG MSR dispatch with and without guest Long Mode capability."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROM = r"""
    .code16
    .text
    .org 0
    .global start

    .macro expect pc, next
        movw $\pc, 0x602
        movw $\next, 0x604
    .endm
start:
    cli
    cld
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $0x7000, %sp
    movw $gp, 0x34
    movw $0xf000, 0x36
    movw $0, 0x600
    movl $1, %eax
    cpuid
    testl $0x20, %edx
    jz fail
    movl $0x80000000, %eax
    cpuid
    cmpl $0x80000001, %eax
    jb no_lm
    movl $0x80000001, %eax
    cpuid
    testl $0x20000000, %edx
    jz no_lm
    .if EXPECT_LM == 0
    jmp fail
    .endif

    /* 64-bit-capable CPU supports these MSRs before entering Long Mode. */
    movw $msrs, %si
    movw $6, %bp
valid_loop:
    movl %cs:(%si), %ecx
    movl $0x12345678, %eax
    xorl %edx, %edx
    wrmsr
    rdmsr
    cmpl $0x12345678, %eax
    jne fail
    testl %edx, %edx
    jne fail
    addw $4, %si
    decw %bp
    jnz valid_loop
    movl $0xc0000080, %ecx
    rdmsr
    movl %eax, %ebx
    orl $0x100, %eax
    wrmsr
    rdmsr
    testl $0x100, %eax
    jz fail
    testl $0x400, %eax
    jnz fail
    movl %ebx, %eax
    wrmsr
    cmpw $0, 0x600
    jne fail
    jmp shared

no_lm:
    .if EXPECT_LM != 0
    jmp fail
    .endif
    movw $msrs, %si
    movw $6, %bp
invalid_loop:
    movl %cs:(%si), %ecx
    movl $0x12345678, %eax
    movl $0x89abcdef, %edx
    expect bad_write, after_write
bad_write:
    wrmsr
after_write:
    cmpl $0x12345678, %eax
    jne fail
    cmpl $0x89abcdef, %edx
    jne fail
    expect bad_read, after_read
bad_read:
    rdmsr
after_read:
    cmpl $0x12345678, %eax
    jne fail
    cmpl $0x89abcdef, %edx
    jne fail
    addw $4, %si
    decw %bp
    jnz invalid_loop
    cmpw $12, 0x600
    jne fail
    /* The existing common EFER mask must also keep LME/LMA off. */
    movl $0xc0000080, %ecx
    rdmsr
    movl %eax, %ebx
    orl $0x100, %eax
    wrmsr
    rdmsr
    testl $0x500, %eax
    jnz fail
    movl %ebx, %eax
    wrmsr

shared:
    /* STAR and TSC_AUX remain independently available on CPUs that
     * advertise the corresponding SYSCALL and RDTSCP capabilities. */
    movl $0x80000000, %eax
    cpuid
    cmpl $0x80000001, %eax
    jb done
    movl $0x80000001, %eax
    cpuid
    movl %edx, %ebx
    testl $0x800, %ebx
    jz no_star
    movl $0xc0000081, %ecx
    movl $0x2468, %eax
    xorl %edx, %edx
    wrmsr
    rdmsr
    cmpl $0x2468, %eax
    jne fail
    testl %edx, %edx
    jne fail
no_star:
    testl $0x08000000, %ebx
    jz done
    movl $0xc0000103, %ecx
    movl $0x1357, %eax
    xorl %edx, %edx
    wrmsr
    rdmsr
    cmpl $0x1357, %eax
    jne fail
    testl %edx, %edx
    jne fail
done:
    .if EXPECT_LM
    jmp enter_long_mode
    .endif
    movb $0x10, %al
    jmp finish
gp:
    pushw %bp
    movw %sp, %bp
    pushl %eax
    movw 2(%bp), %ax
    cmpw 0x602, %ax
    jne fail
    cmpw $0xf000, 4(%bp)
    jne fail
    movw 0x604, %ax
    movw %ax, 2(%bp)
    incw 0x600
    popl %eax
    popw %bp
    iret
fail:
    movb $0x11, %al
finish:
    outb %al, $0xf4
    hlt
    jmp finish
msrs:
    .long 0xc0000082, 0xc0000083, 0xc0000084
    .long 0xc0000100, 0xc0000101, 0xc0000102
    .if EXPECT_LM
enter_long_mode:
    /* Actual Long Mode entry on the capable CPU. Identity map the first
     * 2 MiB, including this ROM and the test stack. */
    xorw %ax, %ax
    movw %ax, %es
    movw $0x1000, %di
    movw $3072, %cx
    xorl %eax, %eax
    rep stosl
    movl $0x2003, 0x1000
    movl $0x3003, 0x2000
    movl $0x83, 0x3000
    lgdtl %cs:gdt_desc
    movl %cr0, %eax
    orl $1, %eax
    movl %eax, %cr0
    ljmpl $0x08, $(0xf0000+pm32)
    .code32
pm32:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movl $0x7000, %esp
    movl %cr4, %eax
    orl $0x20, %eax
    movl %eax, %cr4
    movl $0x1000, %eax
    movl %eax, %cr3
    movl $0xc0000080, %ecx
    rdmsr
    orl $0x100, %eax
    wrmsr
    movl %cr0, %eax
    orl $0x80000000, %eax
    movl %eax, %cr0
    ljmpl $0x18, $(0xf0000+lm64)
    .code64
lm64:
    movl $0xc0000080, %ecx
    rdmsr
    andl $0x500, %eax
    cmpl $0x500, %eax
    jne lm_fail
    movabs $0x123456789abcdef0, %r8
    movabs $0x123456789abcdef0, %rax
    cmpq %r8, %rax
    jne lm_fail
    movb $0x10, %al
    jmp lm_exit
lm_fail:
    movb $0x11, %al
lm_exit:
    outb %al, $0xf4
    hlt
    jmp lm_exit
    .code16
    .align 8
gdt:
    .quad 0
    .quad 0x00cf9a000000ffff
    .quad 0x00cf92000000ffff
    .quad 0x00af9a000000ffff
gdt_desc:
    .word gdt_desc - gdt - 1
    .long 0xf0000+gdt
    .endif
    .org 0xfff0
    ljmp $0xf000, $start
    .org 0x10000
"""


def check_policy(work):
    root = Path(__file__).resolve().parents[2]
    src = (root / 'target/i386/tcg/system/misc_helper.c').read_text()
    start = src.index('static bool tcg_has_long_mode(')
    end = src.index('void helper_wrmsr(', start)
    body = src[start:end]
    assert 'if (tcg_has_long_mode(env)) {\n                update_mask |= MSR_EFER_LME;' in src
    for fn, write in [('helper_wrmsr', 'true'), ('helper_rdmsr', 'false')]:
        a = src.index('void ' + fn + '(')
        b = src.index('\n}', a)
        part = src[a:b]
        assert part.index('cpu_svm_check_intercept_param(') < part.index(
            'tcg_access_long_mode_msr(') < part.index('switch (')
        assert f'{write}, &val, GETPC()' in part
        assert 'case MSR_LSTAR:' not in part
    stub = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <setjmp.h>
#include <stdio.h>
#define FEAT_8000_0001_EDX 0
#define CPUID_EXT2_LM (1u << 29)
#define EXCP0D_GPF 13
#define MSR_LSTAR 0xc0000082
#define MSR_CSTAR 0xc0000083
#define MSR_FMASK 0xc0000084
#define MSR_FSBASE 0xc0000100
#define MSR_GSBASE 0xc0000101
#define MSR_KERNELGSBASE 0xc0000102
#define R_FS 0
#define R_GS 1
typedef struct {
    uint32_t features[1];
    struct { uint64_t base; } segs[2];
#ifdef TARGET_X86_64
    uint64_t lstar, cstar, fmask, kernelgsbase;
#endif
} CPUX86State;
static jmp_buf fault;
static void raise_exception_err_ra(CPUX86State *env, int vector, int error,
                                   uintptr_t ra)
{
    assert(env && vector == EXCP0D_GPF && !error && ra == 42);
    longjmp(fault, 1);
}
"""
    checks = r"""
static CPUX86State env;
static uint64_t value;
int main(void)
{
    const uint32_t msrs[] = {MSR_LSTAR, MSR_CSTAR, MSR_FMASK,
                             MSR_FSBASE, MSR_GSBASE, MSR_KERNELGSBASE};
    const uint32_t other[] = {0xc0000080, 0xc0000081, 0xc0000103, 0x10};
    unsigned count = 0;
    for (unsigned lm = 0; lm < 2; lm++) {
        env.features[0] = lm ? CPUID_EXT2_LM : 0;
#ifdef TARGET_X86_64
        bool allowed = lm;
#else
        bool allowed = false;
#endif
        assert(tcg_has_long_mode(&env) == allowed);
        for (unsigned i = 0; i < sizeof(msrs)/sizeof(*msrs); i++) {
            value = 0x123456789abcdef0ULL + i;
            if (!setjmp(fault)) {
                assert(tcg_access_long_mode_msr(&env, msrs[i], true,
                                               &value, 42));
                assert(allowed);
            } else {
                assert(!allowed);
            }
            value = 0xdeadbeef;
            if (!setjmp(fault)) {
                assert(tcg_access_long_mode_msr(&env, msrs[i], false,
                                               &value, 42));
                assert(allowed && value == 0x123456789abcdef0ULL + i);
            } else {
                assert(!allowed && value == 0xdeadbeef);
            }
            count += 2;
        }
        for (unsigned i = 0; i < sizeof(other)/sizeof(*other); i++) {
            assert(!tcg_access_long_mode_msr(&env, other[i], true,
                                            &value, 42));
            assert(!tcg_access_long_mode_msr(&env, other[i], false,
                                            &value, 42));
            count += 2;
        }
    }
    printf("%u shared Long Mode MSR dispatch checks passed\n", count);
}
"""
    c, binary = work / 'policy.c', work / 'policy'
    c.write_text(stub + body + checks)
    for flags in ([], ['-DTARGET_X86_64']):
        subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                        *flags, str(c), '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu', type=Path)
    parser.add_argument('--target', choices=('i386', 'x86_64'))
    args = parser.parse_args()
    if args.qemu and not args.target:
        parser.error('--target is required with --qemu')
    with tempfile.TemporaryDirectory(prefix='long-mode-msr-') as tmp:
        work = Path(tmp)
        check_policy(work)
        asm, obj = work / 'probe.S', work / 'probe.o'
        asm.write_text(ROM)
        roms = {}
        for lm in (0, 1):
            rom = work / f'lm{lm}.bin'
            subprocess.run(['as', '--32', '--fatal-warnings', '--defsym',
                            f'EXPECT_LM={lm}', str(asm), '-o', str(obj)],
                           check=True)
            subprocess.run(['ld', '-m', 'elf_i386', '-Ttext', '0', '--oformat',
                            'binary', '-e', 'start', str(obj), '-o', str(rom)],
                           check=True)
            assert rom.stat().st_size == 65536
            roms[lm] = rom
        print('Both capability-specific guest ROMs assembled')
        if not args.qemu:
            return
        cases = [('qemu32', 0), ('max', int(args.target == 'x86_64'))]
        if args.target == 'x86_64':
            cases += [('qemu64,lm=off', 0), ('qemu64', 1)]
        for cpu, lm in cases:
            result = subprocess.run([
                str(args.qemu.resolve()), '-machine', 'pc', '-cpu', cpu,
                '-accel', 'tcg,thread=single', '-nodefaults', '-display', 'none',
                '-monitor', 'none', '-serial', 'none', '-no-reboot',
                '-bios', str(roms[lm]),
                '-device', 'isa-debug-exit,iobase=0xf4,iosize=4',
            ], timeout=15, capture_output=True, text=True)
            if result.returncode != 33:
                raise RuntimeError(f'{cpu}: exit={result.returncode}\n'
                                   f'{result.stderr}')
            print(f'{args.target} {cpu}: Long Mode capability and MSRs passed')


if __name__ == '__main__':
    main()
