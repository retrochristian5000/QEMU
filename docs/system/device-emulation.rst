.. _device-emulation:

Device Emulation
----------------

QEMU supports the emulation of a large number of devices from
peripherals such network cards and USB devices to integrated systems
on a chip (SoCs). Configuration of these is often a source of
confusion so it helps to have an understanding of some of the terms
used to describes devices within QEMU.

Common Terms
~~~~~~~~~~~~

Device Front End
================

A device front end is how a device is presented to the guest. The type
of device presented should match the hardware that the guest operating
system is expecting to see. All devices can be specified with the
``--device`` command line option. Running QEMU with the command line
options ``--device help`` will list all devices it is aware of. Using
the command line ``--device foo,help`` will list the additional
configuration options available for that device.

A front end is often paired with a back end, which describes how the
host's resources are used in the emulation.

Device Buses
============

Most devices will exist on a BUS of some sort. Depending on the
machine model you choose (``-M foo``) a number of buses will have been
automatically created. In most cases the BUS a device is attached to
can be inferred, for example PCI devices are generally automatically
allocated to the next free address of first PCI bus found. However in
complicated configurations you can explicitly specify what bus
(``bus=ID``) a device is attached to along with its address
(``addr=N``).

Some devices, for example a PCI SCSI host controller, will add an
additional buses to the system that other devices can be attached to.
A hypothetical chain of devices might look like:

  --device foo,bus=pci.0,addr=0,id=foo
  --device bar,bus=foo.0,addr=1,id=baz

which would be a bar device (with the ID of baz) which is attached to
the first foo bus (foo.0) at address 1. The foo device which provides
that bus is itself is attached to the first PCI bus (pci.0).


Parallel ATA drive jumpers
==========================

On two-device parallel ATA buses, the optional ``jumper`` property selects
the drive's device number. ``jumper=master`` selects device 0 and
``jumper=slave`` selects device 1, irrespective of attachment order.
``jumper=cable-select`` requires an explicit ``unit=0`` (CSEL grounded)
or ``unit=1`` (CSEL open). Conflicting settings are rejected.
The default ``jumper=auto`` retains ordinary QEMU unit allocation.
These settings do not apply to single-device SATA ports.

For example, a hard disk and CD-ROM may share the primary IDE cable::

  -drive if=none,id=hd,file=disk.img,format=raw
  -device ide-hd,drive=hd,bus=ide.0,jumper=master
  -device ide-cd,bus=ide.0,jumper=slave

ISA POST diagnostic card
========================

The PC port 80h observer and optional ``-device isa-postcard`` latch
capture raw byte writes, not just firmware POST codes. For example,
older x86 Linux uses port 80h as an I/O delay in its pausing I/O
operations. These writes can replace the last firmware code after
handoff. Repeated writes remain visible in the ISA card's count;
the display avoids redundant updates when both observed bytes match.
No artificial delay is introduced, and reads return the undriven
value FFh. The neighboring ISA DMA page registers remain independent.

Device Back End
===============

The back end describes how the data from the emulated device will be
processed by QEMU. The configuration of the back end is usually
specific to the class of device being emulated. For example serial
devices will be backed by a ``--chardev`` which can redirect the data
to a file or socket or some other system. Storage devices are handled
by ``--blockdev`` which will specify how blocks are handled, for
example being stored in a qcow2 file or accessing a raw host disk
partition. Back ends can sometimes be stacked to implement features
like snapshots.

While the choice of back end is generally transparent to the guest,
there are cases where features will not be reported to the guest if
the back end is unable to support it.

Device Pass Through
===================

Device pass through is where the device is actually given access to
the underlying hardware. This can be as simple as exposing a single
USB device on the host system to the guest or dedicating a video card
in a PCI slot to the exclusive use of the guest.


Generic compatibility models
============================

A generic compatibility model implements a guest-facing interface without
claiming to reproduce a specific physical board. Use a distinct type
with a ``-generic`` or ``-compat`` suffix. Reserve chip and board names
for independently identified profiles; short hardware aliases should
identify physical devices rather than entire families.

The generic device types in this fork are:

* ``cirrus-vga-generic``: default generic Cirrus Logic VGA (PCI).
* ``cirrus-vga-generic-pci``: explicit PCI variant, sharing the
  CL-GD5446-compatible implementation of the default profile.
* ``cirrus-vga-generic-isa``: explicit ISA variant with the
  CL-GD5428-compatible identity.
* ``sb16-generic``: legacy ISA Sound Blaster 16-compatible DSP and mixer,
  not a specific Creative CT-series board or ISA PnP card.

The old ``-device cirrus-vga`` and ``-device isa-cirrus-vga`` names
are no longer registered. Update old generic command lines and
type-specific global properties to the new names. The short ``sb16``
name is a device alias for the canonical ``sb16-ct1740`` experimental
Creative CT1740 PCM/MIDI profile, not the generic model. Use
``sb16-ct1740`` for QOM type lookups and type-specific ``-global``
properties. For ``-audio``, use ``model=sb16-generic``. The legacy
``-vga cirrus`` option still selects the generic model. Guest register
identities, resource defaults, firmware path names and migration section
names are retained; cross-version migration has not been validated.

Cirrus Logic chipset types use the short chip name, with a bus suffix
where appropriate. The ``gd5428`` and ``gd5446-pci`` profiles retain their
historical generic implementations. The explicit ``gd5446a-pci`` and
``gd5446b-pci`` profiles distinguish the silicon revisions' PCI resource
layouts and alternate host BitBLT source paths while sharing the DAC. The GD5422, GD5426 and GD5430
profiles retain their existing behavior. These are registered device
types, not aliases. The previous names ``isa-cirrus-vga-generic``,
``isa-cirrus-gd5422``, ``isa-cirrus-gd5426``, ``isa-cirrus-gd5428``,
``cirrus-gd5430-pci``, ``cirrus-gd5430-vlb`` and
``cirrus-gd5446-pci`` are retired; update explicit device and global
property arguments. Cross-version migration after these renames
has not been validated. The ``sb16-pnp`` and
``awe32`` reserved profiles are not aliases for SB16.

Use the canonical names ``AC97``, ``ich9-ahci``, ``e1000`` and
``mc146818rtc`` instead of the removed aliases ``ac97``, ``ahci``,
``e1000-82540em`` and ``motorola-mc146818`` with ``-device``.
The legacy audio model selector ``-audio ...,model=ac97`` is unchanged.
VirtIO transport selectors retain architecture-dependent behavior;
they are not physical hardware profiles.


CL-GD5434 and Spider Graphics
=============================

The experimental ``gd5434-pci`` profile represents the Cirrus Logic
CL-GD5434 Alpine controller, not a specific retail board. Period chipset
lists associate Spider Graphics Spider 64 with CL-GD5434 on PCI and VLB,
and Spider 32 VLB/32Plus VLB with CL-GD5428. Microsoft's KB175894 lists
these models and the unrelated S3-based Spider Tarantula 64 separately.

The GD5434 profile exposes PCI ID 1013:00A8, CR27 chip ID A8h,
a non-prefetchable 16 MiB BAR0 with a 4 MiB display aperture, and no
BAR1. Supported installed VRAM sizes are 1, 2 (default) and 4 MiB.
SR0F reports the DRAM bandwidth and bank-switching configuration used
by historical driver memory probes. PCI legacy command decoding is on
by default. The shared Cirrus engine supplies the existing 22-bit
BitBLT address masks and extended color registers.

Use for experiments with the PCI chipset, for example::

    -vga none -device gd5434-pci,vgamem_mb=2

The shared SeaVGABIOS is not a Spider Graphics retail ROM. ROM execution,
mode timing, exact DRAM aliasing, reserved registers, BitBLT timing and
driver installation have not been validated for this profile. ISA and
VLB wrappers, board-specific ROMs and board identities remain future
work. No existing Cirrus device changes its defaults.

References:

* `Cirrus Logic Alpine Family Technical Reference Manual, February 1995
  <https://www.vgamuseum.info/index.php/companies/item/download/1329_9aab8e020a5530d0e1ad621f0c48adb5>`_,
  sections 2.1, 4.14, 4.18 and 4.19.
* `Microsoft KB175894
  <https://ftp.zx.net.nz/pub/archive/ftp.microsoft.com/MISC/KB/en-us/175/894.HTM>`_.
* `Period graphics chipset list
  <https://groups.google.com/g/comp.sys.ibm.pc.hardware.video/c/JJsgjMzWWpc>`_.
* `Linux 2.6.27 cirrusfb memory detection
  <https://kernel.googlesource.com/pub/scm/linux/kernel/git/torvalds/linux/+/v2.6.27/drivers/video/cirrusfb.c>`_.

Genoa WindowsVGA 24
===================

The archived Genoa 8500/8500VL Windows VGA 24 driver readme
identifies both CL-GD5426 and CL-GD5428. Surviving 8500VL boards
include examples of both controllers. The WindowsVGA 24 Turbo
label in the Microsoft DirectX driver inventory is therefore
not sufficient to select a single silicon revision or bus.
The similarly named Windows VGA 24+ uses a different, S3-based
controller.

The named ``gd5426`` and ``gd5428`` ISA chip profiles accept
``vgamem_mb=1`` or ``vgamem_mb=2`` (the existing default).
SR0F reset memory-size reporting follows the allocated memory
using the existing Cirrus register encodings. The shared bank
decoder also uses the installed allocation: an out-of-range
bank retains the existing open-bus behavior rather than exposing
the larger allocation. The generic ISA profile still requires
2 MiB. Use matching VRAM sizes for migration.

For example::

    -vga none -device gd5426,vgamem_mb=1

This is a chip-level configuration, not a registered Genoa board.
It does not establish the exact Turbo ROM revision, the VLB
linear-aperture straps, the DRAM chip organization or all
differences in the GD5428 accelerator. The 512 KiB silicon
configuration and VLB wrappers for these chips remain unimplemented.

References:

* `Genoa Windows VGA 24 8500/8500VL driver installation readme
  <https://driverzone.com/drivers/genoa/video/win31/85vl_v20.htm>`_.
* `DOS Days, Genoa Systems board history
  <https://www.dosdays.co.uk/topics/Manufacturers/genoa.php>`_.
* `CL-GD542X Technical Reference Manual, January 1994
  <https://bitsavers.trailing-edge.com/components/cirrusLogic/graphics/CL-GD542X_Technical_Reference_Manual_Jan1994.pdf>`_,
  table 2-1 and figure 3-1.
* `Microsoft KB175894, Video Adapter Drivers Included with DirectX 5
  <https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/175894>`_.

Cirrus GD5446 configuration resistors
--------------------------------------

The November 1996 CL-GD5446 manual (table 3-3 and appendix B5)
documents nominal 250 kOhm internal pull-ups on MD[63:48].
A 6.8 kOhm external pull-down selects the corresponding low CF bit
at hardware reset. These are board configuration inputs rather
than software-writable resistance values.

Both explicit silicon revisions now honor MD54/CF6: the
``md54-pulldown=on`` property represents a populated 6.8 kOhm
resistor and initializes GR17[3] (feature connector direction) to
one. Without it the connector control initializes to zero.
Guest writes can override the latched direction until the next
hardware reset. Both revisions implement the documented GR16/17
display-line readback and the writable GR17 control bits. The
generic compatibility profile stays unchanged. Functional external
video-connector signaling and analog termination are not modeled.

The same manual specifies 75 Ohm board and monitor terminations
in parallel on the RGB outputs (37.5 Ohm nominal), and 1 kOhm
series resistors on the DDC2B connector. These are separate from
the reset straps. Do not apply the 6.8 kOhm resistor value to
these circuits.

Reference: https://old.vgamuseum.info/images/stories/doc/cirrus/gd5446trm.pdf
(sections 8.26, B2.4 and B5).

Cirrus GD5446 PowerPC framebuffer apertures
-------------------------------------------

The CL-GD5446 Technical Reference Manual (November 1996), section 2.4
and table 9-6, documents three CPU framebuffer views in the first
16 MiB window. Offsets 0, 4 MiB and 8 MiB expose the same 4 MiB
physical VRAM with native, word-swapped and DWORD-swapped byte
ordering. Both explicit revision A and B profiles now implement
these views, including active host-source BitBLTs in the first
window. The separate 16 MiB alternate-source window remains
revision B only. The generic compatibility profiles retain their
existing mapping, and the special video aperture remains unimplemented.

These byte-swapped views help big-endian PowerPC guests access a
PCI framebuffer. They do not establish that a PC VGA option ROM
provides Macintosh Open Firmware FCode or a native Macintosh
graphics driver. The contemporary MacPicasso 540 PCI board used
a different Cirrus GD5480 accelerator; do not identify it as a
GD5446 merely because the cards share a vendor.

References:

* https://bitsavers.org/components/cirrusLogic/_dataSheets/385446-002_CL-GD5446_Technical_Reference_199611.pdf
* https://macsonly.com/article/1998/review-mac-picasso-540

Cirrus GD5446 indexed-color palette
------------------------------------

In Windows 98, an application can realize a logical palette into the
shared 256-entry display palette. Colors in other windows can change
as a result even on physical hardware. A persistent incorrect color,
or failure to restore the prior palette, needs separate investigation.

The GD5446 palette DAC stores 256 18-bit RGB entries (six bits per
component). The guest writes three successive components to port 3C9h;
the entry commits after the blue component. The pixel mask at 3C6h
affects the lookup index, not the CPU's palette address or RGB values.
The normal display LUT now stores and reads six-bit components for the
GD5446 profiles, while retaining the separate cursor LUT behavior.
Older migrated LUT values are masked at readback. No migration layout
change is required.

The display tests exercise full palette replacement, index wrap,
abandoned RGB writes and mask-independent palette addressing. An
indexed framebuffer scanout test changes blue/brown regions to
blue/green by changing the palette alone, and verifies pixel-mask
aliasing and restoration using QMP screendump.

These tests isolate palette semantics from BitBLT, Windows GDI palette
realization and actual application behavior. They do not establish
that any particular application color corruption has been resolved.

A further guest observation was that the AOL 4.0 splash screen changed
brown areas of Taz and also affected the Warner Bros. shield in the
IE 4.0 Active Channel. The user subsequently confirmed that the colors
returned to normal when the splash closed. This reversible behavior is
consistent with foreground palette realization and subsequent palette
restoration or repaint, rather than persistent framebuffer corruption.
It does not prove that the Cirrus hardware path or the guest GDI path
is free of defects.

Windows owns foreground and background logical palette arbitration
(SelectPalette, RealizePalette, WM_QUERYNEWPALETTE and WM_PALETTECHANGED).
The device model must not reserve application-specific palette entries
or automatically restore the palette when a guest window closes. The
scanout regression now exercises repeated brown-to-green-to-brown
palette changes with the same framebuffer, checking both RGB output
and unchanged VRAM indices after each restoration and replacement.
This synthetic test does not run Windows or validate its palette
messages; screendump verifies the rendered result on demand.

See also Microsoft's palette-message reference:
https://learn.microsoft.com/en-us/windows/win32/gdi/palette-messages

The GD5446 system-to-screen alignment field GR2F[6:5] is now honored
for forward eight-bit transparent copies as well as ordinary copies.
Previously the transparent path bypassed the aligned prefix. The
regression exercises four prefix lengths, two padded rows and an
eight-bit transparency key. The DAC mask is deliberately non-identity
to distinguish indices 2Ah and AAh: transparency compares the full
pixel value, not the masked DAC address. Sixteen-bit transparent
alignment, color-expanded host alignment and other chips are not
changed by this correction. See TRM sections 5.8 and 5.9.

For guest diagnosis, compare the original image after AOL closes
and after refreshing the Active Channel. Repeat in High Color and
with Windows display hardware acceleration reduced. Compare palette
writes and BitBLT traces before attributing a change to the device.
Microsoft's system palette reference:
https://learn.microsoft.com/en-us/windows/desktop/gdi/system-palette

Reference: CL-GD5446 Technical Reference Manual, November 1996,
sections 2.2.12 and 4.9--4.13:
https://bitsavers.org/components/cirrusLogic/_dataSheets/385446-002_CL-GD5446_Technical_Reference_199611.pdf

Emulated Devices
~~~~~~~~~~~~~~~~

.. toctree::
   :maxdepth: 1

   devices/virtio/index.rst

   devices/ahci-raid.rst
   devices/amd-lineage.rst
   devices/ati-lineage.rst
   devices/ati-mach64.rst
   devices/bt8xx-tv-capture.rst
   devices/can.rst
   devices/canokey.rst
   devices/ccid.rst
   devices/cdrom-xa.rst
   devices/cxl.rst
   devices/display-edid.rst
   devices/cirrus-laguna.rst
   devices/eltorito-readahead.rst
   devices/emmc.rst
   devices/hayes-modem.rst
   devices/igb.rst
   devices/infrared-controllers.rst
   devices/intel-82420-82430-bridges.rst
   devices/ivshmem-flat.rst
   devices/ivshmem.rst
   devices/keyboard.rst
   devices/ls120-superdisk.rst
   devices/net.rst
   devices/nvme.rst
   devices/pcmcia-pc-card.rst
   devices/rendition-verite.rst
   devices/scsi/index.rst
   devices/usb-u2f.rst
   devices/usb.rst
   devices/vfio-user.rst
