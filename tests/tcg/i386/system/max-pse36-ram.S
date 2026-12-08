/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Non-PAE 4 MiB pages must respect the CPU's physical address width. */
    .text
    .code32
    .macro bad_pde bits
    movl $(0x83 | \bits), pd + 4
    movl %cr3, %eax
    movl %eax, %cr3
    movl $1f, fault_ip
    movl $2f, resume_ip
1:
    movl 0x450000, %eax
    jmp fail
2:
    .endm

    .globl main
main:
    cli
    pushl %ebx
    movl %esp, saved_sp
    sidt saved_idtr
    movl %cr0, %eax
    movl %eax, saved_cr0
    movl %cr3, %eax
    movl %eax, saved_cr3
    movl %cr4, %eax
    movl %eax, saved_cr4

    movl $1, %eax
    cpuid
    testl $(1 << 17), %edx
    jz fail
    movl $0x80000008, %eax
    cpuid
    cmpb $36, %al
    jne fail

    movl $pf_handler, %eax
    movw %ax, idt + 14 * 8
    shrl $16, %eax
    movw %ax, idt + 14 * 8 + 6
    movw $8, idt + 14 * 8 + 2
    movw $0x8e00, idt + 14 * 8 + 4
    lidt idtr

    /* Identity map the test and alias low RAM at linear 4 MiB. */
    movl $0x83, pd
    movl $0x83, pd + 4
    movl $0x12345678, 0x50000
    movl $pd, %eax
    movl %eax, %cr3
    movl saved_cr4, %eax
    andl $~0x20, %eax
    orl $0x10, %eax
    movl %eax, %cr4
    movl saved_cr0, %eax
    orl $0x80000000, %eax
    movl %eax, %cr0

    cmpl $0x12345678, 0x450000
    jne fail
    movl $0x87654321, 0x450000
    cmpl $0x87654321, 0x50000
    jne fail

    /* PDE bits 17 and 20 encode PA bits 36 and 39, beyond MAXPHYADDR. */
    bad_pde 0x20000
    bad_pde 0x100000
    /* PDE bit 21 is reserved independently of MAXPHYADDR. */
    bad_pde 0x200000
    cmpl $3, faults
    jne fail

    /* Restore a legal mapping after the faults. */
    movl $0x83, pd + 4
    movl %cr3, %eax
    movl %eax, %cr3
    cmpl $0x87654321, 0x450000
    jne fail
    xorl %edx, %edx
    jmp finish

pf_handler:
    cmpl $9, (%esp) /* present, reserved-bit violation, supervisor read */
    jne fail
    movl fault_ip, %eax
    cmpl %eax, 4(%esp)
    jne fail
    movl %cr2, %eax
    cmpl $0x450000, %eax
    jne fail
    incl faults
    movl resume_ip, %eax
    movl %eax, 4(%esp)
    addl $4, %esp
    iretl

fail:
    movl $1, %edx
finish:
    movl saved_cr0, %eax
    movl %eax, %cr0
    movl saved_cr4, %eax
    movl %eax, %cr4
    movl saved_cr3, %eax
    movl %eax, %cr3
    lidt saved_idtr
    movl saved_sp, %esp
    popl %ebx
    movl %edx, %eax
    ret

    .data
idtr:
    .word 32 * 8 - 1
    .long idt
saved_idtr: .space 6
saved_sp: .long 0
saved_cr0: .long 0
saved_cr3: .long 0
saved_cr4: .long 0
fault_ip: .long 0
resume_ip: .long 0
faults: .long 0

    .bss
    .balign 8
idt: .zero 32 * 8
    .balign 4096
pd: .zero 4096
    .section .note.GNU-stack,"",@progbits
