/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Standalone real-mode ROM; read only, with patterned ATA sectors. */
.section .text
.code16
    cli
    cld
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $0x7000, %sp
    movw $0x3f6, %dx
    movb $2, %al
    outb %al, %dx
    movw $0x1f6, %dx
    movb $0xe0, %al
    outb %al, %dx
    call ready
    movw $0x1f2, %dx
    movb $2, %al
    outb %al, %dx
    incw %dx
    movb $1, %al
    outb %al, %dx
    incw %dx
    xorb %al, %al
    outb %al, %dx
    incw %dx
    outb %al, %dx
    movw $0x1f7, %dx
    movb $0x20, %al
    outb %al, %dx

    /* Cross both a 4 KiB guest and a 16 KiB-aligned guest boundary. */
    call drq
    movw $0x1f0, %dx
    movl $0xabcd3ffe, %edi
    movl $0x12340100, %ecx
    rep insw
    cmpl $0xabcd41fe, %edi
    jne fail
    cmpl $0x12340000, %ecx
    jne fail
    movw $0x3ffe, %si
    movw $0x1000, %ax
    call verify

    /* The first dword straddles the guest page; check every word. */
    call drq
    movw $0x1f0, %dx
    movl $0xabcd3ffe, %edi
    movl $0x12340000, %ecx
    rep insl
    cmpl $0xabcd3ffe, %edi
    jne fail
    movw $128, %cx
    rep insl
    cmpl $0xabcd41fe, %edi
    jne fail
    cmpl $0x12340000, %ecx
    jne fail
    movw $0x3ffe, %si
    movw $0x2000, %ax
    call verify
    call ready
    movb $0x10, %al
    jmp exit
verify:
    movw $256, %cx
1:  cmpw (%si), %ax
    jne fail
    addw $2, %si
    incw %ax
    loop 1b
    ret
ready:
    xorb %bh, %bh
    jmp poll
drq:
    movb $8, %bh
poll:
    movw $0x3f6, %dx
    movl $10000000, %ecx
2:  inb %dx, %al
    testb $0x80, %al
    jnz 3f
    testb $0x21, %al
    jnz fail
    andb $8, %al
    cmpb %bh, %al
    je 4f
3:  decl %ecx
    jnz 2b
    jmp fail
4:  ret
fail:
    movb $0x20, %al
exit:
    outb %al, $0xf4
    cli
5:  hlt
    jmp 5b
.org 0xfff0, 0xff
    ljmp $0xf000, $0
.org 0x10000, 0xff
