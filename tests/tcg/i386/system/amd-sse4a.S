/* SPDX-License-Identifier: GPL-2.0-or-later */
/* AMD SSE4a immediate EXTRQ selects ModR/M.r/m, not ModR/M.reg. */
    .text
    .code32
    .globl main
main:
    cli
    pushl %ebx
    movl %esp, saved_sp
    movl $0x80000001, %eax
    cpuid
    testl $0x40, %ecx
    jz fail
    movl %cr0, %eax
    andl $~0xc, %eax
    movl %eax, %cr0
    movl %cr4, %eax
    orl $0x200, %eax
    movl %eax, %cr4

    movl $ud_handler, %eax
    movw %ax, idt + 6 * 8
    shrl $16, %eax
    movw %ax, idt + 6 * 8 + 6
    movw $8, idt + 6 * 8 + 2
    movw $0x8e00, idt + 6 * 8 + 4
    lidt idtr

    movq sentinel, %xmm0
    movq input, %xmm3
    /* EXTRQ xmm3, length=12, index=8. */
    .byte 0x66, 0x0f, 0x78, 0xc3, 12, 8
    movq %xmm3, result
    cmpl $0xbcd, result
    jne fail
    cmpl $0, result + 4
    jne fail
    movq %xmm0, result
    cmpl $0x76543210, result
    jne fail
    cmpl $0xfedcba98, result + 4
    jne fail

    movq input, %xmm7
    /* Length 0 encodes 64 bits, valid at index 0. */
    .byte 0x66, 0x0f, 0x78, 0xc7, 0, 0
    movq %xmm7, result
    cmpl $0x89abcdef, result
    jne fail
    cmpl $0x01234567, result + 4
    jne fail

    /* Reserved /1 field must not execute. */
    movl $bad_reg, %ebx
bad_reg:
    .byte 0x66, 0x0f, 0x78, 0xcb, 12, 8
    cmpl $1, ud_seen
    jne fail
    movq %xmm3, result
    cmpl $0xbcd, result
    jne fail
    cmpl $0, result + 4
    jne fail

    /* ModR/M.mod != 3 is not a valid EXTRQ operand. */
    movl $bad_mem, %ebx
bad_mem:
    .byte 0x66, 0x0f, 0x78, 0x03, 12, 8
    cmpl $2, ud_seen
    jne fail
    movq %xmm0, result
    cmpl $0x76543210, result
    jne fail
    cmpl $0xfedcba98, result + 4
    jne fail
    xorl %eax, %eax
    jmp done
ud_handler:
    cmpl %ebx, (%esp)
    jne fail
    incl ud_seen
    addl $6, (%esp)
    iretl
fail:
    movl $1, %eax
done:
    movl saved_sp, %esp
    popl %ebx
    ret

    .data
    .balign 8
sentinel:
    .quad 0xfedcba9876543210
input:
    .quad 0x0123456789abcdef
result:
    .quad 0
idt:
    .zero 32 * 8
idt_end:
idtr:
    .word idt_end - idt - 1
    .long idt
saved_sp:
    .long 0
ud_seen:
    .long 0
    .section .note.GNU-stack,"",@progbits
