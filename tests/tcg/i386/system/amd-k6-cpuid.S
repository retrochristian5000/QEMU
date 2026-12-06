/* SPDX-License-Identifier: GPL-2.0-or-later */
/* AMD 23913A/0, appendix B, table 39. */
    .text
    .code32
    .globl main
main:
    pushl %ebx
    xorl %eax, %eax
    cpuid
    cmpl $1, %eax
    jne fail
    cmpl $0x68747541, %ebx
    jne fail
    cmpl $0x69746e65, %edx
    jne fail
    cmpl $0x444d4163, %ecx
    jne fail

    movl $1, %eax
    cpuid
    cmpl $EXPECT_SIGNATURE, %eax
    jne fail
    testl %ebx, %ebx
    jnz fail
    testl %ecx, %ecx
    jnz fail
    cmpl $0x008021bf, %edx
    jne fail

    movl $0x80000000, %eax
    cpuid
    cmpl $EXPECT_XLEVEL, %eax
    jne fail
    orl %ecx, %ebx
    orl %edx, %ebx
    jnz fail

    movl $0x80000001, %eax
    cpuid
    cmpl $(EXPECT_SIGNATURE + 0x100), %eax
    jne fail
    orl %ecx, %ebx
    jnz fail
    cmpl $0x808029bf, %edx
    jne fail

    movl $0x80000005, %eax
    cpuid
    testl %eax, %eax
    jnz fail
    cmpl $0x02800140, %ebx
    jne fail
    cmpl $0x20020220, %ecx
    jne fail
    cmpl $0x20020220, %edx
    jne fail

#if EXPECT_XLEVEL == 0x80000006
    movl $0x80000006, %eax
    cpuid
    orl %ebx, %eax
    orl %edx, %eax
    jnz fail
    cmpl $0x01004220, %ecx
    jne fail
#endif
    xorl %eax, %eax
    jmp done
fail:
    movl $1, %eax
done:
    popl %ebx
    ret

    .section .note.GNU-stack,"",@progbits
