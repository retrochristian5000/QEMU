/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Exercise the BIOS contracts implicated by Microsoft Q88264 and Q82712.
 * This is a synthetic guest, not a copy of the proprietary HIMEM driver. */
.code16
.global _start
.text
_start:
    ljmp $0, $start
start:
    cli
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %ss
    movw $0x7c00, %sp
    sti
    /* /EISA is not required for the ordinary >16 MiB memory report. */
    movb $0x21, phase
    movw $0x8800, %ax
    int $0x15
    jc fail
    cmpw $((RAM_MIB-2)*1024), %ax
    jb fail
    cmpw $((RAM_MIB-1)*1024), %ax
    ja fail
    movw %ax, mem88
    movw $0xe801, %ax
    int $0x15
    jc fail
    cmpw $0x3c00, %ax
    jne fail
    cmpw %ax, %cx
    jne fail
    cmpw %bx, %dx
    jne fail
    cmpw $((RAM_MIB-17)*16), %bx
    jb fail
    cmpw $((RAM_MIB-16)*16), %bx
    ja fail
    /* EISA identification and independent slot enumeration. */
    movb $0x22, phase
    movw $0xf000, %ax
    movw %ax, %es
    cmpl $0x41534945, %es:0xffd9
    jne fail
    movw $0xd800, %ax
    xorw %cx, %cx
    int $0x15
    jc fail
    cmpw $0x0010, %ax
    jne fail
    cmpw $0xac10, %di
    jne fail
    cmpw $0x0500, %si
    jne fail
    testb %dh, %dh
    jz fail
    movb %dh, nfunc
    movb $0, index
next:
    movw $0xd801, %ax
    xorw %cx, %cx
    movb index, %ch
    movw $0x6000, %si
    int $0x15
    jc fail
    testb $2, 0x6022
    jz fail
    movl 0x6075, %eax
    andl $0x00ffffff, %eax
    shll $8, %eax
    cmpl $0x100000, %eax
    jb skip
    movzwl 0x6078, %edx
    testl %edx, %edx
    jnz addmem
    movl $65536, %edx
addmem:
    addl %edx, total
skip:
    incb index
    movb index, %al
    cmpb nfunc, %al
    jb next
    cmpl $((RAM_MIB-2)*1024), total
    jb fail
    cmpl $((RAM_MIB-1)*1024), total
    ja fail
    /* Exercise the standard BIOS A20 gate on the same Dell boot. */
    movb $0x23, phase
    movw $0xffff, %ax
    movw %ax, %es
    movw $0x2401, %ax
    int $0x15
    jc fail
    movw $0x1357, 0x7000
    movw $0x2468, %es:0x7010
    movw $0x2400, %ax
    int $0x15
    jc fail
    cmpw $0x1357, %es:0x7010
    jne fail
    movw $0x2401, %ax
    int $0x15
    jc fail
    cmpw $0x2468, %es:0x7010
    jne fail
    /* Direct 8042 A20 writes must preserve the inactive CPU reset line.
     * 0xdd and 0xdf are the historically used AT port-2 values. */
    movb $0x24, phase
    movw $0x2400, %ax
    int $0x15
    jc fail
    cli
    movb $0xd1, %al
    outb %al, $0x64
    movb $0xdf, %al
    outb %al, $0x60
    cmpw $0x2468, %es:0x7010
    jne fail
    movb $0xd1, %al
    outb %al, $0x64
    movb $0xdd, %al
    outb %al, $0x60
    cmpw $0x1357, %es:0x7010
    jne fail
    sti
    movw $0x8800, %ax
    int $0x15
    jc fail
    cmpw mem88, %ax
    jne fail
    movb $0x10, %al
    jmp finish
fail:
    movb phase, %al
finish:
    outb %al, $0xf4
    cli
    hlt
phase: .byte 0
nfunc: .byte 0
index: .byte 0
mem88: .word 0
total: .long 0
.org 510
.word 0xaa55
