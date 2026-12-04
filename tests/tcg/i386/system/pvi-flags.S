/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Protected-mode VIF, physical IF, VIP and IOPL transitions. */
    .text
    .code32
    .macro gate vec, handler, attr=0x8e00
    movl $\handler, %eax
    movw %ax, idt + 8 * \vec
    shrl $16, %eax
    movw %ax, idt + 8 * \vec + 6
    movw $8, idt + 8 * \vec + 2
    movw $\attr, idt + 8 * \vec + 4
    .endm
    .macro check_flags expected
    pushfl
    popl %eax
    andl $0x183200, %eax
    cmpl $\expected, %eax
    jne user_fail
    .endm

    .globl main
main:
    cli
    movl %esp, saved_sp
    lgdt gdtr
    gate 3, monitor, 0xee00
    gate 13, gp_fault
    lidt idtr
    movl $tss, %eax
    movw %ax, gdt + 0x28 + 2
    shrl $16, %eax
    movb %al, gdt + 0x28 + 4
    movb %ah, gdt + 0x28 + 7
    movl %esp, tss + 4
    movw $0x10, tss + 8
    movw $104, tss + 102
    movw $0x28, %ax
    ltr %ax
    movl %cr4, %eax
    andl $~1, %eax
    orl $2, %eax
    movl %eax, %cr4
    movw $0x23, %ax
    movw %ax, %ds
    movw %ax, %es
    pushl $0x23
    pushl $user_stack_end
    pushl $2
    pushl $0x1b
    pushl $user_entry
    iretl

user_entry:
    check_flags 0
    sti
    check_flags 0x80000

    /* PVI virtualizes CLI/STI, not POPFD. */
    pushl $0x202
    popfl
    check_flags 0x80000
    cli
    check_flags 0
    pushl $0x80002
    popfl
    check_flags 0

    movl $1, %ebx
    int3
    check_flags 0x100000
blocked_sti:
    sti
    check_flags 0x100000

    movl $2, %ebx
    int3
full_iopl:
    /* Virtual pending recognition is inactive with IOPL=3. */
    cli
    check_flags 0x183000
    movl $3, %ebx
    int3
user_fail:
    xorl %ebx, %ebx
    int3
    ud2

gp_fault:
    cmpl $0, (%esp)
    jne fail
    cmpl $blocked_sti, 4(%esp)
    jne fail
    cmpl $0x1b, 8(%esp)
    jne fail
    cmpl $user_stack_end, 16(%esp)
    jne fail
    movl 12(%esp), %eax
    andl $0x183200, %eax
    cmpl $0x100000, %eax
    jne fail
    incl gp_seen
    incl 4(%esp)
    addl $4, %esp
    iretl

monitor:
    cmpl $0x1b, 4(%esp)
    jne fail
    movl 8(%esp), %eax
    andl $0x183200, %eax
    cmpl $1, %ebx
    jne second
    testl %eax, %eax
    jnz fail
    orl $0x100000, 8(%esp)
    iretl
second:
    cmpl $2, %ebx
    jne last
    cmpl $0x100000, %eax
    jne fail
    cmpl $1, gp_seen
    jne fail
    cmpl $full_iopl, (%esp)
    jne fail
    orl $0x83000, 8(%esp)
    iretl
last:
    cmpl $3, %ebx
    jne fail
    cmpl $0x183000, %eax
    jne fail
    cmpl $1, gp_seen
    jne fail
    xorl %eax, %eax
    jmp finish
fail:
    movl $1, %eax
finish:
    movw $0x10, %dx
    movw %dx, %ds
    movw %dx, %es
    movw %dx, %fs
    movw %dx, %gs
    movl saved_sp, %esp
    ret

    .data
    .balign 8
gdt:
    .quad 0
    .quad 0x00cf9b000000ffff /* ring 0 code */
    .quad 0x00cf93000000ffff /* ring 0 data */
    .quad 0x00cffb000000ffff /* ring 3 code */
    .quad 0x00cff3000000ffff /* ring 3 data */
    .quad 0x0000890000000067 /* 32-bit TSS */
gdt_end:
gdtr:
    .word gdt_end - gdt - 1
    .long gdt
    .balign 8
idt:
    .zero 32 * 8
idt_end:
idtr:
    .word idt_end - idt - 1
    .long idt
    .balign 16
tss:
    .zero 104
saved_sp:
    .long 0
gp_seen:
    .long 0
    .balign 16
user_stack:
    .zero 4096
user_stack_end:
    .section .note.GNU-stack,"",@progbits
