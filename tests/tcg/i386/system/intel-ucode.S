/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Synthetic revision queries; no actual microcode data is loaded. */
    .text
    .code32
    .globl main
main:
    cli
    pushl %ebx
    movl $1, %eax
    cpuid
    call read_revision
    cmpl $EXPECT_LOW, %eax
    jne fail
    cmpl $EXPECT_HIGH, %edx
    jne fail

    movl $0x8b, %ecx
    xorl %eax, %eax
    xorl %edx, %edx
    wrmsr
    call read_revision
#if EXPECT_LATCH
    orl %edx, %eax
    jne fail
#else
    cmpl $EXPECT_LOW, %eax
    jne fail
    cmpl $EXPECT_HIGH, %edx
    jne fail
#endif
    /* The documented verification sequence refreshes the signature. */
    movl $1, %eax
    cpuid
    call read_revision
    cmpl $EXPECT_LOW, %eax
    jne fail
    cmpl $EXPECT_HIGH, %edx
    jne fail

    /* Clearing the latch must not modify the configured revision. */
    movl $0x8b, %ecx
    xorl %eax, %eax
    xorl %edx, %edx
    wrmsr
    movl $1, %eax
    cpuid
    call read_revision
    cmpl $EXPECT_LOW, %eax
    jne fail
    cmpl $EXPECT_HIGH, %edx
    jne fail
    xorl %eax, %eax
    jmp done
fail:
    movl $1, %eax
done:
    popl %ebx
    ret
read_revision:
    movl $0x8b, %ecx
    rdmsr
    ret
    .section .note.GNU-stack,"",@progbits
