/* SPDX-License-Identifier: GPL-2.0-or-later */
/* PAT writes must validate all eight entries before changing the MSR. */
    .text
    .code32
    .macro bad_pat low, high
    movl $\low, %eax
    movl $\high, %edx
    movl $1f, %ebx
1:
    wrmsr
    rdmsr
    cmpl $0x00010706, %eax
    jne fail
    cmpl $0x05040607, %edx
    jne fail
    .endm

    .globl main
main:
    cli
    pushl %ebx
    movl %esp, saved_sp

    movl $1, %eax
    cpuid
    testl $(1 << 16), %edx
    jz fail

    movl $gp_handler, %eax
    movw %ax, idt + 13 * 8
    shrl $16, %eax
    movw %ax, idt + 13 * 8 + 6
    movw $8, idt + 13 * 8 + 2
    movw $0x8e00, idt + 13 * 8 + 4
    lidt idtr

    movl $0x277, %ecx
    rdmsr
    movl %eax, original_low
    movl %edx, original_high

    /* Exercise all six legal memory types. */
    movl $0x00010706, %eax
    movl $0x05040607, %edx
    wrmsr
    rdmsr
    cmpl $0x00010706, %eax
    jne fail
    cmpl $0x05040607, %edx
    jne fail

    /* Unsupported types and reserved bits, including the last entry. */
    bad_pat 0x00010702, 0x05040607
    bad_pat 0x00010706, 0x03040607
    bad_pat 0x00010f06, 0x05040607
    bad_pat 0x00010706, 0x85040607

    cmpl $4, gp_seen
    jne fail
    movl original_low, %eax
    movl original_high, %edx
    wrmsr
    xorl %eax, %eax
    jmp done

gp_handler:
    cmpl $0, (%esp)
    jne fail
    cmpl %ebx, 4(%esp)
    jne fail
    incl gp_seen
    addl $2, 4(%esp)
    addl $4, %esp
    iretl

fail:
    movl $1, %eax
done:
    movl saved_sp, %esp
    popl %ebx
    ret

    .data
    .balign 8
idt:
    .zero 32 * 8
idt_end:
idtr:
    .word idt_end - idt - 1
    .long idt
saved_sp:
    .long 0
gp_seen:
    .long 0
original_low:
    .long 0
original_high:
    .long 0
    .section .note.GNU-stack,"",@progbits
