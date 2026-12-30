/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * ATAPI CD-ROM drives, as the SeaBIOS core serves them: INT 13h services
 * for drives E0h and up, El Torito boot (the BEV), floppy and hard disk
 * emulation and AH=4Ah-4Dh.  SS:BP is the INT 13h frame (the BEV builds
 * the same one), FS is the caller's DS, GS the PMM memory and DS zero.
 */

/* Start a command packet with opcode AL and no data phase.  Clobbers ECX. */
cdb_new:
    xorl %ecx, %ecx
    movw %cx, L_XHEAD(%bp)
    movw %cx, L_XSTORE(%bp)
    movl %ecx, L_CDB+4(%bp)
    movl %ecx, L_CDB+8(%bp)
    movl %ecx, L_CDB+12(%bp)
    movb %al, %cl
    movl %ecx, L_CDB(%bp)
    ret

/* READ (10) of CX blocks at LBA EAX.  Clobbers EAX; keeps CX. */
cdb_read10:
    pushw %cx
    pushl %eax
    movb $0x28, %al
    call cdb_new
    popl %eax
    xchgb %al, %ah                  /* Big-endian LBA. */
    roll $16, %eax
    xchgb %al, %ah
    movl %eax, L_CDB+2(%bp)
    popw %cx
    xchgb %cl, %ch
    movw %cx, L_CDB+7(%bp)
    xchgb %cl, %ch
    ret

/*
 * Packet command for the CD drive in BX, packet at L_CDB.  Discards
 * L_XHEAD words of data, stores the next L_XSTORE words at ES:DI and
 * discards the rest; L_XWORDS: words received.  AH: 0, or 0Ch as the core
 * reports any failure, unless the device completed the command and sent
 * all the data wanted.  Clobbers AL, CX, DX, SI.
 */
atapi_cmd:
    movw L_XHEAD(%bp), %ax
    addw L_XSTORE(%bp), %ax
    movw %ax, L_XREQ(%bp)
    movw $0, L_XWORDS(%bp)
    movw %cs:D_CTL(%bx), %dx
    movb $(CTL_HD15 | CTL_NIEN), %al
    outb %al, %dx
    movw %cs:D_IO1(%bx), %dx
    addw $REG_DEVICE, %dx
    movb %cs:D_DEV(%bx), %al
    outb %al, %dx
    call ata_delay
    call wait_notbusy
    jc pk_fail
    movw %cs:D_IO1(%bx), %dx
    incw %dx                        /* Features: PIO data transfer. */
    xorb %al, %al
    outb %al, %dx
    addw $3, %dx                    /* Byte count limit. */
    outb %al, %dx
    incw %dx
    movb $(PKT_LIMIT >> 8), %al
    outb %al, %dx
    addw $2, %dx
    movb $0xa0, %al                 /* PACKET */
    outb %al, %dx
    call ata_delay
    call wait_drq
    jc pk_fail
    call pk_reason
    cmpb $1, %al                    /* C/D only: the device wants the packet. */
    jne pk_fail
    movw %cs:D_IO1(%bx), %dx
    movzbw %cs:D_PKTW(%bx), %cx
    leaw L_CDB(%bp), %si
    rep outsw %ss:(%si), (%dx)
pk_phase:
    call ata_delay
    movl $PKT_POLL, %ecx
    call wait_notbusy_ecx
    jc pk_fail
    testb $ST_ERR, %al              /* CHK: the command failed. */
    jnz pk_fail
    movb %al, %ah
    call pk_reason
    testb $ST_DRQ, %ah
    jnz 1f
    cmpb $3, %al                    /* Status phase: the command completed. */
    jne pk_fail
    movw L_XWORDS(%bp), %ax
    cmpw L_XREQ(%bp), %ax
    jb pk_fail
    xorb %ah, %ah
    jmp pk_done
1:  cmpb $2, %al                    /* I/O only: data for the host. */
    jne pk_fail
    movw %cs:D_IO1(%bx), %dx
    addw $4, %dx
    inb %dx, %al
    movb %al, %cl
    incw %dx
    inb %dx, %al
    movb %al, %ch
    testw %cx, %cx
    jz pk_fail
    testb $1, %cl
    jnz pk_fail
    cmpw $PKT_LIMIT, %cx
    ja pk_fail
    shrw $1, %cx
    addw %cx, L_XWORDS(%bp)
    movw %cs:D_IO1(%bx), %dx
2:  testw %cx, %cx
    jz pk_phase
    cmpw $0, L_XHEAD(%bp)
    je 3f
    inw %dx, %ax
    decw L_XHEAD(%bp)
    decw %cx
    jmp 2b
3:  movw L_XSTORE(%bp), %ax
    testw %ax, %ax
    jz 5f
    cmpw %cx, %ax
    jbe 4f
    movw %cx, %ax
4:  subw %ax, L_XSTORE(%bp)
    subw %ax, %cx
    pushw %cx
    movw %ax, %cx
    movw %di, %si                   /* Normalize ES:DI for this phase. */
    shrw $4, %si
    movw %es, %ax
    addw %si, %ax
    movw %ax, %es
    andw $15, %di
    rep insw
    popw %cx
    jmp 2b
5:  inw %dx, %ax                    /* Data beyond what is wanted. */
    loop 5b
    jmp pk_phase
pk_fail:
    movb $RET_BADTRACK, %ah
pk_done:
    pushw %ax
    movw %cs:D_IO1(%bx), %dx        /* Acknowledge, then unmask the drive. */
    addw $REG_STATUS, %dx
    inb %dx, %al
    movw %cs:D_CTL(%bx), %dx
    movb $CTL_HD15, %al
    outb %al, %dx
    popw %ax
    ret
/* AL: the interrupt reason (REL, I/O, C/D). */
pk_reason:
    movw %cs:D_IO1(%bx), %dx
    addw $REG_COUNT, %dx
    inb %dx, %al
    andb $7, %al
    ret

/* SI: index of the CD drive in BX. */
cd_index:
    movzbw %cs:D_CDIX(%bx), %si
    ret

/*
 * After a failed command, the INT 13h status its sense data reports, as
 * the core's cdrom_sense_status; AH is 0 if none applies.  A disc change
 * or a missing disc sets the AH=49h latch.  Keeps ES:DI.
 */
cd_sense:
    pushw %es
    pushw %di
    movb $0x03, %al                 /* REQUEST SENSE */
    call cdb_new
    movb $18, L_CDB+4(%bp)
    movw $7, L_XSTORE(%bp)          /* Fixed format through ASC/ASCQ. */
    pushw %ss
    popw %es
    leaw L_BUF(%bp), %di
    call atapi_cmd
    popw %di
    popw %es
    testb %ah, %ah
    jnz 8f
    movb L_BUF+2(%bp), %cl
    andb $0x0f, %cl                 /* Sense key. */
    movw L_BUF+12(%bp), %dx         /* DL: ASC, DH: ASCQ. */
    movb $RET_LOCKED, %ah
    cmpb $0x53, %dl                 /* Medium removal prevented. */
    jne 1f
    cmpb $0x02, %dh
    je 9f
    cmpb $0x04, %cl
    jne 9f
1:  movb $RET_CHANGED, %ah
    cmpb $0x06, %cl                 /* Unit attention. */
    je 2f
    cmpb $0x02, %cl                 /* Not ready. */
    jne 8f
    movb $RET_NOTREADY, %ah
    cmpb $0x3a, %dl
    jne 9f
    movb $RET_NOMEDIA, %ah
2:  call cd_index
    movb $1, %gs:R_CHANGED(%si)
    ret
8:  xorb %ah, %ah
9:  ret

/* AH=15h: removable drive without change line. */
cd_size:
    movb $1, %ah
    jmp finish_special

/* AH=42h-44h, 47h on 2048-byte blocks, as the core's extended_access. */
cd_read:
    movb $OP_READ, %cl
    jmp cd_access
cd_write:
    movb $OP_WRITE, %cl
    jmp cd_access
cd_verify:
    movb $OP_VERIFY, %cl
    jmp cd_access
cd_seek:
    movb $OP_SEEK, %cl
cd_access:
    movb %cl, L_OP(%bp)
    movw F_SI(%bp), %si
    cmpw $0xfff0, %si               /* The 16-byte packet must fit. */
    ja ret_param
    cmpb $16, %fs:(%si)
    jb ret_param
    cmpb $0, %fs:1(%si)
    jne ret_param
    cmpb $OP_WRITE, %cl             /* Write with verify is not advertised. */
    jne 1f
    cmpb $1, F_AL(%bp)
    ja cd_range
1:  movw %fs:2(%si), %cx
    cmpw $127, %cx
    ja cd_range
    testw %cx, %cx
    jz ret_ok
    cmpb $OP_VERIFY, L_OP(%bp)      /* Verify and seek have no buffer. */
    jae 2f
    cmpl $0xffffffff, %fs:4(%si)    /* Flat buffers are not advertised. */
    je cd_range
    /* As the core's process_op: at most 64 KiB, and a failure that moved
     * nothing reports a zero count. */
2:  movb $RET_BOUNDARY, %ah
    cmpw $32, %cx
    ja cd_none
    cmpb $OP_VERIFY, L_OP(%bp)      /* Verify and seek succeed. */
    jae ret_ok
    movb $RET_WRPROTECT, %ah
    cmpb $OP_WRITE, L_OP(%bp)
    je cd_none
    movl %fs:8(%si), %eax
    call cdb_read10
    shlw $10, %cx
    movw %cx, L_XSTORE(%bp)
    movw %fs:4(%si), %di
    movw %fs:6(%si), %es
    call atapi_cmd
    movw L_XWORDS(%bp), %cx         /* Complete blocks only. */
    shrw $10, %cx
    movw F_SI(%bp), %si
    testb %ah, %ah
    jz 3f
    cmpw %fs:2(%si), %cx
    jne 3f
cd_none:
    xorw %cx, %cx
3:  movw %cx, %fs:2(%si)
    testb %ah, %ah
    jz finish
cd_failed:
    pushw %ax                       /* Report what the sense data says. */
    call cd_sense
    popw %cx
    testb %ah, %ah
    jnz finish
    movb %ch, %ah
    jmp finish
cd_range:
    movw $0, %fs:2(%si)
    jmp ret_param

/* AH=45h: lock, unlock and status, counted per drive. */
cd_lock:
    call cd_index
    movb %gs:R_LOCKS(%si), %cl
    movb F_AL(%bp), %al
    cmpb $1, %al
    jb 1f
    je 2f
    cmpb $2, %al
    jne ret_param
    jmp 3f
1:  movb $1, F_AL(%bp)
    movb $RET_TOOMANYLOCKS, %ah
    cmpb $0xff, %cl
    je finish
    incb %gs:R_LOCKS(%si)
    jmp ret_ok
2:  movb $RET_NOTLOCKED, %ah
    testb %cl, %cl
    jz 4f
    decb %cl
    movb %cl, %gs:R_LOCKS(%si)
3:  xorb %ah, %ah
    testb %cl, %cl
    jz 4f
    movb $1, F_AL(%bp)
    jmp finish
4:  movb $0, F_AL(%bp)
    jmp finish

/* AH=46h: eject unless locked or vetoed by INT 15h AH=52h. */
cd_eject:
    cmpb $0, F_AL(%bp)
    jne ret_param
    call cd_index
    movb $RET_LOCKED, %ah
    cmpb $0, %gs:R_LOCKS(%si)
    jne finish
    movw $0x5200, %ax
    movb F_DL(%bp), %dl
    pushw %bx
    int $0x15
    popw %bx
    jc 1f
    testb %ah, %ah
    jz 2f
1:  cmpb $RET_INUSE, %ah
    je finish
    movb $RET_LOCKED, %ah
    jmp finish
2:  call cd_index                   /* The hook may have locked it. */
    movb $RET_LOCKED, %ah
    cmpb $0, %gs:R_LOCKS(%si)
    jne finish
    movw $2, L_CNT(%bp)
3:  movb $0x1b, %al                 /* START STOP UNIT: LoEj, stop. */
    call cdb_new
    movb $0x02, L_CDB+4(%bp)
    call atapi_cmd
    testb %ah, %ah
    jnz 4f
    call cd_index
    movb $1, %gs:R_CHANGED(%si)
    jmp ret_ok
4:  call cd_sense                   /* A pending change fails the first try. */
    cmpb $RET_LOCKED, %ah
    je finish
    cmpb $RET_NOMEDIA, %ah
    je finish
    cmpb $RET_CHANGED, %ah
    movb $RET_EJECTFAILED, %ah
    jne finish
    decw L_CNT(%bp)
    jnz 3b
    jmp finish

/* AH=48h: the generic table, then the disc's capacity if it can be read. */
cd_params:
    call edd_check_size
    movw $0x74, %fs:2(%si)          /* Removable, change line, lockable, max. */
    movl $0xffffffff, %eax
    movl %eax, %fs:4(%si)
    movl %eax, %fs:8(%si)
    movl %eax, %fs:12(%si)
    movl %eax, %fs:16(%si)
    movl %eax, %fs:20(%si)
    movw $2048, %fs:24(%si)
    call edd_tail
    movw $2, L_DONE(%bp)
1:  movb $0x25, %al                 /* READ CAPACITY (10) */
    call cdb_new
    movw $4, L_XSTORE(%bp)
    pushw %ss
    popw %es
    leaw L_BUF(%bp), %di
    call atapi_cmd
    testb %ah, %ah
    jz 2f
    call cd_sense                   /* Retry once after a unit attention. */
    cmpb $RET_CHANGED, %ah
    jne ret_ok
    decw L_DONE(%bp)
    jnz 1b
    jmp ret_ok
2:  cmpl $0x00080000, L_BUF+4(%bp)  /* 2048-byte blocks, big-endian. */
    jne ret_ok
    movl L_BUF(%bp), %eax
    xchgb %al, %ah
    roll $16, %eax
    xchgb %al, %ah
    incl %eax
    jz ret_ok                       /* Last block FFFFFFFFh: not current. */
    movw F_SI(%bp), %si
    movw $0x34, %fs:2(%si)          /* Removable, change line, lockable. */
    movl %eax, %fs:16(%si)
    movl $0, %fs:20(%si)
    jmp ret_ok

/* AH=49h: a change seen since the last call, or one the drive reports. */
cd_changed:
    call cd_index
    cmpb $0, %gs:R_CHANGED(%si)
    jne 2f
    xorb %al, %al                   /* TEST UNIT READY */
    call cdb_new
    call atapi_cmd
    testb %ah, %ah
    jz 1f
    call cd_sense
    cmpb $RET_CHANGED, %ah
    je 2f
    cmpb $RET_NOMEDIA, %ah
    je 2f
1:  xorb %ah, %ah
    jmp 3f
2:  movb $RET_CHANGED, %ah
3:  call cd_index
    movb $0, %gs:R_CHANGED(%si)
    jmp finish

/* AH=4Eh: only "disable DMA" (AL=06h), which PIO already satisfies. */
cd_config:
    cmpb $0x06, F_AL(%bp)
    jne ret_param
    movb $0, F_AL(%bp)
    jmp ret_ok

/* ESI/EDI/EDX: geometry of the emulated drive.  CF: not INT 13h CHS. */
emu_chs:
    movzbl %gs:R_EMU+E_SPT, %edx
    movl %edx, %esi
    shll $2, %esi
    andl $0x300, %esi
    movzbl %gs:R_EMU+E_CYL, %eax
    addl %eax, %esi
    incl %esi
    movzbl %gs:R_EMU+E_HEADS, %edi
    incl %edi
    andb $0x3f, %dl
    jmp legacy_chs_check

/*
 * L_CNT 512-byte sectors at L_LBA of the emulated drive, as the core's
 * cdemu_process_op: reads come from the image on the CD in BX, writes are
 * write-protected and verify succeeds.  AH: status, L_DONE: sectors.
 */
emu_op:
    movw $0, L_DONE(%bp)            /* A failure that moved nothing: none. */
    movb $RET_WRPROTECT, %ah
    cmpb $OP_WRITE, L_OP(%bp)
    je 3f
    movw L_CNT(%bp), %cx
    movw %cx, L_DONE(%bp)
    xorb %ah, %ah
    cmpb $OP_READ, L_OP(%bp)
    jne 3f
    movl L_LBA(%bp), %eax
    movw %ax, %dx
    andw $3, %dx                    /* Sectors before the first wanted. */
    shrl $2, %eax
    addl %gs:R_EMU+E_ILBA, %eax
    addw %dx, %cx
    addw $3, %cx
    shrw $2, %cx
    call cdb_read10
    movw %dx, %ax
    shlw $8, %ax
    movw %ax, L_XHEAD(%bp)
    movw L_CNT(%bp), %ax
    shlw $8, %ax
    movw %ax, L_XSTORE(%bp)
    pushw %dx
    call atapi_cmd
    popw %dx
    movw L_XWORDS(%bp), %cx         /* Sectors of the complete blocks. */
    shrw $10, %cx
    shlw $2, %cx
    subw %dx, %cx
    jae 1f
    xorw %cx, %cx
1:  cmpw L_CNT(%bp), %cx
    jb 2f
    xorw %cx, %cx                   /* Failed with the whole count: none. */
    testb %ah, %ah
    jnz 2f
    movw L_CNT(%bp), %cx
2:  movw %cx, L_DONE(%bp)
3:  ret

/* AH=05h on the emulated drive: validate, then write-protected. */
emu_format:
    call emu_chs
    movzbl F_CH(%bp), %eax
    cmpl %esi, %eax
    jae ret_param
    movzbl F_DH(%bp), %eax
    cmpl %edi, %eax
    jae ret_param
    movzbl F_AL(%bp), %eax
    testl %eax, %eax
    jz ret_param
    cmpl %edx, %eax
    ja ret_param
    movb $RET_WRPROTECT, %ah
    jmp finish

/* AH=08h on the emulated drive: the image's exact geometry. */
emu_geometry:
    call emu_chs
    jc ret_param
    movw %si, %ax
    decw %ax
    movb %al, F_CH(%bp)
    shrw $2, %ax
    andb $0xc0, %al
    orb %dl, %al
    movb %al, F_CL(%bp)
    movw %di, %ax
    decw %ax
    movb %al, F_DH(%bp)
    movb $0, F_AL(%bp)
    movb BDA_DRIVES, %al            /* Disks, this one included. */
    testb $0x80, F_DL(%bp)
    jnz geometry_done
    movzbw %gs:R_EMU+E_MEDIA, %ax
    shlw $1, %ax
    movw %ax, F_BX(%bp)
    movw $emu_dbt - _start, F_DI(%bp)
    movw %cs, F_ES(%bp)
    movb %gs:R_EQUIP, %ah           /* Floppies: real drives, then this. */
    xorb %al, %al
    testb $1, %ah
    jz 1f
    movb %ah, %al
    shrb $6, %al
    incb %al
1:  incb %al
    cmpb $2, %al
    jbe geometry_done
    movb $2, %al
    jmp geometry_done

/* AH=15h on the emulated drive. */
emu_size:
    testb $0x80, F_DL(%bp)
    jnz 1f
    movb $1, %ah                    /* Floppy without change line. */
    jmp finish_special
1:  call emu_chs
    jc ret_param
    movl %esi, %eax
    imull %edi, %eax
    imull %edx, %eax
    movw %ax, F_DX(%bp)
    shrl $16, %eax
    movw %ax, F_CX(%bp)
    movb $3, %ah
    jmp finish_special

/* AH=0Dh: hard disks only. */
emu_altreset:
    testb $0x80, F_DL(%bp)
    jz ret_param
    jmp ret_ok

/* AH=16h: an emulated floppy always reports a change. */
emu_changeline:
    testb $0x80, F_DL(%bp)
    jnz ret_param
    movb $RET_CHANGED, %ah
    jmp finish

/* Restore the drive numbering of the BIOS (DS zero, GS memory). */
emu_terminate:
    movb %gs:R_EMU+E_MEDIA, %al
    testb %al, %al
    jz 3f
    cmpb $4, %al
    jne 1f
    cmpb $0, BDA_DRIVES
    je 2f
    decb BDA_DRIVES
    jmp 2f
1:  movb BDA_EQUIP, %al
    andb $0x3e, %al
    orb %gs:R_EQUIP, %al
    movb %al, BDA_EQUIP
2:  movb $0, %gs:R_EMU+E_MEDIA
3:  ret

/* Geometry fixed by the floppy type in L_SPEC. */
floppy_geometry:
    movb $79, L_SPEC+E_CYL(%bp)
    movb $1, L_SPEC+E_HEADS(%bp)
    movb L_SPEC+E_MEDIA(%bp), %al
    movb $15, %cl                   /* 1.2 MB */
    cmpb $1, %al
    je 1f
    movb $18, %cl                   /* 1.44 MB */
    cmpb $2, %al
    je 1f
    movb $36, %cl                   /* 2.88 MB */
1:  movb %cl, L_SPEC+E_SPT(%bp)
    ret

/* Install the emulation in L_SPEC for the CD in BX, as cdemu_install. */
emu_install:
    call emu_terminate
    movb L_SPEC+E_MEDIA(%bp), %al
    testb %al, %al
    jz 2f
    cmpb $4, %al
    jne 1f
    incb BDA_DRIVES
    jmp 2f
1:  call floppy_geometry
    movb BDA_EQUIP, %al
    movb %al, %cl
    andb $0xc1, %cl
    movb %cl, %gs:R_EQUIP
    andb $0x3e, %al
    orb $0x01, %al                  /* One floppy, or two with a real one. */
    testb $1, %cl
    jz 3f
    orb $0x40, %al
3:  movb %al, BDA_EQUIP
2:  movw $0, L_SPEC+E_BUFSEG(%bp)
    pushw %ds
    pushw %es
    pushw %gs
    popw %es
    pushw %ss
    popw %ds
    leaw L_SPEC(%bp), %si
    movw $R_EMU, %di
    movw $E_LEN, %cx
    rep movsb
    popw %es
    popw %ds
    movw %bx, %gs:R_EMUCD
    ret

/* CF: 40:75 has no room for another disk (unless one is emulated). */
hd_room:
    cmpb $EXT_CD - 0x80, BDA_DRIVES
    jb 1f
    cmpb $4, %gs:R_EMU+E_MEDIA
    je 1f
    stc
    ret
1:  clc
    ret

/* AX segment, CX sectors: CF unless at 7C00h or above, inside base memory. */
load_range_ok:
    movzwl %ax, %eax
    shll $4, %eax
    cmpl $0x7c00, %eax
    jb 1f
    movzwl BDA_MEMKB, %edx
    shll $10, %edx
    cmpl $0xa0000, %edx
    jbe 2f
    movl $0xa0000, %edx
2:  subl %eax, %edx
    jbe 1f
    movzwl %cx, %eax
    shll $9, %eax
    cmpl %edx, %eax
    ja 1f
    clc
    ret
1:  stc
    ret

/* The El Torito boot record at DS:SI.  EAX: catalog LBA.  CF: invalid. */
check_boot_record:
    cmpb $0, (%si)
    jne 1f
    incw %si
    pushw %es
    pushw %cs
    popw %es
    movw $eltorito_id - _start, %di
    movw $eltorito_id_end - eltorito_id, %cx
    repe cmpsb
    popw %es
    jne 1f
    movl 0x47 - 31(%si), %eax
    clc
    ret
1:  stc
    ret

/* Copy the caller's El Torito packet (AL zero) to L_SPEC. */
copy_spec:
    cmpb $0, F_AL(%bp)
    jne ret_param
    movw F_SI(%bp), %si
    cmpw $0x10000 - E_LEN, %si
    ja ret_param
    pushw %ds
    pushw %es
    pushw %ss
    popw %es
    pushw %fs
    popw %ds
    leaw L_SPEC(%bp), %di
    movw $E_LEN, %cx
    rep movsb
    popw %es
    popw %ds
    ret

/* BX: the CD drive at the packet's controller and device.  CF: none. */
find_cd_spec:
    movzbw L_SPEC+E_CTRL(%bp), %ax
    shlw $1, %ax
    addw L_SPEC+E_DEVSPEC(%bp), %ax
    movw $cd_drives - _start, %bx
    movzbw %cs:cd_count, %cx
    testw %cx, %cx
    jz 2f
1:  movzbw %cs:D_CNTL(%bx), %dx
    cmpw %ax, %dx
    je 3f
    addw $D_SIZE, %bx
    loop 1b
2:  stc
3:  ret

/* AH=4Ah: initiate floppy or hard disk emulation without booting. */
et_initiate:
    call copy_spec
    cmpb $E_LEN, L_SPEC+E_SIZE(%bp)
    jne ret_param
    movb L_SPEC+E_MEDIA(%bp), %al
    decb %al
    cmpb $3, %al
    ja ret_param
    cmpl $0, L_SPEC+E_ILBA(%bp)
    je ret_param
    cmpw $1, L_SPEC+E_DEVSPEC(%bp)
    ja ret_param
    xorb %ah, %ah                   /* A: or C: */
    cmpb $3, %al
    jne 1f
    movb $0x80, %ah
1:  cmpb %ah, L_SPEC+E_DRIVE(%bp)
    jne ret_param
    call find_cd_spec
    jc ret_param
    cmpb $4, L_SPEC+E_MEDIA(%bp)
    jne 2f
    testb $0x3f, L_SPEC+E_SPT(%bp)
    jz ret_param
    call hd_room
    jc ret_param
    jmp 3f
2:  call floppy_geometry
3:  movzbl L_SPEC+E_SPT(%bp), %ecx  /* Read the last block the geometry covers. */
    movl %ecx, %eax
    shll $2, %eax
    andl $0x300, %eax
    movzbl L_SPEC+E_CYL(%bp), %edx
    addl %edx, %eax
    incl %eax
    movzbl L_SPEC+E_HEADS(%bp), %edx
    incl %edx
    imull %edx, %eax
    andl $0x3f, %ecx
    imull %ecx, %eax
    decl %eax
    shrl $2, %eax
    addl L_SPEC+E_ILBA(%bp), %eax
    jc ret_param
    movw $1, %cx
    call cdb_read10
    movw $1024, L_XHEAD(%bp)
    call atapi_cmd
    testb %ah, %ah
    jnz finish
    movl $0, L_SPEC+E_LOADSEG(%bp)  /* No load segment or count for 4Ah. */
    call emu_install
    jmp ret_ok

/* AH=4Bh: return the specification packet; AL=00h also terminates. */
et_status:
    cmpb $1, F_AL(%bp)
    ja ret_param
    movw F_SI(%bp), %di
    cmpw $0x10000 - E_LEN, %di
    ja ret_param
    cmpb $0, %gs:R_EMU+E_MEDIA
    je 1f
    movb F_DL(%bp), %al
    cmpb $0x7f, %al                 /* All drives. */
    je 1f
    cmpb %gs:R_EMU+E_DRIVE, %al
    jne ret_param
1:  pushw %ds
    pushw %es
    pushw %fs
    popw %es
    pushw %gs
    popw %ds
    movw $R_EMU, %si
    movw $E_LEN, %cx
    rep movsb
    popw %es
    popw %ds
    cmpb $0, F_AL(%bp)
    jne ret_ok
    call emu_terminate
    jmp ret_ok

/* AH=4Ch: load one block of an image and boot it (no return on success). */
et_boot:
    call copy_spec
    cmpb $E_LEN, L_SPEC+E_SIZE(%bp)
    jne ret_param
    cmpb $4, L_SPEC+E_MEDIA(%bp)
    ja ret_param
    cmpl $0, L_SPEC+E_ILBA(%bp)
    je ret_param
    movw L_SPEC+E_COUNT(%bp), %ax   /* One to four 512-byte sectors. */
    decw %ax
    cmpw $3, %ax
    ja ret_param
    cmpw $1, L_SPEC+E_DEVSPEC(%bp)
    ja ret_param
    call find_cd_spec
    jc ret_param
    movb L_SPEC+E_MEDIA(%bp), %ah
    movb $0x80, %al
    cmpb $4, %ah
    je 1f
    xorb %al, %al
    testb %ah, %ah
    jnz 1f
    movb %cs:D_CDIX(%bx), %al
    addb $EXT_CD, %al
1:  cmpb %al, L_SPEC+E_DRIVE(%bp)
    jne ret_param
    cmpb $4, %ah
    jne 2f
    testb $0x3f, L_SPEC+E_SPT(%bp)
    jz ret_param
2:  movw L_SPEC+E_LOADSEG(%bp), %ax
    testw %ax, %ax
    jnz 3f
    movw $0x07c0, %ax
    movw %ax, L_SPEC+E_LOADSEG(%bp)
3:  movw L_SPEC+E_COUNT(%bp), %cx
    call load_range_ok
    jc ret_param
    cmpb $4, L_SPEC+E_MEDIA(%bp)
    jne 4f
    call hd_room
    jc ret_param
4:  movl L_SPEC+E_ILBA(%bp), %eax
    movw $1, %cx
    call cdb_read10
    movw L_SPEC+E_COUNT(%bp), %ax
    shlw $8, %ax
    movw %ax, L_XSTORE(%bp)
    movw L_SPEC+E_LOADSEG(%bp), %es
    xorw %di, %di
    call atapi_cmd
    testb %ah, %ah
    jnz finish
    call emu_install
    /* As the core's INT 19h entry: a fresh stack and the image at seg:0. */
    movw L_SPEC+E_LOADSEG(%bp), %cx
    movb L_SPEC+E_DRIVE(%bp), %dl
    cli
    xorw %ax, %ax
    movw %ax, %ss
    movw $0x7000, %sp
    pushw %cs
    pushw $et_boot_return - _start
    pushw %cx
    pushw %ax
    call enter_image
et_boot_return:
    cli
    cld
    xorw %ax, %ax
    movw %ax, %ds
    movw %cs:ram_seg, %ax
    movw %ax, %gs
    call emu_terminate
    int $0x19

/*
 * Jump to the far address on the stack (above our return address) with
 * AX=AA55h, DL the boot drive and the other registers zero, as the core's
 * call_boot_entry; the image returns past it, to the address below.
 */
enter_image:
    popw %ax                        /* Our return address is not used. */
    movw $0xaa55, %ax
    xorw %bx, %bx
    xorw %cx, %cx
    xorw %si, %si
    xorw %di, %di
    xorw %bp, %bp
    movw %bx, %ds
    movw %bx, %es
    xorb %dh, %dh
    sti
    lret

/* AH=4Dh: return blocks of the boot catalog. */
et_catalog:
    cmpb $0, F_AL(%bp)
    jne ret_param
    movw F_SI(%bp), %si
    cmpw $0x10000 - 8, %si
    ja ret_param
    cmpb $8, %fs:(%si)
    jne ret_param
    movzbl %fs:1(%si), %eax
    testl %eax, %eax
    jz ret_param
    shll $11, %eax                  /* Bytes. */
    movzwl %fs:2(%si), %edx
    addl %eax, %edx                 /* The buffer offset must not wrap. */
    cmpl $0x10000, %edx
    ja ret_param
    movzwl %fs:4(%si), %edx
    shll $4, %edx
    movzwl %fs:2(%si), %ecx
    addl %ecx, %edx                 /* Linear buffer address. */
    cmpl $0x500, %edx
    jb ret_param
    movzwl BDA_MEMKB, %ecx
    shll $10, %ecx
    subl %edx, %ecx
    jbe ret_param
    cmpl %ecx, %eax
    ja ret_param
    addl %eax, %edx
    cmpl $0xa0000, %edx
    ja ret_param
    movb F_DL(%bp), %al
    cmpb $EXT_CD, %al
    jb 1f
    subb $EXT_CD, %al
    cmpb %cs:cd_count, %al
    jae ret_param
    movb $D_SIZE, %ah
    mulb %ah
    addw $cd_drives - _start, %ax
    movw %ax, %bx
    jmp 2f
1:  cmpb $0, %gs:R_EMU+E_MEDIA
    je ret_param
    cmpb %gs:R_EMU+E_DRIVE, %al
    jne ret_param
    movw %gs:R_EMUCD, %bx
2:  movw %bx, L_DRV(%bp)
    /* The descriptor goes through the caller's buffer: no bounce buffer. */
    movl $0x11, %eax
    movw $1, %cx
    call cdb_read10
    movw $1024, L_XSTORE(%bp)
    call catalog_buffer
    call atapi_cmd
    testb %ah, %ah
    jnz finish
    movw F_SI(%bp), %si
    pushw %ds
    movw %fs:4(%si), %ds
    movw %fs:2(%si), %si
    call check_boot_record
    popw %ds
    jc ret_param
    testl %eax, %eax
    jz ret_param
    movw F_SI(%bp), %si
    movzwl %fs:6(%si), %edx
    addl %edx, %eax
    jc ret_param
    movzbw %fs:1(%si), %cx
    movzwl %cx, %edx
    addl %eax, %edx                 /* Up to 2^32 exactly. */
    jnc 3f
    testl %edx, %edx
    jnz ret_param
3:  call cdb_read10
    shlw $10, %cx
    movw %cx, L_XSTORE(%bp)
    call catalog_buffer
    call atapi_cmd
    jmp finish
catalog_buffer:
    movw F_SI(%bp), %si
    movw %fs:2(%si), %di
    movw %fs:4(%si), %es
    ret

/*
 * BEV: boot the first CD with a bootable El Torito image, as the core's
 * boot_cdrom.  Returns to the BIOS if none boots or the image returns.
 */
bev_entry:
    pushw %bp
    movw %sp, %bp
    subw $(LOCALS - F_SAVED), %sp   /* The INT 13h frame's layout. */
    pushal
    pushw %ds
    pushw %es
    pushw %fs
    pushw %gs
    cld
    xorw %ax, %ax
    movw %ax, %ds
    movw %cs:ram_seg, %ax
    testw %ax, %ax
    jz 2f
    movw %ax, %gs
    movw $cd_drives - _start, %bx
    movzbw %cs:cd_count, %cx
1:  pushw %cx
    call cd_boot
    popw %cx
    jnc 2f
    addw $D_SIZE, %bx
    loop 1b
2:  popw %gs
    popw %fs
    popw %es
    popw %ds
    popal
    movw %bp, %sp
    popw %bp
    lret

/* Boot the CD in BX.  CF: not bootable; otherwise the image returned. */
cd_boot:
    movw $4, L_DONE(%bp)            /* Consume unit attentions first. */
1:  xorb %al, %al                   /* TEST UNIT READY */
    call cdb_new
    call atapi_cmd
    testb %ah, %ah
    jz 2f
    call cd_sense
    decw L_DONE(%bp)
    jnz 1b
2:  movl $0x11, %eax                /* Boot record volume descriptor. */
    call read_scratch
    jnz 9f
    movw $0x7c00, %si
    call check_boot_record
    jc 9f
    call read_scratch               /* Boot catalog. */
    jnz 9f
    cmpw $0x0001, 0x7c00            /* Validation entry: x86 platform, */
    jne 9f
    cmpw $0xaa55, 0x7c1e            /* key bytes, */
    jne 9f
    xorw %ax, %ax                   /* and a zero word sum. */
    movw $0x7c00, %si
    movw $16, %cx
3:  addw (%si), %ax
    addw $2, %si
    loop 3b
    testw %ax, %ax
    jnz 9f
    cmpb $0x88, 0x7c20              /* Bootable initial entry. */
    jne 9f
    movb 0x7c21, %al                /* Media type. */
    cmpb $4, %al
    ja 9f
    movw 0x7c26, %cx                /* Sectors to load. */
    testw %cx, %cx
    jz 9f
    movb $E_LEN, L_SPEC+E_SIZE(%bp)
    movb %al, L_SPEC+E_MEDIA(%bp)
    movw %cx, L_SPEC+E_COUNT(%bp)
    movw %cx, L_CNT(%bp)
    movl 0x7c28, %eax
    movl %eax, L_SPEC+E_ILBA(%bp)
    movl %eax, L_LBA(%bp)
    movw 0x7c22, %ax                /* Load segment. */
    testw %ax, %ax
    jnz 4f
    movw $0x07c0, %ax
4:  movw %ax, L_SPEC+E_LOADSEG(%bp)
    call load_range_ok
    jc 9f
    movzbw %cs:D_CNTL(%bx), %ax
    shrb $1, %al
    movb %al, L_SPEC+E_CTRL(%bp)
    adcb $0, %ah
    movb %ah, L_SPEC+E_DEVSPEC(%bp)
    movb $0, L_SPEC+E_DEVSPEC+1(%bp)
    movw L_SPEC+E_LOADSEG(%bp), %es
    xorw %di, %di
5:  movw L_CNT(%bp), %dx            /* 64 KiB, 32 blocks, at a time. */
    cmpw $128, %dx
    jbe 6f
    movw $128, %dx
6:  subw %dx, L_CNT(%bp)
    movw %dx, %cx
    addw $3, %cx
    shrw $2, %cx
    movl L_LBA(%bp), %eax
    call cdb_read10
    shlw $8, %dx
    movw %dx, L_XSTORE(%bp)
    pushw %es
    call atapi_cmd
    popw %es
    testb %ah, %ah
    jnz 9f
    movw %es, %ax
    addw $0x1000, %ax
    movw %ax, %es
    xorw %di, %di
    addl $32, L_LBA(%bp)
    cmpw $0, L_CNT(%bp)
    jne 5b
    movb L_SPEC+E_MEDIA(%bp), %al   /* The drive the image boots from. */
    xorb %dl, %dl
    cmpb $4, %al
    jb 7f
    movw L_SPEC+E_LOADSEG(%bp), %es /* Disk: geometry of partition 1's end. */
    movb %es:0x1c3, %ah
    movb %ah, L_SPEC+E_HEADS(%bp)
    movb %es:0x1c4, %ah
    movb %ah, L_SPEC+E_SPT(%bp)
    movb %es:0x1c5, %ah
    movb %ah, L_SPEC+E_CYL(%bp)
    movb $0x80, %dl
    jmp 8f
7:  testb %al, %al
    jnz 8f
    movb %cs:D_CDIX(%bx), %dl
    addb $EXT_CD, %dl
8:  movb %dl, L_SPEC+E_DRIVE(%bp)
    call emu_install
    movw L_SPEC+E_LOADSEG(%bp), %cx /* Canonical CS:IP, as the core. */
    movw %cx, %ax
    andw $0x0fff, %ax
    shlw $4, %ax
    andw $0xf000, %cx
    pushw %bp
    pushw %cs
    pushw $cd_boot_return - _start
    pushw %cx
    pushw %ax
    call enter_image
cd_boot_return:
    cli
    popw %bp
    cld
    xorw %ax, %ax
    movw %ax, %ds
    movw %cs:ram_seg, %ax
    movw %ax, %gs
    call emu_terminate
    clc
    ret
9:  stc
    ret

/* One block at LBA EAX into 0000:7C00.  ZF: read. */
read_scratch:
    movw $1, %cx
    call cdb_read10
    movw $1024, L_XSTORE(%bp)
    xorw %di, %di
    movw %di, %es
    movw $0x7c00, %di
    call atapi_cmd
    testb %ah, %ah
    ret

cd_dispatch:
    .byte 0x00
    .word ret_ok - _start
    .byte 0x01
    .word h_status - _start
    .byte 0x02
    .word chs_invalid - _start
    .byte 0x03
    .word chs_invalid - _start
    .byte 0x04
    .word chs_invalid - _start
    .byte 0x09
    .word ret_ok - _start
    .byte 0x0c
    .word ret_ok - _start
    .byte 0x10
    .word ret_ok - _start
    .byte 0x11
    .word ret_ok - _start
    .byte 0x14
    .word ret_ok - _start
    .byte 0x15
    .word cd_size - _start
    .byte 0x41
    .word h_edd_check - _start
    .byte 0x42
    .word cd_read - _start
    .byte 0x43
    .word cd_write - _start
    .byte 0x44
    .word cd_verify - _start
    .byte 0x45
    .word cd_lock - _start
    .byte 0x46
    .word cd_eject - _start
    .byte 0x47
    .word cd_seek - _start
    .byte 0x48
    .word cd_params - _start
    .byte 0x49
    .word cd_changed - _start
    .byte 0x4e
    .word cd_config - _start
    .byte 0xff
    .word ret_param - _start

emu_dispatch:
    .byte 0x00
    .word ret_ok - _start
    .byte 0x01
    .word h_status - _start
    .byte 0x02
    .word h_chs_read - _start
    .byte 0x03
    .word h_chs_write - _start
    .byte 0x04
    .word h_chs_verify - _start
    .byte 0x05
    .word emu_format - _start
    .byte 0x08
    .word emu_geometry - _start
    .byte 0x09
    .word ret_ok - _start
    .byte 0x0c
    .word ret_ok - _start
    .byte 0x0d
    .word emu_altreset - _start
    .byte 0x10
    .word ret_ok - _start
    .byte 0x11
    .word ret_ok - _start
    .byte 0x14
    .word ret_ok - _start
    .byte 0x15
    .word emu_size - _start
    .byte 0x16
    .word emu_changeline - _start
    .byte 0xff
    .word ret_param - _start

eltorito_dispatch:
    .byte 0x4a
    .word et_initiate - _start
    .byte 0x4b
    .word et_status - _start
    .byte 0x4c
    .word et_boot - _start
    .byte 0x4d
    .word et_catalog - _start
    .byte 0xff
    .word ret_param - _start

eltorito_id:
    .ascii "CD001"
    .byte 1
    .ascii "EL TORITO SPECIFICATION"
    .byte 0
eltorito_id_end:

/* The core's 1.44 MB diskette parameter table (AH=08h on an emulated A:). */
emu_dbt:
    .byte 0xaf, 0x02, 37, 0x02, 18, 0x1b, 0xff, 0x6c, 0xf6, 0x0f, 0x08
    .byte 79, 0, 4
