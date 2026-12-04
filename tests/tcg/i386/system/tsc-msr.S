/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The TSC MSR and RDTSC share a counter at 200 MHz under fixed icount. */
    .text
    .code32
    .globl main
main:
    cli
    pushl %ebx
    pushl %esi
    pushl %edi
    movl $0x10, %ecx
    movl $0x10000000, %eax
    movl $0x12345678, %edx
    wrmsr

    /* Old Intel writes clear the high dword; AMD writes retain it. */
    rdtsc
    cmpl $EXPECT_HIGH, %edx
    jne fail
    cmpl $0x10000000, %eax
    jb fail
    cmpl $0x10000020, %eax
    ja fail
    movl %eax, %esi
    rdmsr
    cmpl $EXPECT_HIGH, %edx
    jne fail
    cmpl %esi, %eax
    jb fail
    rdtsc
    cmpl $EXPECT_HIGH, %edx
    jne fail
    movl %eax, %edi

    /* 20,000 guest instructions at 1 ns each yield about 4,000 ticks. */
    movl $10000, %ecx
1:
    decl %ecx
    jnz 1b
    rdtsc
    cmpl $EXPECT_HIGH, %edx
    jne fail
    subl %edi, %eax
    cmpl $4000, %eax
    jb fail
    cmpl $4020, %eax
    ja fail

    /* A second write must replace rather than accumulate the bias. */
    movl $0x10, %ecx
    xorl %eax, %eax
    xorl %edx, %edx
    wrmsr
    rdmsr
    testl %edx, %edx
    jnz fail
    cmpl $32, %eax
    ja fail
    xorl %eax, %eax
    jmp done
fail:
    movl $1, %eax
done:
    popl %edi
    popl %esi
    popl %ebx
    ret
    .section .note.GNU-stack,"",@progbits
