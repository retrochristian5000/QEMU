/* SPDX-License-Identifier: GPL-2.0-or-later */
/* P5 numeric exception handshake on the synthetic 440FX/PIIX3 PC. */
    .text
    .code32
    .globl main
main:
    cli
    pushl %ebx
    movl $1, %eax
    cpuid
    andl $0xff0, %eax
    cmpl $0x520, %eax
    jne fail

    /* Verify the actual host bridge and PIIX3 PCI functions. */
    movl $0x80000000, %eax
    call pci_id
    cmpl $0x12378086, %eax
    jne fail
    movl $0x80000800, %eax
    call pci_id
    cmpl $0x70008086, %eax
    jne fail
    movl $0x80000900, %eax
    call pci_id
    cmpl $0x70108086, %eax
    jne fail

    /* Legacy numeric exceptions, with EM, TS and NE clear. */
    movl %cr0, %eax
    andl $~0x2c, %eax
    movl %eax, %cr0
    fninit
    call init_pic

    /* F0 with no pending exception must not suppress a future IRQ13. */
    xorb %al, %al
    outb %al, $0xf0
    fldcw control
    fld1
    fdivs zero
    fwait
    call expect_irq13

    /* Acknowledge IRQ13, but leave the x87 exception pending. */
    xorb %al, %al
    outb %al, $0xf0
    call init_pic
    fwait
    call expect_no_irq13

    /* FNCLEX releases IGNNE so a later exception can signal again. */
    fnclex
    fdivs zero
    fwait
    call expect_irq13

    /* FNINIT releases IGNNE as well. */
    xorb %al, %al
    outb %al, $0xf0
    call init_pic
    fninit
    fldcw control
    fld1
    fdivs zero
    fwait
    call expect_irq13

    xorb %al, %al
    outb %al, $0xf0
    fninit
    xorl %eax, %eax
    popl %ebx
    ret

pci_id:
    movw $0xcf8, %dx
    outl %eax, %dx
    movw $0xcfc, %dx
    inl %dx, %eax
    ret

init_pic:
    /* Mask all interrupts and clear the previous latched requests. */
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
    ret

expect_irq13:
    movb $0x0a, %al
    outb %al, $0xa0
    inb $0xa0, %al
    testb $0x20, %al
    jz fail
    ret
expect_no_irq13:
    movb $0x0a, %al
    outb %al, $0xa0
    inb $0xa0, %al
    testb $0x20, %al
    jnz fail
    ret
fail:
    /* May be reached from a subroutine; terminate directly. */
    movw $1, %ax
    outw %ax, $0xf4
    cli
1:  hlt
    jmp 1b
    .data
control: .word 0x037b
    .balign 4
zero: .long 0
    .section .note.GNU-stack,"",@progbits
