#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Test real-mode INS/OUTS faults and ATAPI packet transfers."""
import argparse
import struct
from pathlib import Path
import subprocess
import tempfile

ROM = r"""
    .code16
    .text
    .org 0
    .globl start
start:
    cli
    cld
    xorw %ax, %ax
    movw %ax, %ss
    movw $0x7000, %sp
    movw %ax, %ds
    movw $0xf000, 0x36
    movw $gp, 0x34
    movw $ss_fault, 0x30
    movw $0xf000, 0x32
    movw $0, 0x600
    movw $0x2000, %ax
    movw %ax, %es
    movw $0x3000, %ax
    movw %ax, %fs

    /* Port 80h is a harmless byte/word I/O target. A word at FFFEh
     * fits; the following word uses offset zero, not offset 10000h. */
    movw $0x80, %dx
    movl $0x1234fffe, %edi
    movl $0xabcd0002, %ecx
    rep insw
    cmpl $0x12340002, %edi
    jne fail
    cmpl $0xabcd0000, %ecx
    jne fail
    cmpw $0, 0x600
    jne fail

    /* Zero count must not touch the port, memory, or invalid offset. */
    movw $0xffff, %di
    rep insw
    cmpw $0xffff, %di
    jne fail
    cmpw $0, 0x600
    jne fail

    /* Word crossing the segment boundary must fault before the store
     * or changing the index/count. Both bytes are sentinel values. */
    movb $0x5a, %es:0xffff
    movb $0xa5, %fs:0
    movw $fault_ins, 0x602
    movw $after_ins, 0x604
    movw $2, %cx
fault_ins:
    rep insw
after_ins:
    cmpw $1, 0x600
    jne fail
    cmpl $0x1234ffff, %edi
    jne fail
    cmpl $0xabcd0002, %ecx
    jne fail
    cmpb $0x5a, %es:0xffff
    jne fail
    cmpb $0xa5, %fs:0
    jne fail

    /* A completed iteration must survive the fault in the following
     * repetition: the remaining count and index are restartable. */
    movw $fault_partial, 0x602
    movw $after_partial, 0x604
    movw $0xfffd, %di
    movw $2, %cx
fault_partial:
    rep insw
after_partial:
    cmpw $2, 0x600
    jne fail
    cmpl $0x1234ffff, %edi
    jne fail
    cmpl $0xabcd0001, %ecx
    jne fail
    cmpb $0x5a, %es:0xffff
    jne fail
    cmpb $0xa5, %fs:0
    jne fail

    /* Address override uses EDI; high bits cannot wrap the operand
     * into the 16-bit segment (nor overflow a 32-bit end offset). */
    movw $fault_addr32, 0x602
    movw $after_addr32, 0x604
    movl $0xffffffff, %edi
    movl $1, %ecx
fault_addr32:
    addr32 rep insw
after_addr32:
    cmpw $3, 0x600
    jne fail
    cmpl $0xffffffff, %edi
    jne fail
    cmpl $1, %ecx
    jne fail

    /* OUTSW honors a source segment override and faults before I/O. */
    movw $fault_outs, 0x602
    movw $after_outs, 0x604
    movl $0x5678ffff, %esi
    movw $2, %cx
fault_outs:
    .byte 0x26, 0xf3, 0x6f /* ES: REP OUTSW */
after_outs:
    cmpw $4, 0x600
    jne fail
    cmpl $0x5678ffff, %esi
    jne fail
    cmpw $2, %cx
    jne fail
    /* SS override must raise #SS, not #GP, before any port write. */
    movw $fault_ss, 0x602
    movw $after_ss, 0x604
    movl $0x5678ffff, %esi
    movw $2, %cx
fault_ss:
    .byte 0x36, 0xf3, 0x6f /* SS: REP OUTSW */
after_ss:
    cmpw $5, 0x600
    jne fail
    cmpl $0x5678ffff, %esi
    jne fail
    cmpw $2, %cx
    jne fail
    movb $0x10, %al
    jmp finish

ss_fault:
    cmpw $4, 0x600
    jne fail
    jmp recover
gp:
    cmpw $4, 0x600
    jae fail
recover:
    pushw %bp
    movw %sp, %bp
    pushw %ax
    movw 2(%bp), %ax
    cmpw 0x602, %ax
    jne fail
    cmpw $0xf000, 4(%bp)
    jne fail
    movw 0x604, %ax
    movw %ax, 2(%bp)
    incw 0x600
    popw %ax
    popw %bp
    iret
fail:
    movb $0x11, %al
finish:
    outb %al, $0xf4
    hlt
    jmp finish

    .org 0xfff0
    ljmp $0xf000, $start
    .org 0x10000
"""


ATAPI_ROM = r"""
    .code16
    .text
    .org 0
    .globl start
start:
    cli
    cld
    xorw %ax, %ax
    movw %ax, %ss
    movw $0x7000, %sp
    movw %ax, %ds
    movw $0xf000, 0x32
    movw $ss_fault, 0x30
    movw $0, 0x600

    /* A ROM bypasses BIOS PCI setup. Enable PIIX3 IDE I/O decoding. */
    movw $0xcf8, %dx
    movl $0x80000904, %eax
    outl %eax, %dx
    movw $0xcfc, %dx
    movw $1, %ax
    outw %ax, %dx
    movw $0xcf8, %dx
    movl $0x80000940, %eax
    outl %eax, %dx
    movw $0xcfe, %dx
    movw $0x8000, %ax
    outw %ax, %dx

    /* Secondary master, polled PIO, one 2048-byte READ(10). */
    movw $0x376, %dx
    movb $2, %al
    outb %al, %dx
    movw $0x176, %dx
    movb $0xa0, %al
    outb %al, %dx
    movw $0x171, %dx
    xorb %al, %al
    outb %al, %dx
    movw $0x174, %dx
    outb %al, %dx
    incw %dx
    movb $8, %al
    outb %al, %dx
    movw $0x177, %dx
    movb $0xa0, %al
    outb %al, %dx
    movb $8, %bh
    call wait_status
    movw $0x172, %dx
    inb %dx, %al
    andb $3, %al
    cmpb $1, %al
    jne fail

    /* Fault before the first packet word; controller must still accept
     * the complete CDB afterwards. SS source differs from ordinary DS. */
    movw $0x170, %dx
    movl $0xaaaaFFFF, %esi
    movl $0xbbbb0006, %ecx
fault_packet:
    .byte 0x36, 0xf3, 0x6f
after_fault:
    cmpw $1, 0x600
    jne fail
    cmpl $0xaaaaffff, %esi
    jne fail
    cmpl $0xbbbb0006, %ecx
    jne fail
    movw $0x0028, 0xfff4
    movw $0, 0xfff6
    movw $0, 0xfff8
    movw $0, 0xfffa
    movw $1, 0xfffc
    movw $0, 0xfffe
    movw $0xfff4, %si
    .byte 0x36, 0xf3, 0x6f
    cmpl $0xaaaa0000, %esi
    jne fail
    cmpl $0xbbbb0000, %ecx
    jne fail

    movb $8, %bh
    call wait_status
    movw $0x172, %dx
    inb %dx, %al
    andb $3, %al
    cmpb $2, %al
    jne fail
    movw $0x174, %dx
    inb %dx, %al
    testb %al, %al
    jne fail
    incw %dx
    inb %dx, %al
    cmpb $8, %al
    jne fail

    /* The 16-bit index wraps between complete words. Check every word
     * from the actual optical image, not just the final register values. */
    movw $0x2000, %ax
    movw %ax, %es
    movw $0x170, %dx
    movl $0x1234fc00, %edi
    movl $0xabcd0400, %ecx
    rep insw
    cmpl $0x12340400, %edi
    jne fail
    cmpl $0xabcd0000, %ecx
    jne fail
    xorb %bh, %bh
    call wait_status
    movw $0xfc00, %di
    movw $1024, %cx
    movw $0x1000, %ax
1:
    scasw
    jne fail
    incw %ax
    loop 1b
    movb $0x10, %al
    jmp finish

wait_status:
    movw $0x376, %dx
    movl $1000000, %ebp
2:
    inb %dx, %al
    testb $0x80, %al
    jnz 3f
    testb $0x21, %al
    jnz fail
    andb $8, %al
    cmpb %bh, %al
    je 4f
3:
    decl %ebp
    jnz 2b
    jmp fail
4:
    retw

ss_fault:
    pushw %bp
    movw %sp, %bp
    cmpw $fault_packet, 2(%bp)
    jne fail
    cmpw $0xf000, 4(%bp)
    jne fail
    movw $after_fault, 2(%bp)
    incw 0x600
    popw %bp
    iretw
fail:
    movb $0x11, %al
finish:
    outb %al, $0xf4
    hlt
    jmp finish
    .org 0xfff0
    ljmp $0xf000, $start
    .org 0x10000
"""

VM86_PREFIX = r"""
    .code16
    .text
    .org 0
    .globl start
start:
    cli
    cld
    /* Descriptor accessed/busy bits must be writable, not in the ROM. */
    movw %cs, %ax
    movw %ax, %ds
    xorw %ax, %ax
    movw %ax, %es
    movw $gdt, %si
    movw $0x5000, %di
    movw $32, %cx
    rep movsb
    lgdtl %cs:gdtr
    movl %cr0, %eax
    orl $1, %eax
    movl %eax, %cr0
    ljmpl $8, $(pm + 0xf0000)
    .code32
pm:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movl $0x9000, %esp

    /* Ring-zero TSS and all-clear I/O bitmap: the VM86 instructions
     * are permitted to access ATA, so only the segment fault can fire. */
    xorl %eax, %eax
    movl $0x1000, %edi
    movl $0x81b, %ecx
    rep stosl
    movl $0x9000, 0x1004
    movw $0x10, 0x1008
    movw $104, 0x1066
    movb $0xff, 0x3068
    movw $0x18, %ax
    ltr %ax

    movl $0x4000, %edi
    xorl %eax, %eax
    movl $64, %ecx
    rep stosl
    .macro gate vec, handler
    movl $(\handler + 0xf0000), %eax
    movw %ax, 0x4000 + 8 * \vec
    shrl $16, %eax
    movw %ax, 0x4000 + 8 * \vec + 6
    movw $8, 0x4000 + 8 * \vec + 2
    movw $0x8e00, 0x4000 + 8 * \vec + 4
    .endm
    gate 12, vm_ss
    gate 13, vm_gp
    lidt (idtr + 0xf0000)

    movl $(vm_blob + 0xf0000), %esi
    movl $0x7000, %edi
    movl $(vm_end - vm_blob), %ecx
    rep movsb
    pushl $0
    pushl $0
    pushl $0
    pushl $0
    pushl $0
    pushl $0x6000
    pushl $0x23002 /* VM, IOPL=3, IF=0; bitmap permits port I/O */
    pushl $0x700
    pushl $0
    iretl

vm_ss:
    pushl %eax
    movw $0x10, %ax
    movw %ax, %ds
    cmpl $(fault_packet - vm_blob), 8(%esp)
    jne pm_fail
    cmpw $0, 0x600
    jne pm_fail
    movl $(after_fault - vm_blob), 8(%esp)
    jmp vm_recover
vm_gp:
    pushl %eax
    movw $0x10, %ax
    movw %ax, %ds
    cmpl $(fault_data - vm_blob), 8(%esp)
    jne pm_fail
    cmpw $1, 0x600
    jne pm_fail
    movl $(after_data_fault - vm_blob), 8(%esp)
vm_recover:
    cmpl $0, 4(%esp)
    jne pm_fail
    cmpl $0x700, 12(%esp)
    jne pm_fail
    testl $0x20000, 16(%esp)
    jz pm_fail
    incw 0x600
    popl %eax
    addl $4, %esp
    iretl
pm_fail:
    movb $0x11, %al
    outb %al, $0xf4
    hlt
    jmp pm_fail

    .balign 8
gdt:
    .quad 0
    .quad 0x00cf9b000000ffff
    .quad 0x00cf93000000ffff
    .quad 0x0000890010002068
gdtr:
    .word 31
    .long 0x5000
idtr:
    .word 255
    .long 0x4000
    .code16
vm_blob:
    cld
    xorw %ax, %ax
    movw %ax, %ds
    movw $0, 0x600
"""

VM86_DATA_FAULT = r"""
    /* Fault before the first data word: INS must not consume a word
     * from the CD or modify the destination, count, or index. */
    movw $0x2000, %ax
    movw %ax, %es
    movb $0x5a, %es:0xffff
    movw $0x3000, %ax
    movw %ax, %fs
    movb $0xa5, %fs:0
    movw $0x170, %dx
    movl $0x1234ffff, %edi
    movl $0xabcd0002, %ecx
fault_data:
    rep insw
after_data_fault:
    cmpw $2, 0x600
    jne fail
    cmpl $0x1234ffff, %edi
    jne fail
    cmpl $0xabcd0002, %ecx
    jne fail
    cmpb $0x5a, %es:0xffff
    jne fail
    cmpb $0xa5, %fs:0
    jne fail
"""

VM86_SUFFIX = r"""
fail:
    movb $0x11, %al
finish:
    outb %al, $0xf4
    hlt
    jmp finish
vm_end:
    .org 0xfff0
    ljmp $0xf000, $start
    .org 0x10000
"""


def vm86_atapi_rom():
    # Reuse the same ATA command, packet, polling and data checks as
    # real mode, but enter VM86 through a TSS with an allowed I/O bitmap.
    body = ATAPI_ROM[ATAPI_ROM.index("    /* A ROM bypasses"):
                     ATAPI_ROM.index("\nss_fault:")]
    data = body.index("    /* The 16-bit index wraps")
    return VM86_PREFIX + body[:data] + VM86_DATA_FAULT + body[data:] + VM86_SUFFIX


def breakpoint_atapi_rom():
    """An I/O breakpoint must trap after the first successful REP iteration."""
    rom = ATAPI_ROM.replace(
        "    movw $0, 0x600",
        """    movw $0, 0x600
    movw $0, 0x608
    movw $io_debug, 0x4
    movw $0xf000, 0x6
    movl %cr4, %eax
    orl $8, %eax
    movl %eax, %cr4
    movl $0x170, %eax
    movl %eax, %dr0""", 1)
    rom = rom.replace(
        """    movw $0xfff4, %si
    .byte 0x36, 0xf3, 0x6f
    cmpl""",
        """    movw $0xfff4, %si
    movw $1, 0x606
    movl $0x60401, %eax
    movl %eax, %dr7
packet_debug_site:
    .byte 0x36, 0xf3, 0x6f
    cmpw $1, 0x608
    jne fail
    cmpl""", 1)
    rom = rom.replace(
        """    movl $0xabcd0400, %ecx
    rep insw
    cmpl""",
        """    movl $0xabcd0400, %ecx
    movw $2, 0x606
    movl $0x60401, %eax
    movl %eax, %dr7
data_debug_site:
    rep insw
    cmpw $2, 0x608
    jne fail
    cmpl""", 1)
    rom = rom.replace(
        """    movb $0x10, %al
    jmp finish

wait_status:""",
        """    /* The last iteration has no remaining count: next IP, not REP. */
    movl $0x80, %eax
    movl %eax, %dr0
    movw $0x80, %dx
    movl $0x12340000, %edi
    movl $0xabcd0001, %ecx
    movw $3, 0x606
    movl $0x60401, %eax
    movl %eax, %dr7
    rep insw
last_debug_next:
    cmpw $3, 0x608
    jne fail
    cmpl $0xabcd0000, %ecx
    jne fail
    cmpl $0x12340002, %edi
    jne fail
    movb $0x10, %al
    jmp finish

wait_status:""", 1)
    handler = r"""
io_debug:
    pushw %bp
    movw %sp, %bp
    pushl %eax
    movl %dr6, %eax
    testl $1, %eax
    jz fail
    movl $0xffff0ff0, %eax
    movl %eax, %dr6
    movl $0x400, %eax
    movl %eax, %dr7
    cmpw $0xf000, 4(%bp)
    jne fail
    cmpw $1, 0x606
    jne check_data_debug
    cmpw $packet_debug_site, 2(%bp)
    jne fail
    cmpl $0xaaaafff6, %esi
    jne fail
    cmpl $0xbbbb0005, %ecx
    jne fail
    jmp debug_resume
check_data_debug:
    cmpw $2, 0x606
    jne check_last_debug
    cmpw $data_debug_site, 2(%bp)
    jne fail
    cmpl $0x1234fc02, %edi
    jne fail
    cmpl $0xabcd03ff, %ecx
    jne fail
    jmp debug_resume
check_last_debug:
    cmpw $3, 0x606
    jne fail
    cmpw $last_debug_next, 2(%bp)
    jne fail
    cmpl $0xabcd0000, %ecx
    jne fail
    cmpl $0x12340002, %edi
    jne fail
debug_resume:
    incw 0x608
    popl %eax
    popw %bp
    iretw
"""
    assert "packet_debug_site:" in rom and "data_debug_site:" in rom
    assert "last_debug_next:" in rom
    return rom.replace("\nss_fault:", handler + "\nss_fault:", 1)


PROTECTED_CDDA_ROM = r"""
    .code16
    .text
    .org 0
    .globl start
start:
    cli
    cld
    movw %cs, %ax
    movw %ax, %ds
    xorw %ax, %ax
    movw %ax, %es
    movw $gdt, %si
    movw $0x5000, %di
    movw $48, %cx
    rep movsb
    lgdtl %cs:gdtr
    movl %cr0, %eax
    orl $1, %eax
    movl %eax, %cr0
    ljmpl $8, $(pm + 0xf0000)
    .code32
pm:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movl $0x9000, %esp
    xorl %eax, %eax
    movl $0x4000, %edi
    movl $64, %ecx
    rep stosl
    movl $(gp + 0xf0000), %eax
    movw %ax, 0x4000 + 8*13
    shrl $16, %eax
    movw %ax, 0x4000 + 8*13 + 6
    movw $8, 0x4000 + 8*13 + 2
    movw $0x8e00, 0x4000 + 8*13 + 4
    lidt (idtr + 0xf0000)
    movl $0, 0x600

    /* PCI configuration, secondary IDE master, polled PIO. */
    movw $0xcf8, %dx
    movl $0x80000904, %eax
    outl %eax, %dx
    movw $0xcfc, %dx
    movw $1, %ax
    outw %ax, %dx
    movw $0xcf8, %dx
    movl $0x80000940, %eax
    outl %eax, %dx
    movw $0xcfe, %dx
    movw $0x8000, %ax
    outw %ax, %dx
    movw $0x376, %dx
    movb $2, %al
    outb %al, %dx
    movw $0x176, %dx
    movb $0xa0, %al
    outb %al, %dx
    movw $0x171, %dx
    xorb %al, %al
    outb %al, %dx
    movw $0x174, %dx
    movb $16, %al
    outb %al, %dx
    incw %dx
    xorb %al, %al
    outb %al, %dx
    movw $0x177, %dx
    movb $0xa0, %al
    outb %al, %dx
    movb $8, %bh
    call wait_status
    movw $0x172, %dx
    inb %dx, %al
    andb $3, %al
    cmpb $1, %al
    jne fail

    /* READ SUB-CHANNEL, SUBQ=1, format=1, allocation length=16.
     * OUTSW must fault at the end of the cached FS segment before the
     * packet word is sent, then accept the full CDB. */
    movl $0x01400042, 0x2fff4
    movl $0, 0x2fff8
    movl $0x10, 0x2fffc
    movw $0x18, %ax
    movw %ax, %fs
    movw $0x170, %dx
    movl $0xffff, %esi
    movl $6, %ecx
    movl $(bad_packet + 0xf0000), 0x604
    movl $(after_packet + 0xf0000), 0x608
bad_packet:
    fs rep outsw
after_packet:
    cmpl $1, 0x600
    jne fail
    cmpl $0xffff, %esi
    jne fail
    cmpl $6, %ecx
    jne fail
    movl $0xfff4, %esi
    fs rep outsw
    cmpl $0, %ecx
    jne fail
    cmpl $0x10000, %esi
    jne fail
    movb $8, %bh
    call wait_status
    movw $0x172, %dx
    inb %dx, %al
    andb $3, %al
    cmpb $2, %al
    jne fail
    movw $0x174, %dx
    inb %dx, %al
    cmpb $16, %al
    jne fail
    incw %dx
    inb %dx, %al
    testb %al, %al
    jne fail

    .macro expect_ins selector, off, site, resume, count
    movw $\selector, %ax
    movw %ax, %es
    movl $\off, %edi
    movl $8, %ecx
    movl $(\site + 0xf0000), 0x604
    movl $(\resume + 0xf0000), 0x608
\site:
    rep insw
\resume:
    cmpl $\count, 0x600
    jne fail
    cmpl $\off, %edi
    jne fail
    cmpl $8, %ecx
    jne fail
    .endm
    movw $0x170, %dx
    /* Read-only, expand-up overrun, and expand-down lower bound. */
    expect_ins 0x20, 0x1000, bad_ro, after_ro, 2
    expect_ins 0x18, 0xffff, bad_upper, after_upper, 3
    expect_ins 0x28, 0xffe0, bad_lower, after_lower, 4

    /* A valid 16-bit expand-down data segment accepts exactly the remaining
     * response, including its final byte at FFFFh. */
    movl $0xfff0, %edi
    rep insw
    cmpl $0, %ecx
    jne fail
    cmpl $0x10000, %edi
    jne fail
    cmpl $0x0c000000, 0x2fff0
    jne fail
    cmpl $0x01011401, 0x2fff4
    jne fail
    cmpl $0, 0x2fff8
    jne fail
    cmpl $0, 0x2fffc
    jne fail
    xorb %bh, %bh
    call wait_status
    movb $0x10, %al
    jmp finish

wait_status:
    movw $0x376, %dx
    movl $1000000, %ebp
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
    decl %ebp
    jnz 1b
    jmp fail
3:
    ret

gp:
    pushl %eax
    cmpl $0, 4(%esp)
    jne fail
    movl 8(%esp), %eax
    cmpl 0x604, %eax
    jne fail
    movl 0x608, %eax
    movl %eax, 8(%esp)
    incl 0x600
    popl %eax
    addl $4, %esp
    iretl
fail:
    movb $0x11, %al
finish:
    outb %al, $0xf4
    hlt
    jmp finish

    .balign 8
gdt:
    .quad 0
    .quad 0x00cf9b000000ffff
    .quad 0x00cf93000000ffff
    .quad 0x004093020000ffff
    .quad 0x004091020000ffff
    .quad 0x000097020000ffe0
gdtr:
    .word 47
    .long 0x5000
idtr:
    .word 255
    .long 0x4000
    .code16
    .org 0xfff0
    ljmp $0xf000, $start
    .org 0x10000
"""


def check_fault_helper(work):
    root = Path(__file__).resolve().parents[2]
    helper = (root / 'target/i386/tcg/excp_helper.c').read_text()
    start = helper.index('G_NORETURN void helper_raise_real_segment_limit(')
    body = helper[start:helper.index('\n}', start) + 2]
    stub = r"""
#include <assert.h>
#define G_NORETURN
#define GETPC() 42
#define EXCP0D_GPF 13
#define EXCP0C_STACK 12
enum { R_ES, R_CS, R_SS, R_DS, R_FS, R_GS };
typedef struct { int exception; } CPUX86State;
static void raise_exception_err_ra(CPUX86State *env, int n, int err, int ra)
{ assert(err == 0 && ra == 42); env->exception = n; }
"""
    checks = r"""
int main(void)
{
    for (int seg=R_ES; seg<=R_GS; seg++) {
        CPUX86State env = {0};
        helper_raise_real_segment_limit(&env, seg);
        assert(env.exception == (seg == R_SS ? EXCP0C_STACK : EXCP0D_GPF));
    }
}
"""
    c, exe = work / 'limits.c', work / 'limits'
    c.write_text(stub + body + checks)
    subprocess.run(['cc', '-Wall', '-Wextra', '-Werror', str(c), '-o',
                    str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    translate = (root / 'target/i386/tcg/translate-generic.c.inc').read_text()
    assert 'gen_helper_raise_real_segment_limit(tcg_env, tcg_constant_i32(seg))' in translate
    start = translate.index('static void gen_check_real_memory_limit(')
    end = translate.index('\nstatic void gen_movs(', start)
    policy = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
typedef uint64_t TCGv;
typedef uint64_t *TCGv_i64;
typedef unsigned MemOp;
typedef int TCGLabel;
typedef struct { unsigned limit; } SegmentCache;
typedef struct { SegmentCache segs[6]; } CPUX86State;
typedef struct { int pe, vm86; unsigned aflag; } DisasContext;
enum { R_ES, R_CS, R_SS, R_DS, R_FS, R_GS };
#define PE(s) ((s)->pe)
#define VM86(s) ((s)->vm86)
#define TCG_COND_LEU 1
static CPUX86State env, *tcg_env = &env;
static TCGv cpu_regs[8];
static uint64_t temps[2];
static int nt, skipped, fault;
static TCGLabel label;
static TCGv gen_ext_tl(void *unused, TCGv v, MemOp aflag, bool sign)
{
    assert(!unused && !sign);
    return v & (aflag == 1 ? 0xffffu : 0xffffffffu);
}
static TCGv_i64 tcg_temp_new_i64(void) { return &temps[nt++]; }
static TCGLabel *gen_new_label(void) { return &label; }
static void tcg_gen_extu_tl_i64(TCGv_i64 dst, TCGv src) { *dst = src; }
static void tcg_gen_addi_i64(TCGv_i64 dst, TCGv_i64 src, unsigned v)
{ *dst = *src + v; }
static void tcg_gen_ld32u_i64(TCGv_i64 dst, CPUX86State *p, size_t off)
{ *dst = *(unsigned *)((char *)p + off); }
static void tcg_gen_brcond_i64(int cond, TCGv_i64 a, TCGv_i64 b,
                              TCGLabel *l)
{ assert(cond == TCG_COND_LEU && l == &label); skipped = *a <= *b; }
static int tcg_constant_i32(int value) { return value; }
static void gen_helper_raise_real_segment_limit(CPUX86State *p, int seg)
{ assert(p == &env); if (!skipped) fault = seg + 1; }
static void gen_set_label(TCGLabel *l) { assert(l == &label); }
"""
    checks = r"""
int main(void)
{
    const uint64_t offsets[] = {0, 0xfffc, 0xfffd, 0xfffe, 0xffff,
                                0x10000, 0xffffffff};
    const uint32_t limits[] = {0, 0x7fff, 0xffff, 0x10000, 0xffffffff};
    unsigned checks = 0;
    for (unsigned mode = 0; mode < 3; mode++)
    for (unsigned aflag = 1; aflag <= 2; aflag++)
    for (unsigned ot = 0; ot < 3; ot++)
    for (unsigned seg = 0; seg < 6; seg++)
    for (unsigned i = 0; i < sizeof(offsets)/sizeof(offsets[0]); i++)
    for (unsigned j = 0; j < sizeof(limits)/sizeof(limits[0]); j++) {
        DisasContext ctx = {mode != 0, mode == 2, aflag};
        env.segs[seg].limit = limits[j];
        cpu_regs[0] = offsets[i];
        nt = skipped = fault = 0;
        gen_check_real_string_limit(&ctx, ot, 0, seg);
        uint64_t offset = offsets[i] & (aflag == 1 ? 0xffffu : 0xffffffffu);
        bool bad = mode != 1 && offset + (1u << ot) - 1 > limits[j];
        assert(fault == (bad ? (int)seg + 1 : 0));
        checks++;
    }
    printf("%u real/protected/VM86 cached string limits passed\n", checks);
    checks = 0;
    for (unsigned mode = 0; mode < 3; mode++)
    for (unsigned aflag = 1; aflag <= 2; aflag++)
    for (unsigned size = 4; size <= 6; size += 2)
    for (unsigned seg = 0; seg < 6; seg++)
    for (unsigned i = 0; i < sizeof(offsets)/sizeof(offsets[0]); i++)
    for (unsigned j = 0; j < sizeof(limits)/sizeof(limits[0]); j++) {
        DisasContext ctx = {mode != 0, mode == 2, aflag};
        env.segs[seg].limit = limits[j];
        nt = skipped = fault = 0;
        gen_check_real_memory_limit(&ctx, offsets[i], size, seg);
        uint64_t offset = offsets[i] & (aflag == 1 ? 0xffffu : 0xffffffffu);
        bool bad = mode != 1 && offset + size - 1 > limits[j];
        assert(fault == (bad ? (int)seg + 1 : 0));
        checks++;
    }
    printf("%u real/protected/VM86 far-pointer spans passed\n", checks);
    return 0;
}
"""
    c, exe = work / 'policy.c', work / 'policy'
    c.write_text(policy + translate[start:end] + checks)
    subprocess.run(['cc', '-Wall', '-Wextra', '-Werror', str(c), '-o',
                    str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    print('Real-mode I/O fault vector: six segment cases passed')


def check_io_breakpoint(work):
    root = Path(__file__).resolve().parents[2]
    path = root / 'target/i386/tcg'
    helper = (path / 'system/bpt_helper.c').read_text()
    a = helper.index('static inline bool hw_local_breakpoint_enabled')
    b = helper.index('static int hw_breakpoint_insert', a)
    c = helper.index('void helper_bpt_io(')
    helper = helper[a:b] + helper[c:helper.index('\n}', c) + 2]
    stub = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
typedef uint64_t target_ulong;
typedef struct {
    target_ulong dr[8], eip, eflags;
    unsigned exception;
} CPUX86State;
#define DR7_MAX_BP 4
#define DR7_TYPE_SHIFT 16
#define DR7_LEN_SHIFT 18
#define DR7_TYPE_IO_RW 2
#define EXCP01_DB 1
#define RF_MASK (1u << 16)
static void raise_exception(CPUX86State *p, int n) { p->exception = n; }
"""
    ir = r"""
typedef uint64_t *TCGv;
typedef uint32_t *TCGv_i32;
typedef unsigned MemOp;
typedef struct { unsigned flags; } DisasContext;
#define HF_IOBPT_MASK 1
#define TCG_COND_NE 1
enum { R_EDX };
static CPUX86State env, *tcg_env = &env;
static uint64_t regs[1], temps[32];
static uint32_t temps32[32];
static TCGv cpu_regs[] = { &regs[R_EDX] };
static unsigned n, n32, calls;
static TCGv tcg_temp_new(void) { assert(n < 32); return &temps[n++]; }
static TCGv_i32 tcg_temp_new_i32(void) { assert(n32 < 32); return &temps32[n32++]; }
static TCGv tcg_constant_tl(uint64_t v) { TCGv t = tcg_temp_new(); *t = v; return t; }
static TCGv_i32 tcg_constant_i32(uint32_t v) { TCGv_i32 t = tcg_temp_new_i32(); *t = v; return t; }
static TCGv eip_cur_tl(DisasContext *s) { (void)s; return tcg_constant_tl(0x1234); }
static TCGv eip_next_tl(DisasContext *s) { (void)s; return tcg_constant_tl(0x1236); }
static void tcg_gen_trunc_tl_i32(TCGv_i32 d, TCGv v) { *d = *v; }
static void tcg_gen_andi_i32(TCGv_i32 d, TCGv_i32 v, uint32_t mask) { *d = *v & mask; }
static void tcg_gen_andi_tl(TCGv d, TCGv v, uint64_t mask) { *d = *v & mask; }
static void tcg_gen_setcondi_tl(int cond, TCGv d, TCGv v, uint64_t imm)
{ assert(cond == TCG_COND_NE); *d = *v != imm; }
static void tcg_gen_movcond_tl(int cond, TCGv d, TCGv a, TCGv b, TCGv yes, TCGv no)
{ assert(cond == TCG_COND_NE); *d = *a != *b ? *yes : *no; }
static void gen_helper_bpt_io(CPUX86State *p, TCGv_i32 port, TCGv_i32 size,
                              TCGv next, TCGv_i32 restart)
{
    calls++;
    helper_bpt_io(p, *port, *size, *next, *restart);
}
"""
    checks = r"""
int main(void)
{
    const uint64_t masks[] = {0xffff, 0xffffffff, UINT64_MAX};
    const uint64_t counts[] = {0, 1, 0x10000, 0x10001, 0x100000000,
                               0x100000001, UINT64_MAX};
    unsigned checks = 0;
    for (unsigned i = 0; i < 3; i++)
    for (unsigned j = 0; j < sizeof(counts)/sizeof(counts[0]); j++)
    for (unsigned ot = 0; ot < 3; ot++)
    for (unsigned flags = 0; flags < 2; flags++)
    for (unsigned hit = 0; hit < 2; hit++)
    for (unsigned rf = 0; rf < 2; rf++) {
        DisasContext ctx = {flags};
        n = n32 = calls = 0;
        env = (CPUX86State){ .dr = {hit ? 0x170 : 0x180, 0, 0, 0, 0, 0,
                                   0xffff0ff0, 0x60401},
                             .eflags = rf ? RF_MASK : 0, .eip = 0x5678 };
        regs[R_EDX] = 0xaaaa0170;
        TCGv count = tcg_constant_tl(counts[j]);
        gen_rep_bpt_io(&ctx, ot, count, masks[i]);
        assert(calls == flags);
        bool trapped = flags && hit;
        bool partial = (masks[i] & counts[j]) != 0;
        assert(env.exception == (trapped ? EXCP01_DB : 0));
        assert(env.eip == (trapped ? (partial ? 0x1234 : 0x1236) : 0x5678));
        assert(!!(env.eflags & RF_MASK) == (trapped ? partial : !!rf));
        assert(!!(env.dr[6] & 1) == trapped);
        checks++;
    }
    n = n32 = 0;
    DisasContext ctx = {HF_IOBPT_MASK};
    env = (CPUX86State){ .dr = {0x170, 0, 0, 0, 0, 0, 0, 0x60401},
                         .eflags = RF_MASK };
    gen_bpt_io(&ctx, tcg_constant_i32(0x170), 1);
    assert(env.eip == 0x1236 && !(env.eflags & RF_MASK));
    checks++;
    printf("%u I/O breakpoint resume and RF cases passed\n", checks);
    return 0;
}
"""
    program = work / 'bpt-check.c'
    exe = work / 'bpt-check'
    program.write_text(stub + helper + ir +
                       (path / 'translate-io-breakpoint.c.inc').read_text() +
                       checks)
    subprocess.run(['cc', '-Wall', '-Wextra', '-Werror', str(program),
                    '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

    for name in ('translate-generic.c.inc', 'translate-original-x86.c.inc'):
        source = (path / name).read_text()
        rep = source[source.index('static void do_gen_rep('):
                     source.index('static void do_gen_string(')]
        assert rep.count('gen_rep_bpt_io(s, ot, cx_next, cx_mask);') == 2
        for part in rep.split('gen_rep_bpt_io(s, ot, cx_next, cx_mask);')[:-1]:
            assert part.rindex('tcg_gen_mov_tl(cpu_regs[R_ECX], cx_next);') > part.rindex('fn(s, ot, dshift);')


def check_protected_cd_io(work):
    root = Path(__file__).resolve().parents[2]
    helper = (root / 'target/i386/tcg/excp_helper.c').read_text()
    start = helper.index('void helper_check_protected_io_segment(')
    helper = helper[start:helper.index('\n}', start) + 2]
    translator = (root / 'target/i386/tcg/translate-generic.c.inc').read_text()
    start = translator.index('static void gen_check_protected_io_limit(')
    body = translator[start:translator.index('\n}', start) + 2]
    assert 'PE(s) && !VM86(s) && !CODE64(s)' in body
    assert 'gen_helper_check_protected_io_segment' in body
    # Exercise the exact fast-path mask expression as well as the helper.
    start = body.index('uint32_t expected =')
    masks = body[start:body.index(';', body.index('uint32_t mask =', start)) + 1]
    stub = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
typedef uint64_t target_ulong;
#define DESC_B_MASK (1u << 22)
#define DESC_P_MASK (1u << 15)
#define DESC_S_MASK (1u << 12)
#define DESC_CS_MASK (1u << 11)
#define DESC_E_MASK (1u << 10)
#define DESC_R_MASK (1u << 9)
#define DESC_W_MASK (1u << 9)
#define EXCP0D_GPF 13
#define EXCP0C_STACK 12
#define GETPC() 42
enum { R_ES, R_CS, R_SS, R_DS, R_FS, R_GS };
typedef struct { unsigned flags, limit; } SegmentCache;
typedef struct { SegmentCache segs[6]; int fault; } CPUX86State;
static void raise_exception_err_ra(CPUX86State *env, int type, int err, int pc)
{ assert(!err && pc == 42); env->fault = type; }
static bool fast_accept(unsigned flags, uint32_t limit, uint32_t offset,
                        unsigned size, bool write)
{
"""
    fast = "\n" + masks + r"""
    return (flags & mask) == expected && (uint64_t)offset + size - 1 <= limit;
}
"""
    checks = r"""
int main(void)
{
    const unsigned bits[] = {DESC_P_MASK, DESC_S_MASK, DESC_CS_MASK,
                             DESC_E_MASK, DESC_W_MASK, DESC_B_MASK};
    const uint32_t limits[] = {0, 0xffe0, 0xffff, UINT32_MAX};
    const uint32_t offsets[] = {0, 1, 0xffe0, 0xffe1, 0xfffe, 0xffff,
                                0x10000, UINT32_MAX};
    unsigned checks = 0;
    for (unsigned i = 0; i < 64; i++)
    for (unsigned write = 0; write < 2; write++)
    for (unsigned l = 0; l < 4; l++)
    for (unsigned o = 0; o < 8; o++)
    for (unsigned size = 1; size <= 4; size *= 2)
    for (int seg = R_ES; seg <= R_GS; seg++) {
        unsigned flags = 0;
        for (unsigned b = 0; b < 6; b++)
            if (i & (1u << b))
                flags |= bits[b];
        CPUX86State env = {0};
        env.segs[seg] = (SegmentCache){flags, limits[l]};
        helper_check_protected_io_segment(&env, offsets[o], size, seg, write);
        bool code = i & 4, down = !code && (i & 8);
        bool rights = (i & 3) == 3 &&
                      (write ? !code && (i & 16) : !code || (i & 16));
        uint64_t end = (uint64_t)offsets[o] + size - 1;
        bool bounds = down ? offsets[o] > limits[l] &&
                       end <= (i & 32 ? UINT32_MAX : UINT16_MAX) :
                       end <= limits[l];
        bool expected = rights && bounds;
        assert(env.fault == (expected ? 0 :
                             seg == R_SS ? EXCP0C_STACK : EXCP0D_GPF));
        assert(!fast_accept(flags, limits[l], offsets[o], size, write) ||
               expected);
        checks++;
    }
    printf("%u protected-mode string-I/O access-rights and limit cases passed\n",
           checks);
    return 0;
}
"""
    program, exe = work / 'protected.c', work / 'protected'
    program.write_text(stub + fast + helper + checks)
    subprocess.run(['cc', '-Wall', '-Wextra', '-Werror', '-fsanitize=undefined',
                    str(program), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--qemu', type=Path, required=True)
    parser.add_argument('--assemble-only', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='qemu-real-io-') as tmp:
        work = Path(tmp)
        check_fault_helper(work)
        check_io_breakpoint(work)
        check_protected_cd_io(work)
        asm, obj, rom = (work / name for name in ('test.S', 'test.o', 'test.bin'))
        asm.write_text(ROM)
        subprocess.run(['as', '--32', str(asm), '-o', str(obj)], check=True)
        subprocess.run(['ld', '-m', 'elf_i386', '-Ttext', '0',
                        '--oformat', 'binary', '-e', 'start',
                        str(obj), '-o', str(rom)], check=True)
        assert rom.stat().st_size == 65536
        atapi_asm, atapi_obj, atapi_rom = (work / name for name in
                                           ('atapi.S', 'atapi.o', 'atapi.bin'))
        atapi_asm.write_text(ATAPI_ROM)
        subprocess.run(['as', '--32', str(atapi_asm), '-o', str(atapi_obj)], check=True)
        subprocess.run(['ld', '-m', 'elf_i386', '-Ttext', '0',
                        '--oformat', 'binary', '-e', 'start',
                        str(atapi_obj), '-o', str(atapi_rom)], check=True)
        assert atapi_rom.stat().st_size == 65536
        vm_asm, vm_obj, vm_rom = (work / name for name in
                                  ('vm86.S', 'vm86.o', 'vm86.bin'))
        vm_asm.write_text(vm86_atapi_rom())
        subprocess.run(['as', '--32', str(vm_asm), '-o', str(vm_obj)], check=True)
        subprocess.run(['ld', '-m', 'elf_i386', '-Ttext', '0',
                        '--oformat', 'binary', '-e', 'start',
                        str(vm_obj), '-o', str(vm_rom)], check=True)
        assert vm_rom.stat().st_size == 65536
        bp_asm, bp_obj, bp_rom = (work / name for name in
                                  ('bpt.S', 'bpt.o', 'bpt.bin'))
        bp_asm.write_text(breakpoint_atapi_rom())
        subprocess.run(['as', '--32', str(bp_asm), '-o', str(bp_obj)], check=True)
        subprocess.run(['ld', '-m', 'elf_i386', '-Ttext', '0',
                        '--oformat', 'binary', '-e', 'start',
                        str(bp_obj), '-o', str(bp_rom)], check=True)
        assert bp_rom.stat().st_size == 65536
        cd_asm, cd_obj, cd_rom = (work / name for name in
                                  ('cdda.S', 'cdda.o', 'cdda.bin'))
        cd_asm.write_text(PROTECTED_CDDA_ROM)
        subprocess.run(['as', '--32', str(cd_asm), '-o', str(cd_obj)], check=True)
        subprocess.run(['ld', '-m', 'elf_i386', '-Ttext', '0',
                        '--oformat', 'binary', '-e', 'start',
                        str(cd_obj), '-o', str(cd_rom)], check=True)
        assert cd_rom.stat().st_size == 65536
        if args.assemble_only:
            print('Real-mode, VM86, breakpoint and protected CD-DA ROMs assembled')
            return
        for cpu, extra in (('486', []), ('pentium_mmx', []),
                           ('pentium_mmx', ['-icount', 'shift=0,sleep=off']),
                           ('max', []),
                           ('max', ['-icount', 'shift=0,sleep=off']),
                           ('max,vme=off', [])):
            result = subprocess.run([
                str(args.qemu.resolve()), '-machine', 'pc', '-cpu', cpu,
                '-accel', 'tcg,thread=single', '-nodefaults',
                '-display', 'none', '-monitor', 'none', '-serial', 'none',
                '-no-reboot', '-bios', str(rom),
                '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x4', *extra
            ], timeout=15, capture_output=True, text=True)
            if result.returncode != 33:
                raise RuntimeError(f'{cpu} {extra}: exit={result.returncode}\n'
                                   f'{result.stderr}')
            print(f'{cpu} {extra}: real-mode string I/O passed')
        # Read a deterministic raw optical sector; no guest image writes.
        cd = work / 'test.iso'
        cd.write_bytes(struct.pack('<1024H', *range(0x1000, 0x1400)) + bytes(31*2048))
        for cpu, extra in (('486', []), ('max', []),
                           ('max', ['-icount', 'shift=0,sleep=off'])):
            result = subprocess.run([
                str(args.qemu.resolve()), '-machine', 'pc', '-cpu', cpu,
                '-accel', 'tcg,thread=single', '-nodefaults',
                '-display', 'none', '-monitor', 'none', '-serial', 'none',
                '-no-reboot', '-bios', str(atapi_rom),
                '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x4',
                '-drive', f'file={cd},if=none,id=optical,media=cdrom,format=raw,readonly=on',
                '-device', 'ide-cd,drive=optical,bus=ide.1,unit=0', *extra,
            ], timeout=15, capture_output=True, text=True)
            if result.returncode != 33:
                raise RuntimeError(f'{cpu} {extra}: ATAPI exit={result.returncode}\n'
                                   f'{result.stderr}')
            print(f'{cpu} {extra}: real-mode ATAPI packet and sector data passed')

        for cpu, extra in (('486', []), ('max', []),
                           ('max', ['-icount', 'shift=0,sleep=off'])):
            result = subprocess.run([
                str(args.qemu.resolve()), '-machine', 'pc', '-cpu', cpu,
                '-accel', 'tcg,thread=single', '-nodefaults',
                '-display', 'none', '-monitor', 'none', '-serial', 'none',
                '-no-reboot', '-bios', str(vm_rom),
                '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x4',
                '-drive', f'file={cd},if=none,id=optical,media=cdrom,format=raw,readonly=on',
                '-device', 'ide-cd,drive=optical,bus=ide.1,unit=0', *extra,
            ], timeout=15, capture_output=True, text=True)
            if result.returncode != 33:
                raise RuntimeError(f'{cpu} {extra}: VM86 ATAPI exit={result.returncode}\n'
                                   f'{result.stderr}')
            print(f'{cpu} {extra}: VM86 ATAPI packet and data faults preserved stream')

        for cpu, extra in (('pentium_mmx', []), ('max', []),
                           ('max', ['-icount', 'shift=0,sleep=off'])):
            result = subprocess.run([
                str(args.qemu.resolve()), '-machine', 'pc', '-cpu', cpu,
                '-accel', 'tcg,thread=single', '-nodefaults',
                '-display', 'none', '-monitor', 'none', '-serial', 'none',
                '-no-reboot', '-bios', str(bp_rom),
                '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x4',
                '-drive', f'file={cd},if=none,id=optical,media=cdrom,format=raw,readonly=on',
                '-device', 'ide-cd,drive=optical,bus=ide.1,unit=0', *extra,
            ], timeout=15, capture_output=True, text=True)
            if result.returncode != 33:
                raise RuntimeError(f'{cpu} {extra}: I/O breakpoint ATAPI exit={result.returncode}\n'
                                   f'{result.stderr}')
            print(f'{cpu} {extra}: ATAPI REP I/O breakpoints preserved stream')

        for cpu, extra in (('486', []), ('max', []),
                           ('max', ['-icount', 'shift=0,sleep=off'])):
            result = subprocess.run([
                str(args.qemu.resolve()), '-machine', 'pc', '-cpu', cpu,
                '-accel', 'tcg,thread=single', '-nodefaults',
                '-display', 'none', '-monitor', 'none', '-serial', 'none',
                '-no-reboot', '-bios', str(cd_rom),
                '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x4',
                '-drive', f'file={cd},if=none,id=optical,media=cdrom,format=raw,readonly=on',
                '-device', 'ide-cd,drive=optical,bus=ide.1,unit=0', *extra,
            ], timeout=15, capture_output=True, text=True)
            if result.returncode != 33:
                raise RuntimeError(f'{cpu} {extra}: protected CD-DA exit={result.returncode}\n'
                                   f'{result.stderr}')
            print(f'{cpu} {extra}: protected CD-DA subchannel transfer passed')


if __name__ == '__main__':
    main()
