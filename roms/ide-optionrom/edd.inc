/* SPDX-License-Identifier: GPL-2.0-or-later */
/* EDD services, matching the core: AH=41h subset 1+2+4 (fixed disk access,
 * removable-media functions, EDD), packet transfers and the AH=48h table
 * through EDD 3.0.  FS is caller DS; SS:BP is the INT 13h frame. */
h_edd_check:
    cmpw $0x55aa, F_BX(%bp)
    jne ret_param
    movw $0xaa55, F_BX(%bp)
    movw $0x0007, F_CX(%bp)
    movb $0x30, %ah                 /* EDD 3.0 */
    jmp finish_special

h_edd_read:
    movb $OP_READ, %cl
    jmp edd_access
h_edd_write:
    movb $OP_WRITE, %cl
    jmp edd_access
h_edd_verify:
    movb $OP_VERIFY, %cl
    jmp edd_access
h_edd_seek:
    movb $OP_SEEK, %cl
edd_access:
    movb %cl, L_OP(%bp)
    movw F_SI(%bp), %si
    cmpw $0xfff0, %si               /* The 16-byte packet must fit. */
    ja ret_param
    cmpb $16, %fs:(%si)
    jb ret_param
    cmpb $0, %fs:1(%si)
    jne ret_param
    movw %fs:2(%si), %cx
    cmpw $127, %cx                  /* Basic packets carry at most 127. */
    ja edd_range
    movl %fs:8(%si), %eax
    movl %fs:12(%si), %edx
    cmpl %cs:D_SECT+4(%bx), %edx
    ja edd_range
    jb 1f
    cmpl %cs:D_SECT(%bx), %eax
    jae edd_range
1:  movl %eax, L_LBA(%bp)
    movw %dx, L_LBAH(%bp)
    movw %cx, L_CNT(%bp)
    cmpb $OP_SEEK, L_OP(%bp)
    je 2f
    movl %cs:D_SECT(%bx), %eax      /* Blocks left from the start block. */
    movzwl %cs:D_SECT+4(%bx), %edx
    subl L_LBA(%bp), %eax
    movzwl L_LBAH(%bp), %edi
    sbbl %edi, %edx
    jnz 2f
    movzwl %cx, %edi
    cmpl %eax, %edi
    ja edd_range
2:  cmpb $OP_VERIFY, L_OP(%bp)
    jae 3f
    testw %cx, %cx
    jz 3f
    cmpl $0xffffffff, %fs:4(%si)    /* Flat buffers are not advertised. */
    je edd_range
3:  testw %cx, %cx
    jz ret_ok
    cmpb $OP_SEEK, L_OP(%bp)
    je ret_ok
    movw %fs:4(%si), %di
    movw %fs:6(%si), %es
    call disk_op
    movw F_SI(%bp), %si
    movw L_DONE(%bp), %cx
    movw %cx, %fs:2(%si)
    jmp finish
edd_range:
    movw $0, %fs:2(%si)
    jmp ret_param

/* AH=48h: 26-byte EDD 1.x table, DPTE pointer (30), EDD 3.0 path (66/74). */
edd_parameters:
    call edd_check_size
    movzwl %cs:D_PHEAD(%bx), %eax
    movl %eax, %fs:8(%si)
    movzwl %cs:D_PSPT(%bx), %ecx
    movl %ecx, %fs:12(%si)
    /* Physical geometry is valid when it spans the whole disk. */
    xorw %di, %di
    cmpw $0, %cs:D_PCYL(%bx)
    je 2f
    testl %eax, %eax
    jz 2f
    testl %ecx, %ecx
    jz 2f
    cmpl $63, %ecx
    ja 2f
    mull %ecx
    movl $0x3fff, %ecx
    mull %ecx
    cmpl %cs:D_SECT+4(%bx), %edx
    ja 3f
    jb 2f
    cmpl %cs:D_SECT(%bx), %eax
    jb 2f
3:  movw $2, %di
2:  movw %di, %fs:2(%si)
    movl $0x3fff, %eax
    testw %di, %di
    jz 4f
    movzwl %cs:D_PCYL(%bx), %eax
4:  movl %eax, %fs:4(%si)
    movl %cs:D_SECT(%bx), %eax
    movl %eax, %fs:16(%si)
    movl %cs:D_SECT+4(%bx), %eax
    movl %eax, %fs:20(%si)
    movw $512, %fs:24(%si)
    call edd_tail
    jmp ret_ok

/* FS:SI: the caller's table, which must hold every byte returned. */
edd_check_size:
    movw F_SI(%bp), %si
    cmpw $0xfffe, %si
    ja ret_param
    movw %fs:(%si), %ax
    movw $26, %cx
    cmpw $30, %ax
    jb 1f
    movw $30, %cx
    cmpw $66, %ax
    jb 1f
    movw $66, %cx
    cmpw $74, %ax
    jne 1f
    movw $74, %cx
1:  cmpw $26, %ax
    jb ret_param
    movzwl %si, %edx                /* Every byte returned must fit. */
    movzwl %cx, %ecx
    addl %ecx, %edx
    cmpl $0x10000, %edx
    ja ret_param
    movw %ax, L_CNT(%bp)
    movw $26, %fs:(%si)
    ret

/* The DPTE pointer and EDD 3.0 device path, as the requested size allows. */
edd_tail:
    movw L_CNT(%bp), %ax
    cmpw $30, %ax
    jb 9f
    movw $30, %fs:(%si)
    leaw D_DPTE(%bx), %dx
    movw %dx, %fs:26(%si)
    movw %cs, %fs:28(%si)
    cmpw $66, %ax
    jb 9f
    movw $0xbedd, %fs:30(%si)
    movb $36, %cl
    cmpw $74, %ax
    jne 1f
    movb $44, %cl                   /* T13 EDD 3.0 layout. */
1:  movb %cl, %fs:32(%si)
    movb $0, %fs:33(%si)
    movw $0, %fs:34(%si)
    movl $0x20415349, %fs:36(%si)   /* "ISA " */
    movl $0x20415441, %fs:40(%si)   /* "ATA     " */
    movl $0x20202020, %fs:44(%si)
    cmpw $cd_drives - _start, %bx
    jb 5f
    movl $0x50415441, %fs:40(%si)   /* "ATAPI   " */
    movl $0x20202049, %fs:44(%si)
5:
    movzwl %cs:D_IO1(%bx), %edx
    movl %edx, %fs:48(%si)
    movl $0, %fs:52(%si)
    movzbl %cs:D_SLAVE(%bx), %edx
    movl %edx, %fs:56(%si)
    movl $0, %fs:60(%si)
    movw $35, %cx
    cmpw $74, %ax
    jne 6f
    movl $0, %fs:64(%si)
    movl $0, %fs:68(%si)
    movb $0, %fs:72(%si)
    movw $43, %cx
    jmp 7f
6:  movb $0, %fs:64(%si)
7:  leaw 30(%si), %di
    xorb %al, %al
8:  addb %fs:(%di), %al
    incw %di
    loop 8b
    negb %al
    movb %al, %fs:(%di)
9:  ret
