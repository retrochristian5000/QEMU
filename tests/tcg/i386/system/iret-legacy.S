/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Legacy IRET must validate the return frame before changing CPU state. */
    .text
    .code32
    .macro gate vec, handler, attr=0x8e00
    movl $\handler, %eax
    movw %ax, idt + 8 * \vec
    shrl $16, %eax
    movw %ax, idt + 8 * \vec + 6
    movw $8, idt + 8 * \vec + 2
    movw $\attr, idt + 8 * \vec + 4
    .endm
    .globl main
main:
    cli
    movl %esp, saved_sp
    lgdt gdtr
    gate 3, monitor, 0xee00
    gate 12, ss_fault
    gate 13, gp_fault
    lidt idtr
    movl $tss, %eax
    movw %ax, gdt + 0x28 + 2
    shrl $16, %eax
    movb %al, gdt + 0x28 + 4
    movb %ah, gdt + 0x28 + 7
    movl %esp, tss + 4
    movw $0x10, tss + 8
    movw $104, tss + 102
    movw $0x28, %ax
    ltr %ax

    /* Same-level return beyond a 256-byte destination CS limit. */
    pushl $2
    pushl $0x30
    pushl $0x100
    movl %esp, fault_sp
    movl $bad_limit, expected_ip
    movl $13, expected_vector
    movl $0, expected_error
bad_limit:
    iretl
    addl $12, %esp
    cmpl $1, faults
    jne fail

    /* VM86 entry must not silently truncate an oversized EIP. */
    pushl $0
    pushl $0
    pushl $0
    pushl $0
    pushl $0x900
    pushl $0x1000
    pushl $0x20002
    pushl $0x700
    pushl $0x10000
    movl %esp, fault_sp
    movl $bad_vm_ip, expected_ip
bad_vm_ip:
    iretl
    addl $36, %esp
    cmpl $2, faults
    jne fail

    /* An absent return stack segment raises #SS(selector), not #NP. */
    pushl $0x3b
    pushl $user_stack_end
    pushl $2
    pushl $0x1b
    pushl $user_entry
    movl %esp, fault_sp
    movl $bad_ss, expected_ip
    movl $12, expected_vector
    movl $0x38, expected_error
bad_ss:
    iretl
    addl $20, %esp
    cmpl $3, faults
    jne fail

    /* Valid outer-level return, then same-level IRET with VM in image. */
    movw $0x23, %ax
    movw %ax, %ds
    movw %ax, %es
    pushl $0x23
    pushl $user_stack_end
    pushl $2
    pushl $0x1b
    pushl $user_entry
    iretl
user_entry:
    pushl $0x20002
    pushl $0x1b
    pushl $user_resume
    iretl
user_resume:
    cmpl $user_stack_end, %esp
    jne user_fail
    movw %cs, %ax
    cmpw $0x1b, %ax
    jne user_fail
    movl $1, %ebx
    int3
user_fail:
    xorl %ebx, %ebx
    int3
    ud2

ss_fault:
    movl $12, %eax
    jmp fault
gp_fault:
    movl $13, %eax
fault:
    cmpl expected_vector, %eax
    jne fail
    movl expected_error, %eax
    cmpl %eax, (%esp)
    jne fail
    movl expected_ip, %eax
    cmpl %eax, 4(%esp)
    jne fail
    cmpl $8, 8(%esp)
    jne fail
    leal 16(%esp), %eax
    cmpl fault_sp, %eax
    jne fail
    incl faults
    incl 4(%esp) /* IRETD is a single byte in 32-bit code. */
    addl $4, %esp
    iretl

monitor:
    cmpl $1, %ebx
    jne fail
    cmpl $0x1b, 4(%esp)
    jne fail
    testl $0x20000, 8(%esp)
    jnz fail
    cmpl $user_stack_end, 12(%esp)
    jne fail
    cmpl $3, faults
    jne fail
    xorl %eax, %eax
    jmp finish
fail:
    movl $1, %eax
finish:
    movw $0x10, %dx
    movw %dx, %ds
    movw %dx, %es
    movl saved_sp, %esp
    ret

    .data
    .balign 8
gdt:
    .quad 0
    .quad 0x00cf9b000000ffff /* ring 0 code */
    .quad 0x00cf93000000ffff /* ring 0 data */
    .quad 0x00cffb000000ffff /* ring 3 code */
    .quad 0x00cff3000000ffff /* ring 3 data */
    .quad 0x0000890000000067 /* 32-bit TSS */
    .quad 0x00409b00000000ff /* short ring 0 code */
    .quad 0x00cf73000000ffff /* absent ring 3 data */
gdt_end:
gdtr:
    .word gdt_end - gdt - 1
    .long gdt
idtr:
    .word 32 * 8 - 1
    .long idt
saved_sp: .long 0
fault_sp: .long 0
expected_ip: .long 0
expected_vector: .long 0
expected_error: .long 0
faults: .long 0
    .bss
    .balign 16
idt: .zero 32 * 8
tss: .zero 104
    .balign 16
user_stack: .zero 4096
user_stack_end:
    .section .note.GNU-stack,"",@progbits
