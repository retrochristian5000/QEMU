# Sawtooth AGP selection and shared interrupts

References:
- Apple, Power Mac G4 Computer developer note, October 1999:
  https://leopard-adc.pepas.com/documentation/Hardware/Developer_Notes/Macintosh_CPUs-G4/Original_PowerMac_G4/Original_G4.pdf
- ATI Rage 128 Pro register reference:
  https://manuals.plus/m/3c905b1ae7b627e49575c36787fa1f9f035cf1fbf24730c62caf8a473ce4eb96
- Linux UniNorth AGP driver:
  https://github.com/torvalds/linux/blob/master/drivers/char/agp/uninorth-agp.c

PowerMac3,1 already places the default Rage 128 Pro at AGP slot 16.
Its specialized VGA switch omitted VGA_ATI, silently creating no
automatic graphics card for -vga ati. Treat that option like std,
retaining explicit -device bus and address selection.

The three UniNorth roots previously drove the same four OpenPIC inputs
independently. Combine each shared line with a three-input OR gate so
one root cannot deassert another's pending interrupt. Retain the
existing interrupt numbers and swizzling; this does not establish the
physical interrupt routing of every real Sawtooth revision. Keep
generic mac99 and U3 wiring unchanged. The gates add migration state;
migration compatibility with older PowerMac3,1 builds is not assured.

QTests verify native CFA0 ATI identification on the AGP root with both
automatic selection modes, and exercise overlapping root interrupt
levels at the new gates. Existing BAR/CRTC tests remain unchanged.
The IRQ test injects root contributions at the gates, not actual
Rage 128 VBlank or PCI device-generated interrupts.

The AGP bus flag and PCI BAR apertures are not a full AGP transport.
No fabricated capability or GART translation is advertised by this
change. The existing GART register storage, actual AGP master
transactions, aperture translations, and firmware/native driver
handoff need further implementation and runtime validation.
