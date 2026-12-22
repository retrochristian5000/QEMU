/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ISA IDE option ROM: ATA disks on the two legacy IDE channels.
 *
 * The BCV probes primary/secondary master/slave, numbers the disks from
 * 80h and hooks INT 13h.  Geometry, FDPT, DPTE, EDD tables and status
 * codes follow the SeaBIOS core ATA driver, so the external-IDE core plus
 * this ROM presents the same disks as the full core.  Transfers use PIO
 * polling with drive interrupts masked (nIEN); IRQ 14 is serviced as the
 * core services it.  The ROM image is written only during the BCV, while
 * option-ROM shadow is writable.
 */
.code16
.section .text,"ax",@progbits
.global _start
_start:
    .word 0xaa55
    .byte 0                         /* ROM size in sectors (seal.py). */
    lret                            /* PnP initialization; BCV connects disks. */
    .org 0x18
    .word 0                         /* Not a PCI ROM. */
    .word pnp_header - _start
pnp_header:
    .ascii "$PnP"
    .byte 1, 2                      /* Revision, length in 16-byte units. */
    .word 0
    .byte 0, 0                      /* Reserved, checksum (build tool). */
    .long 0
    .word manufacturer - _start, product - _start
    .byte 1, 1, 0, 0x14             /* Mass storage, IDE, IPL device. */
    .word connect - _start, 0, 0, 0, 0

.equ IVT_INT13, 0x13 * 4
.equ IVT_INT41, 0x41 * 4
.equ IVT_INT46, 0x46 * 4
.equ IVT_INT76, 0x76 * 4
.equ BDA_STATUS, 0x474
.equ BDA_DRIVES, 0x475
.equ BDA_CONTROL, 0x476
.equ BDA_IRQFLAG, 0x48e
.equ CMOS_INDEX, 0x70
.equ CMOS_DATA, 0x71
.equ CMOS_TRANSLATION, 0x39
.equ NMI_DISABLE, 0x80
.equ POLL_LIMIT, 1000000
.equ FLUSH_LIMIT, 30000000
.equ MAX_DRIVES, 4

/* Command block register offsets and control/status bits. */
.equ REG_COUNT, 2
.equ REG_DEVICE, 6
.equ REG_STATUS, 7
.equ ST_BSY, 0x80
.equ ST_DRDY, 0x40
.equ ST_DF, 0x20
.equ ST_DRQ, 0x08
.equ ST_ERR, 0x01
.equ CTL_HD15, 0x08
.equ CTL_SRST, 0x04
.equ CTL_NIEN, 0x02
.equ DEV_LBA, 0x40

/* INT 13h status codes, as the core returns them. */
.equ RET_PARAM, 0x01
.equ RET_BADTRACK, 0x0c
.equ RET_CONTROLLER, 0x20
.equ RET_TIMEOUT, 0x80
.equ RET_NOTREMOVABLE, 0xb2
.equ RET_NOTREADY, 0xaa

/* Drive table entry, filled by the BCV. */
.equ D_IO1, 0                       /* Command block base. */
.equ D_CTL, 2                       /* Device control / alternate status. */
.equ D_DEV, 4                       /* A0h master, B0h slave. */
.equ D_FLUSH, 5                     /* Cache flush command, 0 if none. */
.equ D_TRANS, 6                     /* CMOS translation: none/LBA/large/R-ECHS. */
.equ D_SLAVE, 7
.equ D_SECT, 8                      /* 48-bit sector count in a quadword. */
.equ D_LCYL, 16                     /* Logical CHS; all zero if unusable. */
.equ D_LHEAD, 18
.equ D_LSPT, 20
.equ D_PCYL, 22                     /* Physical CHS from IDENTIFY. */
.equ D_PHEAD, 24
.equ D_PSPT, 26
.equ D_IRQ, 28
.equ D_DPTE, 32                     /* EDD 2.x device parameter table. */
.equ D_SIZE, 48

/* INT 13h frame: saved BP at 0(%bp), then PUSHAL, DS, ES, FS, locals. */
.equ F_FLAGS, 6
.equ F_AL, -4
.equ F_AH, -3
.equ F_CL, -8
.equ F_CH, -7
.equ F_CX, -8
.equ F_DL, -12
.equ F_DH, -11
.equ F_DX, -12
.equ F_BX, -16
.equ F_SI, -28
.equ F_DI, -32
.equ F_DS, -34
.equ F_ES, -36
.equ F_SAVED, -38                   /* Lowest saved register. */
.equ L_DRV, -40                     /* Drive table entry. */
.equ L_LBA, -44                     /* Start block, bits 0-31. */
.equ L_LBAH, -46                    /* Start block, bits 32-47. */
.equ L_CNT, -48                     /* Blocks requested. */
.equ L_DONE, -50                    /* Blocks completed. */
.equ L_OP, -52
.equ LOCALS, 14

.equ OP_READ, 0
.equ OP_WRITE, 1
.equ OP_VERIFY, 2
.equ OP_SEEK, 3

/* IDENTIFY words kept by the BCV, at -2*index-of-list below %bp. */
.equ W1, -32
.equ W3, -30
.equ W6, -28
.equ W49, -26
.equ W60, -24
.equ W83, -20
.equ W100, -18
.equ W102, -14
.equ W106, -10
.equ ID_COUNT, 12

/*
 * BCV.  Attach only when no other provider has registered a fixed disk:
 * the external-IDE core has no ATA driver, and a core with one already
 * owns these channels.
 */
connect:
    pushfw
    cli
    pushal
    pushw %ds
    pushw %es
    pushw %bp
    movw %sp, %bp
    subw $32, %sp
    cld
    xorw %ax, %ax
    movw %ax, %ds
    cmpb $0, BDA_DRIVES
    jne connect_done
    pushw %cs
    popw %es
    movb $0x5a, %es:drive_count     /* Requires writable option-ROM shadow. */
    cmpb $0x5a, %cs:drive_count
    jne connect_done
    movb $0, %es:drive_count
    /* The core sets the control byte and IRQ 14 whether or not disks exist. */
    movb $0xc0, BDA_CONTROL
    movw $irq14_handler - _start, IVT_INT76
    movw %cs, IVT_INT76+2
    inb $0xa1, %al
    andb $0xbf, %al
    outb %al, $0xa1
    inb $0x21, %al
    andb $0xfb, %al
    outb %al, $0x21
    movw $drives - _start, %bx
    xorw %si, %si                   /* Controller id: channel * 2 + slave. */
next_device:
    movw %si, %di
    andw $2, %di
    shlw $1, %di
    movw %cs:channel_io(%di), %ax
    movw %ax, %es:D_IO1(%bx)
    movw %cs:channel_io+2(%di), %ax
    movw %ax, %es:D_CTL(%bx)
    shrw $2, %di
    movb %cs:channel_irq(%di), %al
    movb %al, %es:D_IRQ(%bx)
    movw %si, %ax
    andb $1, %al
    movb %al, %es:D_SLAVE(%bx)
    shlb $4, %al
    orb $0xa0, %al
    movb %al, %es:D_DEV(%bx)
    call probe_drive
    jc 1f
    addw $D_SIZE, %bx
    incb %es:drive_count
1:  incw %si
    cmpw $MAX_DRIVES, %si
    jb next_device
    /* Drive interrupts back on, with any completion acknowledged. */
    movw $channel_io - _start, %si
2:  movw %cs:(%si), %dx
    addw $REG_STATUS, %dx
    inb %dx, %al
    movw %cs:2(%si), %dx
    movb $CTL_HD15, %al
    outb %al, %dx
    addw $4, %si
    cmpw $channel_io_end - _start, %si
    jb 2b
    cmpb $0, %cs:drive_count
    je connect_done
    movw $drives - _start, %bx
    movw $fdpt0 - _start, %di
    movw $IVT_INT41, %si
    call build_fdpt
    cmpb $2, %cs:drive_count
    jb 3f
    movw $drives + D_SIZE - _start, %bx
    movw $fdpt1 - _start, %di
    movw $IVT_INT46, %si
    call build_fdpt
3:  movl IVT_INT13, %eax
    movl %eax, %es:previous_int13
    movb $0x80, %es:first_drive
    movw $int13_handler - _start, IVT_INT13
    movw %cs, IVT_INT13+2
    movb %cs:drive_count, %al
    movb %al, BDA_DRIVES
    movb $0, BDA_STATUS
connect_done:
    movw %bp, %sp
    popw %bp
    popw %es
    popw %ds
    popal
    popfw
    lret

/* BX: entry with ports/device set, SI: controller id.  CF: no ATA disk. */
probe_drive:
    pushw %si
    movw %es:D_CTL(%bx), %dx
    movb $(CTL_HD15 | CTL_NIEN), %al
    outb %al, %dx
    movw %es:D_IO1(%bx), %dx
    addw $REG_DEVICE, %dx
    movb %es:D_DEV(%bx), %al
    outb %al, %dx
    call ata_delay
    movw %es:D_IO1(%bx), %dx
    addw $REG_STATUS, %dx
    inb %dx, %al
    cmpb $0xff, %al                 /* Floating bus. */
    je probe_absent
    testb %al, %al                  /* No device at this position. */
    jz probe_absent
    call wait_notbusy
    jc probe_absent
    testb $ST_DRDY, %al
    jz probe_absent
    movw %es:D_IO1(%bx), %dx
    addw $REG_STATUS, %dx
    movb $0xec, %al                 /* IDENTIFY DEVICE; ATAPI aborts it. */
    outb %al, %dx
    call ata_delay
    call wait_drq
    jc probe_absent
    movw %es:D_IO1(%bx), %dx
    xorw %cx, %cx
1:  inw %dx, %ax
    movw $id_words - _start, %di
    xorw %si, %si
2:  cmpb %cs:(%di), %cl
    jne 3f
    movw %ax, W1(%bp, %si)
3:  incw %di
    addw $2, %si
    cmpw $2 * ID_COUNT, %si
    jb 2b
    incw %cx
    cmpw $256, %cx
    jb 1b
    call ata_delay
    call wait_notbusy
    jc probe_absent
    testb $(ST_ERR | ST_DF), %al
    jnz probe_absent
    testw $0x200, W49(%bp)          /* LBA addressing is required. */
    jz probe_absent
    movw W106(%bp), %ax             /* Only 512-byte logical sectors. */
    andw $0xd000, %ax
    cmpw $0x5000, %ax
    je probe_absent
    /* Capacity: words 100-103 when LBA48 is valid, else LBA28 words 60-61. */
    movw W83(%bp), %ax
    andw $0xc400, %ax
    cmpw $0x4400, %ax
    jne 4f
    movl W100(%bp), %eax
    movl W102(%bp), %edx
    testl $0xffff0000, %edx
    jnz 4f
    movl %eax, %ecx
    orl %edx, %ecx
    jnz 5f
4:  movl W60(%bp), %eax
    xorl %edx, %edx
    cmpl $0x0fffffff, %eax
    jbe 5f
    movl $0x0fffffff, %eax
5:  movl %eax, %es:D_SECT(%bx)
    movl %edx, %es:D_SECT+4(%bx)
    /* Flush command from word 83, valid only when bits 15:14 are 01. */
    movw W83(%bp), %ax
    xorb %cl, %cl
    movw %ax, %dx
    andw $0xc000, %dx
    cmpw $0x4000, %dx
    jne 6f
    movw %ax, %dx
    andw $0x2400, %dx
    cmpw $0x2400, %dx
    jne 7f
    movb $0xea, %cl                 /* FLUSH CACHE EXT */
    jmp 6f
7:  testw $0x1000, %ax
    jz 6f
    movb $0xe7, %cl                 /* FLUSH CACHE */
6:  movb %cl, %es:D_FLUSH(%bx)
    movw W1(%bp), %ax
    movw %ax, %es:D_PCYL(%bx)
    movw W3(%bp), %ax
    movw %ax, %es:D_PHEAD(%bx)
    movw W6(%bp), %ax
    movw %ax, %es:D_PSPT(%bx)
    /* QEMU passes the translation mode in CMOS, two bits per disk. */
    popw %si
    pushw %si
    movb $(NMI_DISABLE | CMOS_TRANSLATION), %al
    outb %al, $CMOS_INDEX
    inb $CMOS_DATA, %al
    movw %si, %cx
    shlb $1, %cl
    shrb %cl, %al
    andb $3, %al
    movb %al, %es:D_TRANS(%bx)
    call setup_translation
    call build_dpte
    popw %si
    clc
    ret
probe_absent:
    popw %si
    stc
    ret

/* Logical CHS from physical CHS, capacity and translation, as the core. */
setup_translation:
    movzwl %es:D_PCYL(%bx), %esi
    movzwl %es:D_PHEAD(%bx), %edi
    movzwl %es:D_PSPT(%bx), %ecx
    movb %es:D_TRANS(%bx), %al
    cmpb $1, %al
    je t_lba
    testl %edi, %edi                /* Explicit modes need valid PCHS. */
    jz t_zero
    cmpl $255, %edi
    ja t_zero
    testl %esi, %esi
    jz t_zero
    testl %ecx, %ecx
    jz t_zero
    cmpl $63, %ecx
    ja t_zero
    testb %al, %al
    jz t_clip
    cmpb $3, %al
    jne t_large
    cmpl $16, %edi                  /* R-ECHS: 16 heads become 15. */
    jne t_large
    cmpl $61439, %esi
    jbe 1f
    movl $61439, %esi
1:  movl $15, %edi
    movl %esi, %eax
    shll $4, %eax
    xorl %edx, %edx
    pushl %ecx
    movl $15, %ecx
    divl %ecx
    popl %ecx
    movzwl %ax, %esi
t_large:
    cmpl $1024, %esi
    jbe t_clip
    cmpl $128, %edi
    ja t_zero
    shrl $1, %esi
    shll $1, %edi
    cmpl $127, %edi
    ja t_clip
    jmp t_large
t_lba:
    movl $63, %ecx
    movl %es:D_SECT(%bx), %eax
    movl %es:D_SECT+4(%bx), %edx
    testl %edx, %edx
    jnz t_lba_max
    testl %eax, %eax
    jz t_lba_std
    cmpl $16 * 63, %eax
    jae 2f
    cmpl $63, %eax                  /* Tiny disk: one cylinder. */
    jae 3f
    movl %eax, %ecx
3:  xorl %edx, %edx
    divl %ecx
    movl %eax, %edi
    movl $1, %esi
    jmp t_clip
2:  cmpl $63 * 255 * 1024, %eax
    ja t_lba_max
t_lba_std:
    xorl %edx, %edx
    divl %ecx
    movl %eax, %esi
    shrl $10, %eax
    movl $255, %edi
    cmpl $128, %eax
    ja 4f
    movl $128, %edi
    cmpl $64, %eax
    ja 4f
    movl $64, %edi
    cmpl $32, %eax
    ja 4f
    movl $32, %edi
    cmpl $16, %eax
    ja 4f
    movl $16, %edi
4:  movl %esi, %eax
    xorl %edx, %edx
    divl %edi
    movzwl %ax, %esi
    jmp t_clip
t_lba_max:
    movl $255, %edi
    movl $1024, %esi
t_clip:
    cmpl $1024, %esi
    jbe 5f
    movl $1024, %esi
5:  movw %si, %es:D_LCYL(%bx)
    movw %di, %es:D_LHEAD(%bx)
    movw %cx, %es:D_LSPT(%bx)
    ret
t_zero:
    xorl %esi, %esi
    xorl %edi, %edi
    xorl %ecx, %ecx
    jmp 5b

/* EDD 2.x device parameter table for the entry in BX. */
build_dpte:
    leaw D_DPTE(%bx), %di
    movw %es:D_IO1(%bx), %ax
    stosw
    movw %es:D_CTL(%bx), %ax
    stosw
    movb %es:D_DEV(%bx), %al
    orb $DEV_LBA, %al
    stosb
    xorb %al, %al                   /* AMIBIOS: byte 5 is reserved zero. */
    stosb
    movb %es:D_IRQ(%bx), %al
    stosb
    movb $1, %al                    /* Block count. */
    stosb
    xorw %ax, %ax                   /* DMA and PIO type. */
    stosw
    movw $0x10, %ax                 /* Taskfile LBA addressing. */
    movb %es:D_TRANS(%bx), %cl
    testb %cl, %cl
    jz 1f
    orb $0x08, %al                  /* CHS translation. */
    cmpb $1, %cl
    jne 2f
    orw $0x200, %ax                 /* LBA-assisted. */
2:  cmpb $3, %cl
    jne 1f
    orw $0x600, %ax                 /* R-ECHS. */
1:  stosw
    xorw %ax, %ax
    stosw
    movb $0x11, %al                 /* Revision. */
    stosb
    leaw D_DPTE(%bx), %si
    movw $15, %cx
    xorb %al, %al
3:  addb %es:(%si), %al
    incw %si
    loop 3b
    negb %al
    stosb
    ret

/* Fixed disk parameter table at ES:DI for entry BX; IVT slot at DS:SI. */
build_fdpt:
    pushw %di
    xorl %eax, %eax
    movw $4, %cx
    rep stosl
    popw %di
    movw %es:D_LCYL(%bx), %ax
    testw %ax, %ax
    jz fdpt_none
    cmpw $1024, %ax
    ja fdpt_none
    movw %es:D_LHEAD(%bx), %ax
    testw %ax, %ax
    jz fdpt_none
    cmpw $255, %ax
    ja fdpt_none
    movw %es:D_LSPT(%bx), %ax
    testw %ax, %ax
    jz fdpt_none
    cmpw $63, %ax
    ja fdpt_none
    cmpw $0, %es:D_PCYL(%bx)
    je fdpt_none
    movw %es:D_PHEAD(%bx), %ax
    testw %ax, %ax
    jz fdpt_none
    cmpw $255, %ax
    ja fdpt_none
    movw %es:D_PSPT(%bx), %ax
    testw %ax, %ax
    jz fdpt_none
    cmpw $63, %ax
    ja fdpt_none
    movw $0xffff, %es:5(%di)        /* Write precompensation: none. */
    movb $0xc0, %al
    cmpw $8, %es:D_PHEAD(%bx)
    jbe 1f
    orb $0x08, %al                  /* More than eight heads. */
1:  movb %al, %es:8(%di)
    movw %es:D_PCYL(%bx), %ax
    movw %ax, %es:12(%di)           /* Landing zone. */
    movw %es:D_LCYL(%bx), %ax
    movw %ax, %es:0(%di)
    movb %es:D_LHEAD(%bx), %al
    movb %al, %es:2(%di)
    movb %es:D_LSPT(%bx), %al
    movb %al, %es:14(%di)
    movw %es:D_LCYL(%bx), %ax
    cmpw %es:D_PCYL(%bx), %ax
    jne 2f
    movw %es:D_LHEAD(%bx), %ax
    cmpw %es:D_PHEAD(%bx), %ax
    jne 2f
    movw %es:D_LSPT(%bx), %ax
    cmpw %es:D_PSPT(%bx), %ax
    je 4f
2:  movw %es:D_PCYL(%bx), %ax       /* Translated (Phoenix) layout. */
    movw %ax, %es:9(%di)
    movb %es:D_PHEAD(%bx), %al
    movb %al, %es:11(%di)
    movb %es:D_PSPT(%bx), %al
    movb %al, %es:4(%di)
    movb $0xa0, %es:3(%di)
    xorb %al, %al
    movw $15, %cx
    pushw %di
3:  addb %es:(%di), %al
    incw %di
    loop 3b
    negb %al
    movb %al, %es:(%di)
    popw %di
4:  movw %di, (%si)
    movw %es, 2(%si)
    ret
fdpt_none:
    movl $0, (%si)
    ret

/* Hard disk interrupt: as the core's INT 76h handler. */
irq14_handler:
    pushw %ax
    pushw %ds
    xorw %ax, %ax
    movw %ax, %ds
    movb $0xff, BDA_IRQFLAG
    movb $0x20, %al
    outb %al, $0xa0
    outb %al, $0x20
    popw %ds
    popw %ax
    iretw

/* Requests for other drives keep the caller's flags and registers. */
int13_handler:
    pushfw
    pushw %ax
    movb %dl, %al
    subb %cs:first_drive, %al
    cmpb %cs:drive_count, %al
    popw %ax
    jb 1f
    popfw
    ljmpw *%cs:previous_int13
1:  popfw
    pushw %bp
    movw %sp, %bp
    pushal
    pushw %ds
    pushw %es
    pushw %fs
    subw $LOCALS, %sp
    cld
    xorw %ax, %ax
    movw %ax, %ds
    movw F_DS(%bp), %fs             /* Caller DS: EDD packet segment. */
    movb $0, BDA_IRQFLAG
    movb F_DL(%bp), %al
    subb %cs:first_drive, %al
    movb $D_SIZE, %ah
    mulb %ah
    addw $drives - _start, %ax
    movw %ax, L_DRV(%bp)
    movw %ax, %bx
    movb F_AH(%bp), %al
    movw $dispatch - _start, %si
2:  movb %cs:(%si), %ah
    cmpb %al, %ah
    je 3f
    addw $3, %si
    cmpw $dispatch_end - _start, %si
    jb 2b
    jmp ret_param
3:  jmpw *%cs:1(%si)

ret_param:
    movb $RET_PARAM, %ah
    jmp finish
ret_ok:
    xorb %ah, %ah
finish:
    movb %ah, BDA_STATUS
finish_nobda:
    movb %ah, F_AH(%bp)
    andw $0xfffe, F_FLAGS(%bp)      /* Carry in interrupted FLAGS. */
    testb %ah, %ah
    jz leave
    orw $1, F_FLAGS(%bp)
leave:
    leaw F_SAVED(%bp), %sp
    popw %fs
    popw %es
    popw %ds
    popal
    popw %bp
    iretw
/* Success with a function-specific AH (AH=15h, AH=41h). */
finish_special:
    movb $0, BDA_STATUS
    movb %ah, F_AH(%bp)
    andw $0xfffe, F_FLAGS(%bp)
    jmp leave

h_status:
    movb BDA_STATUS, %ah
    jmp finish_nobda

h_reset:
    call ata_reset
    jmp finish

h_not_removable:
    movb $RET_NOTREMOVABLE, %ah
    jmp finish

h_config:
    movb F_AL(%bp), %al
    cmpb $1, %al
    je ret_ok
    cmpb $3, %al
    je ret_ok
    cmpb $4, %al
    je ret_ok
    cmpb $6, %al
    je ret_ok
    jmp ret_param

/* AH=10h: the selected device must be ready, not busy or requesting data. */
h_ready:
    movw %cs:D_CTL(%bx), %dx
    inb %dx, %al
    testb $(ST_BSY | ST_DRQ), %al
    jnz 1f
    movw %cs:D_IO1(%bx), %dx
    addw $REG_DEVICE, %dx
    movb %cs:D_DEV(%bx), %al
    outb %al, %dx
    call ata_delay
    movw %cs:D_CTL(%bx), %dx
    inb %dx, %al
    andb $(ST_BSY | ST_DRDY | ST_DF | ST_DRQ), %al
    cmpb $ST_DRDY, %al
    je ret_ok
1:  movb $RET_NOTREADY, %ah
    jmp finish

/* ESI/EDI/EDX: logical cylinders/heads/sectors.  CF: not INT 13h CHS. */
legacy_chs:
    movzwl %cs:D_LCYL(%bx), %esi
    movzwl %cs:D_LHEAD(%bx), %edi
    movzwl %cs:D_LSPT(%bx), %edx
    testl %esi, %esi
    jz 1f
    cmpl $1024, %esi
    ja 1f
    testl %edi, %edi
    jz 1f
    cmpl $256, %edi
    ja 1f
    testl %edx, %edx
    jz 1f
    cmpl $63, %edx
    ja 1f
    clc
    ret
1:  stc
    ret

/* AH=08h: one cylinder is reserved, as on the core and historic BIOSes. */
h_geometry:
    call legacy_chs
    jc ret_param
    movb F_DL(%bp), %al
    cmpb $0x80, %al
    jne 1f
    movl IVT_INT41, %ecx
    jmp 2f
1:  cmpb $0x81, %al
    jne 3f
    movl IVT_INT46, %ecx
2:  movw %cx, F_DI(%bp)             /* AMI: ES:DI is the FDPT. */
    shrl $16, %ecx
    movw %cx, F_ES(%bp)
3:  movw %si, %ax
    cmpw $1, %ax
    jbe 4f
    decw %ax
4:  decw %ax
    movb %al, F_CH(%bp)
    shrw $2, %ax
    andb $0xc0, %al
    orb %dl, %al
    movb %al, F_CL(%bp)
    movw %di, %ax
    decw %ax
    movb %al, F_DH(%bp)
    movb BDA_DRIVES, %al
    movb %al, F_DL(%bp)
    movb $0, F_AL(%bp)
    jmp ret_ok

/* AH=15h: fixed disk, with the capacity AH=08h advertises. */
h_size:
    call legacy_chs
    jc ret_param
    movl %esi, %eax
    cmpl $1, %eax
    jbe 1f
    decl %eax
1:  imull %edi, %eax
    imull %edx, %eax
    movw %ax, F_DX(%bp)
    shrl $16, %eax
    movw %ax, F_CX(%bp)
    movb $3, %ah
    jmp finish_special

/* AH=05h: validate the track; ATA needs no formatting. */
h_format:
    movzbw F_AL(%bp), %ax
    testw %ax, %ax
    jz ret_param
    cmpw %cs:D_LSPT(%bx), %ax
    ja ret_param
    movzbw F_CH(%bp), %ax
    cmpw %cs:D_LCYL(%bx), %ax
    jae ret_param
    movzbw F_DH(%bp), %ax
    cmpw %cs:D_LHEAD(%bx), %ax
    jae ret_param
    jmp ret_ok

h_chs_read:
    movb $OP_READ, %cl
    jmp chs_access
h_chs_write:
    movb $OP_WRITE, %cl
    jmp chs_access
h_chs_verify:
    movb $OP_VERIFY, %cl
chs_access:
    movb %cl, L_OP(%bp)
    movzbw F_AL(%bp), %ax
    testw %ax, %ax
    jz chs_invalid
    cmpw $128, %ax
    ja chs_invalid
    movw %ax, L_CNT(%bp)
    call legacy_chs
    jc chs_invalid
    movzbl F_CL(%bp), %eax          /* Cylinder. */
    shll $2, %eax
    andl $0x300, %eax
    movb F_CH(%bp), %al
    cmpl %esi, %eax
    jae chs_invalid
    imull %edi, %eax
    movzbl F_DH(%bp), %ecx          /* Head. */
    cmpl %edi, %ecx
    jae chs_invalid
    addl %ecx, %eax
    imull %edx, %eax
    movzbl F_CL(%bp), %ecx          /* Sector. */
    andb $0x3f, %cl
    jz chs_invalid
    cmpl %edx, %ecx
    ja chs_invalid
    leal -1(%eax, %ecx), %eax
    /* The whole request must lie within the CHS geometry and the disk. */
    imull %edi, %esi
    imull %edx, %esi
    cmpw $0, %cs:D_SECT+4(%bx)
    jne 1f
    cmpl %cs:D_SECT(%bx), %esi
    jbe 1f
    movl %cs:D_SECT(%bx), %esi
1:  cmpl %esi, %eax
    jae chs_invalid
    subl %eax, %esi
    movzwl L_CNT(%bp), %ecx
    cmpl %esi, %ecx
    ja chs_invalid
    movl %eax, L_LBA(%bp)
    movw $0, L_LBAH(%bp)
    movw F_ES(%bp), %es
    movw F_BX(%bp), %di
    call disk_op
    movb L_DONE(%bp), %al
    movb %al, F_AL(%bp)
    jmp finish
chs_invalid:
    movb $0, F_AL(%bp)
    jmp ret_param

/*
 * Transfer L_CNT (1..128) blocks at L_LBA/L_LBAH for L_OP; ES:DI is the
 * buffer, which may cross 64 KiB boundaries.  Returns AH status and
 * L_DONE blocks completed.
 */
disk_op:
    movw $0, L_DONE(%bp)
    movw L_DRV(%bp), %bx
    movw %cs:D_CTL(%bx), %dx
    movb $(CTL_HD15 | CTL_NIEN), %al
    outb %al, %dx
    movw %cs:D_IO1(%bx), %dx
    addw $REG_DEVICE, %dx
    movb %cs:D_DEV(%bx), %al
    outb %al, %dx
    call ata_delay
    call wait_notbusy
    jc op_select_failed
    /* LBA48 commands only when the request ends beyond LBA28. */
    xorw %si, %si
    cmpw $0, L_LBAH(%bp)
    jne 1f
    movl L_LBA(%bp), %eax
    movzwl L_CNT(%bp), %ecx
    addl %eax, %ecx
    jc 1f
    cmpl $0x10000000, %ecx
    jbe 2f
1:  movw $3, %si
    movw %cs:D_IO1(%bx), %dx
    addw $REG_COUNT, %dx
    xorb %al, %al
    outb %al, %dx
    incw %dx
    movb L_LBA+3(%bp), %al
    outb %al, %dx
    incw %dx
    movb L_LBAH(%bp), %al
    outb %al, %dx
    incw %dx
    movb L_LBAH+1(%bp), %al
    outb %al, %dx
2:  movw %cs:D_IO1(%bx), %dx
    addw $REG_COUNT, %dx
    movb L_CNT(%bp), %al
    outb %al, %dx
    incw %dx
    movb L_LBA(%bp), %al
    outb %al, %dx
    incw %dx
    movb L_LBA+1(%bp), %al
    outb %al, %dx
    incw %dx
    movb L_LBA+2(%bp), %al
    outb %al, %dx
    incw %dx
    movb %cs:D_DEV(%bx), %al
    orb $DEV_LBA, %al
    testw %si, %si
    jnz 3f
    movb L_LBA+3(%bp), %ah
    andb $0x0f, %ah
    orb %ah, %al
3:  outb %al, %dx
    movzbw L_OP(%bp), %ax
    addw %ax, %si
    movb %cs:ata_commands(%si), %al
    incw %dx
    outb %al, %dx
    call ata_delay
    cmpb $OP_VERIFY, L_OP(%bp)
    je op_verify
op_next:
    call wait_drq
    jc op_failed
    movw %di, %ax                   /* Normalize ES:DI for this block. */
    shrw $4, %ax
    movw %es, %cx
    addw %ax, %cx
    movw %cx, %es
    andw $15, %di
    movw %cs:D_IO1(%bx), %dx
    movw $256, %cx
    cmpb $OP_WRITE, L_OP(%bp)
    je 4f
    rep insw
    jmp 5f
4:  movw %di, %si
    rep outsw %es:(%si), (%dx)
    movw %si, %di
5:  incw L_DONE(%bp)
    movw L_DONE(%bp), %ax
    cmpw L_CNT(%bp), %ax
    jb op_next
    call ata_delay
    call wait_notbusy
    jc op_last_failed
    testb $(ST_ERR | ST_DF), %al
    jnz op_last_failed
    cmpb $OP_WRITE, L_OP(%bp)
    jne op_ok
    /* Make writes to sector zero durable before reporting success. */
    cmpl $0, L_LBA(%bp)
    jne op_ok
    cmpw $0, L_LBAH(%bp)
    jne op_ok
    movb %cs:D_FLUSH(%bx), %al
    testb %al, %al
    jz op_ok
    movw %cs:D_IO1(%bx), %dx
    addw $REG_STATUS, %dx
    outb %al, %dx
    call ata_delay
    movl $FLUSH_LIMIT, %ecx
    call wait_notbusy_ecx
    movb $RET_TIMEOUT, %ah
    jc op_zero
    testb $(ST_ERR | ST_DF), %al
    movb $RET_CONTROLLER, %ah
    jnz op_zero
op_ok:
    xorb %ah, %ah
    jmp op_done
op_verify:
    call wait_notbusy
    movb $RET_TIMEOUT, %ah
    jc op_zero
    testb $(ST_ERR | ST_DF), %al
    movb $RET_BADTRACK, %ah
    jnz op_zero
    movw L_CNT(%bp), %ax
    movw %ax, L_DONE(%bp)
    jmp op_ok
op_select_failed:
    movb $RET_BADTRACK, %ah
    cmpb $OP_VERIFY, L_OP(%bp)
    jne op_zero
    movb $RET_TIMEOUT, %ah
op_zero:
    movw $0, L_DONE(%bp)
    jmp op_done
op_last_failed:
    decw L_DONE(%bp)
op_failed:
    movb $RET_BADTRACK, %ah
op_done:
    pushw %ax
    movw %cs:D_IO1(%bx), %dx        /* Acknowledge, then unmask the drive. */
    addw $REG_STATUS, %dx
    inb %dx, %al
    movw %cs:D_CTL(%bx), %dx
    movb $CTL_HD15, %al
    outb %al, %dx
    popw %ax
    ret

/* Software reset of the channel, then wait for this device. AH: status. */
ata_reset:
    movw %cs:D_CTL(%bx), %dx
    movb $(CTL_HD15 | CTL_NIEN | CTL_SRST), %al
    outb %al, %dx
    call ata_delay
    call ata_delay
    movw %cs:D_CTL(%bx), %dx
    movb $(CTL_HD15 | CTL_NIEN), %al
    outb %al, %dx
    movw $2000, %cx                 /* About 2 ms of status reads. */
1:  inb %dx, %al
    loop 1b
    call wait_notbusy
    jc 3f
    movw %cs:D_IO1(%bx), %dx
    addw $REG_DEVICE, %dx
    movb %cs:D_DEV(%bx), %al
    outb %al, %dx
    call ata_delay
    call wait_notbusy
    jc 3f
    movl $POLL_LIMIT, %ecx
2:  inb %dx, %al
    testb $ST_DRDY, %al
    jnz 4f
    decl %ecx
    jnz 2b
3:  movb $RET_TIMEOUT, %ah
    jmp 6f
4:  xorb %ah, %ah
    testb $ST_DF, %al
    jz 6f
    movb $RET_CONTROLLER, %ah
6:  movw %cs:D_CTL(%bx), %dx
    movb $CTL_HD15, %al
    outb %al, %dx
    ret

/* EDD services. */
.include "edd.inc"

/* Status helpers.  BX: drive entry.  AL: status; CF: timeout or error. */
ata_delay:
    movw %cs:D_CTL(%bx), %dx
    inb %dx, %al
    inb %dx, %al
    inb %dx, %al
    inb %dx, %al
    ret
wait_notbusy:
    movl $POLL_LIMIT, %ecx
wait_notbusy_ecx:
    movw %cs:D_IO1(%bx), %dx
    addw $REG_STATUS, %dx
1:  inb %dx, %al
    testb $ST_BSY, %al
    jz 2f
    decl %ecx
    jnz 1b
    stc
    ret
2:  clc
    ret
wait_drq:
    call wait_notbusy
    jc 1f
    testb $(ST_ERR | ST_DF), %al
    jnz 2f
    testb $ST_DRQ, %al
    jz 2f
    clc
    ret
2:  stc
1:  ret

dispatch:
    .byte 0x00
    .word h_reset - _start
    .byte 0x01
    .word h_status - _start
    .byte 0x02
    .word h_chs_read - _start
    .byte 0x03
    .word h_chs_write - _start
    .byte 0x04
    .word h_chs_verify - _start
    .byte 0x05
    .word h_format - _start
    .byte 0x08
    .word h_geometry - _start
    .byte 0x09
    .word ret_ok - _start
    .byte 0x0c
    .word ret_ok - _start
    .byte 0x0d
    .word h_reset - _start
    .byte 0x10
    .word h_ready - _start
    .byte 0x11
    .word ret_ok - _start
    .byte 0x14
    .word ret_ok - _start
    .byte 0x15
    .word h_size - _start
    .byte 0x41
    .word h_edd_check - _start
    .byte 0x42
    .word h_edd_read - _start
    .byte 0x43
    .word h_edd_write - _start
    .byte 0x44
    .word h_edd_verify - _start
    .byte 0x45
    .word ret_ok - _start
    .byte 0x46
    .word h_not_removable - _start
    .byte 0x47
    .word h_edd_seek - _start
    .byte 0x48
    .word edd_parameters - _start
    .byte 0x49
    .word ret_ok - _start
    .byte 0x4e
    .word h_config - _start
dispatch_end:

/* READ/WRITE/VERIFY SECTORS, then their EXT forms. */
ata_commands:
    .byte 0x20, 0x30, 0x40, 0x24, 0x34, 0x42
id_words:
    .byte 1, 3, 6, 49, 60, 61, 83, 100, 101, 102, 103, 106
channel_io:
    .word 0x1f0, 0x3f6, 0x170, 0x376
channel_io_end:
channel_irq:
    .byte 14, 15
manufacturer: .asciz "WHP"
product: .asciz "ISA IDE disk services"

/* Written by the BCV only. */
    .balign 4
previous_int13: .long 0
first_drive: .byte 0
drive_count: .byte 0
    .balign 4
fdpt0: .space 16
fdpt1: .space 16
drives: .space MAX_DRIVES * D_SIZE
    .byte 0                         /* Checksum (seal.py). */
    .balign 512, 0
