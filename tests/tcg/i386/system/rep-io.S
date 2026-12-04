/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Interruptible REP port I/O and a complete ATA IDENTIFY transfer. */
    .text
    .code32
    .globl main
main:
    cli
    cld
    pushl %ebx
    pushl %esi
    pushl %edi
    movl $irq0_handler, %eax
    movw %ax, idt + 32 * 8
    shrl $16, %eax
    movw %ax, idt + 32 * 8 + 6
    movw $8, idt + 32 * 8 + 2
    movw $0x8e00, idt + 32 * 8 + 4
    lidt idtr

    /* Remap and mask both PICs, then latch a PIT mode-0 interrupt. */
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
    movb $0x30, %al
    outb %al, $0x43
    xorb %al, %al
    outb %al, $0x40
    movb $1, %al
    outb %al, $0x40
    movb $0x0a, %al
    outb %al, $0x20
    movl $10000000, %ebx
1:
    inb $0x20, %al
    testb $1, %al
    jnz 2f
    decl %ebx
    jnz 1b
    jmp fail
2:
    /* Zero count must not write the PIC mask. */
    movl $masks, %esi
    xorl %ecx, %ecx
    movw $0x21, %dx
    rep outsb
    inb $0x21, %al
    cmpb $0xff, %al
    jne fail
    cmpl $masks, %esi
    jne fail

    /* The first byte unmasks IRQ0; the rest must resume after IRET. */
    movl $256, %ecx
    sti
    nop
rep_site:
    rep outsb
    cli
    testl %ecx, %ecx
    jnz fail
    cmpl $(masks + 256), %esi
    jne fail
    cmpl $1, irq_seen
    jne fail
    cmpl $255, irq_count
    jne fail
    cmpl $(masks + 1), irq_index
    jne fail
    cmpl $rep_site, irq_ip
    jne fail

    /* A null-backed primary disk supplies IDENTIFY data without writes. */
    movb $0xff, %al
    outb %al, $0x21
    movw $0x3f6, %dx
    movb $2, %al
    outb %al, %dx
    movw $0x1f6, %dx
    movb $0xa0, %al
    outb %al, %dx
    movw $0x1f7, %dx
    movb $0xec, %al
    outb %al, %dx
    movw $0x3f6, %dx
    movl $10000000, %ebx
3:
    inb %dx, %al
    testb $0x80, %al
    jnz 4f
    testb $1, %al
    jnz fail
    testb $8, %al
    jnz 5f
4:
    decl %ebx
    jnz 3b
    jmp fail
5:
    movw $0x1f0, %dx
    movl $identify, %edi
    movl $256, %ecx
    rep insw
    testl %ecx, %ecx
    jnz fail
    cmpl $(identify + 512), %edi
    jne fail
    cmpw $0, identify
    je fail
    cmpw $0xffff, identify
    je fail
    movw $0x1f7, %dx
    inb %dx, %al
    testb $0x89, %al
    jnz fail
    xorl %eax, %eax
    jmp done

irq0_handler:
    pushl %eax
    movl %ecx, irq_count
    movl %esi, irq_index
    movl 4(%esp), %eax
    movl %eax, irq_ip
    incl irq_seen
    movb $0x20, %al
    outb %al, $0x20
    popl %eax
    iretl
fail:
    cli
    movl $1, %eax
done:
    popl %edi
    popl %esi
    popl %ebx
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
masks:
    .fill 256, 1, 0xfe
    .balign 16
identify:
    .zero 512
    .section .note.GNU-stack,"",@progbits
