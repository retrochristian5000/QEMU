/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Exercise ATA PIO string input with operand and address size variations. */
    .text
    .code32
    .globl main
main:
    cli
    cld
    pushl %ebx
    pushl %esi
    pushl %edi
    movl %esp, saved_stack
    movw $0x3f6, %dx
    movb $2, %al
    outb %al, %dx
    movw $0x1f6, %dx
    movb $0xe0, %al
    outb %al, %dx
    movw $0x1f7, %dx
    movb $0xec, %al
    outb %al, %dx
    call wait_drq
    movw $0x1f0, %dx
    movl $identify16, %edi
    movl $256, %ecx
    rep insw
    cmpl $(identify16 + 512), %edi
    jne fail
    testl %ecx, %ecx
    jne fail
    call wait_done

    movw $0x1f7, %dx
    movb $0xec, %al
    outb %al, %dx
    call wait_drq
    movw $0x1f0, %dx
    movl $identify32, %edi
    xorl %ecx, %ecx
    rep insl
    cmpl $identify32, %edi
    jne fail
    movl $128, %ecx
    rep insl
    cmpl $(identify32 + 512), %edi
    jne fail
    testl %ecx, %ecx
    jne fail
    call wait_done
    movl $identify16, %esi
    movl $identify32, %edi
    movl $128, %ecx
    repe cmpsl
    jne fail

    /* READ SECTORS, four blocks beginning at LBA 1. */
    movw $0x1f2, %dx
    movb $4, %al
    outb %al, %dx
    incw %dx
    movb $1, %al
    outb %al, %dx
    incw %dx
    xorb %al, %al
    outb %al, %dx
    incw %dx
    outb %al, %dx
    movw $0x1f7, %dx
    movb $0x20, %al
    outb %al, %dx

    /* Forward word reads cross a page, backward dwords reverse DI. */
    movl $crossing, %edi
    call fill_buffer
    call wait_drq
    movw $0x1f0, %dx
    movl $crossing, %edi
    movl $256, %ecx
    rep insw
    cmpl $(crossing + 512), %edi
    jne fail
    testl %ecx, %ecx
    jne fail
    movl $crossing, %edi
    call check_zero

    movl $crossing, %edi
    call fill_buffer
    call wait_drq
    movw $0x1f0, %dx
    movl $(crossing + 508), %edi
    movl $128, %ecx
    std
    rep insl
    cld
    cmpl $(crossing - 4), %edi
    jne fail
    testl %ecx, %ecx
    jne fail
    movl $crossing, %edi
    call check_zero

    /* Address override uses CX/DI and preserves their upper halves. */
    movl $0x9000, %edi
    call fill_buffer
    call wait_drq
    movw $0x1f0, %dx
    movl $0xabcd9000, %edi
    movl $0x12340100, %ecx
    addr16 rep insw
    cmpl $0xabcd9200, %edi
    jne fail
    cmpl $0x12340000, %ecx
    jne fail
    movl $0x9000, %edi
    call check_zero

    movl $0x9200, %edi
    call fill_buffer
    call wait_drq
    movw $0x1f0, %dx
    movl $0xabcd9200, %edi
    movl $0x12340000, %ecx
    addr16 rep insl
    cmpl $0xabcd9200, %edi
    jne fail
    cmpl $0x12340000, %ecx
    jne fail
    movw $128, %cx
    addr16 rep insl
    cmpl $0xabcd9400, %edi
    jne fail
    cmpl $0x12340000, %ecx
    jne fail
    movl $0x9200, %edi
    call check_zero
    call wait_done
    xorl %eax, %eax
    jmp done

fill_buffer:
    movl $0xa5a5a5a5, %eax
    movl $128, %ecx
    rep stosl
    ret
check_zero:
    xorl %eax, %eax
    movl $128, %ecx
    repe scasl
    jne fail
    ret
wait_drq:
    movb $8, %bh
    jmp wait_status
wait_done:
    xorb %bh, %bh
wait_status:
    movw $0x3f6, %dx
    movl $10000000, %ecx
1:
    inb %dx, %al
    testb $0x80, %al
    jnz 2f
    testb $0x21, %al
    jnz fail
    andb $8, %al
    cmpb %bh, %al
    je 3f
2:
    decl %ecx
    jnz 1b
    jmp fail
3:
    ret
fail:
    cld
    /* A failure inside a helper may leave its return address on the stack. */
    movl saved_stack, %esp
    movl $1, %eax
    jmp done
done:
    popl %edi
    popl %esi
    popl %ebx
    ret
    .data
    .balign 4
saved_stack: .long 0
identify16: .zero 512
identify32: .zero 512
    .balign 4096
    .space 4094
crossing: .zero 512
    .section .note.GNU-stack,"",@progbits
