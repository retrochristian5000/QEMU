/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Split translated accesses across RAM and the pc-testdev MMIO aperture. */
    .text
    .code32
    .globl main
main:
    cli
    cld
    pushl %edi
    movl %cr3, %eax
    pushl %eax
    movl %cr0, %eax
    pushl %eax

    /* Identity-map the boot code and tables in the first 4 MiB. */
    movl $identity, %edi
    movl $3, %eax
    movl $1024, %ecx
1:
    stosl
    addl $4096, %eax
    loop 1b
    movl $identity, %eax
    orl $3, %eax
    movl %eax, pd
    movl $mixed, %eax
    orl $3, %eax
    movl %eax, pd+4

    /* RAM -> MMIO -> RAM at successive virtual pages. */
    movl $0x50003, mixed
    movl $0xff00001b, mixed+4
    movl $0x51003, mixed+8
    movl $pd, %eax
    movl %eax, %cr3
    movl %cr0, %eax
    orl $0x80000000, %eax
    movl %eax, %cr0

    /* Cross the first boundary: low bytes in RAM, high bytes in MMIO. */
    movl $0xaaaaaaaa, 0x50ffc
    movl $0x55555555, 0x401000
    movl $0x87654321, %eax
    movl %eax, 0x400ffe
    cmpl $0x4321aaaa, 0x50ffc
    jne fail
    cmpl $0x55558765, 0x401000
    jne fail
    cmpl $0x87654321, 0x400ffe
    jne fail

    /* Cross the other boundary, this time beginning in MMIO. */
    movl $0xaaaaaaaa, 0x401ffc
    movl $0x55555555, 0x51000
    movl $0x12345678, %eax
    movl %eax, 0x401fff
    cmpl $0x78aaaaaa, 0x401ffc
    jne fail
    cmpl $0x55123456, 0x51000
    jne fail
    cmpl $0x12345678, 0x401fff
    jne fail

    /* A split word store must leave adjacent bytes intact. */
    movw $0xbeef, 0x400fff
    cmpw $0xbeef, 0x400fff
    jne fail
    cmpl $0xef21aaaa, 0x50ffc
    jne fail
    cmpl $0x555587be, 0x401000
    jne fail

    xorl %edx, %edx
    jmp finish
fail:
    movl $1, %edx
finish:
    popl %eax
    movl %eax, %cr0
    popl %eax
    movl %eax, %cr3
    popl %edi
    movl %edx, %eax
    ret

    .bss
    .balign 4096
pd: .space 4096
identity: .space 4096
mixed: .space 4096
    .section .note.GNU-stack,"",@progbits
