/* SPDX-License-Identifier: GPL-2.0-or-later */
/* VME enumeration and CR4 capability enforcement with -cpu max. */
    .text
    .code32
    .globl main
main:
    cli
    pushl %ebx
    pushl %esi
    movl %esp, saved_sp
    movl $gp_handler, %eax
    movw %ax, idt + 13 * 8
    shrl $16, %eax
    movw %ax, idt + 13 * 8 + 6
    movw $8, idt + 13 * 8 + 2
    movw $0x8e00, idt + 13 * 8 + 4
    lidt idtr

    movl $1, %eax
    cpuid
    andl $2, %edx
    cmpl $(2 * EXPECT_VME), %edx
    jne fail
    /* max uses the AMD vendor by default; verify its VME alias. */
    movl $0x80000001, %eax
    cpuid
    andl $2, %edx
    cmpl $(2 * EXPECT_VME), %edx
    jne fail

    movl %cr4, %esi
    testl $3, %esi
    jnz fail
    movl %esi, %eax
    orl $1, %eax
    movl $write_vme, %ebx
write_vme:
    movl %eax, %cr4
    movl %cr4, %eax
    movl %esi, %ecx
    orl $EXPECT_VME, %ecx
    cmpl %ecx, %eax
    jne fail
    movl %esi, %cr4

    movl %esi, %eax
    orl $2, %eax
    movl $write_pvi, %ebx
write_pvi:
    movl %eax, %cr4
    movl %cr4, %eax
    movl %esi, %ecx
    orl $(2 * EXPECT_VME), %ecx
    cmpl %ecx, %eax
    jne fail
    movl %esi, %cr4

    cmpl $(2 * (1 - EXPECT_VME)), gp_seen
    jne fail
    xorl %eax, %eax
    jmp done
gp_handler:
    /* A disabled capability faults before CR4 changes. */
    cmpl $0, (%esp)
    jne fail
    cmpl %ebx, 4(%esp)
    jne fail
    movl %cr4, %eax
    cmpl %esi, %eax
    jne fail
    incl gp_seen
    addl $3, 4(%esp)
    addl $4, %esp
    iretl
fail:
    movl $1, %eax
done:
    movl saved_sp, %esp
    popl %esi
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
    .section .note.GNU-stack,"",@progbits
