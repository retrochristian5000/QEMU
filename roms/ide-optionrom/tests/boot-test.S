/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Disposable guest test; success is isa-debug-exit value 0x10.  The host
 * checks that LBA 3 holds 0x3c bytes and LBA 4 holds 0xc3 bytes. */
.code16
.text
.global _start
_start:
    cli
    xorw %ax, %ax
    movw %ax, %ss
    movw $0x7c00, %sp
    movw %ax, %ds
    movw %ax, %es
    sti
    cld
    /* 2 MiB disk: 4/16/63, one cylinder reserved, one disk. */
    movw $0x0080, %dx
    movw $0x0800, %ax
    int $0x13
    jc fail_geometry
    cmpb $15, %dh
    jne fail_geometry
    cmpb $1, %dl
    jne fail_geometry
    cmpb $2, %ch
    jne fail_geometry
    cmpb $63, %cl
    jne fail_geometry
    /* ES:DI is the fixed disk parameter table, as on the core. */
    cmpw $4, %es:(%di)
    jne fail_geometry
    cmpb $63, %es:14(%di)
    jne fail_geometry
    xorw %ax, %ax
    movw %ax, %es

    movw $0x0202, %ax
    movw $0x0002, %cx
    movw $0x0080, %dx
    movw $0x0600, %bx
    int $0x13
    jc fail_read
    cmpw $2, %ax
    jne fail_read
    movw $0x0600, %di
    movw $256, %cx
    movw $0x5a5a, %ax
    repe scasw
    jne fail_data
    movw $256, %cx
    movw $0xa5a5, %ax
    repe scasw
    jne fail_data

    /* CHS write of LBA 3, then read it back. */
    movw $0x0a00, %di
    movw $256, %cx
    movw $0x3c3c, %ax
    rep stosw
    movw $0x0301, %ax
    movw $0x0004, %cx
    movw $0x0080, %dx
    movw $0x0a00, %bx
    int $0x13
    jc fail_write
    cmpw $1, %ax
    jne fail_write
    movw $0x0201, %ax
    movw $0x0004, %cx
    movw $0x0e00, %bx
    int $0x13
    jc fail_write
    movw $0x0a00, %si
    movw $0x0e00, %di
    movw $256, %cx
    repe cmpsw
    jne fail_write

    /* Sector 0 is a parameter error (01h), as on the core. */
    movw $0x0201, %ax
    xorw %cx, %cx
    int $0x13
    jnc fail_invalid
    cmpw $0x0100, %ax
    jne fail_invalid
    movw $0x0100, %ax
    int $0x13
    jnc fail_invalid
    cmpb $1, %ah
    jne fail_invalid

    /* Packet read through original DS:SI. */
    movw $dap, %si
    movw $0x4200, %ax
    int $0x13
    jc fail_edd
    movw $0x1000, %di
    movw $256, %cx
    movw $0x5a5a, %ax
    repe scasw
    jne fail_edd
    movw $256, %cx
    movw $0xa5a5, %ax
    repe scasw
    jne fail_edd
    /* Packet write of LBA 4. */
    movw $0x0a00, %di
    movw $256, %cx
    movw $0xc3c3, %ax
    rep stosw
    movw $4, dap+8
    movw $1, dap+2
    movw $0x0a00, dap+4
    movw $0, dap+6
    movw $dap, %si
    movw $0x4300, %ax
    int $0x13
    jc fail_edd
    cmpw $1, dap+2
    jne fail_edd
    /* Capacity, and geometry valid for a CHS-sized disk. */
    movw $params, %si
    movw $0x4800, %ax
    int $0x13
    jc fail_edd
    cmpw $26, params
    jne fail_edd
    cmpw $2, params+2
    jne fail_edd
    cmpl $4096, params+16
    jne fail_edd
    cmpw $512, params+24
    jne fail_edd
    /* A block beyond the disk fails with no blocks transferred. */
    movw $dap, %si
    movl $1, dap+12
    movw $1, dap+2
    movw $0x4200, %ax
    int $0x13
    jnc fail_edd
    cmpb $1, %ah
    jne fail_edd
    cmpw $0, dap+2
    jne fail_edd
    movw $0x4100, %ax
    movw $0x55aa, %bx
    int $0x13
    jc fail_edd
    cmpw $0xaa55, %bx
    jne fail_edd
    cmpb $0x30, %ah
    jne fail_edd
    cmpw $7, %cx
    jne fail_edd
    movb $0x10, %al
    jmp report
fail_edd:      movb $0x16, %al; jmp report
fail_geometry: movb $0x11, %al; jmp report
fail_read:     movb $0x12, %al; jmp report
fail_data:     movb $0x13, %al; jmp report
fail_write:    movb $0x14, %al; jmp report
fail_invalid:  movb $0x15, %al
report:
    movzbl %al, %eax
    movw $0xf4, %dx
    outl %eax, %dx
1:  cli
    hlt
    jmp 1b
    .balign 4
dap:
    .byte 16, 0
    .word 2, 0x1000, 0
    .quad 1
params:
    .word 26
    .space 24
    .org 510
    .word 0xaa55
