/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Exercise warmed data and instruction translations across A20 transitions. */
    .text
    .code32
    .globl main
main:
    cli
    cld
    /* Keep test code, stack, and paging structures below the A20 boundary. */
    movl %esp, saved_esp
    movb $0xdf, %al
    outb %al, $0x64
    movb $2, %al
    outb %al, $0x92
    movl $low_blob, %esi
    movl $0x7000, %edi
    movl $(low_end - low_blob), %ecx
    rep movsb

    /* mov eax, immediate; ret -- distinct code at aliased addresses. */
    movb $0xb8, 0x60000
    movl $0x11111111, 0x60001
    movb $0xc3, 0x60005
    movb $0xb8, 0x160000
    movl $0x22222222, 0x160001
    movb $0xc3, 0x160005
    movl $0x12345678, 0x61000
    movl $0x87654321, 0x161000

    /* Identity map 4 MiB with 4 KiB pages. */
    xorl %eax, %eax
    movl $0x30000, %edi
    movl $1024, %ecx
    rep stosl
    movl $0x31003, 0x30000
    movl $0x31000, %edi
    movl $3, %eax
    movl $1024, %ecx
1:
    stosl
    addl $4096, %eax
    loop 1b

    movl $0x9000, %esp
    movl $0x7000, %eax
    jmp *%eax

low_blob:
    movb $0xdd, %al
    outb %al, $0x64
    movl $2, %ebp
phase:
    movl $32, %ebx
again:
    movb $2, %al
    outb %al, $0x92
    cmpl $0x87654321, 0x161000
    jne fail
    movl $0x160000, %edx
    call *%edx
    cmpl $0x22222222, %eax
    jne fail
    xorl %eax, %eax
    outb %al, $0x92
    cmpl $0x12345678, 0x161000
    jne fail
    movl $0x160000, %edx
    call *%edx
    cmpl $0x11111111, %eax
    jne fail
    movl $0xabcdef01, 0x161000
    cmpl $0xabcdef01, 0x61000
    jne fail
    movl $0x12345678, 0x61000
    movb $2, %al
    outb %al, $0x92
    cmpl $0x87654321, 0x161000
    jne fail
    decl %ebx
    jnz again

    decl %ebp
    jz pass
    movl $0x30000, %eax
    movl %eax, %cr3
    movl %cr0, %eax
    orl $0x80000000, %eax
    movl %eax, %cr0
    jmp phase

pass:
    xorl %ecx, %ecx
    jmp finish
fail:
    movl $1, %ecx
finish:
    movb $2, %al
    outb %al, $0x92
    movl %cr0, %eax
    andl $0x7fffffff, %eax
    movl %eax, %cr0
    movl $protected_return, %edx
    jmp *%edx
low_end:

protected_return:
    movl saved_esp, %esp
    movl %ecx, %eax
    ret

    .data
saved_esp:
    .long 0
