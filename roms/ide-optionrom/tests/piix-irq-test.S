/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A real primary ATA IRQ14 and secondary ATAPI IRQ15 on VS440FX.
 * The external IDE ROM must own INT 76h and notify INT 15h/AH=91h
 * without acknowledging secondary IRQ15 during a DOS-style chain. */
.code16
.text
.global _start
_start:
    ljmp $0,$start
start:
    cli
    xorw %ax,%ax
    movw %ax,%ds
    movw %ax,%ss
    movw $0x7c00,%sp
    movb $0x21,phase
    /* Integrated PIIX3 IDE function 7:1, PCI command and IDETIM. */
    movw $0xcf8,%dx
    movl $0x80003904,%eax
    outl %eax,%dx
    movw $0xcfc,%dx
    inw %dx,%ax
    testw $1,%ax
    jz fail
    movw $0xcf8,%dx
    movl $0x80003940,%eax
    outl %eax,%dx
    movw $0xcfc,%dx
    inl %dx,%eax
    andl $0x80008000,%eax
    cmpl $0x80008000,%eax
    jne fail
    /* Confirm expansion ROM owns INT76, not the core. */
    cmpw $0xc000,0x1da
    jb fail
    cmpw $0xf000,0x1da
    jae fail
    movw $completion_hook,0x54
    movw $0,0x56
    movb $0,completion
    movb $0,0x48e
    movb $0x22,phase
    /* Primary disk interrupt through the actual option-ROM ISR. */
    movb $0xfb,%al
    outb %al,$0x21
    movb $0xbf,%al
    outb %al,$0xa1
    movw $0x1f6,%dx
    movb $0xa0,%al
    outb %al,%dx
    movw $0x1f7,%dx
    inb %dx,%al
    movw $0x3f6,%dx
    movb $8,%al
    outb %al,%dx
    inb %dx,%al
    inb %dx,%al
    inb %dx,%al
    inb %dx,%al
    movw $0x1f7,%dx
    movb $0xec,%al
    outb %al,%dx
    sti
    hlt
    cli
    cmpb $1,completion
    jne fail
    cmpb $0xff,0x48e
    jne fail
    movb $0x0b,%al
    outb %al,$0xa0
    inb $0xa0,%al
    testb $0x40,%al
    jnz fail
    movb $0x0b,%al
    outb %al,$0x20
    inb $0x20,%al
    testb $4,%al
    jnz fail
    movw $0x1f7,%dx
    inb %dx,%al
    andb $0x89,%al
    cmpb $8,%al
    jne fail
    movw $0x1f0,%dx
    movw $256,%cx
1:  inw %dx,%ax
    loop 1b
    /* Secondary ATAPI is independent, including MIRQ0 steering. */
    movb $0x23,phase
    movw $irq15,0x1dc
    movw $0,0x1de
    movb $0x7f,%al
    outb %al,$0xa1
    movw $0x176,%dx
    movb $0xa0,%al
    outb %al,%dx
    movw $0x177,%dx
    inb %dx,%al
    movw $0x376,%dx
    movb $8,%al
    outb %al,%dx
    inb %dx,%al
    inb %dx,%al
    inb %dx,%al
    inb %dx,%al
    movw $0x177,%dx
    movb $0xa1,%al
    outb %al,%dx
    sti
    hlt
    cli
    jmp fail
irq15:
    movb $0x0b,%al
    outb %al,$0xa0
    inb $0xa0,%al
    testb $0x80,%al
    jz fail
    movb $0x0b,%al
    outb %al,$0x20
    inb $0x20,%al
    testb $4,%al
    jz fail
    movb $0x24,phase
    movl $0x12345678,%ebx
    int $0x76
    cmpl $0x12345678,%ebx
    jne fail
    cmpb $2,completion
    jne fail
    movb $0x0b,%al
    outb %al,$0xa0
    inb $0xa0,%al
    testb $0x80,%al
    jz fail
    movb $0x0b,%al
    outb %al,$0x20
    inb $0x20,%al
    testb $4,%al
    jz fail
    movw $0x177,%dx
    inb %dx,%al
    andb $0x89,%al
    cmpb $8,%al
    jne fail
    movw $0x170,%dx
    movw $256,%cx
    inw %dx,%ax
    testw $0x8000,%ax
    jz fail
    decw %cx
1:  inw %dx,%ax
    loop 1b
    movb $0x67,%al
    outb %al,$0xa0
    movb $0x62,%al
    outb %al,$0x20
    movb $0x10,%al
    jmp finish
completion_hook:
    cmpw $0x9100,%ax
    jne 1f
    incb %cs:completion
    movl $0xdeadbeef,%ebx /* Caller must preserve full registers. */
    movw $0x1234,%ax
    movw %ax,%ds
1:  iret
fail:
    movb phase,%al
finish:
    outb %al,$0xf4
    cli
    hlt
phase: .byte 0
completion: .byte 0
.org 510
.word 0xaa55
