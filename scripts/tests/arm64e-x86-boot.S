/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * x86 boot-path guest for TCG hosts with pointer authentication (arm64e).
 *
 * SeaBIOS boots this from an IDE disk; sector 0 loads the rest.  Each check
 * depends on TCG finding the guest instruction for a host address:
 *   - faults raised inside helpers (GETPC): #DE from DIV, #BR from BOUND,
 *     #GP from a segment load and a far jump, #PF from FXSAVE;
 *   - a #PF from a JIT memory access (load slow path return address);
 *   - stores into the translation block that is executing;
 *   - real -> protected (with paging) -> real mode switches.
 * A handler checks the saved IP/EIP, error code and CR2 against what the
 * check expects, then resumes at the address the check recorded.
 * Success writes 10h to isa-debug-exit (port F4h); a failure writes
 * 20h + the check number.  Markers go to debugcon port 402h.
 *
 * Code and data are addressed from segment base 7C00h (real mode CS/DS
 * 07C0h, protected mode segment bases 7C00h), so this assembles to a flat
 * binary without a linker.
 */
.section .text
.code16
.equ BASE, 0x7c00
.equ STAGE2, 5                      /* Sectors after the boot sector. */
.equ SEL_CODE32, 0x08
.equ SEL_DATA32, 0x10
.equ SEL_FLAT, 0x18
.equ SEL_CODE16, 0x20
.equ SEL_DATA16, 0x28
.equ PD, 0x10000                    /* Page directory and table (linear). */
.equ PT, 0x11000
.equ HOLE, 0x300000                 /* Unmapped linear page. */

start:
    ljmp $0x07c0, $boot
boot:
    cli
    cld
    movw %cs, %ax
    movw %ax, %ds
    movw %ax, %es
    xorw %ax, %ax
    movw %ax, %ss
    movw $0x7000, %sp
    sti
    movw $0x0200 + STAGE2, %ax      /* Read sectors 1..STAGE2 behind us. */
    movw $0x0002, %cx
    xorb %dh, %dh
    movw $0x0200, %bx
    int $0x13
    jnc stage2
    movb $0x2f, %al                 /* Check 0Fh: stage 2 did not load. */
    outb %al, $0xf4
1:  hlt
    jmp 1b
    .org 510
    .word 0xaa55

/* ------------------------------------------------------------------ */
stage2:
    movw $msg_start, %si
    call puts
    /* Real-mode fault handler for #DE (0) and #BR (5). */
    cli
    xorw %ax, %ax
    movw %ax, %es
    movw $rm_fault, %es:0
    movw %cs, %es:2
    movw $rm_fault, %es:20
    movw %cs, %es:22
    sti
    call real_mode_checks

    /* Real -> protected mode. */
    movb $8, check
    cli
    lgdt gdtr
    lidt idtr
    movl %cr0, %eax
    orb $1, %al
    movl %eax, %cr0
    ljmpl $SEL_CODE32, $pm_entry

.code32
pm_entry:
    movw $SEL_DATA32, %ax
    movw %ax, %ds
    movw $SEL_FLAT, %ax
    movw %ax, %es
    movw %ax, %ss
    movl $0x7000, %esp
    movw $msg_pm, %si
    call puts32

    /* #GP from the segment-load helper: selector 78h is past the GDT. */
    movb $9, check
    movl $13, expect_vec
    movl $0x78, expect_err
    movl $gp_load, expect_eip
    movl $1f, resume_eip
    movb $0, hits
    movw $0x78, %ax
gp_load:
    movw %ax, %fs
    jmp fail32
1:  cmpb $1, hits
    jne fail32

    /* #GP from the far-jump helper: code selector 80h is past the GDT. */
    movb $10, check
    movl $0x80, expect_err
    movl $gp_jump, expect_eip
    movl $1f, resume_eip
    movb $0, hits
gp_jump:
    ljmp $0x80, $0
    jmp fail32
1:  cmpb $1, hits
    jne fail32

    /* Paging: identity map 0-4 MiB except HOLE. */
    movb $11, check
    movl $PD, %edi
    xorl %eax, %eax
    movl $1024, %ecx
    rep stosl
    movl $PT + 3, %es:PD
    movl $PT, %edi
    movl $3, %eax
    movl $1024, %ecx
2:  stosl
    addl $0x1000, %eax
    loop 2b
    movl $0, %es:PT + (HOLE >> 12) * 4
    movl $PD, %eax
    movl %eax, %cr3
    movl %cr0, %eax
    orl $0x80000000, %eax
    movl %eax, %cr0
    jmp 3f
3:  movw $msg_paging, %si
    call puts32

    /* #PF from a JIT load: not present, read. */
    movb $12, check
    movl $14, expect_vec
    movl $0, expect_err
    movl $HOLE, expect_cr2
    movl $pf_load, expect_eip
    movl $1f, resume_eip
    movb $0, hits
pf_load:
    movl %es:HOLE, %eax
    jmp fail32
1:  cmpb $1, hits
    jne fail32

    /* #PF from inside the FXSAVE helper: not present, write. */
    movb $13, check
    movl $2, expect_err
    movl $pf_helper, expect_eip
    movl $1f, resume_eip
    movb $0, hits
pf_helper:
    fxsave %es:HOLE
    jmp fail32
1:  cmpb $1, hits
    jne fail32

    /* A store into the executing translation block, in protected mode. */
    movb $14, check
    movl $0x5a5a5a5a, %ebx
    movl $0xc3c3c3c3, smc32 + 1
smc32:
    movl $0x5a5a5a5a, %ebx
    cmpl $0xc3c3c3c3, %ebx
    jne fail32

    /* Paging off, then back to real mode through a 16-bit segment. */
    movb $15, check
    movl %cr0, %eax
    andl $0x7fffffff, %eax
    movl %eax, %cr0
    jmp 4f
4:  ljmp $SEL_CODE16, $pm16

.code16
pm16:
    movw $SEL_DATA16, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movl %cr0, %eax
    andb $0xfe, %al
    movl %eax, %cr0
    ljmp $0x07c0, $rm_back
rm_back:
    movw %cs, %ax
    movw %ax, %ds
    movw %ax, %es
    xorw %ax, %ax
    movw %ax, %ss
    movw $0x7000, %sp
    lidt rm_idtr
    sti
    movw $msg_real, %si
    call puts
    call real_mode_checks           /* Again, after the round trip. */
    movw $msg_done, %si
    call puts
    movb $0x10, %al
    outb %al, $0xf4
5:  hlt
    jmp 5b

/* #DE, #BR and stores into the executing block, in real mode. */
real_mode_checks:
    pushw %cs                       /* REP MOVSB below writes ES:DI. */
    popw %es
    /* #DE from the DIV helper. */
    movb $1, check
    movw $de_insn, expect_ip
    movw $1f, resume_ip
    movb $0, hits
    movw $0x1234, %ax
    xorb %bl, %bl
de_insn:
    divb %bl
    jmp fail
1:  cmpb $1, hits
    jne fail

    /* #BR from the BOUND helper. */
    movb $2, check
    movw $br_insn, expect_ip
    movw $1f, resume_ip
    movb $0, hits
    movw $0x100, %ax
br_insn:
    bound %ax, bounds
    jmp fail
1:  cmpb $1, hits
    jne fail

    /* Patch the next instruction's immediate, three times. */
    movb $3, check
    movw $3, %cx
    movw $0x1111, %dx
2:  addw $0x1111, %dx
    movw %dx, %cs:smc16 + 1
smc16:
    movw $0x1111, %bx
    cmpw %dx, %bx
    jne fail
    loop 2b

    /* Replace a subroutine with REP MOVSB, then call it. */
    movb $4, check
    call smc_sub
    cmpw $0x1111, %bx
    jne fail
    movw $smc_new, %si
    movw $smc_sub, %di
    movw $smc_new_end - smc_new, %cx
    rep movsb
    call smc_sub
    cmpw $0x7777, %bx
    jne fail
    movw $smc_old, %si              /* Restore it for the second pass. */
    movw $smc_sub, %di
    movw $smc_new_end - smc_new, %cx
    rep movsb
    ret

smc_sub:
    movw $0x1111, %bx
    ret
smc_old:
    movw $0x1111, %bx
    ret
smc_new:
    movw $0x7777, %bx
    ret
smc_new_end:

/* Real-mode #DE/#BR handler: the saved CS:IP must be the faulting insn. */
rm_fault:
    pushw %bp
    movw %sp, %bp
    pushw %ax
    movw 2(%bp), %ax
    cmpw %cs:expect_ip, %ax
    jne fail
    movw 4(%bp), %ax
    cmpw $0x07c0, %ax
    jne fail
    movw %cs:resume_ip, %ax
    movw %ax, 2(%bp)
    incb %cs:hits
    popw %ax
    popw %bp
    iret

fail:
    movb %cs:check, %al
    addb $0x20, %al
    outb %al, $0xf4
1:  hlt
    jmp 1b

puts:
    lodsb
    testb %al, %al
    jz 1f
    pushw %dx
    movw $0x402, %dx
    outb %al, %dx
    popw %dx
    jmp puts
1:  ret

.code32
/* Protected-mode #GP/#PF handlers: vector, error code, EIP and CR2. */
gp_stub:
    pushl $13
    jmp pm_fault
pf_stub:
    pushl $14
pm_fault:
    pushl %eax
    movl 4(%esp), %eax
    cmpl expect_vec, %eax
    jne fail32
    movl 8(%esp), %eax
    cmpl expect_err, %eax
    jne fail32
    movl 12(%esp), %eax
    cmpl expect_eip, %eax
    jne fail32
    movl 16(%esp), %eax
    cmpl $SEL_CODE32, %eax
    jne fail32
    cmpl $14, 4(%esp)
    jne 1f
    movl %cr2, %eax
    cmpl expect_cr2, %eax
    jne fail32
1:  movl resume_eip, %eax
    movl %eax, 12(%esp)
    incb hits
    popl %eax
    addl $8, %esp                   /* Vector and error code. */
    iret

fail32:
    movb check, %al
    addb $0x20, %al
    outb %al, $0xf4
1:  hlt
    jmp 1b

puts32:
    lodsb
    testb %al, %al
    jz 1f
    pushl %edx
    movw $0x402, %dx
    outb %al, %dx
    popl %edx
    jmp puts32
1:  ret

/* ------------------------------------------------------------------ */
    .balign 8
gdt:
    .quad 0
    .word 0xffff, BASE              /* 08h: 32-bit code, base 7C00h, 4 GiB */
    .byte 0, 0x9a, 0xcf, 0
    .word 0xffff, BASE              /* 10h: 32-bit data, base 7C00h, 4 GiB */
    .byte 0, 0x92, 0xcf, 0
    .word 0xffff, 0                 /* 18h: flat data */
    .byte 0, 0x92, 0xcf, 0
    .word 0xffff, BASE              /* 20h: 16-bit code, base 7C00h */
    .byte 0, 0x9a, 0, 0
    .word 0xffff, BASE              /* 28h: 16-bit data, base 7C00h */
    .byte 0, 0x92, 0, 0
gdt_end:
idt:
    .fill 13, 8, 0
    .word gp_stub, SEL_CODE32       /* 13: #GP, 32-bit interrupt gate */
    .byte 0, 0x8e
    .word 0
    .word pf_stub, SEL_CODE32       /* 14: #PF */
    .byte 0, 0x8e
    .word 0
idt_end:
gdtr:
    .word gdt_end - gdt - 1
    .long BASE + gdt
idtr:
    .word idt_end - idt - 1
    .long BASE + idt
rm_idtr:
    .word 0x3ff
    .long 0
bounds:
    .word 0, 0x10
    .balign 4
expect_vec: .long 0
expect_err: .long 0
expect_eip: .long 0
expect_cr2: .long 0
resume_eip: .long 0
expect_ip: .word 0
resume_ip: .word 0
check: .byte 0
hits: .byte 0
msg_start: .asciz "X86BOOT: stage 2\n"
msg_pm: .asciz "X86BOOT: protected mode\n"
msg_paging: .asciz "X86BOOT: paging\n"
msg_real: .asciz "X86BOOT: real mode again\n"
msg_done: .asciz "X86BOOT: done\n"
    .org (STAGE2 + 1) * 512
