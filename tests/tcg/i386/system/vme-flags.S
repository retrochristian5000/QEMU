/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Restricted VM86 virtual flags and precise stack/privilege exceptions. */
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
    .globl main
main:
    cli
    movl %esp, saved_sp
    lgdt gdtr
    gate 3, monitor, 0xee00
    gate 12, ss_fault
    gate 13, gp_fault
    lidt idtr
    movl $tss, %eax
    movw %ax, gdt + 0x18 + 2
    shrl $16, %eax
    movb %al, gdt + 0x18 + 4
    movb %ah, gdt + 0x18 + 7
    movl %esp, tss + 4
    movw $0x10, tss + 8
    movw $104, tss + 102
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
    pushl $0
    pushl $0
    pushl $0
    pushl $0
    pushl $0x900
    pushl $0x1000
    pushl $0x20002 /* VM=1, IOPL=IF=VIF=VIP=0 */
    pushl $0x700
    pushl $0
    iretl

ss_fault:
    movl $12, %eax
    jmp fault
gp_fault:
    movl $13, %eax
fault:
    cmpw %bp, %ax
    jne fail
    cmpl $0, (%esp)
    jne fail
    movzwl %si, %eax
    cmpl %eax, 4(%esp)
    jne fail
    movzwl %di, %eax
    cmpl %eax, 16(%esp)
    jne fail
    testl $0x20000, 12(%esp)
    jz fail
    /* Entry fault: keep the exact IP and consume the deferred interrupt. */
    testw %dx, %dx
    jnz skip_fault
    movl 12(%esp), %eax
    andl $0x180000, %eax
    cmpl $0x180000, %eax
    jne fail
    andl $~0x100000, 12(%esp)
skip_fault:
    movzwl %dx, %eax
    addl %eax, 4(%esp)
    addl $4, %esp
    iretl

monitor:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    testl $0x3200, 8(%esp) /* Physical IF and IOPL remain clear. */
    jnz fail
    cmpw $1, %bx
    jne final_check
    testl $0x80000, 8(%esp)
    jnz fail
    orl $0x100000, 8(%esp) /* Inject VIP, keep VIF clear. */
    iretl
final_check:
    cmpw $2, %bx
    jne entry_check
    movl 8(%esp), %eax
    andl $0x180000, %eax
    cmpl $0x100000, %eax
    jne fail
    /* A privileged IRET can restore both flags. Fault before next IP. */
    orl $0x80000, 8(%esp)
    iretl
entry_check:
    cmpw $3, %bx
    jne fail
    movl 8(%esp), %eax
    andl $0x180000, %eax
    cmpl $0x80000, %eax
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
    .macro expect vec, site, length, stack
    movw $\vec, %bp
    movw $(\site - vm_blob), %si
    movw $\length, %dx
    movw $\stack, %di
    .endm
vm_blob:
    sti
    pushfw
    popw %ax
    andw $0x3200, %ax
    cmpw $0x3200, %ax
    jne vm_fail
    cli
    pushfw
    popw %ax
    andw $0x3200, %ax
    cmpw $0x3000, %ax
    jne vm_fail
    pushw $0x0202
    popfw
    pushfw
    popw %ax
    testw $0x200, %ax
    jz vm_fail
    cli

    expect 12, bad_push, 1, 1
    movw $1, %sp
bad_push:
    pushfw
    cmpw $1, %sp
    jne vm_fail
    expect 12, bad_pop, 1, 0xffff
    movw $0xffff, %sp
bad_pop:
    popfw
    cmpw $0xffff, %sp
    jne vm_fail
    movw $0x1000, %sp

    /* TF in a restricted POPF image must fault without consuming it. */
    pushw $0x0102
    expect 13, bad_tf, 1, 0xffe
bad_tf:
    popfw
    cmpw $0xffe, %sp
    jne vm_fail
    popw %ax
    cmpw $0x0102, %ax
    jne vm_fail

    expect 13, bad_wide, 2, 0x1000
bad_wide:
    .byte 0x66, 0x9c
    cmpw $0x1000, %sp
    jne vm_fail

    movw $1, %bx
    int3
    expect 13, bad_sti, 1, 0x1000
bad_sti:
    sti
    pushw $0x0202
    expect 13, bad_vip, 1, 0xffe
bad_vip:
    popfw
    cmpw $0xffe, %sp
    jne vm_fail
    popw %ax
    cmpw $0x0202, %ax
    jne vm_fail
    expect 13, pending_entry, 0, 0x1000
    movw $2, %bx
    int3
pending_entry:
    incw %bx
    pushfw
    popw %ax
    testw $0x200, %ax
    jz vm_fail
    int3
vm_fail:
    xorw %bx, %bx
    int3
    ud2
vm_end:

    .data
    .balign 8
gdt:
    .quad 0
    .quad 0x00cf9b000000ffff
    .quad 0x00cf93000000ffff
    .quad 0x0000890000000067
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
    .section .note.GNU-stack,"",@progbits
