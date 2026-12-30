/* SPDX-License-Identifier: GPL-2.0-or-later */
/* INT encodings, descriptor error codes, and VM86 vector redirection. */
    .text
    .code32
    .macro gate vec, handler, attr=0x8e00
    movl $\handler, %eax
    movw %ax, idt + 8 * \vec
    shrl $16, %eax
    movw %ax, idt + 8 * \vec + 6
    movw $0x8, idt + 8 * \vec + 2
    movw $\attr, idt + 8 * \vec + 4
    .endm

    .globl main
main:
    cli
    movl %esp, saved_sp
    lgdt gdtr
    gate 1, trap_handler
    gate 3, trap_handler
    gate 4, trap_handler
    gate 13, gp_handler
    gate 0x80, trap_handler
    gate 0xff, trap_handler
    lidt idtr

    movl $1f, %edx
    int $0x80
1:
    movl $2f, %edx
    int $0xff
2:
    movl $3f, %edx
    int3
3:
    movl $4f, %edx
    .byte 0xcd, 3
4:
    movl $5f, %edx
    .byte 0xf1
5:
    movl $6f, %edx
    .byte 0xcd, 1
6:
    xorl %eax, %eax
    into
    cmpl $6, seen
    jne fail
    movl $0x7fffffff, %eax
    movl $7f, %edx
    addl $1, %eax
    into
7:
    cmpl $7, seen
    jne fail

    /* CD 01 is software INT; F1 is a privileged software exception. */
    movw $0, idt + 8 + 4
    movl $10, %ebx
    movl $8f, %edx
    .byte 0xcd, 1
8:
    movl $11, %ebx
    movl $9f, %edx
    .byte 0xf1
9:
    cmpl $2, gp_seen
    jne fail
    cmpl saved_sp, %esp
    jne fail

    /* Build a 32-bit TSS with a clear interrupt redirection bitmap. */
    movl $tss, %eax
    movw %ax, gdt + 0x18 + 2
    shrl $16, %eax
    movb %al, gdt + 0x18 + 4
    movb %ah, gdt + 0x18 + 7
    movl %esp, tss + 4
    movw $0x10, tss + 8
    movw $136, tss + 102
    movw $0x18, %ax
    ltr %ax
    movl %cr4, %eax
    orl $1, %eax
    movl %eax, %cr4

    cld
    movl $vm_blob, %esi
    movl $0x7000, %edi
    movl $(vm_end - vm_blob), %ecx
    rep movsb
    /* CD03 follows the bitmap; CC must reach the protected IDT. */
    .irp v,3,0x80,0xff
    movw $(vm_handler - vm_blob), 4 * \v
    movw $0x700, 4 * \v + 2
    .endr
    movw $(vm_mux - vm_blob), 4 * 0x2f
    movw $0x700, 4 * 0x2f + 2
    gate 3, vm_exit, 0xee00

    xorl %ebx, %ebx
    pushl $0       /* GS */
    pushl $0       /* FS */
    pushl $0       /* DS */
    pushl $0       /* ES */
    pushl $0x900   /* SS */
    pushl $0x1000  /* ESP */
    pushl $0x20002 /* VM=1, IOPL=0 */
    pushl $0x700   /* CS */
    pushl $0       /* EIP */
    iretl

trap_handler:
    cmpl %edx, (%esp)
    jne fail
    incl seen
    iretl

gp_handler:
    testl $0x20000, 12(%esp)
    jnz vm_mux_gp
    cmpl %ebx, (%esp)
    jne fail
    incl gp_seen
    movl %edx, 4(%esp)
    addl $4, %esp
    iretl

vm_exit:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    cmpl $(vm_return - vm_blob), (%esp)
    jne fail
    cmpl $0x700, 4(%esp)
    jne fail
    testl $0x20000, 8(%esp)
    jz fail
    cmpl $0x1000, 12(%esp)
    jne fail
    cmpw $3, %bx
    jne fail
    cmpw $0x0a03, %cx
    jne fail

    /* Intercept the next INT 2Fh in the VM86 monitor, IOPL=0. */
    orb $0x80, tss + 104 + (0x2f >> 3)
    iretl

vm_mux_gp:
    movw $0x10, %dx
    movw %dx, %ds
    movw %dx, %es
    cmpl $0, (%esp)
    jne fail
    cmpl $(vm_blocked - vm_blob), 4(%esp)
    jne fail
    cmpl $0x700, 8(%esp)
    jne fail
    cmpl $0x1000, 16(%esp)
    jne fail
    cmpw $0x1687, %ax
    jne fail
    xorl %eax, %eax
    jmp finish
fail:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movl $1, %eax
finish:
    movl saved_sp, %esp
    ret

    .code16
vm_blob:
    int $0x80
    int $0xff
    .byte 0xcd, 3
    movw $0x1600, %ax
    int $0x2f
    movw %ax, %cx
    int3
vm_return:
    movw $0x1687, %ax
vm_blocked:
    int $0x2f
    ud2
vm_handler:
    incw %bx
    iretw
vm_mux:
    cmpw $0x1600, %ax
    jne 1f
    movw $0x0a03, %ax
    iretw
1:
    ud2
vm_end:

    .data
    .balign 8
gdt:
    .quad 0
    .quad 0x00cf9b000000ffff
    .quad 0x00cf93000000ffff
    .quad 0x0000890000000087
gdt_end:
gdtr:
    .word gdt_end - gdt - 1
    .long gdt
    .balign 8
idt:
    .zero 256 * 8
idt_end:
idtr:
    .word idt_end - idt - 1
    .long idt
    .balign 16
tss:
    .zero 136
saved_sp:
    .long 0
seen:
    .long 0
gp_seen:
    .long 0
    .section .note.GNU-stack,"",@progbits
