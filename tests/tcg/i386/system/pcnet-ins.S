/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Exercise translated INS with PCnet port input and an MMIO destination. */
    .text
    .code32
    .globl main
main:
    pushl %edi
    cld

    /* PCI slot 4, verify AMD vendor/device, then assign both BARs. */
    movw $0xcf8, %dx
    movl $0x80002000, %eax
    outl %eax, %dx
    movw $0xcfc, %dx
    inl %dx, %eax
    cmpl $0x20001022, %eax
    jne fail

    movw $0xcf8, %dx
    movl $0x80002010, %eax
    outl %eax, %dx
    movw $0xcfc, %dx
    movl $0xc001, %eax
    outl %eax, %dx
    movw $0xcf8, %dx
    movl $0x80002014, %eax
    outl %eax, %dx
    movw $0xcfc, %dx
    movl $0xe0000000, %eax
    outl %eax, %dx
    movw $0xcf8, %dx
    movl $0x80002004, %eax
    outl %eax, %dx
    movw $0xcfc, %dx
    movw $3, %ax
    outw %ax, %dx

    /* Reset to word I/O and select CSR4 through RAP. */
    movw $0xc014, %dx
    inw %dx, %ax
    movw $0xc012, %dx
    movw $4, %ax
    outw %ax, %dx

    /* APROM word 0 is 0x8002. A dummy zero MMIO store locks EN124. */
    movw $0xc000, %dx
    movl $0xe0000010, %edi
    insw
    cmpl $0xe0000012, %edi
    jne fail
    movw $0xc010, %dx
    inw %dx, %ax
    testw $0x8000, %ax
    jz fail

    /* Repeat the APROM read into RAM in both directions. */
    movw $0xc000, %dx
    movl $words, %edi
    movl $2, %ecx
    rep insw
    testl %ecx, %ecx
    jnz fail
    cmpl $(words + 4), %edi
    jne fail
    cmpl $0x80028002, words
    jne fail

    std
    movl $(words + 6), %edi
    movl $2, %ecx
    rep insw
    cld
    testl %ecx, %ecx
    jnz fail
    cmpl $(words + 2), %edi
    jne fail
    cmpl $0x80028002, words + 4
    jne fail

    /* Zero count leaves the destination and index unchanged. */
    movl $sentinel, %edi
    xorl %ecx, %ecx
    rep insw
    cmpl $sentinel, %edi
    jne fail
    cmpw $0xa55a, sentinel
    jne fail

    xorl %eax, %eax
    jmp done
fail:
    cld
    movl $1, %eax
done:
    popl %edi
    ret

    .data
    .balign 4
words:
    .zero 8
sentinel:
    .word 0xa55a
    .section .note.GNU-stack,"",@progbits
