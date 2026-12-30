/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A reserved CR3 bit must raise #GP(0), leaving CR3 unchanged. */
    .text
    .code64
    .globl main
main:
    cli
    sidt old_idtr(%rip)
    leaq gp_handler(%rip), %rax
    movw %ax, idt+13*16(%rip)
    movw %cs, idt+13*16+2(%rip)
    movw $0x8e00, idt+13*16+4(%rip)
    shrq $16, %rax
    movw %ax, idt+13*16+6(%rip)
    shrq $16, %rax
    movl %eax, idt+13*16+8(%rip)
    lidt test_idtr(%rip)
    movq %cr3, %rax
    movq %rax, saved_cr3(%rip)
    btsq $63, %rax
bad_cr3:
    movq %rax, %cr3
resume:
    cmpl $1, gp_seen(%rip)
    jne fail
    movq %cr3, %rax
    cmpq saved_cr3(%rip), %rax
    jne fail
    movq %rax, %cr3
    xorl %eax, %eax
    jmp finish
fail:
    movl $1, %eax
finish:
    lidt old_idtr(%rip)
    ret

gp_handler:
    cmpq $0, (%rsp)
    jne bad_fault
    leaq bad_cr3(%rip), %rax
    cmpq %rax, 8(%rsp)
    jne bad_fault
    incl gp_seen(%rip)
    leaq resume(%rip), %rax
    movq %rax, 8(%rsp)
    addq $8, %rsp
    iretq
bad_fault:
    movl $2, %eax
    outl %eax, $0xf4
    hlt
    jmp bad_fault

    .data
    .balign 8
test_idtr:
    .word 14*16-1
    .quad idt
old_idtr: .space 10
saved_cr3: .quad 0
gp_seen: .long 0
    .bss
    .balign 16
idt: .space 14*16
    .section .note.GNU-stack,"",@progbits
