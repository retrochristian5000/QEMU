/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A legacy descriptor-table address wraps before paging and CR2 capture. */
    .text
    .code64
    .globl main
main:
    cli
    sgdt old_gdtr(%rip)
    sidt old_idtr(%rip)
    movq %cr3, %rax
    movq %rax, old_cr3(%rip)
    movq %cr4, %rax
    movq %rax, old_cr4(%rip)
    movq %cr0, %rax
    movq %rax, old_cr0(%rip)

    /* GDT base 0xfffffff8: selectors 8, 16, 24 wrap to low RAM. */
    leaq gdt+8(%rip), %rsi
    xorl %edi, %edi
    movl $3, %ecx
    cld
    rep movsq

    /* Identity map the first 4 MiB, except linear page 0x1000. */
    leaq pt(%rip), %rdi
    movl $3, %eax
    movl $1024, %ecx
1:
    stosl
    addl $4096, %eax
    loop 1b
    movl $0, pt+4(%rip)
    leaq pt(%rip), %rax
    orl $3, %eax
    movl %eax, pd(%rip)

    leaq pf_handler(%rip), %rax
    movw %ax, idt+14*8(%rip)
    movw $0x18, idt+14*8+2(%rip)
    movw $0x8e00, idt+14*8+4(%rip)
    shrl $16, %eax
    movw %ax, idt+14*8+6(%rip)

    lgdt gdtr(%rip)
    pushq $0x18
    leaq compat_entry(%rip), %rax
    pushq %rax
    lretq

    .code32
compat_entry:
    movw $0x10, %ax
    movw %ax, %ss
    movw %ax, %ds
    movw %ax, %es
    movl %cr0, %eax
    andl $0x7fffffff, %eax
    movl %eax, %cr0
    movl %cr4, %eax
    andl $~0x20, %eax
    movl %eax, %cr4
    movl $0xc0000080, %ecx
    rdmsr
    andl $~0x100, %eax
    wrmsr
    movl $pd, %eax
    movl %eax, %cr3
    movl old_cr0, %eax
    movl %eax, %cr0
    lidt legacy_idtr
    lgdt wrapped_gdtr

    /* Selector 0x1008 yields 0x100001000 before truncation. */
    movw $0x1008, %ax
fault_ip:
    movw %ax, %fs
    jmp fail32
resume_ip:
    cmpl $1, faults
    jne fail32

    /* Return to IA-32e mode without writing CR2. */
    lgdt gdtr
    movl %cr0, %eax
    andl $0x7fffffff, %eax
    movl %eax, %cr0
    movl old_cr4, %eax
    movl %eax, %cr4
    movl old_cr3, %eax
    movl %eax, %cr3
    movl $0xc0000080, %ecx
    rdmsr
    orl $0x100, %eax
    wrmsr
    movl old_cr0, %eax
    movl %eax, %cr0
    ljmp $8, $long_return

pf_handler:
    cmpl $0, (%esp)
    jne fail32
    cmpl $fault_ip, 4(%esp)
    jne fail32
    incl faults
    movl $resume_ip, 4(%esp)
    addl $4, %esp
    iretl

fail32:
    movl $1, %eax
    outl %eax, $0xf4
    hlt
    jmp fail32

    .code64
long_return:
    movq %cr2, %rax
    cmpq $0x1000, %rax
    setne %al
    movzbl %al, %eax
    lgdt old_gdtr(%rip)
    lidt old_idtr(%rip)
    ret

    .data
    .balign 8
gdt:
    .quad 0
    .quad 0x00af9b000000ffff /* 64-bit code */
    .quad 0x00cf93000000ffff /* flat data */
    .quad 0x00cf9b000000ffff /* 32-bit code */
gdt_end:
gdtr:
    .word gdt_end - gdt - 1
    .quad gdt
wrapped_gdtr:
    .word 0x100f
    .long 0xfffffff8
legacy_idtr:
    .word 32 * 8 - 1
    .long idt
old_gdtr: .space 10
old_idtr: .space 10
old_cr0: .quad 0
old_cr3: .quad 0
old_cr4: .quad 0
faults: .long 0
    .bss
    .balign 8
idt: .zero 32 * 8
    .balign 4096
pd: .zero 4096
pt: .zero 4096
    .section .note.GNU-stack,"",@progbits
