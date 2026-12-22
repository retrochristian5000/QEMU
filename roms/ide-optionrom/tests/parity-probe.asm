; SPDX-License-Identifier: GPL-2.0-or-later
; INT 13h hard-disk parity probe.  Boots from the first disk, exercises every
; hard disk the BIOS reports and prints one line per result to debugcon
; port 0x402.  scripts/tests/test-ide-optionrom-parity.py runs it under the
; core ATA driver and under the external-IDE core plus the IDE option ROM
; and requires identical output.  Write tests use disposable disks only.
bits 16
org 0x7c00
STAGE2 equ 32

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7c00
    sti
    mov ax, 0x0200 | STAGE2
    mov cx, 0x0002
    mov dx, 0x0080
    mov bx, 0x7e00
    int 0x13
    jc .f
    jmp 0:stage2
.f: mov si, m_lf
    call puts
    jmp halt
m_lf db 'PROBE: stage2 load failed', 10, 0
halt:
    mov si, m_done
    call puts
.h: cli
    hlt
    jmp .h
m_done db 'PROBE-DONE', 10, 0
puts:
    push ax
    push dx
    mov dx, 0x402
.l: lodsb
    test al, al
    jz .e
    out dx, al
    jmp .l
.e: pop dx
    pop ax
    ret
    times 446-($-$$) db 0
    ; one partition so DOS-style tools see a disk label
    db 0x80, 1, 1, 0, 0x06, 15, 63, 100
    dd 63, 100000
    times 48 db 0
    dw 0xaa55

; --------------------------------------------------------------- stage 2
stage2:
    mov si, m_start
    call puts
    ; number of hard disks
    mov ah, 0x08
    mov dl, 0x80
    int 0x13
    mov [ndisk], dl
    mov si, m_n
    call puts
    mov al, dl
    call puthex8
    call nl
    call global_state
    mov byte [drv], 0x80
.drives:
    mov al, [drv]
    sub al, 0x80
    cmp al, [ndisk]
    jae .done
    call test_drive
    inc byte [drv]
    jmp .drives
.done:
    ; a drive number past the last disk must fail
    mov ah, 0x08
    mov dl, [drv]
    int 0x13
    call save
    call tag
    mov si, s_08nx
    call line
    jmp halt

; ---------------------------------------------------------------
test_drive:
    ; AH=08 geometry
    mov ah, 0x08
    mov dl, [drv]
    xor di, di
    mov es, di
    int 0x13
    call save
    mov [r_es], es
    mov [r_di], di
    call tag
    mov si, s_08
    call line
    call tag
    mov si, s_esdi
    call puts
    mov ax, [r_es]
    or ax, [r_di]
    setnz al
    call puthex8
    mov al, ' '
    call putc
    les di, [r_di]
    call dump16
    call nl
    ; decode geometry: maxcyl, maxhead, spt
    mov al, [r_cx+1]
    mov ah, [r_cx]
    shr ah, 6
    mov [maxcyl], ax
    mov al, [r_dx+1]
    mov [maxhead], al
    mov al, [r_cx]
    and al, 0x3f
    mov [spt], al
    test byte [r_fl], 1
    jz .g
    ret                         ; no geometry: nothing more for this drive
.g:
    ; AH=15 type and size
    mov ah, 0x15
    mov dl, [drv]
    int 0x13
    call save
    call tag
    mov si, s_15
    call line
    ; AH=41
    mov ah, 0x41
    mov bx, 0x55aa
    mov dl, [drv]
    int 0x13
    call save
    call tag
    mov si, s_41
    call line
    mov [ext], byte 0
    test byte [r_fl], 1
    jnz .noext
    cmp word [r_bx], 0xaa55
    jne .noext
    mov byte [ext], 1
.noext:
    ; AH=48 with a 26-byte buffer
    push ds
    pop es
    mov di, edd
    mov cx, 0x22
    xor ax, ax
    rep stosw
    mov word [edd], 0x1a
    mov si, edd
    mov ah, 0x48
    mov dl, [drv]
    int 0x13
    call save
    call tag
    mov si, s_48
    call line
    call tag
    mov si, s_48t
    call puts
    mov ax, [edd]
    call puthex16
    mov al, ' '
    call putc
    mov ax, [edd+2]
    call puthex16
    mov al, ' '
    call putc
    mov eax, [edd+4]
    call puthex32
    mov al, '/'
    call putc
    mov eax, [edd+8]
    call puthex32
    mov al, '/'
    call putc
    mov eax, [edd+12]
    call puthex32
    mov al, ' '
    call putc
    mov eax, [edd+20]
    call puthex32
    mov eax, [edd+16]
    call puthex32
    mov al, ' '
    call putc
    mov ax, [edd+24]
    call puthex16
    call nl
    mov eax, [edd+16]
    mov [total], eax
    mov eax, [edd+20]
    mov [total+4], eax
    mov word [eddsz], 30
    call edd_params_sized
    mov word [eddsz], 66
    call edd_params_sized
    mov word [eddsz], 74
    call edd_params_sized
    mov word [eddsz], 25
    call edd_params_sized
    ; AH=41 without the signature
    mov ah, 0x41
    mov bx, 0x1234
    mov dl, [drv]
    int 0x13
    call save
    call tag
    mov si, s_41bad
    call line
    ; AH=4E AL=01
    mov ax, 0x4e01
    mov dl, [drv]
    int 0x13
    call save
    call tag
    mov si, s_4e01
    call line
    ; AH=05 format track 1 head 0, 63 sectors
    mov ax, 0x0505
    mov cx, 0x0101
    mov dh, 0
    mov dl, [drv]
    push ds
    pop es
    mov bx, edd
    int 0x13
    call save
    call tag
    mov si, s_05
    call line

    ; --- CHS reads
    mov word [c], 0
    mov byte [h], 0
    mov byte [s], 1
    mov byte [n], 1
    call chs_read
    mov word [c], 0
    mov byte [h], 1
    mov byte [s], 1
    mov byte [n], 1
    call chs_read
    mov word [c], 1
    mov byte [h], 0
    mov al, [spt]
    sub al, 1
    mov [s], al
    mov byte [n], 5             ; crosses a head boundary
    call chs_read
    mov ax, [maxcyl]
    mov [c], ax
    mov al, [maxhead]
    mov [h], al
    mov al, [spt]
    dec al
    mov [s], al
    mov byte [n], 2             ; last two addressable sectors
    call chs_read
    mov word [c], 3
    mov al, [maxhead]
    mov [h], al
    mov al, [spt]
    mov [s], al
    mov byte [n], 3             ; crosses a cylinder boundary
    call chs_read
    ; invalid CHS requests
    mov word [c], 0
    mov byte [h], 0
    mov byte [s], 0
    mov byte [n], 1
    call chs_read               ; sector 0
    mov byte [s], 1
    mov byte [n], 0
    call chs_read               ; count 0
    mov al, [maxhead]
    inc al
    jz .nohd
    mov [h], al
    mov byte [n], 1
    call chs_read               ; head past the last
.nohd:

    ; --- CHS write, read back
    mov word [c], 2
    mov byte [h], 1
    mov byte [s], 3
    mov byte [n], 2
    call fill_pattern
    call chs_write
    call chs_readback

    ; read crossing a 64 KiB boundary (2000:FE00, 2 sectors at LBA 0)
    call chs_regs_zero
    mov ax, 0x2000
    mov es, ax
    mov bx, 0xfe00
    mov ax, 0x0202
    int 0x13
    call save
    call tag
    mov si, s_02x
    call puts
    call regs
    push ds
    mov ax, 0x2fe0
    mov ds, ax
    xor si, si
    xor edx, edx
    mov cx, 256
.xc: rol edx, 5
    add edx, [si]
    add si, 4
    loop .xc
    pop ds
    mov si, s_ck
    call puts
    mov eax, edx
    call puthex32
    call nl
    ; 128-sector CHS read at 2000:0000
    call chs_regs_zero
    mov ax, 0x2000
    mov es, ax
    xor bx, bx
    mov ax, 0x0280
    int 0x13
    call save
    call tag
    mov si, s_02m
    call puts
    call regs
    test byte [r_fl], 1
    jnz .m1
    mov cx, 128
    call cksum_print
    jmp .m2
.m1: call nl
.m2:
    ; --- verify and seek
    mov ah, 0x04
    mov al, 2
    mov cx, 0x0203
    mov dh, 1
    mov dl, [drv]
    int 0x13
    call save
    call tag
    mov si, s_04
    call line
    mov ah, 0x0c
    mov cx, 0x0301
    mov dh, 0
    mov dl, [drv]
    int 0x13
    call save
    call tag
    mov si, s_0c
    call line
    mov bp, misc
.misc:
    mov ah, [bp]
    test ah, ah
    jz .misc_end
    mov [cur_ah], ah
    xor al, al
    mov dl, [drv]
    int 0x13
    call save
    call tag
    mov si, s_misc
    call puts
    mov al, [cur_ah]
    call puthex8
    call regs_nl
    inc bp
    jmp .misc
.misc_end:
    ; AH=00 reset, then AH=01 status
    mov ah, 0x00
    mov dl, [drv]
    int 0x13
    call save
    call tag
    mov si, s_00
    call line
    mov ah, 0x01
    mov dl, [drv]
    int 0x13
    call save
    call tag
    mov si, s_01
    call line

    cmp byte [ext], 0
    jne .edd
    ret
.edd:
    ; --- EDD reads
    mov dword [lba], 0
    mov dword [lba+4], 0
    mov word [cnt], 1
    call edd_read
    mov dword [lba], 1000
    mov word [cnt], 17
    call edd_read
    mov eax, [total]
    sub eax, 2
    mov [lba], eax
    mov eax, [total+4]
    sbb eax, 0
    mov [lba+4], eax
    mov word [cnt], 2
    call edd_read               ; last two sectors
    mov eax, [total]
    mov [lba], eax
    mov eax, [total+4]
    mov [lba+4], eax
    mov word [cnt], 1
    call edd_read               ; past the end
    mov eax, [total]
    dec eax
    mov [lba], eax
    mov eax, [total+4]
    sbb eax, 0
    mov [lba+4], eax
    mov word [cnt], 2
    call edd_read               ; runs off the end
    ; above LBA28 when the disk is that large
    cmp dword [total+4], 0
    jne .big
    cmp dword [total], 0x10000100
    jb .nobig
.big:
    mov dword [lba], 0x10000010
    mov dword [lba+4], 0
    mov word [cnt], 4
    call edd_read
    mov dword [lba], 0x10000040
    mov word [cnt], 3
    call fill_pattern
    call edd_write
    call edd_readback
.nobig:
    ; --- EDD write, read back
    mov dword [lba], 2000
    mov dword [lba+4], 0
    mov word [cnt], 3
    call fill_pattern
    call edd_write
    call edd_readback
    ; AH=44 verify, AH=47 seek
    mov dword [lba], 2000
    mov word [cnt], 3
    mov byte [dah], 0x44
    call edd_call
    call save
    call tag
    mov si, s_44
    call line
    mov byte [dah], 0x47
    call edd_call
    call save
    call tag
    mov si, s_47
    call line
    ; reserved packet byte must be rejected
    mov dword [lba], 0
    mov word [cnt], 1
    mov byte [dah], 0x42
    mov byte [dap_bad], 1
    call edd_call
    mov byte [dap_bad], 0
    call save
    call tag
    mov si, s_42bad
    call line
    ; flat buffer pointer must be rejected
    mov word [bufseg], 0xffff
    mov dword [lba], 0
    mov word [cnt], 1
    mov byte [dah], 0x42
    call edd_call_flat
    call save
    call tag
    mov si, s_42flat
    call puts
    call regs
    mov si, s_dc
    call puts
    mov ax, [dap+2]
    call puthex16
    call nl
    ; 128 blocks must be rejected
    mov word [bufseg], 0x2000
    mov word [cnt], 128
    call edd_call
    call save
    call tag
    mov si, s_42big
    call puts
    call regs
    mov si, s_dc
    call puts
    mov ax, [dap+2]
    call puthex16
    call nl
    ; 127 blocks
    mov word [cnt], 127
    call edd_read
    ; seek past the end
    mov eax, [total]
    mov [lba], eax
    mov eax, [total+4]
    mov [lba+4], eax
    mov word [cnt], 1
    mov byte [dah], 0x47
    call edd_call
    call save
    call tag
    mov si, s_47end
    call line
    ; AH=0D alternate reset
    mov ah, 0x0d
    mov dl, [drv]
    int 0x13
    call save
    call tag
    mov si, s_0d
    call line
    ret

; --------------------------------------------------------------- extras
global_state:
    mov si, s_glob
    call puts
    push ds
    xor ax, ax
    mov ds, ax
    mov al, [0x476]
    mov bl, [0x475]
    mov cx, [0x76*4]
    or cx, [0x76*4+2]
    pop ds
    call puthex8
    mov al, ' '
    call putc
    mov al, bl
    call puthex8
    mov al, ' '
    call putc
    mov al, cl
    or al, ch
    setnz al
    call puthex8
    mov al, ' '
    call putc
    in al, 0xa1
    and al, 0x40
    call puthex8
    in al, 0x21
    and al, 0x04
    call puthex8
    call nl
    mov si, s_f41
    call puts
    xor ax, ax
    mov es, ax
    les di, [es:0x41*4]
    call dump16
    call nl
    cmp byte [ndisk], 2
    jb .one
    mov si, s_f46
    call puts
    xor ax, ax
    mov es, ax
    les di, [es:0x46*4]
    call dump16
    call nl
.one:
    ret
; dump16: 16 bytes at ES:DI (nothing for a null pointer)
dump16:
    mov ax, es
    or ax, di
    jz .z
    mov cx, 16
.d: mov al, [es:di]
    call puthex8
    inc di
    loop .d
.z: ret
edd_params_sized:
    push ds
    pop es
    mov di, edd
    mov cx, 0x22
    mov ax, 0xeeee
    rep stosw
    mov ax, [eddsz]
    mov [edd], ax
    mov si, edd
    mov ah, 0x48
    mov dl, [drv]
    int 0x13
    call save
    call tag
    mov si, s_48s
    call puts
    mov ax, [eddsz]
    call puthex16
    call regs
    mov al, ' '
    call putc
    mov ax, [edd]
    call puthex16
    mov al, ' '
    call putc
    cmp word [edd], 30
    jb .n
    les di, [edd+26]
    call dump16
    mov al, ' '
    call putc
.n: push ds
    pop es
    mov di, edd+30
    mov cx, 44
.t: mov al, [es:di]
    call puthex8
    inc di
    loop .t
    call nl
    ret
chs_regs_zero:
    xor cx, cx
    inc cx
    xor dh, dh
    mov dl, [drv]
    ret
edd_call_flat:
    call edd_call.fill
    mov dword [dap+4], 0xffffffff
    jmp edd_call.go

; --------------------------------------------------------------- CHS
; chs_regs: CX/DX from [c],[h],[s], drive [drv]
chs_regs:
    mov ax, [c]
    mov ch, al
    mov cl, ah
    shl cl, 6
    or cl, [s]
    mov dh, [h]
    mov dl, [drv]
    ret
chs_read:
    call chs_regs
    mov ax, 0x2000
    mov es, ax
    xor bx, bx
    mov ah, 0x02
    mov al, [n]
    int 0x13
    call save
    call tag
    mov si, s_02
    call puts
    call chs_desc
    call regs
    test byte [r_fl], 1
    jnz .x
    movzx cx, byte [n]
    call cksum_print
    ret
.x: call nl
    ret
chs_desc:
    mov ax, [c]
    call puthex16
    mov al, '/'
    call putc
    mov al, [h]
    call puthex8
    mov al, '/'
    call putc
    mov al, [s]
    call puthex8
    mov al, '+'
    call putc
    mov al, [n]
    call puthex8
    mov al, ' '
    call putc
    ret
chs_write:
    call chs_regs
    mov ax, 0x3000
    mov es, ax
    xor bx, bx
    mov ah, 0x03
    mov al, [n]
    int 0x13
    call save
    call tag
    mov si, s_03
    call puts
    call chs_desc
    call regs_nl
    ret
chs_readback:
    call chs_regs
    mov ax, 0x2000
    mov es, ax
    xor bx, bx
    mov ah, 0x02
    mov al, [n]
    int 0x13
    call save
    movzx cx, byte [n]
    call compare_back
    ret

; --------------------------------------------------------------- EDD
edd_call:
    call .fill
    jmp .go
.fill:
    mov byte [dap], 0x10
    mov al, [dap_bad]
    mov [dap+1], al
    mov ax, [cnt]
    mov [dap+2], ax
    mov word [dap+4], 0
    mov ax, [bufseg]
    mov [dap+6], ax
    mov eax, [lba]
    mov [dap+8], eax
    mov eax, [lba+4]
    mov [dap+12], eax
    ret
.go:
    mov si, dap
    mov ah, [dah]
    xor al, al
    mov dl, [drv]
    int 0x13
    ret
edd_desc:
    mov eax, [lba+4]
    call puthex32
    mov eax, [lba]
    call puthex32
    mov al, '+'
    call putc
    mov ax, [cnt]
    call puthex16
    mov al, ' '
    call putc
    ret
edd_read:
    mov word [bufseg], 0x2000
    mov byte [dah], 0x42
    call edd_call
    call save
    call tag
    mov si, s_42
    call puts
    call edd_desc
    call regs
    mov si, s_dc
    call puts
    mov ax, [dap+2]
    call puthex16
    test byte [r_fl], 1
    jnz .x
    mov cx, [cnt]
    call cksum_print
    ret
.x: call nl
    ret
edd_write:
    mov word [bufseg], 0x3000
    mov byte [dah], 0x43
    call edd_call
    call save
    call tag
    mov si, s_43
    call puts
    call edd_desc
    call regs
    mov si, s_dc
    call puts
    mov ax, [dap+2]
    call puthex16
    call nl
    ret
edd_readback:
    mov word [bufseg], 0x2000
    mov byte [dah], 0x42
    call edd_call
    call save
    mov cx, [cnt]
    call compare_back
    ret

; fill_pattern: 0x3000:0 gets distinct bytes per drive/run/sector
fill_pattern:
    push es
    mov ax, 0x3000
    mov es, ax
    xor di, di
    mov cx, 64*256
    inc byte [wseq]
    mov al, [drv]
    mov ah, [wseq]
.f: stosw
    add al, 0x35
    adc ah, 0
    loop .f
    pop es
    ret
; compare_back: CX sectors at 2000:0 vs 3000:0
compare_back:
    call tag
    mov si, s_back
    call puts
    test byte [r_fl], 1
    jnz .bad
    push ds
    push es
    mov ax, 0x2000
    mov ds, ax
    mov ax, 0x3000
    mov es, ax
    xor si, si
    xor di, di
    shl cx, 8
    repe cmpsw
    pop es
    pop ds
    jne .bad
    mov si, s_ok
    call puts
    ret
.bad:
    mov si, s_bad
    call puts
    call regs_nl
    ret

; cksum_print: CX sectors at 2000:0
cksum_print:
    push es
    mov si, s_ck
    call puts
    mov ax, 0x2000
    mov es, ax
    xor di, di
    xor edx, edx
    shl cx, 7
.c: rol edx, 5
    add edx, [es:di]
    add di, 4
    loop .c
    mov eax, edx
    call puthex32
    call nl
    pop es
    ret

; --------------------------------------------------------------- output
save:
    pushf
    mov [r_ax], ax
    mov [r_bx], bx
    mov [r_cx], cx
    mov [r_dx], dx
    pop ax
    mov [r_fl], ax
    mov ax, [r_ax]
    ret
tag:
    push si
    mov si, s_d
    call puts
    mov al, [drv]
    call puthex8
    mov al, ' '
    call putc
    pop si
    ret
line:
    call puts
regs_nl:
    call regs
    jmp nl
regs:
    push si
    mov si, s_ax
    call puts
    mov ax, [r_ax]
    call puthex16
    mov si, s_bx
    call puts
    mov ax, [r_bx]
    call puthex16
    mov si, s_cx
    call puts
    mov ax, [r_cx]
    call puthex16
    mov si, s_dx
    call puts
    mov ax, [r_dx]
    call puthex16
    mov si, s_cf
    call puts
    mov al, [r_fl]
    and al, 1
    call puthex8
    pop si
    ret
putc:
    push dx
    mov dx, 0x402
    out dx, al
    pop dx
    ret
nl: push ax
    mov al, 10
    call putc
    pop ax
    ret
puthex32:
    push eax
    shr eax, 16
    call puthex16
    pop eax
puthex16:
    push ax
    mov al, ah
    call puthex8
    pop ax
puthex8:
    push ax
    shr al, 4
    call .n
    pop ax
    push ax
    and al, 15
    call .n
    pop ax
    ret
.n: add al, '0'
    cmp al, '9'
    jbe .o
    add al, 7
.o: jmp putc

misc db 0x09, 0x10, 0x11, 0x14, 0x05, 0x16, 0x45, 0x46, 0x49, 0x4e, 0x50, 0x0a, 0x0b, 0
m_start db 'PROBE: hard disk parity', 10, 0
m_n db 'disks=', 0
s_d db 'D', 0
s_08 db 'AH08', 0
s_08nx db 'AH08-next-drive', 0
s_15 db 'AH15', 0
s_41 db 'AH41', 0
s_48 db 'AH48', 0
s_48t db 'AH48-table ', 0
s_02 db 'AH02 ', 0
s_03 db 'AH03 ', 0
s_04 db 'AH04', 0
s_0c db 'AH0C', 0
s_misc db 'AH', 0
s_00 db 'AH00', 0
s_01 db 'AH01', 0
s_0d db 'AH0D', 0
s_42 db 'AH42 ', 0
s_43 db 'AH43 ', 0
s_44 db 'AH44', 0
s_47 db 'AH47', 0
s_42bad db 'AH42-reserved-byte', 0
s_back db 'readback ', 0
s_ok db 'OK', 10, 0
s_bad db 'BAD', 0
s_ck db ' CK=', 0
s_esdi db 'AH08-esdi ', 0
s_glob db 'BDA476/475 irq76 picmask ', 0
s_f41 db 'FDPT41 ', 0
s_f46 db 'FDPT46 ', 0
s_48s db 'AH48-size ', 0
s_41bad db 'AH41-nosig', 0
s_4e01 db 'AH4E01', 0
s_05 db 'AH05', 0
s_02x db 'AH02-64k-cross', 0
s_02m db 'AH02-128', 0
s_42flat db 'AH42-flat', 0
s_42big db 'AH42-128', 0
s_47end db 'AH47-end', 0
s_dc db ' dapcount=', 0
s_ax db ' ax=', 0
s_bx db ' bx=', 0
s_cx db ' cx=', 0
s_dx db ' dx=', 0
s_cf db ' cf=', 0
ndisk db 0
drv db 0
ext db 0
maxhead db 0
spt db 0
h db 0
s db 0
n db 0
dah db 0
dap_bad db 0
wseq db 0
cur_ah db 0
align 4
maxcyl dw 0
c dw 0
cnt dw 0
bufseg dw 0
r_ax dw 0
r_bx dw 0
r_cx dw 0
r_dx dw 0
r_fl dw 0
r_di dw 0
r_es dw 0
eddsz dw 0
lba dd 0, 0
total dd 0, 0
dap times 16 db 0
edd times 0x44 db 0
    times 512 + STAGE2*512 - ($-$$) db 0
