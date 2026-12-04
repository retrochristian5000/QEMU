Cirrus Logic Laguna research
============================

The Creative Labs Graphics Blaster 3D uses the CL-GD5464 Laguna3D.
Do not confuse it with Creative's Rendition-based 3D Blaster PCI or
the CL-GD5465 Graphics Blaster Eclipse. The commercial board and
controller identities are independent. The original Creative board
ROM and subsystem identifiers have not been recovered in this work.

Cirrus Logic's September 1996 advance product bulletin describes
three related controllers with a Rambus memory interface:

* CL-GD5462 (1013:00D0): 2D/video accelerator, PCI.
* CL-GD5464 (1013:00D4): adds 3D rendering and PCI 2.1 bus mastering.
* CL-GD5465 (1013:00D6): adds AGP support.

The GD5464 can use system memory for rendering resources, including
textures and display lists. Its integrated VGA controller does not
make the accelerator compatible with the GD5446 BitBLT engine.

Initial register helpers
------------------------

The Laguna-specific header ``hw/display/cirrus_laguna.h`` implements
SR14[2:0] memory-size field conversion in 1 MiB increments (1 through
8 MiB encodable), preserving unrelated register bits. These are
encodable field values, not a claim that every retail board accepts
all eight physical configurations.

The header also decodes the VCLK3 register ordering observed in the
Linux cirrusfb driver: Laguna SR0E contains the denominator and
post-divider encoding, whereas SR1E contains the numerator.
The existing GD5446 timing code uses the opposite order.
No undocumented PLL reset values, masks or frequency limits are
inferred from this observation.

The standalone unit test exhausts the SR14 byte field, tests invalid
size requests and checks all VCLK3 byte pairs. These helpers are
preparatory code, not a registered guest-visible display device.

Remaining work
--------------

* Confirm BAR sizes, PCI configuration fields and VGA decode routing
  from the full technical reference manual or actual board probes.
* Implement dedicated MMIO registers, tile addressing, framebuffer
  pitch and scanout; do not reuse the Alpine register map.
* Implement the 2D engine before adding 3D command processing.
* Bound DMA and display-list processing and honor PCI bus mastering
  and address-space permissions.
* Identify Creative board straps, RDRAM population and ROM identity
  independently of the chip profile.

References
----------

* `Cirrus Logic CL-GD546X advance product bulletin, September 1996
  <https://old.vgamuseum.info/images/stories/doc/cirrus/cl-gd546x.pdf>`_,
  pages 1-2.
* `Linux Hardware Compatibility HOWTO, video cards
  <https://www.iitk.ac.in/LDP/HOWTO/Hardware-HOWTO/video.html>`_.
* `Archived Creative Graphics Blaster 3D driver CD
  <https://vogonsdrivers.com/getfile.php?fileid=1578&menustate=0>`_.
* `Linux cirrusfb driver
  <https://kernel.googlesource.com/pub/scm/linux/kernel/git/torvalds/linux/+/b85966adbf5de0668a815c6e3527f87e0c387fb4/drivers/video/fbdev/cirrusfb.c>`_,
  mode setup and memory detection.
