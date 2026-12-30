/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Exercise the STI; HLT; CLI sequence used by the APM CPU Idle call. */
    .text
    .code32
    .globl main
main:
    cli
    movl %esp, saved_sp
    movl $irq0_handler, %eax
    movw %ax, idt + 0x20 * 8
    shrl $16, %eax
    movw %ax, idt + 0x20 * 8 + 6
    movw $0x8, idt + 0x20 * 8 + 2
    movw $0x8e00, idt + 0x20 * 8 + 4
    lidt idtr

    /* Remap the legacy PICs; leave every IRQ masked initially. */
    movb $0x11, %al
    outb %al, $0x20
    outb %al, $0xa0
    movb $0x20, %al
    outb %al, $0x21
    movb $0x28, %al
    outb %al, $0xa1
    movb $4, %al
    outb %al, $0x21
    movb $2, %al
    outb %al, $0xa1
    movb $1, %al
    outb %al, $0x21
    outb %al, $0xa1
    movb $0xff, %al
    outb %al, $0x21
    outb %al, $0xa1

    /* One-shot PIT IRQ pending before STI: do not take it before HLT. */
    call arm_timer
    movb $0x0a, %al
    outb %al, $0x20
    movl $10000000, %ecx
1:
    inb $0x20, %al
    testb $1, %al
    jnz 2f
    loop 1b
    jmp fail
2:
    movl $after_pending, expected_ip
    movb $0xfe, %al
    outb %al, $0x21
    sti
    hlt
after_pending:
    cli
    cmpl $1, seen
    jne fail

    /* No pending timer IRQ: HLT must resume on a new timer edge. */
    movl $after_timer, expected_ip
    call arm_timer
    movb $0xfe, %al
    outb %al, $0x21
    sti
    hlt
after_timer:
    cli
    cmpl $2, seen
    jne fail
    cmpl saved_sp, %esp
    jne fail
    xorl %eax, %eax
    ret

arm_timer:
    /* Channel 0, mode 0, 16-bit count (about 55 ms). */
    movb $0x30, %al
    outb %al, $0x43
    movb $0xff, %al
    outb %al, $0x40
    outb %al, $0x40
    ret

irq0_handler:
    pushl %eax
    movl expected_ip, %eax
    cmpl %eax, 4(%esp)
    jne fail
    testl $0x200, 12(%esp)
    jz fail
    incl seen
    /* Mask IRQ0, then EOI, so each test receives exactly one IRQ. */
    movb $0xff, %al
    outb %al, $0x21
    movb $0x20, %al
    outb %al, $0x20
    popl %eax
    iretl

fail:
    cli
    movl saved_sp, %esp
    movl $1, %eax
    ret

    .data
    .balign 8
idt:
    .zero 0x21 * 8
idt_end:
idtr:
    .word idt_end - idt - 1
    .long idt
saved_sp:
    .long 0
expected_ip:
    .long 0
seen:
    .long 0
    .section .note.GNU-stack,"",@progbits
