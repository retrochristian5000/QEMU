/* SPDX-License-Identifier: GPL-2.0-or-later */
/* CR3 reloads must invalidate cached data and instruction translations. */
    .text
    .code32
    .globl main
main:
    cli
    cld
    pushl %ebx
    pushl %esi
    pushl %edi
    pushl %ebp
    movl %cr3, %eax
    pushl %eax
    movl %cr0, %eax
    pushl %eax

    /* Both directories identity-map the test, stack and paging structures. */
    movl $identity, %edi
    movl $3, %eax
    movl $1024, %ecx
1:
    stosl
    addl $4096, %eax
    loop 1b
    movl $identity, %eax
    orl $3, %eax
    movl %eax, pd_a
    movl %eax, pd_b
    movl $pt_a, %eax
    orl $3, %eax
    movl %eax, pd_a+4
    movl $pt_b, %eax
    orl $3, %eax
    movl %eax, pd_b+4
    movl $0x50003, pt_a
    movl $0x51003, pt_b
    movl $0x52003, pt_a+4
    movl $0x53003, pt_b+4
    movl $0x11111111, 0x50000
    movl $0x22222222, 0x51000
    /* mov eax, immediate; ret */
    movb $0xb8, 0x52000
    movl $0x33333333, 0x52001
    movb $0xc3, 0x52005
    movb $0xb8, 0x53000
    movl $0x44444444, 0x53001
    movb $0xc3, 0x53005

    movl $pd_a, %eax
    movl %eax, %cr3
    movl %cr0, %eax
    orl $0x80000000, %eax
    movl %eax, %cr0
    movl $32, %ebp
again:
    movl $pd_a, %ebx
    orl $0x18, %ebx /* PWT and PCD are not address bits. */
    movl %ebx, %cr3
    movl %cr3, %eax
    cmpl %ebx, %eax
    jne fail
    cmpl $0x11111111, 0x400000
    jne fail
    movl $0x401000, %esi
    call *%esi
    cmpl $0x33333333, %eax
    jne fail

    /* Change PTEs and reload precisely the same CR3 value. */
    movl $0x51003, pt_a
    movl $0x53003, pt_a+4
    movl %ebx, %cr3
    cmpl $0x22222222, 0x400000
    jne fail
    call *%esi
    cmpl $0x44444444, %eax
    jne fail
    movl $0xabcdef01, 0x400000
    cmpl $0xabcdef01, 0x51000
    jne fail
    cmpl $0x11111111, 0x50000
    jne fail
    movl $0x22222222, 0x51000
    movl $0x50003, pt_a
    movl $0x52003, pt_a+4

    movl $pd_b, %eax
    movl %eax, %cr3
    cmpl $0x22222222, 0x400000
    jne fail
    call *%esi
    cmpl $0x44444444, %eax
    jne fail
    decl %ebp
    jnz again
    xorl %edx, %edx
    jmp finish
fail:
    movl $1, %edx
finish:
    popl %eax
    movl %eax, %cr0
    popl %eax
    movl %eax, %cr3
    popl %ebp
    popl %edi
    popl %esi
    popl %ebx
    movl %edx, %eax
    ret

    .bss
    .balign 4096
pd_a: .space 4096
pd_b: .space 4096
identity: .space 4096
pt_a: .space 4096
pt_b: .space 4096
    .section .note.GNU-stack,"",@progbits
