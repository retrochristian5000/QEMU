/* SPDX-License-Identifier: GPL-2.0-or-later */
/* AMD 22529B/0, figures 13-16; AMD 26569, FSTENV/FNSTENV. */
    .text
    .code32
    .macro check_round control, positive, negative
    movw $\control, cw
    fldcw cw
    fldl twohalf
    fistpl result
    cmpl $\positive, result
    jne fail
    fldl twohalf
    fchs
    fistpl result
    cmpl $\negative, result
    jne fail
    .endm

    .macro check_precision control, delta, lo, hi
    movw $\control, cw
    fldcw cw
    fld1
    faddl \delta
    fstpt extended
    cmpl $\lo, extended
    jne fail
    cmpl $\hi, extended + 4
    jne fail
    cmpw $0x3fff, extended + 8
    jne fail
    .endm

    .globl main
main:
    movl %cr0, %eax
    andl $~0xc, %eax
    movl %eax, %cr0
    fninit
    fnstcw cw
    cmpw $0x037f, cw
    jne fail

    check_round 0x037f, 2, -2
    check_round 0x077f, 2, -3
    check_round 0x0b7f, 3, -2
    check_round 0x0f7f, 2, -2

    check_precision 0x007f, delta24, 0, 0x80000000
    check_precision 0x027f, delta24, 0, 0x80000080
    check_precision 0x027f, delta53, 0, 0x80000000
    check_precision 0x037f, delta53, 0x400, 0x80000000

    /* FNSTENV saves the old masks, then masks exceptions in the FPU. */
    fninit
    movw $0x037e, cw
    fldcw cw
    fnstenv env32
    cmpw $0x037e, env32
    jne fail
    fnstcw cw
    cmpw $0x037f, cw
    jne fail
    fldenv env32
    fnstcw cw
    cmpw $0x037e, cw
    jne fail

    /* Pending invalid operation: preserve IE, clear live ES and B. */
    fldz
    fldz
    fdivp
    fnstenv env32
    movw env32 + 4, %ax
    andw $0x8081, %ax
    cmpw $0x8081, %ax
    jne fail
    fnstsw %ax
    andw $0x8081, %ax
    cmpw $1, %ax
    jne fail
    fnstcw cw
    cmpw $0x037f, cw
    jne fail
    fwait

    /* The 14-byte legacy format has the same masking behavior. */
    fninit
    movw $0x077e, cw
    fldcw cw
    data16 fnstenv env16
    cmpw $0x077e, env16
    jne fail
    fnstcw cw
    cmpw $0x077f, cw
    jne fail
    data16 fldenv env16
    fnstcw cw
    cmpw $0x077e, cw
    jne fail
    fninit
    xorl %eax, %eax
    ret
fail:
    fninit
    movl $1, %eax
    ret

    .data
    .balign 8
twohalf:
    .quad 0x4004000000000000
delta24:
    .quad 0x3e70000000000000
delta53:
    .quad 0x3ca0000000000000
cw:
    .word 0
result:
    .long 0
extended:
    .zero 10
env32:
    .zero 28
env16:
    .zero 14
    .section .note.GNU-stack,"",@progbits
