/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * 32-bit Watcom register ABI instruction sequences.
 * Reference: Open Watcom C/C++ User's Guide, 32-bit Passing Arguments
 * Using Register-Based Calling Conventions and Returning Structures.
 * https://open-watcom.github.io/open-watcom-v2-wikidocs/cguide.html
 */
    .text
    .code32
    .globl main
main:
    pushl %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    movl %esp, %ebp
    movl $0x13579bdf, %edi
    movl $0x2468ace0, %esi

    /* Four register arguments, then two caller-cleaned stack arguments. */
    movl $1, %eax
    movl $2, %edx
    movl $3, %ebx
    movl $4, %ecx
    pushl $6
    pushl $5
    call sum_
    cmpl $21, %eax
    jne fail
    cmpl $2, %edx
    jne fail
    leal -8(%ebp), %edx
    cmpl %edx, %esp
    jne fail
    addl $8, %esp
    cmpl $3, %ebx
    jne fail
    cmpl $4, %ecx
    jne fail
    cmpl $0x13579bdf, %edi
    jne fail
    cmpl $0x2468ace0, %esi
    jne fail

    /* Two scalar arguments; MUL returns a wide scalar in EDX:EAX. */
    movl $0xffffffff, %eax
    movl $2, %edx
    call multiply_
    cmpl $0xfffffffe, %eax
    jne fail
    cmpl $1, %edx
    jne fail

    /* Hidden aggregate result address in ESI, returned in EAX. */
    subl $12, %esp
    movl %esp, %esi
    movl $0x11223344, %eax
    movl $0x55667788, %edx
    movl $0x99aabbcc, %ebx
    movl $aggregate_, %edi
    call *%edi
    cmpl %esi, %eax
    jne fail
    cmpl %esp, %eax
    jne fail
    cmpl $0x11223344, (%esp)
    jne fail
    cmpl $0x55667788, 4(%esp)
    jne fail
    cmpl $0x99aabbcc, 8(%esp)
    jne fail
    addl $12, %esp

    /* The hardware-FPU convention returns a value in ST(0). */
    movl %cr0, %eax
    andl $~0xc, %eax
    movl %eax, %cr0
    fninit
    call float_
    subl $8, %esp
    fstpl (%esp)
    cmpl $0, (%esp)
    jne fail
    cmpl $0x40080000, 4(%esp)
    jne fail
    addl $8, %esp
    cmpl %ebp, %esp
    jne fail

    xorl %eax, %eax
    jmp done
fail:
    movl $1, %eax
done:
    movl %ebp, %esp
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret

sum_:
    pushl %ebp
    movl %esp, %ebp
    cmpl $1, %eax
    jne sum_bad
    cmpl $2, %edx
    jne sum_bad
    cmpl $3, %ebx
    jne sum_bad
    cmpl $4, %ecx
    jne sum_bad
    cmpl $5, 8(%ebp)
    jne sum_bad
    cmpl $6, 12(%ebp)
    jne sum_bad
    addl %edx, %eax
    addl %ebx, %eax
    addl %ecx, %eax
    addl 8(%ebp), %eax
    addl 12(%ebp), %eax
    leave
    ret
sum_bad:
    movl $-1, %eax
    leave
    ret

multiply_:
    mull %edx
    ret

aggregate_:
    movl %eax, (%esi)
    movl %edx, 4(%esi)
    movl %ebx, 8(%esi)
    movl %esi, %eax
    ret

float_:
    fld1
    fld1
    faddp
    fld1
    faddp
    ret

    .section .note.GNU-stack,"",@progbits
