/* SPDX-License-Identifier: GPL-2.0-or-later */
.code16
.text
.globl _start
_start:
    cli
    xorw %ax,%ax
    movw %ax,%ds
    movw $handler,0x30
    movw $0xf000,0x32
    movw $0x1000,%ax
    movw %ax,%ss
    movw %ax,%ds
    xorw %cx,%cx
    /* Legal 16-bit wrapping between stack slots. */
    xorw %sp,%sp
    movw $0x1234,%ax
    pushw %ax
    popw %ax
    testw %sp,%sp
    jne fail
    cmpw $0x1234,%ax
    jne fail
    /* A word beginning at ffff cannot fit. */
    movw $0xffff,%sp
    movw $pop_fault,%si
    movw $after_pop,%dx
    movw $0xfff9,%di
pop_fault:
    popw %ax
after_pop:
    cmpw $0xffff,%sp
    jne fail
    cmpw $0x1234,%ax
    jne fail
    movw $ret_fault,%si
    movw $after_ret,%dx
ret_fault:
    retw
after_ret:
    cmpw $0xffff,%sp
    jne fail
    /* First RETF slot fits; second does not. */
    movw $0xfffd,%sp
    movw $far_ret_fault,%si
    movw $after_far_ret,%dx
    movw $0xfff7,%di
far_ret_fault:
    lretw
after_far_ret:
    cmpw $0xfffd,%sp
    jne fail
    /* LEAVE must not commit BP or SP. */
    movw $0x7000,%sp
    movw $0xffff,%bp
    movw $leave_fault,%si
    movw $after_leave,%dx
    movw $0x6ffa,%di
leave_fault:
    leavew
after_leave:
    cmpw $0x7000,%sp
    jne fail
    cmpw $0xffff,%bp
    jne fail
    /* 32-bit PUSH and far CALL on a 16-bit stack. */
    movw $2,%sp
    movw $push_fault,%si
    movw $after_push,%dx
    movw $0xfffc,%di
push_fault:
    pushl %eax
after_push:
    cmpw $2,%sp
    jne fail
    movw $far_call_fault,%si
    movw $after_far_call,%dx
far_call_fault:
    lcalll $0xf000,$fail
after_far_call:
    cmpw $2,%sp
    jne fail
    cmpw $6,%cx
    jne fail
    movb $0x10,%al
    jmp exit
handler:
    movw %sp,%bx
    cmpw %di,%bx
    jne fail
    cmpw %si,(%bx)
    jne fail
    cmpw $0xf000,2(%bx)
    jne fail
    movw %dx,(%bx)
    incw %cx
    iretw
fail:
    movb $0x11,%al
exit:
    outb %al,$0xf4
1:  hlt
    jmp 1b
