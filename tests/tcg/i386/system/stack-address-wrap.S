/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Real-mode RETF must wrap each stack-slot address independently. */
    .text
    .code32
    .globl main
main:
    cli
    movl %esp, saved_esp
    cld
    movl $real_blob, %esi
    movl $0x7000, %edi
    movl $(real_end - real_blob), %ecx
    rep movsb
    movl $real_blob, %esi
    movl $0x9000, %edi
    movl $(real_end - real_blob), %ecx
    rep movsb
    lgdt test_gdtr
    ljmp $0x18, $0

    .code16
real_blob:
    /* Establish 16-bit address widths and an extended data/stack limit. */
    movw $0x20, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss

    /* USE16 code with a 16-bit stack: preserve the high half of ESP. */
    movl $0x12340000, %esp
    pushw $0x1357
    cmpl $0x1234fffe, %esp
    jne fail
    popw %bx
    cmpw $0x1357, %bx
    jne fail
    cmpl $0x12340000, %esp
    jne fail

    /* The operand override changes the transfer size, not stack width. */
    pushl $0x89abcdef
    cmpl $0x1234fffc, %esp
    jne fail
    popl %ebx
    cmpl $0x89abcdef, %ebx
    jne fail
    cmpl $0x12340000, %esp
    jne fail

    /* USE16 code with a 32-bit stack: update the whole ESP. */
    movw $0x10, %ax
    movw %ax, %ss
    movl $0x20000, %esp
    pushw $0x2468
    cmpl $0x1fffe, %esp
    jne fail
    popw %bx
    cmpw $0x2468, %bx
    jne fail
    cmpl $0x20000, %esp
    jne fail

    /* Restore the original test's 16-bit stack descriptor. */
    movw $0x20, %ax
    movw %ax, %ss
    movl %cr0, %eax
    andl $~1, %eax
    movl %eax, %cr0
    ljmp $0x700, $(real_start - real_blob)
real_start:
    movw $0x2000, %ax
    movw %ax, %ss
    movw $0x3000, %ax
    movw %ax, %es

    /* CS must come from SS:0000, not the following linear segment. */
    movw $(return16 - real_blob), %ss:0xfffe
    movw $0x700, %ss:0
    movw $0x900, %es:0
    movl $0x1234fffe, %esp
    lretw
return16:
    movw %cs, %ax
    cmpw $0x700, %ax
    jne fail
    cmpl $0x12340002, %esp
    jne fail

    /* Repeat with a 32-bit operand and the same 16-bit stack. */
    movl $(return32 - real_blob), %ss:0xfffc
    movl $0x700, %ss:0
    movl $0x900, %es:0
    movl $0x5678fffc, %esp
    lretl
return32:
    movw %cs, %ax
    cmpw $0x700, %ax
    jne fail
    cmpl $0x56780004, %esp
    jne fail
    xorl %edx, %edx
    jmp finish
fail:
    movl $1, %edx
finish:
    movl %cr0, %eax
    orl $1, %eax
    movl %eax, %cr0
    ljmpl $0x8, $protected_return
real_end:

    .code32
protected_return:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movl saved_esp, %esp
    movl %edx, %eax
    ret

    .data
    .balign 8
test_gdt:
    .quad 0
    .quad 0x00cf9b000000ffff /* flat 32-bit code */
    .quad 0x00cf93000000ffff /* flat 32-bit data */
    .quad 0x00009b007000ffff /* 16-bit code at 0x7000 */
    /* B=0, G=1: a 16-bit stack with an extended cached segment limit.
     * Isolate stack-address wrapping from segment-limit exceptions.
     */
    .quad 0x008f93000000ffff /* 16-bit data, 4 GiB limit */
test_gdt_end:
test_gdtr:
    .word test_gdt_end - test_gdt - 1
    .long test_gdt
saved_esp:
    .long 0
    .section .note.GNU-stack,"",@progbits
