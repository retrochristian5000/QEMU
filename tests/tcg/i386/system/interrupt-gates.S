/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Legacy protected-mode interrupt gate width and target-limit checks. */
    .text
    .code32
    .globl main
main:
    cli
    movl %esp, entry_sp
    lgdt gdtr
    cld
    movl $low_blob, %esi
    movl $0x7000, %edi
    movl $(low_end - low_blob), %ecx
    rep movsb

    /* 286 interrupt gate: the reserved high word is not an offset. */
    movw $(0x7000 + handler16 - low_blob), idt + 0x30 * 8
    movw $0x8, idt + 0x30 * 8 + 2
    movw $0x8600, idt + 0x30 * 8 + 4
    movw $0x1234, idt + 0x30 * 8 + 6

    /* The 32-bit gate points one byte beyond a 256-byte code segment. */
    movw $0x100, idt + 0x31 * 8
    movw $0x18, idt + 0x31 * 8 + 2
    movw $0x8e00, idt + 0x31 * 8 + 4
    movw $0, idt + 0x31 * 8 + 6

    /* Install a valid 32-bit #GP handler in the flat code segment. */
    movl $gp_handler, %eax
    movw %ax, idt + 13 * 8
    shrl $16, %eax
    movw %ax, idt + 13 * 8 + 6
    movw $0x8, idt + 13 * 8 + 2
    movw $0x8e00, idt + 13 * 8 + 4
    lidt idtr

    /* A 16-bit IRET restores only IP; run the caller below 64 KiB. */
    movl $after16, %ebx
    xorl %eax, %eax
    movl $0x7000, %ecx
    jmp *%ecx
after16:
    cmpl $0x12345678, %eax
    jne fail
    cmpl entry_sp, %esp
    jne fail

    movl %esp, fault_sp
bad_int:
    int $0x31
    cmpl $1, gp_seen
    jne fail
    cmpl fault_sp, %esp
    jne fail
    xorl %eax, %eax
    ret

fail:
    movl entry_sp, %esp
    movl $1, %eax
    ret

gp_handler:
    /* The failed software INT must not commit its own return frame. */
    cmpl $0, (%esp)
    jne fail
    cmpl $bad_int, 4(%esp)
    jne fail
    cmpl $0x8, 8(%esp)
    jne fail
    leal 16(%esp), %eax
    cmpl fault_sp, %eax
    jne fail
    incl gp_seen
    addl $2, 4(%esp)
    addl $4, %esp
    iretl

low_blob:
    int $0x30
    jmp *%ebx
handler16:
    movl $0x12345678, %eax
    iretw
low_end:

    .data
    .balign 8
gdt:
    .quad 0
    .quad 0x00cf9b000000ffff /* flat code */
    .quad 0x00cf93000000ffff /* flat data */
    .quad 0x00409b00000000ff /* 32-bit code, limit 0xff */
gdt_end:
gdtr:
    .word gdt_end - gdt - 1
    .long gdt
    .balign 8
idt:
    .zero 0x32 * 8
idt_end:
idtr:
    .word idt_end - idt - 1
    .long idt
entry_sp:
    .long 0
fault_sp:
    .long 0
gp_seen:
    .long 0
    .section .note.GNU-stack,"",@progbits
