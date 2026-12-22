; SPDX-License-Identifier: GPL-2.0-or-later
; INT 13h CD-ROM parity probe.  The El Torito boot image on a test CD: run
; as a no-emulation image (DL=E0h), from an emulated floppy (DL=00h) or
; from an emulated hard disk (DL=80h).  It exercises the CD drive, the
; emulated drive, the drives renumbered around it and AH=4Ah-4Dh, and
; prints one line per result to debugcon port 0x402.
; scripts/tests/test-ide-optionrom-cdrom.py runs it under the core ATAPI
; driver and under the external-IDE core plus the IDE option ROM and
; requires identical output.  Sector 0 keeps 1BEh-1FDh free for a
; partition table; the rest of the probe follows in sectors 1-15.
bits 16
org 0x7c00
STAGE2 equ 15
BUF equ 0x2000                      ; Transfer buffer (64 KiB at most).
PKT equ 0x1e00                      ; Packets and tables.
FLOPPY_LBA equ 2000                 ; 1.44 MB image on every test CD.

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7000
    sti
    cld
    cmp dl, 0xe0                    ; No emulation: the whole image is loaded.
    jae loaded
    mov ax, 0x0200 | STAGE2         ; Emulated drive: read sectors 1-15.
    mov cx, 0x0002
    xor dh, dh
    mov bx, 0x7e00
    int 0x13
    jc load_failed
loaded:
    mov [bootdrv], dl               ; In sector 1: store it once loaded.
    jmp main
load_failed:
    mov dx, 0x402
    mov al, '!'
    out dx, al
    hlt
    jmp load_failed
    times 0x1be-($-$$) db 0
    times 64 db 0                   ; Partition table (hard disk image).
    dw 0xaa55

; ---------------------------------------------------------------------
%macro INT13 6                      ; tag, AX, BX, CX, DX, SI
    mov word [tagptr], %%tag        ; Printed after the call, in one line.
    mov ax, %2
    mov bx, %3
    mov cx, %4
    mov dx, %5
    mov si, %6
    xor di, di
    push ds
    pop es
    int 0x13
    call report
    jmp %%done
%%tag: db '|', %1, 0
%%done:
%endmacro

%macro DUMP 3                       ; tag, address, length
    mov si, %%tag
    call puts
    mov si, %2
    mov cx, %3
    call dump
    jmp %%done
%%tag: db '|', %1, 0
%%done:
%endmacro

%macro PACKET 4                     ; count, LBA, offset, segment: AH=42h-47h
    mov byte [PKT], 16
    mov byte [PKT+1], 0
    mov word [PKT+2], %1
    mov word [PKT+4], %3
    mov word [PKT+6], %4
    mov dword [PKT+8], %2
    mov dword [PKT+12], 0
%endmacro

main:
    mov si, msg_begin
    call puts
    mov al, [bootdrv]
    call hexb
    call newline
    call bda
    mov al, [bootdrv]
    cmp al, 0xe0
    jae noemu
    test al, al
    jz floppy
    jmp harddisk

; --- No emulation: the CD services, then AH=4Ah on a floppy image. ---
noemu:
    call cd_tests
    call status_packet
    ; 4Ah: emulate the floppy image on this CD as A:, without booting.
    mov di, PKT+0x40
    mov byte [di], 0x13
    mov byte [di+1], 2              ; 1.44 MB
    mov byte [di+2], 0
    mov byte [di+3], 1              ; Secondary controller,
    mov dword [di+4], FLOPPY_LBA
    mov word [di+8], 0              ; master.
    mov dword [di+10], 0
    mov dword [di+14], 0
    mov byte [di+18], 0
    INT13 '4A init', 0x4a00, 0, 0, 0xe0, PKT+0x40
    call bda
    call floppy_reads
    INT13 '4B term', 0x4b00, 0, 0, 0x0000, PKT+0x60
    DUMP '4B pkt', PKT+0x60, 19
    call bda
    INT13 '4A again', 0x4a00, 0, 0, 0xe0, PKT+0x40
    INT13 '4B term', 0x4b00, 0, 0, 0x007f, PKT+0x60
    mov byte [PKT+0x42], 0x80
    INT13 '4A wrong A:', 0x4a00, 0, 0, 0xe0, PKT+0x40
    mov byte [PKT+0x42], 0
    mov byte [PKT+0x43], 3
    INT13 '4A no drive', 0x4a00, 0, 0, 0xe0, PKT+0x40
    call eject_tests
    jmp done

; --- Floppy emulation: A: is the image, the real A: is B:. ---
floppy:
    call floppy_reads
    INT13 '08 B:', 0x0800, 0, 0, 0x0001, 0
    INT13 '08 none', 0x0800, 0, 0, 0x0002, 0
    INT13 '02 B:', 0x0201, BUF, 0x0001, 0x0001, 0
    DUMP 'B: data', BUF, 16
    INT13 '02 none', 0x0201, BUF, 0x0001, 0x0002, 0
    call status_packet
    call cd_tests
    INT13 '4B wrong', 0x4b00, 0, 0, 0x0080, PKT+0x60
    INT13 '4B term', 0x4b00, 0, 0, 0x0000, PKT+0x60
    DUMP '4B pkt', PKT+0x60, 19
    call bda
    INT13 '08 A: after', 0x0800, 0, 0, 0x0000, 0
    INT13 '4B after', 0x4b01, 0, 0, 0x007f, PKT+0x60
    DUMP '4B pkt', PKT+0x60, 19
    jmp done

; --- Hard disk emulation: 80h is the image, the real disk is 81h. ---
harddisk:
    INT13 '08 emu', 0x0800, 0, 0, 0x0080, 0
    INT13 '15 emu', 0x1500, 0, 0, 0x0080, 0
    INT13 '10 emu', 0x1000, 0, 0, 0x0080, 0
    INT13 '0D emu', 0x0d00, 0, 0, 0x0080, 0
    INT13 '16 emu', 0x1600, 0, 0, 0x0080, 0
    INT13 '02 emu', 0x0201, BUF, 0x0001, 0x0080, 0
    DUMP 'emu s0', BUF+0x1be, 16
    INT13 '02 emu h1', 0x0202, BUF, 0x0001, 0x0180, 0
    DUMP 'emu h1', BUF, 8
    DUMP 'emu h1+1', BUF+512, 8
    INT13 '02 emu end', 0x0201, BUF, 0x033f, 0x0f80, 0
    DUMP 'emu end', BUF, 8
    INT13 '02 emu past', 0x0202, BUF, 0x033f, 0x0f80, 0
    INT13 '03 emu', 0x0301, BUF, 0x0001, 0x0080, 0
    INT13 '41 emu', 0x4100, 0x55aa, 0, 0x0080, 0
    INT13 '08 disk', 0x0800, 0, 0, 0x0081, 0
    INT13 '15 disk', 0x1500, 0, 0, 0x0081, 0
    INT13 '02 disk', 0x0201, BUF, 0x0001, 0x0081, 0
    DUMP 'disk s0', BUF, 16
    INT13 '41 disk', 0x4100, 0x55aa, 0, 0x0081, 0
    mov word [PKT+0x80], 74
    INT13 '48 disk', 0x4800, 0, 0, 0x0081, PKT+0x80
    call edd_dump
    INT13 '08 none', 0x0800, 0, 0, 0x0082, 0
    call status_packet
    INT13 '41 cd', 0x4100, 0x55aa, 0, 0x00e0, 0
    INT13 '4B wrong', 0x4b01, 0, 0, 0x0000, PKT+0x60
    INT13 '4B term', 0x4b00, 0, 0, 0x0080, PKT+0x60
    DUMP '4B pkt', PKT+0x60, 19
    call bda
    INT13 '08 80 after', 0x0800, 0, 0, 0x0080, 0
    INT13 '02 80 after', 0x0201, BUF, 0x0001, 0x0080, 0
    DUMP 'disk s0', BUF, 16
    jmp done

done:
    mov si, msg_done
    call puts
    call newline
.halt:
    cli
    hlt
    jmp .halt

; --- Reads and parameters of the emulated floppy A:. ---
floppy_reads:
    INT13 '08 A:', 0x0800, 0, 0, 0x0000, 0
    mov si, msg_dbt                 ; The diskette table at ES:DI.
    call puts
    push ds
    push es
    pop ds
    mov si, di
    mov cx, 14
    call dump
    pop ds
    INT13 '15 A:', 0x1500, 0, 0, 0x0000, 0
    INT13 '16 A:', 0x1600, 0, 0, 0x0000, 0
    INT13 '0D A:', 0x0d00, 0, 0, 0x0000, 0
    INT13 '10 A:', 0x1000, 0, 0, 0x0000, 0
    INT13 '00 A:', 0x0000, 0, 0, 0x0000, 0
    INT13 '02 s20', 0x0201, BUF, 0x0014, 0x0000, 0  ; Sector 20 = LBA 19.
    INT13 '01 A:', 0x0100, 0, 0, 0x0000, 0
    INT13 '02 lba5x3', 0x0203, BUF, 0x0006, 0x0000, 0
    DUMP 'lba5', BUF, 4
    DUMP 'lba6', BUF+512, 4
    DUMP 'lba7', BUF+1024, 4
    INT13 '02 head1', 0x0224, BUF, 0x0001, 0x0000, 0
    DUMP 'h1 first', BUF, 4
    DUMP 'h1 last', BUF+35*512, 4
    INT13 '02 cyl79', 0x0201, BUF, 0x4f12, 0x0100, 0
    DUMP 'c79 last', BUF, 4
    INT13 '02 cyl80', 0x0201, BUF, 0x5001, 0x0000, 0
    INT13 '02 count0', 0x0200, BUF, 0x0001, 0x0000, 0
    INT13 '02 sect0', 0x0201, BUF, 0x0000, 0x0000, 0
    INT13 '02 sect19', 0x0201, BUF, 0x0013, 0x0000, 0
    INT13 '03 A:', 0x0301, BUF, 0x0001, 0x0000, 0
    INT13 '04 A:', 0x0402, BUF, 0x0001, 0x0000, 0
    INT13 '05 A:', 0x0512, BUF, 0x0000, 0x0000, 0
    INT13 '05 bad', 0x0500, BUF, 0x0000, 0x0000, 0
    INT13 '41 A:', 0x4100, 0x55aa, 0, 0x0000, 0
    INT13 '20 A:', 0x2000, 0, 0, 0x0000, 0
    call bda
    ret

; --- The CD drive at E0h. ---
cd_tests:
    INT13 '41', 0x4100, 0x55aa, 0, 0x00e0, 0
    INT13 '41 nosig', 0x4100, 0, 0, 0x00e0, 0
    mov word [PKT+0x80], 26
    INT13 '48 26', 0x4800, 0, 0, 0x00e0, PKT+0x80
    call edd_dump
    mov word [PKT+0x80], 30
    INT13 '48 30', 0x4800, 0, 0, 0x00e0, PKT+0x80
    call edd_dump
    mov word [PKT+0x80], 66
    INT13 '48 66', 0x4800, 0, 0, 0x00e0, PKT+0x80
    call edd_dump
    mov word [PKT+0x80], 74
    INT13 '48 74', 0x4800, 0, 0, 0x00e0, PKT+0x80
    call edd_dump
    mov word [PKT+0x80], 20
    INT13 '48 20', 0x4800, 0, 0, 0x00e0, PKT+0x80
    PACKET 1, 16, BUF, 0
    INT13 '42 pvd', 0x4200, 0, 0, 0x00e0, PKT
    DUMP 'count', PKT+2, 2
    DUMP 'pvd', BUF, 8
    PACKET 2, 17, BUF, 0
    INT13 '42 two', 0x4200, 0, 0, 0x00e0, PKT
    DUMP 'count', PKT+2, 2
    DUMP 'brvd', BUF, 8
    DUMP 'term', BUF+2048, 8
    PACKET 0, 16, BUF, 0
    INT13 '42 zero', 0x4200, 0, 0, 0x00e0, PKT
    PACKET 33, 16, BUF, 0
    INT13 '42 33', 0x4200, 0, 0, 0x00e0, PKT
    DUMP 'count', PKT+2, 2
    PACKET 128, 16, BUF, 0
    INT13 '42 128', 0x4200, 0, 0, 0x00e0, PKT
    DUMP 'count', PKT+2, 2
    PACKET 1, 16, 0xffff, 0xffff
    INT13 '42 flat', 0x4200, 0, 0, 0x00e0, PKT
    DUMP 'count', PKT+2, 2
    PACKET 1, 0x7fffffff, BUF, 0
    INT13 '42 past end', 0x4200, 0, 0, 0x00e0, PKT
    DUMP 'count', PKT+2, 2
    PACKET 1, 16, BUF, 0
    INT13 '43', 0x4300, 0, 0, 0x00e0, PKT
    DUMP 'count', PKT+2, 2
    PACKET 1, 16, BUF, 0
    INT13 '43 al2', 0x4302, 0, 0, 0x00e0, PKT
    DUMP 'count', PKT+2, 2
    PACKET 4, 16, BUF, 0
    INT13 '44', 0x4400, 0, 0, 0x00e0, PKT
    DUMP 'count', PKT+2, 2
    PACKET 4, 16, BUF, 0
    INT13 '47', 0x4700, 0, 0, 0x00e0, PKT
    DUMP 'count', PKT+2, 2
    INT13 '45 status', 0x4502, 0, 0, 0x00e0, 0
    INT13 '45 lock', 0x4500, 0, 0, 0x00e0, 0
    INT13 '45 lock', 0x4500, 0, 0, 0x00e0, 0
    INT13 '45 status', 0x4502, 0, 0, 0x00e0, 0
    INT13 '46 locked', 0x4600, 0, 0, 0x00e0, 0
    INT13 '45 unlock', 0x4501, 0, 0, 0x00e0, 0
    INT13 '45 unlock', 0x4501, 0, 0, 0x00e0, 0
    INT13 '45 unlock', 0x4501, 0, 0, 0x00e0, 0
    INT13 '45 bad', 0x4503, 0, 0, 0x00e0, 0
    INT13 '46 al1', 0x4601, 0, 0, 0x00e0, 0
    INT13 '49', 0x4900, 0, 0, 0x00e0, 0
    INT13 '49 again', 0x4900, 0, 0, 0x00e0, 0
    INT13 '4E 06', 0x4e06, 0, 0, 0x00e0, 0
    INT13 '4E 01', 0x4e01, 0, 0, 0x00e0, 0
    INT13 '00', 0x0000, 0, 0, 0x00e0, 0
    INT13 '01', 0x0100, 0, 0, 0x00e0, 0
    INT13 '02', 0x0201, BUF, 0x0001, 0x00e0, 0
    INT13 '05', 0x0501, BUF, 0x0001, 0x00e0, 0
    INT13 '08', 0x0800, 0, 0, 0x00e0, 0
    INT13 '09', 0x0900, 0, 0, 0x00e0, 0
    INT13 '0D', 0x0d00, 0, 0, 0x00e0, 0
    INT13 '10', 0x1000, 0, 0, 0x00e0, 0
    INT13 '15', 0x1500, 0, 0, 0x00e0, 0
    INT13 '16', 0x1600, 0, 0, 0x00e0, 0
    INT13 '20', 0x2000, 0, 0, 0x00e0, 0
    INT13 'E1', 0x4100, 0x55aa, 0, 0x00e1, 0
    ; 4Dh: the boot catalog, and its checks.
    mov dword [PKT+0x20], 0x00000108  ; Size 8, one block,
    mov dword [PKT+0x22], BUF         ; at 0000:2000,
    mov word [PKT+0x26], 0            ; from the catalog's first block.
    INT13 '4D', 0x4d00, 0, 0, 0x00e0, PKT+0x20
    DUMP 'catalog', BUF, 48
    mov word [PKT+0x26], 0x4000
    INT13 '4D past', 0x4d00, 0, 0, 0x00e0, PKT+0x20
    mov byte [PKT+0x20], 7
    INT13 '4D size', 0x4d00, 0, 0, 0x00e0, PKT+0x20
    mov byte [PKT+0x20], 8
    mov word [PKT+0x26], 0
    mov word [PKT+0x22], 0x400
    INT13 '4D low', 0x4d00, 0, 0, 0x00e0, PKT+0x20
    INT13 '4D al', 0x4d01, 0, 0, 0x00e0, PKT+0x20
    call bda
    ret

; --- Eject last: the disc is gone afterwards. ---
eject_tests:
    INT13 '46', 0x4600, 0, 0, 0x00e0, 0
    INT13 '49 ejected', 0x4900, 0, 0, 0x00e0, 0
    INT13 '49 again', 0x4900, 0, 0, 0x00e0, 0
    PACKET 1, 16, BUF, 0
    INT13 '42 no disc', 0x4200, 0, 0, 0x00e0, PKT
    DUMP 'count', PKT+2, 2
    mov word [PKT+0x80], 74
    INT13 '48 no disc', 0x4800, 0, 0, 0x00e0, PKT+0x80
    call edd_dump
    INT13 '46 no disc', 0x4600, 0, 0, 0x00e0, 0
    ret

; AH=4Bh AL=01h for all drives.
status_packet:
    mov cx, 19
    mov di, PKT+0x60
    mov al, 0xcc
    rep stosb
    INT13 '4B status', 0x4b01, 0, 0, 0x007f, PKT+0x60
    DUMP '4B pkt', PKT+0x60, 19
    ret

; The AH=48h table without its DPTE pointer, then the DPTE contents.
edd_dump:
    DUMP 'edd', PKT+0x80, 26
    cmp word [PKT+0x80], 30
    jb .done
    DUMP 'edd3', PKT+0x80+30, 44
    push ds
    lds si, [PKT+0x80+26]
    mov ax, ds
    pop ds
    cmp ax, 0xffff
    je .done
    push si
    mov si, msg_dpte
    call puts
    pop si
    push ds
    mov ds, ax
    mov cx, 16
    call dump
    pop ds
.done:
    ret

; Equipment flags, disk count and both status bytes.
bda:
    mov si, msg_bda
    call puts
    mov al, [0x410]
    call hexb
    mov al, [0x475]
    call hexb
    mov al, [0x441]
    call hexb
    mov al, [0x474]
    call hexb
    jmp newline

; --- Output to port 0x402. ---
report:
    pushf
    push dx
    push cx
    push bx
    push ax
    mov si, [tagptr]
    call puts
    mov si, msg_ax
    call puts
    pop ax
    call hexw
    pop ax
    call hexw
    pop ax
    call hexw
    pop ax
    call hexw
    pop ax
    and al, 1
    call hexb
    jmp newline

; CX bytes at DS:SI.
dump:
    mov al, ':'
    call putc
.next:
    lodsb
    call hexb
    loop .next
    jmp newline

puts:
    lodsb
    test al, al
    jz .done
    call putc
    jmp puts
.done:
    ret

hexw:
    xchg al, ah
    call hexb2
    xchg al, ah
hexb:
    push ax
    mov al, ' '
    call putc
    pop ax
hexb2:
    push ax
    shr al, 4
    call hexn
    pop ax
    push ax
    call hexn
    pop ax
    ret
hexn:
    and al, 15
    add al, '0'
    cmp al, '9'
    jbe putc
    add al, 7
putc:
    push dx
    mov dx, 0x402
    out dx, al
    pop dx
    ret
newline:
    mov al, 10
    jmp putc

bootdrv: db 0
tagptr: dw 0
msg_dbt: db '|dbt', 0
msg_begin: db 10, 'CD: PROBE boot drive', 0
msg_done: db 'CD: PROBE-DONE', 0
msg_ax: db ' =', 0
msg_bda: db 'CD: BDA 410/475/441/474', 0
msg_dpte: db '|dpte', 0
    times (STAGE2 + 1) * 512 - ($-$$) db 0
