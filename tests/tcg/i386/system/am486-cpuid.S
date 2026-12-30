/* SPDX-License-Identifier: GPL-2.0-or-later */
/* AMD 20736B/0, section 9, table 21. */
    .text
    .code32
    .globl main
main:
    pushl %ebx
    /* EFLAGS.ID is writable on the Enhanced Am486. */
    pushfl
    popl %eax
    movl %eax, %ecx
    xorl $0x200000, %eax
    pushl %eax
    popfl
    pushfl
    popl %eax
    pushl %ecx
    popfl
    xorl %ecx, %eax
    testl $0x200000, %eax
    jz fail

    xorl %eax, %eax
    cpuid
    cmpl $1, %eax
    jne fail
    cmpl $0x68747541, %ebx
    jne fail
    cmpl $0x69746e65, %edx
    jne fail
    cmpl $0x444d4163, %ecx
    jne fail

    movl $1, %eax
    cpuid
    cmpl $EXPECT_SIGNATURE, %eax
    jne fail
    testl %ebx, %ebx
    jnz fail
    testl %ecx, %ecx
    jnz fail
    cmpl $1, %edx
    jne fail

    .irp leaf,2,3,7,0x40000000,0x80000000,0x80000001,0xffffffff
    movl $\leaf, %eax
    cpuid
    orl %ebx, %eax
    orl %ecx, %eax
    orl %edx, %eax
    jnz fail
    .endr

    /* The DX variant has working x87 arithmetic. */
    movl %cr0, %eax
    andl $~0xc, %eax
    movl %eax, %cr0
    fninit
    fld1
    fld1
    faddp
    fistpl result
    cmpl $2, result
    jne fail
    fninit
    xorl %eax, %eax
    jmp done
fail:
    movl $1, %eax
done:
    popl %ebx
    ret

    .data
    .balign 4
result:
    .long 0
    .section .note.GNU-stack,"",@progbits
