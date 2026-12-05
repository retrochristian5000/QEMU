# Windows 98 SYSTEM.INI diagnostic matrix

Scope: Windows 98 on the Pentium/PC TCG path. SYSTEM.INI is guest
configuration, not an emulator configuration file. Do not modify the
user's VM images during this audit. For a guest-side experiment, record
the original setting and change one variable per boot in a disposable
copy or snapshot. Keep the CPU, machine version, memory and device
configuration fixed. A successful workaround is not evidence of a
confirmed emulator defect.

## Documented Windows 98 switches

Microsoft KB Q181966 (Windows 98) and Q142544 (Windows 95/98) describe
the following isolation switches:

| Section/key or WIN switch | What to isolate | QEMU investigation |
| --- | --- | --- |
| [386Enh] EMMExclude=A000-FFFF, WIN /D:X | Suppresses unused upper-memory scanning | i440FX PAM, VGA aperture, option ROM mappings, E820/reservations |
| [386Enh] SystemROMBreakPoint=0, WIN /D:S | Avoids use of system ROM breakpoint space | F0000-FFFFF ROM reads, shadowing and breakpoint/exception handling |
| [386Enh] VirtualHDIRQ=0, WIN /D:V | Uses ROM disk-interrupt handling instead of virtualized route | IDE IRQ14/15, PIC, virtual interrupts, acknowledgement |
| [386Enh] 32BitDiskAccess=False, WIN /D:F | Compatibility-mode disk access | IDE PIO/DMA and BIOS versus protected-mode I/O |
| [386Enh] MaxPhysPage=8000 | Limit available physical pages to 128 MiB | BIOS memory enumeration, paging, guest memory limits |
| [vcache] MaxFileCache=65536 | Example cache ceiling of 64 MiB, in KiB | Distinguish guest cache pressure from host emulation problems |
| [boot] display.drv=vga.drv | Standard VGA troubleshooting driver | VGA legacy aperture, mode switches and display drivers |

The full A000-FFFF exclusion is diagnostic only; it can prevent
EMS/UMB allocation. Do not force EMMInclude over live device/ROM ranges.
The MaxPhysPage and MaxFileCache examples are optional, not default
settings or universal tuning recommendations. A 32-128 MiB guest can
serve as a controlled historical baseline. Preserve the user's
existing settings and restore them after each experiment.

The older Windows 3.1 Resource Kit Q83435 also describes EMMPageFrame,
EMMInclude and EMMSize. Do not assume all those entries have identical
Windows 98 behavior without version-specific evidence. EMS and XMS
settings for DOS drivers belong to CONFIG.SYS, not SYSTEM.INI.
Windows 98's protected-mode memory manager is a distinct layer.

## Existing tests and gaps

- emm386-pageframe: synthetic linear-to-RAM bank switching; alternate
  E0000h configuration, adjacent guards and all internal boundaries.
- cr3-tlb, a20-tlb: translation invalidation.
- vme-flags, pvi-flags, interrupt-gates, iret-legacy: virtual flag and
  interrupt semantics.
- rep-io: repeated port I/O.
- tests/qtest/i440fx-test.c: chipset configuration and memory mappings.

The EMS test does not verify actual Windows upper-memory scanning,
ROM shadowing, disk interrupts or VxD startup. Inspect chipset and
device behavior next if the corresponding single-variable test makes
a reproducible difference. No production CPU or device logic changed
without a demonstrated fault.

## Sources (archived Microsoft Knowledge Base)

- Q181966: https://helparchive.huntertur.net/document/106543
- Q142544: https://www.betaarchive.com/wiki/index.php?title=Microsoft_KB_Archive%2F142544
- Q71264: https://ftp.zx.net.nz/pub/archive/ftp.microsoft.com/MISC/KB/en-us/71/264.HTM
- Q181862: https://helparchive.huntertur.net/document/44885
- Q253912: https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/253912
- Q83435 (Windows 3.1 only): https://ftp.zx.net.nz/pub/archive/ftp.microsoft.com/MISC/KB/en-us/83/435.HTM

## PAM register fidelity

Intel 82441FX datasheet 290549-001 section 3.2.18 specifies the
PAM0 BIOS RE/WE field in bits 4-5 and two RE/WE pairs for PAM1-6.
The native strict-reserved-config policy now masks those registers
to 30h and 33h respectively, including post-load normalization.
Compatibility and derivative profiles retain their previous policy.
The i440fx qtests cover single-bit, byte, word and dword writes,
independent PAM3 windows and reset. This addresses configuration
readback fidelity, not a demonstrated Windows boot failure.

## SeaBIOS memory service audit

The pinned X86-Firmware fork already bounds legacy AH=88h/E801h memory
reports to contiguous usable ranges, handles A20 gate state, and
classifies PAM upper-memory blocks. INT 15h/E820h now additionally
rejects result buffers that would wrap a 16-bit segment during the
far copy. The same checked predicate retains the AH=87h descriptor-table
boundary policy. No valid E820 entry or UMB allocation policy changes.
The firmware regression checks all 65536 offsets for 20- and 48-byte
buffers. Standalone C predicate checks passed under UBSan; complete
firmware build and DOS/Windows boot tests remain outstanding.

Firmware commit: 13ed17c6b6a5cb7286e38ee9ba162af4da28e839

## SeaBIOS ATA and memory-service follow-up

The pinned X86-Firmware tree already validates INT 15h/87h descriptor
moves and reports contiguous legacy memory through AH=88h and E801h.
Those services, A20 and E820 are relevant to HIMEM/EMM386, but no
new memory-service defect was established in this pass.

The firmware update validates the supported 16-byte INT 13h EDD disk
address packet prefix before reading the request fields. It rejects
undersized, reserved-byte and segment-wrapping packets, checks the
entire non-seek sector range, and rejects the unadvertised flat-buffer
sentinel for transfers. ATA command setup failures report zero sectors;
DMA failures without reliable completion counts also report zero.
Successful transfers and the existing PIO partial-progress path retain
their count semantics. This affects firmware-mediated disk access, not
the Windows protected-mode IDE driver directly.

Firmware host regressions (from roms/seabios):
    python3 scripts/test-int13-packet.py
    python3 scripts/test-ata-command-count.py

These are mock-backed source-level tests, not full ROM/guest tests.
No Windows or DOS disk image was accessed. Full GNU firmware build and
Windows 98/EMM386 boot verification remain outstanding.

## ATAPI final DRQ word

A final ATAPI PIO data-in phase may report an odd byte count. The legacy
word data-port handler formerly refused the last read when only one
payload byte remained, leaving DRQ asserted indefinitely. It now returns
that byte in the low half of the word, zero padding in the high half,
and invokes normal completion without advancing past the data buffer.
This is confined to ATAPI replies, with no change to ATA sector writes,
DMA or AHCI transfer sizes. SeaBIOS already consumes odd reply tails
with a word read and retains only its low byte.

The ide-test /ide/cdrom/odd-drq regression checks INQUIRY allocation
lengths 1, 5, 35 and 13 (the last split into 6+6+1 byte phases), including
byte-count reporting, DRQ, INTRQ, completion reason and subsequent command
acceptance. A 36-byte even reply serves as a data reference. The test uses
a temporary synthetic image, not an installed guest. Full execution
remains outstanding.
