/* SPDX-License-Identifier: GPL-2.0-or-later */
/* AMD 22529B/0, figure 7 and the legacy x86 instruction set. */
    .text
    .code32
    .globl main
main:
    pushl %ebx

    /* Byte and word writes preserve the unaffected register bits. */
    movl $0x12345678, %eax
    movb $0xab, %al
    cmpl $0x123456ab, %eax
    jne fail
    movb $0xcd, %ah
    cmpl $0x1234cdab, %eax
    jne fail
    xchgb %al, %ah
    cmpl $0x1234abcd, %eax
    jne fail
    movw $0x5678, %ax
    cmpl $0x12345678, %eax
    jne fail

    /* CBW sign extends AL only into AX. */
    movl $0x12345680, %eax
    cbw
    cmpl $0x1234ff80, %eax
    jne fail
    cwde
    cmpl $0xffffff80, %eax
    jne fail

    /* CWD changes DX, preserving the upper half of EDX. */
    movl $0x76543210, %edx
    cwd
    cmpl $0x7654ffff, %edx
    jne fail
    cmpl $0xffffff80, %eax
    jne fail

    /* MUL byte writes AX; DIV byte writes quotient AL/remainder AH. */
    movl $0xa5a50012, %eax
    movb $0x10, %bl
    mulb %bl
    cmpl $0xa5a50120, %eax
    jne fail
    movb $0x11, %bl
    divb %bl
    cmpl $0xa5a51010, %eax
    jne fail

    /* Word multiply/divide update DX:AX, not the upper halves. */
    movl $0x12340100, %eax
    movl $0x76543210, %edx
    movw $0x0101, %bx
    mulw %bx
    cmpl $0x12340100, %eax
    jne fail
    cmpl $0x76540001, %edx
    jne fail
    divw %bx
    cmpl $0x12340100, %eax
    jne fail
    cmpl $0x76540000, %edx
    jne fail

    /* SAHF and LAHF use AH without corrupting AL or upper EAX. */
    movl $0x1234d5ab, %eax
    sahf
    lahf
    cmpl $0x1234d7ab, %eax
    jne fail

    /* Decimal adjustment operates on AL. */
    movl $0x12345609, %eax
    addb $9, %al
    daa
    cmpl $0x12345618, %eax
    jne fail

    /* XLAT loads AL from DS:EBX+unsigned AL. */
    movl $table, %ebx
    movl $0x12345602, %eax
    xlat
    cmpl $0x1234569a, %eax
    jne fail

    xorl %eax, %eax
    jmp done
fail:
    movl $1, %eax
done:
    popl %ebx
    ret

    .section .rodata
table:
    .byte 0x12, 0x34, 0x9a
    .section .note.GNU-stack,"",@progbits
