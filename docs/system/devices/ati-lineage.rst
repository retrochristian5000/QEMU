ATI hardware lineage
====================

ATI Technologies developed its graphics and chipset families before
the AMD acquisition became effective on October 25, 2006. Preserve
the original ATI attribution for those devices, even when later
documentation or driver downloads use AMD branding.

Graphics
--------

* Mach8, Mach32 and Mach64 (including 3D Rage and Rage Pro).
* Rage 128 and Rage 128 Pro.
* Radeon R100, RV100 and subsequent Radeon generations.
* All-in-Wonder boards combine a graphics controller with
  board-specific multimedia components; classify those separately.

The existing ``ati-vga`` and ``ati-rage128p`` profiles retain PCI
1002:5046; ``ati-rv100`` retains PCI 1002:5159. None is a Mach64
substitute. See :doc:`ati-mach64` for the separate Mach64 foundation.

Platform logic
--------------

ATI's Radeon Xpress and IXP chipset families include the RS485M
northbridge and SB600 southbridge. ATI announced SB600 in May 2006,
before the acquisition. The Dell Inspiron 1501 combines an AMD
processor with these ATI components. The SB600 SMBus function
(1002:4385) has calculation helpers, not a registered controller.
Later SB710 and RS880 products are post-acquisition AMD products in
the ATI-derived chipset line; validate their registers independently.

ATI's original PCI vendor namespace is 1002h, retained by AMD for
many later graphics and chipset devices. Do not replace this ID with
1022h or rename a historical ATI device merely because AMD acquired
the company. Conversely, the vendor ID alone does not establish
architecture compatibility. Radeon HD, GCN and RDNA require their
own documented device generations, rather than aliases to Rage 128.

The AMD CPU, InterWave and PCnet tracks are covered separately in
:doc:`amd-lineage`. This inventory does not assert full emulation
of any unimplemented device.

SB600 fan routing
-----------------

The SB600 databook (42119, rev. 3.07, p. 9) specifies three fan
outputs and AMDSI, but excludes thermal diode temperature sensing.
The public register reference (46155, rev. 3.03, p. 160) describes
PM register 60h, Options_0. Bits 6, 2 and 3 select FANOUT0, FANOUT1
and FANOUT2 on GPIO3, GPIO48 and GPIO49, respectively. Bits 0 and 1
enable full-speed overrides on asserted TALERT# and PROCHOT#.
The documented fan selection and override bits reset clear.

``include/hw/sensor/sb600-fan.h`` decodes the output selection mask
and the thermal override request separately. Its inputs are resolved
logical assertions rather than electrical pin levels. Unselected
outputs remain GPIOs; the override request alone does not route pins.
The test enumerates all 256 option values and all four combinations
of the thermal input assertions. This is not a registered southbridge,
PWM generator or RPM model. Preserve the programmed duty state
during an override; actual duty encoding, PM I/O decode, reset and
migration require separate implementation.

SB710 and SB800 must not be treated as register-compatible solely
because of their lineage. The SB800 IMC firmware policy and the
later processor SB-TSI sensor are distinct interfaces; neither is
provided by the SB600 helper. Do not expose these features on an
AMD-756 or Intel PIIX chipset or manipulate host fans.

References:

* AMD SB600 Databook, 42119 rev. 3.07, p. 9:
  https://www.amd.com/content/dam/amd/en/documents/archived-tech-docs/datasheets/42119_sb600_ds_pub_3_07.pdf
* AMD SB600 Register Reference Manual, 46155 rev. 3.03, p. 160:
  https://www.manualslib.com/manual/446605/Amd-Sb600.html?page=160


* `ATI chipset announcement, May 23, 2006
  <https://hexus.net/tech/items/mainboard/5719-ati-unveils-new-chipset-line-up-bringing-new-features-performance-amd-socket-am2-pcs/>`_
* `AMD acquisition filing, October 30, 2006
  <https://ir.amd.com/financial-information/sec-filings/content/0001193125-06-217735/d8k.htm>`_
