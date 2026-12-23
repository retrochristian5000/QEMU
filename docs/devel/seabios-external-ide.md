# External IDE firmware

The normal isapc BIOS explicitly retains CONFIG_ATA=y and remains the boot
default. The separately named seabios-128k-external-ide variant retains the 128 KiB capacity, option-ROM
discovery, core INT 13h services and floppy support, but omits the internal
ATA driver. QEMU's existing general option-ROM path publishes a supplied
image through fw_cfg genroms/. SeaBIOS already supports legacy BCV and
PnP BCV/BEV initialization and boot registration. No new private firmware ABI
is introduced.

## Build only

    make -C roms seabios-external-ide \
        SEABIOS_CROSS_PREFIX=/path/to/i386-none-elf-

Only the explicit seabios-external-ide target builds the second 128 KiB
core. The ordinary x86 build produces one 128 KiB BIOS and ide-isa.rom,
not both core variants. The experimental image does not replace bios.bin. CI checks the generated Kconfig and retained linker-script input
sections for ATA implementation helpers. Set SEABIOS_OUTPUT_DIR and SEABIOS_BUILD_ROOT to separate
directories if desired.

## Experimental use

    qemu-system-i386 -machine isapc \
        -bios /path/to/bios-128k-external-ide.bin \
        -option-rom /path/to/ide-isa.rom

The source-built x86 SeaBIOS target now also builds and installs
ide-isa.rom (make -C roms ide-option-rom builds it separately). It has a
checksummed ISA option-ROM header and two chained PnP headers: one with the
BCV, one with the CD boot BEV (SeaBIOS takes a BCV or a BEV from each
header). The BCV attaches only when no other fixed-disk provider is
registered (BDA disk count zero) and no CD drive answers at E0h, so it stays
inactive under the normal BIOS, whose ATA driver already owns the channels.

The BCV probes the primary and secondary channels (1F0h/3F6h, 170h/376h),
master then slave, with ATA IDENTIFY. ATA disks are numbered from 80h in
that order, as the core numbers them. ATAPI devices (the packet signature,
or IDENTIFY aborted with it) get IDENTIFY PACKET DEVICE; CD-ROM drives
(command set 5, 12- or 16-byte packets) are numbered from E0h, as the core
numbers them. For each disk the ROM records, as the core does:

- the capacity from IDENTIFY words 100-103 when LBA48 is valid, otherwise
  words 60-61 (at most 0FFFFFFFh);
- the physical CHS from words 1, 3 and 6;
- the logical CHS from QEMU's CMOS translation byte 39h (none, LBA, large,
  R-ECHS), using the same arithmetic and limits as the core;
- the cache flush command from word 83;
- an EDD 2.x DPTE, and fixed disk parameter tables for 80h and 81h
  (INT 41h and INT 46h, in the Phoenix translated form when the logical
  and physical geometry differ).

For each CD drive it builds the core's ATAPI DPTE (no LBA bit; removable,
ATAPI and IRQ-DRQ options). CD state that changes at run time (lock counts,
media-change latches, the El Torito specification packet) lives in 32 bytes
of permanent conventional memory from PMM, requested during the BCV; without
PMM the CD drives are not attached.

Only a BCV that attaches a drive sets the BDA control byte, installs INT 76h
and unmasks IRQ 14. The handler reports completion through INT 15h/AH=91h
and specifically acknowledges IRQ14 only if it is in service; chaining it
during secondary PIIX IDE IRQ15 must not clear that IRQ or the cascade.
PIIX3 channel decode and board-selected MBIRQ0 routing are initialized by
the motherboard BIOS PCI setup before the BCV; the legacy-port ROM does
not reprogram PCI configuration or override another controller's routing.

INT 13h for those drives implements the core's hard-disk set: reset (00h,
0Dh), status, CHS read/write/verify (02h-04h, up to 128 blocks, buffers may
cross 64 KiB), format check, geometry with one reserved cylinder and the
FDPT in ES:DI, drive ready, size, the EDD 3.0 installation check (subset 7),
packet read/write/verify/seek (up to 127 blocks), drive parameters with the
DPTE and the EDD 3.0 device path, and the lock, eject, media-change and
configuration answers for fixed disks. Status codes, partial counts and
error paths follow the core. Requests that end beyond LBA28 use the EXT
commands. A write that includes sector 0 is followed by the drive's cache
flush. Transfers use polled PIO with drive interrupts masked. Requests for
other drives go to the previous INT 13h handler unchanged.

For CD drives INT 13h implements the core's set on 2048-byte blocks: packet
reads (at most 64 KiB, else 09h), write protection, verify and seek, per-
drive locks (45h), eject through INT 15h AH=52h and START STOP UNIT (46h),
drive parameters with the disc capacity from READ CAPACITY (48h), the
media-change latch (49h) and 4Eh, with REQUEST SENSE turned into the core's
status codes (06h, 31h, AAh, B1h). The other functions fail as the core's do.

The BEV boots the first CD with a valid El Torito boot record and catalog,
as the core's boot_cdrom: no emulation (DL=E0h+), 1.2/1.44/2.88 MB floppy
emulation (the image becomes A:, the real A: becomes B:, 40:10 is adjusted)
and hard disk emulation (the image becomes 80h with the geometry of its
first partition, the other disks move up one, 40:75 counts it). The
emulated drive answers the old-style services (00h-16h) from the image;
AH=4Ah-4Dh initiate emulation, return or terminate it, boot a staged image
and return the boot catalog. If the image returns, the emulation ends and
the BIOS tries the next boot device. The core gives the BEV of an IDE
mass-storage PnP header the CD place in QEMU's CMOS boot order.

The ROM requires an i386 or later processor, 512-byte logical sectors and
writable option-ROM shadow during the BCV. It occupies 7.5 KiB of the 8 KiB
its linker script allows.

scripts/tests/test-ide-optionrom-parity.py runs the same INT 13h probe
(roms/ide-optionrom/tests/parity-probe.asm, nasm) under the normal 128 KiB
BIOS and under the external-IDE core plus this ROM, on disposable sparse
disks in five layouts: no translation, auto LBA, a 140 GiB LBA48 disk,
large and R-ECHS translation, a single disk, and a CD-ROM sharing a channel
with a disk. It requires identical results and identical host disk
contents after the probe's writes.

scripts/tests/test-ide-optionrom-cdrom.py does the same for CD drives: it
builds El Torito test CDs around roms/ide-optionrom/tests/cd-parity-probe.asm
and boots them under both BIOSes with no emulation, floppy emulation beside a
real floppy drive, hard disk emulation beside a real disk, and from a second
CD after a data CD. The probe exercises the CD services, the emulated drive,
the renumbered drives and AH=4Ah-4Dh, and the results must be identical.

Not yet covered, and so not yet a replacement for the normal BIOS:

- host-supplied logical geometry (fw_cfg bios-geometry, the lcyls/lheads/
  lsecs drive properties), which the core honours;
- DMA (the 128 KiB core does not use it either);
- native-mode PCI IDE controllers (compatibility-mode PIIX IDE uses the
  legacy ports above).

Measure raw core bytes, not the final fixed-size padded image. Separately
account for the expansion ROM and its conventional option-ROM allocation
below 1 MiB; moving bytes out of the core does not eliminate them from the
guest address space. No arbitrary reduction of the 128 KiB ROM capacity or
memory reservations is part of this experiment.

## Linker layout

The IDE ROM uses its own ide-rom.ld script, with an ELF32/i386 load segment
and both virtual and physical addresses at zero. ELF metadata remains outside
the loadable ROM section. The raw image contains only .text; linker assertions
check the entry offset, sector granularity, 8 KiB size limit and unexpected
code/data sections. GNU ld and LLD are tested independently. The script is a
link dependency, so layout edits do not reuse an outdated linked image.

The EDD 1.1 reference is T10 95-153r0, sections 3.1.1–3.2.8:
https://www.t10.org/ftp/t10/document.95/95-153r0.pdf
The EDD 3.0 table layout follows T13 D1386 and the core's fill_generic_edd().
