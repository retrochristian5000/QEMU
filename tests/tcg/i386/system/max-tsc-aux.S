/* SPDX-License-Identifier: GPL-2.0-or-later */
/* CPUID and fixed-width processor-ID results under -cpu max. */
    .text
    .code32
    .globl main
main:
    pushl %ebx
    movl $7, %eax
    xorl %ecx, %ecx
    cpuid
    testl $(1 << 22), %ecx
    jz fail
    movl $0x80000001, %eax
    cpuid
    testl $(1 << 27), %edx
    jz fail

    movl $0xc0000103, %ecx
    movl $0x89abcdef, %eax
    xorl %edx, %edx
    wrmsr
    rdmsr
    cmpl $0x89abcdef, %eax
    jne fail
    testl %edx, %edx
    jnz fail

    /* F3 0F C7 /7, with and without a redundant 66 prefix. */
    movl $0x12345678, %ebx
    .byte 0xf3, 0x0f, 0xc7, 0xfb
    cmpl $0x89abcdef, %ebx
    jne fail
    movl $0x12345678, %ebx
    .byte 0x66, 0xf3, 0x0f, 0xc7, 0xfb
    cmpl $0x89abcdef, %ebx
    jne fail

    movl $0x12345678, %ecx
    rdtscp
    cmpl $0x89abcdef, %ecx
    jne fail
    movl $0x12345678, %ecx
    .byte 0x66, 0x0f, 0x01, 0xf9
    cmpl $0x89abcdef, %ecx
    jne fail
    xorl %eax, %eax
    jmp done
fail:
    movl $1, %eax
done:
    popl %ebx
    ret
    .section .note.GNU-stack,"",@progbits
