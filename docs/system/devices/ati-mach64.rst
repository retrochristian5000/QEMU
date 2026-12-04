ATI Mach64 and All-in-Wonder PRO research
=========================================

The Windows 98 driver label "ALL-IN-WONDER PRO (atir3)" appears in
ATI's 1998 installation guide (137-70047-40 Rev D). The board uses
3D RAGE PRO (Mach64 GT PRO), not RAGE 128 PRO. The existing
``ati-vga``, ``ati-rage128p`` and ``ati-rv100`` implementations
must not be renamed to advertise Mach64 compatibility.

The RAGE PRO PCI identities distinguish the controller package and
attachment: GB (1002:4742, BGA AGP), GD (1002:4744, BGA AGP 1x),
GI (1002:4749, BGA PCI), GP (1002:4750, PQFP PCI) and GQ
(1002:4751, PQFP limited 3D). The board's actual PCI ID and ROM
must be established independently. The Linux atyfb driver also
records a GI-specific memory-size probe quirk.

Register and memory foundations
--------------------------------

The separate Mach64 helper in ``hw/display/ati_mach64.h`` resolves
the first linear aperture's two 1 KiB register blocks at offsets
7FF800h (multimedia block 1) and 7FFC00h (block 0). The equivalent
legacy physical addresses are BF800h and BFC00h when the small
register aperture is enabled. BUS_CNTL bit 27 enables block 1.
The linear register aperture can be disabled via BUS_CNTL bit 4.
The helper does not decide framebuffer routing, PCI command or
CONFIG_CNTL state, auxiliary BAR layout or the upper endian view.

ATI's later online manual lists All-in-Wonder PRO memory
configurations of 2 or 4 MiB with upgrades to 6 or 8 MiB.
The helper encodes these capacities using the GTB/GT PRO MEM_CNTL
size field (3, 7, 9, Bh respectively), preserving other bits.
This is not a general Mach64 memory controller or a complete
probe of physical memory. The 16 MiB silicon capability, GI
quirk and memory timing are outside this initial board scope.

Multimedia hardware
-------------------

A contemporary review of the 4 MiB PAL PCI board (PCB 2.0)
identifies the Brooktree Bt829AKRF video decoder. The board also
has a tuner, capture facilities, TV output and an audio path.
A decoder must be modeled separately from the Bt848/Bt878 PCI
capture chips: it supplies decoded video to the Mach64 video
input and capture engine. Reuse the shared analogue-video
signal layer for composite and S-Video inputs, not an invented
PCI identity for the external decoder. Tuner, TV encoder,
audio circuitry and their configuration remain board-specific.

The deterministic unit tests cover every byte in the register
windows and adjacent boundaries for all enable combinations,
and canonical memory encodings plus rejection of unsupported
capacities. No Mach64 device is registered yet. No 2D/3D engine,
video capture DMA, tuner, Bt829A register model or ROM is supplied.

References
----------

* `ATI All-in-Wonder PRO Installation and Setup, 1998
  <https://drivers.amd.com/manuals/Aiwpro.pdf>`_,
  Windows 98 driver installation and input/output adapters.
* `ATI Online Manual
  <https://drivers.amd.com/manuals/online.pdf>`_,
  All-in-Wonder PRO system requirements.
* `RAGE PRO and Derivatives Programmer's Guide, March 2000
  <https://www2.vgamuseum.info/images/doc/ati/rage/prg-215r3-00-10_rage_pro_and_derivatives_programmers_guide_mar00.pdf>`_,
  table 3-1 and section 8.3 (figure 8-1 and the block 1
  example establish 7FF800h, notwithstanding a conflicting
  prose offset in section 8.3.2).
* `Linux Mach64 register definitions
  <https://codebrowser.dev/linux/linux/include/video/mach64.h.html>`_
  and `atyfb driver
  <https://codebrowser.dev/linux/linux/drivers/video/fbdev/aty/atyfb_base.c.html>`_.
* `HardwareZone, ATI All-in-Wonder Pro PAL PCI review
  <https://assets.hardwarezone.com/2009/reviews/video/atipro/atipro.htm>`_.
