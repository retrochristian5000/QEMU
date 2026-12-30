# UniNorth 1.x AGP GART

References: Linux PowerPC UniNorth register notes and AGP driver:
https://codebrowser.dev/linux/linux/arch/powerpc/include/asm/uninorth.h.html
https://codebrowser.dev/linux/linux/drivers/char/agp/uninorth-agp.c.html
ATI Rage 128 Software Development Manual, section 2.6.5–2.6.6.

Implement a separate explicit AGP transaction interface, not an IOMMU
for normal PCI DMA and not a CPU-visible aperture. UniNorth 1.x GART
table pages are 4 KiB; each maps 4 MiB of aperture using 1024 little-
endian entries. Accept power-of-two table sizes 1 through 64 pages
as in the Linux driver. Preserve page offsets and split transfers at
page boundaries. Check the full aperture range and table overflow;
invalid entries or failed guest RAM accesses return an error.
A transfer spanning pages may complete partially before an error.
Use the documented high four bits for AGP_BASE and the table address
and size fields for GART_BASE. The exact reserved-bit readback is a
modeling choice based on the supported size encodings.

The host attaches the callback to the UniNorth AGP root, and callers
must explicitly use pci_agp_rw with PCI bus mastering enabled.
Normal PCI DMA, framebuffer BARs, other buses and U3 are unchanged.
No cached GART translations are introduced, so invalidate writes
require no cache flush. The existing configuration migration layout
is unchanged; reset clears GART control and address registers.

The Rage 128's AGP image and rendering/command engine are not yet
connected to this interface. Do not expose an AGP capability until
that endpoint path is implemented and checked against the real card
aperture geometry. No claim of successful Mac OS boot or of actual
AGP 2X timing. Unit tests exercise the actual page-walk helper; QTest
covers register masks, not end-to-end GPU access.
