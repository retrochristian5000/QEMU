/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Intel Pentium specification update, erratum 23: corrected x87 results. */
    .text
    .code32
    .macro check_result
    fstpt result
    movl 4(%esi), %eax
    cmpl %eax, result
    jne fail
    movl 8(%esi), %eax
    cmpl %eax, result+4
    jne fail
    cmpw $0x3fff, result+8
    jne fail
    fnstsw %ax
    andw $0x387f, %ax
    cmpw $0x20, %ax
    jne fail
    fnclex
    .endm
    .globl main
main:
    pushl %esi
#ifndef NATIVE_TEST
    movl %cr0, %eax
    andl $~0xc, %eax
    movl %eax, %cr0
#endif
    movl $cases, %esi
next_case:
    fninit
    fldcw (%esi)
    fildl numerator
    fdivl denominator_fp
    check_result
    fildl numerator
    fidivl denominator
    check_result
    fildl denominator
    fdivrl numerator_fp
    check_result
    fildl denominator
    fidivrl numerator
    check_result
    /* Explicit opcodes avoid assembler-dependent reverse-divide syntax. */
    fildl denominator
    fildl numerator
    .byte 0xd8, 0xf1 /* FDIV ST(0), ST(1) */
    fstp %st(1)
    check_result
    fildl numerator
    fildl denominator
    .byte 0xd8, 0xf9 /* FDIVR ST(0), ST(1) */
    fstp %st(1)
    check_result
    fildl numerator
    fildl denominator
    .byte 0xde, 0xf9 /* FDIVP ST(1), ST(0) */
    check_result
    fildl denominator
    fildl numerator
    .byte 0xde, 0xf1 /* FDIVRP ST(1), ST(0) */
    check_result
    addl $12, %esi
    cmpl $cases_end, %esi
    jne next_case
    fninit
    xorl %eax, %eax
    popl %esi
    ret
fail:
    fninit
    movl $1, %eax
    popl %esi
    ret

    .data
    .balign 8
numerator: .long 4195835
denominator: .long 3145727
numerator_fp: .double 4195835.0
denominator_fp: .double 3145727.0
result: .zero 10
    .balign 4
/* CW, low and high significand words; exact integer-ratio rounding. */
cases:
    .long 0x007f, 0, 0xaabaa100
    .long 0x047f, 0, 0xaabaa000
    .long 0x087f, 0, 0xaabaa100
    .long 0x0c7f, 0, 0xaabaa000
    .long 0x027f, 0xe35a1800, 0xaabaa0e3
    .long 0x067f, 0xe35a1000, 0xaabaa0e3
    .long 0x0a7f, 0xe35a1800, 0xaabaa0e3
    .long 0x0e7f, 0xe35a1000, 0xaabaa0e3
    .long 0x037f, 0xe35a14bd, 0xaabaa0e3
    .long 0x077f, 0xe35a14bc, 0xaabaa0e3
    .long 0x0b7f, 0xe35a14bd, 0xaabaa0e3
    .long 0x0f7f, 0xe35a14bc, 0xaabaa0e3
cases_end:
    .section .note.GNU-stack,"",@progbits
