/* SPDX-License-Identifier: GPL-2.0-or-later */
/* AMD 21928G/0 tables 14, 18; 22466D/0 chapter 2. */
    .text
    .code32
    .macro check_recip opcode, input, expected
    movq \input, %mm0
    .byte 0x0f, 0x0f, 0xc0, \opcode
    movq %mm0, result
    cmpl $\expected, result
    jne fail
    cmpl $\expected, result + 4
    jne fail
    .endm

    .globl main
main:
    cli
    pushl %ebx
    movl %esp, saved_sp
    movl $0x80000001, %eax
    cpuid
    testl $0x80000000, %edx
    jz fail
    andl $0x40000000, %edx
    cmpl $(EXPECT_EXT * 0x40000000), %edx
    jne fail
    movl %cr0, %eax
    andl $~0xc, %eax
    movl %eax, %cr0
    fninit
    movl $ud_handler, %eax
    movw %ax, idt + 6 * 8
    shrl $16, %eax
    movw %ax, idt + 6 * 8 + 6
    movw $8, idt + 6 * 8 + 2
    movw $0x8e00, idt + 6 * 8 + 4
    lidt idtr

    check_recip 0x96, poszero, 0x7f7fffff
    check_recip 0x96, negzero, 0xff7fffff
    check_recip 0x97, poszero, 0x7f7fffff
    check_recip 0x97, negzero, 0xff7fffff
    check_recip 0x96, four, 0x3e800000
    check_recip 0x97, four, 0x3f000000
    check_recip 0x97, negfour, 0xbf000000

    /* Each enhanced opcode is independent of the base 3DNow! bit. */
    .irp opcode,0x0c,0x1c,0x8a,0x8e,0xbb
    movq poszero, %mm0
    movq poszero, %mm1
    movl $1f, %ebx
1:
    .byte 0x0f, 0x0f, 0xc1, \opcode
    .endr
    cmpl $(5 * (1 - EXPECT_EXT)), ud_seen
    jne fail

    /* PSWAPD gives a nontrivial result when the extension is enabled. */
    movq packed, %mm0
    movl $swap, %ebx
swap:
    .byte 0x0f, 0x0f, 0xc0, 0xbb
    movq %mm0, result
#if EXPECT_EXT
    cmpl $0x55667788, result
    jne fail
    cmpl $0x11223344, result + 4
#else
    cmpl $0x11223344, result
    jne fail
    cmpl $0x55667788, result + 4
#endif
    jne fail
    cmpl $(6 * (1 - EXPECT_EXT)), ud_seen
    jne fail

    /* FEMMS returns the aliased x87 stack to the empty-tag state. */
    .byte 0x0f, 0x0e
    fnstenv x87_env
    cmpw $0xffff, x87_env + 8
    jne fail
    xorl %eax, %eax
    jmp done
ud_handler:
    cmpl %ebx, (%esp)
    jne fail
    incl ud_seen
    addl $4, (%esp)
    iretl
fail:
    movl $1, %eax
done:
    movl saved_sp, %esp
    popl %ebx
    ret

    .data
    .balign 8
poszero:
    .long 0, 0
negzero:
    .long 0x80000000, 0
four:
    .long 0x40800000, 0
negfour:
    .long 0xc0800000, 0
packed:
    .long 0x11223344, 0x55667788
result:
    .quad 0
x87_env:
    .zero 28
idt:
    .zero 32 * 8
idt_end:
idtr:
    .word idt_end - idt - 1
    .long idt
saved_sp:
    .long 0
ud_seen:
    .long 0
    .section .note.GNU-stack,"",@progbits
