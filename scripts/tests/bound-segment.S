/* SPDX-License-Identifier: GPL-2.0-or-later */
.code16
.text
.globl _start
_start:
    cli
    cld
    xorw %ax,%ax
    movw %ax,%ds
    movw %ax,%ss
    movw $0x7000,%sp
    movw $br,0x14
    movw $0xf000,0x16
    movw $ss,0x30
    movw $0xf000,0x32
    movw $gp,0x34
    movw $0xf000,0x36
    movw $0x1000,%ax
    movw %ax,%ds
    xorw %cx,%cx
    movw $-2,0xfffc
    movw $1,0xfffe
    movw $-1,%ax
    boundw %ax,0xfffc
    testw %cx,%cx
    jnz fail
    /* Bounds failure at an entirely valid address. */
    movw $2,%ax
    movb $5,%bl
    movw $range_fault,%si
    movw $after_range,%di
range_fault:
    boundw %ax,0xfffc
after_range:
    /* Lower word fits, but the upper word does not. */
    movb $13,%bl
    movw $ds_fault,%si
    movw $after_ds,%di
ds_fault:
    boundw %ax,0xfffd
after_ds:
    /* Explicit SS override. */
    movb $12,%bl
    movw $ss_fault,%si
    movw $after_ss,%di
ss_fault:
    boundw %ax,%ss:0xfffd
after_ss:
    /* BP selects SS even without a prefix. */
    movw $0xfffd,%bp
    movw $bp_fault,%si
    movw $after_bp,%di
bp_fault:
    boundw %ax,0(%bp)
after_bp:
    /* Explicit DS overrides BP's default SS. */
    movb $13,%bl
    movw $override_fault,%si
    movw $after_override,%di
override_fault:
    boundw %ax,%ds:0(%bp)
after_override:
    /* 32-bit operand requires eight bytes, not four. */
    movl $-2,0xfff8
    movl $1,0xfffc
    movl $-1,%eax
    boundl %eax,0xfff8
    movw $wide_fault,%si
    movw $after_wide,%di
wide_fault:
    boundl %eax,0xfff9
after_wide:
    /* 32-bit address size: offset outside cached 64 KiB segment. */
    movl $0x10000,%edx
    movw $addr_fault,%si
    movw $after_addr,%di
addr_fault:
    boundw %ax,(%edx)
after_addr:
    cmpw $7,%cx
    jne fail
    cmpw $0x7000,%sp
    jne fail
    movb $0x10,%al
    jmp exit
br:
    movb $5,%bh
    jmp fault
ss:
    movb $12,%bh
    jmp fault
gp:
    movb $13,%bh
fault:
    cmpb %bl,%bh
    jne fail
    pushw %bp
    movw %sp,%bp
    cmpw $0x6ff8,%bp
    jne fail
    cmpw %si,2(%bp)
    jne fail
    cmpw $0xf000,4(%bp)
    jne fail
    movw %di,2(%bp)
    incw %cx
    popw %bp
    iret
fail:
    movb $0x11,%al
exit:
    outb %al,$0xf4
1:  hlt
    jmp 1b
