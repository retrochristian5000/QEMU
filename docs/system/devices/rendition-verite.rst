Rendition Vérité and Sierra Screamin' 3D
======================================

Sierra On-Line marketed the Screamin' 3D in 1996 with a Rendition
Vérité V1000 controller and 4 MiB of EDO memory. It is unrelated
to the Sierra Semiconductor SC15064 Falcon/64 compatibility
device already in this fork. Other V1000 boards include Creative
3D Blaster PCI, Canopus Total3D and Intergraph Reactor. Creative's
Cirrus-based Graphics Blaster 3D is a different product.

The V1000 (PCI 1163:0001) is a programmable VGA/2D/3D accelerator.
Later V2100 and V2200 controllers share PCI identity 1163:2000;
this identity is insufficient to distinguish their board or bus
configuration. Do not confuse the V1000 instruction set with the
later V2x00 triangle setup facilities.

Initial word-order helpers
--------------------------

The historical XFree86 rendition driver defines MEMENDIAN at I/O
offset 43h, with bits 1:0 selecting one of four PCI memory byte
orders. It also defines four word input FIFO ports, each with its
own byte-order selection:

===========  ==========  =========================
MEMENDIAN    FIFO offset  Logical word 01234567h
===========  ==========  =========================
0            00h         01234567h
1            04h         67452301h
2            08h         23016745h
3            0Ch         45670123h
===========  ==========  =========================

The helper in ``hw/display/rendition_verite.h`` operates on a
logical 32-bit word without depending on the host CPU endianness.
It extracts only the two byte-order bits from MEMENDIAN, rather
than interpreting the DMA busy status bit as a byte-order mode.
The FIFO port decoder accepts only the four documented aligned
word offsets. Byte and halfword PCI transactions, register
accesses, actual FIFO queues and DMA are not implemented here.

The deterministic unit test checks every possible MEMENDIAN
byte, all 32 individual input bits, the inverse transformation,
and the FIFO offset decoder. No guest-visible device is
registered yet.

Microcode and compatibility
---------------------------

The XFree86 board initialization routine uploads a monitor
program into video memory, starts the onboard RISC processor,
then loads chip-specific 2D microcode. An ordinary VGA/VBE
framebuffer cannot substitute for this execution path. A future
implementation needs:

* verified PCI resources and independent VGA/native/VESA modes;
* a bounded, resumable RISC execution engine with explicit
  V1000 versus V2x00 instruction semantics;
* FIFO, interrupt and bus-master DMA state;
* native CRTC, framebuffer and pixel-engine logic;
* original board ROM and guest-supplied microcode; and
* driver and application validation, including Rendition-optimized
  IndyCar Racing II, Speedy3D for DOS and RRedline for Windows.

No Sierra driver, ROM or proprietary microcode is included.

References
----------

* `Sierra Gamers, Screamin' 3D, 1996
  <https://www.sierragamers.com/screamin-3d-1996/>`_.
* `Race Sim Central, contemporary Sierra board announcement
  <https://racesimcentral.net/sierra-rendition-graphics-video-card/>`_.
* XFree86 rendition driver, NetBSD xsrc mirror:
  `commonregs.h <https://github.com/NetBSD/xsrc/blob/trunk/external/mit/xf86-video-rendition/dist/src/commonregs.h>`_,
  `vtypes.h <https://github.com/NetBSD/xsrc/blob/trunk/external/mit/xf86-video-rendition/dist/src/vtypes.h>`_
  and
  `vboard.c <https://github.com/NetBSD/xsrc/blob/trunk/external/mit/xf86-video-rendition/dist/src/vboard.c>`_.
* `freedesktop.org DRI Rendition architecture notes
  <https://dri.freedesktop.org/wiki/Rendition/>`_.
