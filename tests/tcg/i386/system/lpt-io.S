/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Exercise x86 translated LPT I/O and IRQ7 restart without physical output. */
    .text
    .code32
    .globl main
main:
    cli
    cld
    pushl %esi
    pushl %edi
    movl $irq7_handler, %eax
    movw %ax, idt + 39 * 8
    shrl $16, %eax
    movw %ax, idt + 39 * 8 + 6
    movw $8, idt + 39 * 8 + 2
    movw $0x8e00, idt + 39 * 8 + 4
    lidt idtr

    /* Remap both PICs; only master IRQ7 is unmasked. */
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
    movb $0x7f, %al
    outb %al, $0x21
    movb $0xff, %al
    outb %al, $0xa1

    movw $0x37a, %dx
    movb $0x0c, %al
    outb %al, %dx
    movw $0x378, %dx
    movb $0xa5, %al
    outb %al, %dx

    /* Zero count must not touch the data latch or advance ESI. */
    movl $bytes, %esi
    xorl %ecx, %ecx
    rep outsb
    cmpl $bytes, %esi
    jne fail
    inb %dx, %al
    cmpb $0xa5, %al
    jne fail

    /* Forward and reverse string I/O must preserve byte order and indices. */
    movl $3, %ecx
    rep outsb
    testl %ecx, %ecx
    jnz fail
    cmpl $(bytes + 3), %esi
    jne fail
    inb %dx, %al
    cmpb $0x7e, %al
    jne fail

    std
    movl $(bytes + 2), %esi
    movl $3, %ecx
    rep outsb
    cld
    testl %ecx, %ecx
    jnz fail
    cmpl $(bytes - 1), %esi
    jne fail
    inb %dx, %al
    cmpb $0x12, %al
    jne fail

    movl $input, %edi
    movl $3, %ecx
    rep insb
    testl %ecx, %ecx
    jnz fail
    cmpl $(input + 3), %edi
    jne fail
    cmpl $0xa5121212, input
    jne fail

    /*
     * Strobe assertion and release are the first two iterations.
     * IRQ7 must interrupt REP before the third write (printer reset).
     * The remaining writes must resume once, after IRET.
     */
    movw $0x37a, %dx
    movl $controls, %esi
    movl $4, %ecx
    sti
    nop
rep_site:
    rep outsb
    cli
    testl %ecx, %ecx
    jnz fail
    cmpl $(controls + 4), %esi
    jne fail
    cmpl $1, irq_seen
    jne fail
    cmpl $2, irq_count
    jne fail
    cmpl $(controls + 2), irq_index
    jne fail
    cmpl $rep_site, irq_ip
    jne fail
    inb %dx, %al
    cmpb $0xcc, %al
    jne fail
    movw $0x379, %dx
    inb %dx, %al
    andb $0xf8, %al
    cmpb $0xd8, %al
    jne fail
    xorl %eax, %eax
    jmp done

irq7_handler:
    pushl %eax
    pushl %edx
    movl %ecx, irq_count
    movl %esi, irq_index
    movl 8(%esp), %eax
    movl %eax, irq_ip
    incl irq_seen
    movw $0x379, %dx
    inb %dx, %al
    movb $0x67, %al
    outb %al, $0x20
    popl %edx
    popl %eax
    iretl

fail:
    cli
    cld
    movl $1, %eax
done:
    popl %edi
    popl %esi
    ret

    .data
    .balign 8
idt:
    .zero 48 * 8
idt_end:
idtr:
    .word idt_end - idt - 1
    .long idt
irq_seen:
    .long 0
irq_count:
    .long 0
irq_index:
    .long 0
irq_ip:
    .long 0
bytes:
    .byte 0x12, 0x34, 0x7e
controls:
    .byte 0x1d, 0x1c, 0x00, 0x0c
input:
    .byte 0, 0, 0, 0xa5
    .section .note.GNU-stack,"",@progbits
