/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Real mode cannot enable paging without entering protected mode. */
    .text
    .code32
    .globl main
main:
    cli
    cld
    movl %esp, saved_sp
    sgdt saved_gdtr
    sidt saved_idtr
    movl $low_blob, %esi
    movl $0x7000, %edi
    movl $(low_end - low_blob), %ecx
    rep movsb
    movw $(0x7000 + gp_handler - low_blob), 0x8000 + 13 * 4
    movw $0, 0x8000 + 13 * 4 + 2
    lgdt gdtr
    lidt real_idtr
    ljmp $0x18, $0x7000

low_blob:
    .code16
    movw $0x20, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movl $0x9000, %esp
    movl %cr0, %eax
    andl $~1, %eax
    movl %eax, %cr0
    ljmp $0, $(0x7000 + real_entry - low_blob)
real_entry:
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movl %cr0, %esi
    testl $0x80000001, %esi
    jnz fail
    xorw %di, %di

    /* A valid real-mode write must still succeed. */
    movl %esi, %eax
    movl %eax, %cr0
    movl %cr0, %eax
    cmpl %esi, %eax
    jne fail

    movl %esi, %eax
    orl $0x80000000, %eax
    movw $(0x7000 + bad_cr0 - low_blob), %bx
bad_cr0:
    movl %eax, %cr0
    cmpw $1, %di
    jne fail
    movl %cr0, %eax
    cmpl %esi, %eax
    jne fail
    xorl %ecx, %ecx
    jmp finish

gp_handler:
    pushw %bp
    movw %sp, %bp
    cmpw %bx, 2(%bp)
    jne fail
    cmpw $0, 4(%bp)
    jne fail
    incw %di
    addw $3, 2(%bp)
    popw %bp
    iretw

fail:
    movl $1, %ecx
finish:
    movl %esi, %eax
    andl $0x7fffffff, %eax
    orl $1, %eax
    movl %eax, %cr0
    ljmpl $8, $protected_return
low_end:

    .code32
protected_return:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movl saved_sp, %esp
    lgdt saved_gdtr
    lidt saved_idtr
    movl %ecx, %eax
    ret

    .data
    .balign 8
gdt:
    .quad 0
    .quad 0x00cf9b000000ffff /* flat 32-bit code */
    .quad 0x00cf93000000ffff /* flat 32-bit data */
    .quad 0x00009b000000ffff /* 16-bit code */
    .quad 0x000093000000ffff /* 16-bit data */
gdt_end:
gdtr:
    .word gdt_end - gdt - 1
    .long gdt
real_idtr:
    .word 0x3ff
    .long 0x8000
saved_gdtr: .space 6
saved_idtr: .space 6
saved_sp: .long 0
    .section .note.GNU-stack,"",@progbits
