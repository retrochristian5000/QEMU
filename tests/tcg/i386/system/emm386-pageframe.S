/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * EMS-style 16 KiB page-frame bank switching on 32-bit non-PAE paging.
 * No DOS executable, firmware modification, or disk image is required.
 */
    .text
    .code32
    .globl main
#ifndef EMS_FRAME
#define EMS_FRAME 0xd0000
#endif
    .set FRAME, EMS_FRAME
    .set FRAME_PTE, FRAME / 4096 * 4

    .macro bank_map bank
    movl $\bank, %eax
    orl $3, %eax
    movl $identity + FRAME_PTE, %edi
    movl $4, %ecx
    movl $FRAME, %edx
.Lmap\@:
    stosl
    invlpg (%edx)
    addl $4096, %eax
    addl $4096, %edx
    loop .Lmap\@
    .endm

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

    /* First 4 MiB identity mapped, including test and stack. */
    movl $identity, %edi
    movl $3, %eax
    movl $1024, %ecx
1:
    stosl
    addl $4096, %eax
    loop 1b
    movl $identity, %eax
    orl $3, %eax
    movl %eax, directory

    /* Back adjacent pages with RAM, never probe or write physical ROM. */
    movl $guard_before, %eax
    orl $3, %eax
    movl %eax, identity + FRAME_PTE - 4
    movl $guard_after, %eax
    orl $3, %eax
    movl %eax, identity + FRAME_PTE + 16
    movl $0x13579bdf, guard_before + 4092
    movl $0x2468ace0, guard_after

    /* Four distinct sentinel values per 16 KiB backing bank. */
    movl $bank_a, %edi
    movl $0xa0000000, %eax
    movl $4, %ecx
2:
    movl %eax, (%edi)
    incl %eax
    addl $4096, %edi
    loop 2b
    movl $bank_b, %edi
    movl $0xb0000000, %eax
    movl $4, %ecx
3:
    movl %eax, (%edi)
    incl %eax
    addl $4096, %edi
    loop 3b

    movl $directory, %eax
    movl %eax, %cr3
    movl %cr0, %eax
    orl $0x80000000, %eax
    movl %eax, %cr0
    bank_map bank_a
    movl $32, %ebp
4:
    /* Warm both neighboring translations before each remap. */
    cmpl $0x13579bdf, FRAME - 4
    jne fail
    cmpl $0x2468ace0, FRAME + 16384
    jne fail
    /* Read every page: warm the translations before changing the PTEs. */
    movl $FRAME, %esi
    movl $0xa0000000, %eax
    movl $4, %ecx
5:
    cmpl %eax, (%esi)
    jne fail
    incl %eax
    addl $4096, %esi
    loop 5b
    bank_map bank_b
    movl $FRAME, %esi
    movl $0xb0000000, %eax
    movl $4, %ecx
6:
    cmpl %eax, (%esi)
    jne fail
    incl %eax
    addl $4096, %esi
    loop 6b

    /* Check all three internal 4 KiB boundaries, including bank isolation. */
    movl $4096, %esi
    movl $1, %ebx
7:
    movl $0x12345678, FRAME - 2(%esi)
    cmpw $0x5678, bank_b - 2(%esi)
    jne fail
    cmpw $0x1234, bank_b(%esi)
    jne fail
    leal 0xa0000000(%ebx), %eax
    cmpl %eax, bank_a(%esi)
    jne fail
    cmpw $0, bank_a - 2(%esi)
    jne fail
    leal 0xb0000000(%ebx), %eax
    movl %eax, bank_b(%esi)
    movw $0, bank_b - 2(%esi)
    addl $4096, %esi
    incl %ebx
    cmpl $4, %ebx
    jne 7b
    cmpl $0x13579bdf, FRAME - 4
    jne fail
    cmpl $0x2468ace0, FRAME + 16384
    jne fail
    bank_map bank_a
    cmpl $0xa0000000, FRAME
    jne fail
    cmpl $0xa0000001, FRAME + 4096
    jne fail
    cmpl $0x13579bdf, guard_before + 4092
    jne fail
    cmpl $0x2468ace0, guard_after
    jne fail
    decl %ebp
    jnz 4b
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
directory: .space 4096
identity: .space 4096
bank_a: .space 16384
bank_b: .space 16384
guard_before: .space 4096
guard_after: .space 4096
    .section .note.GNU-stack,"",@progbits
