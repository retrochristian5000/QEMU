# Takara Mintone Arrow (2002): embedded-chip research

Status: unidentified silicon; not an emulated device.

## Evidence

Takara's 2002-05-09 product announcement lists the Mintone Arrow
(ミントーンアロー) at 2,200 yen. A later retail catalog lists it at
2,420 yen. The manufacturer announcement establishes the product by May
2002; the catalog date is not independently established as its first sale.
A secondary listing for a working unit describes light and sound activated
by pulling the bow. None of these sources identifies the IC, its instruction
set, firmware, clock, or circuit.

Sources:

- Takara, 2002-05-09: https://www.takaratomy.co.jp/product_release/pdf_takara/02/p020509_3.pdf
- Catalog: https://www.suruga-ya.jp/product/detail/607081814
- Secondary functional observation: https://jp.mercari.com/item/m83016039475

## Comparison silicon (not an identification)

- Holtek HT85XXX: programmable speech and melody family documented in
  August 2000, with I/O and timers. A plausible functional comparison.
  https://dtsheet.com/doc/467808/holtek-ht85048
- Holtek HT86XXX: 8-bit voice-synthesis MCU, documented in November 2002.
  This dated revision is later than the Takara announcement and cannot
  establish use in the toy.
  https://www.alldatasheet.com/datasheet-pdf/pdf/206079/HOLTEK/HT86XXX_07.html
- SSD XaviX: documented in MAME's Takara e-kara product family (2000).
  Same vendor ecosystem, different product and no evidence of shared IC.
  https://github.com/mamedev/mame/blob/master/src/mame/tvgames/xavix.cpp
- Sunplus unSP: separate embedded ISA used in consumer multimedia systems.
  MAME has separate ISA revisions. No link to the Mintone Arrow is known.
  https://github.com/mamedev/mame/blob/master/src/devices/cpu/unsp/unsp.cpp

## Fork audit

Baseline: e2726b686cf81af787833220d4078066ab65cc5a.

The target directory has AVR, RX and other embedded architectures but no
dedicated Holtek, XaviX or unSP target. The hw/audio directory has no
identified model for the listed comparison families. Searches for Mintone,
HT85XXX, XaviX and Sunplus returned no matches; Holtek returned an SMBIOS
management-device name in a test, not a voice MCU implementation. These are
bounded tree and search checks, not proof of absence in every dependency.

## Implementation gate

Obtain a board photo, legible IC markings or a reliable teardown. Establish
whether the component is a fixed-function sound IC or a programmable MCU.
Identify pin functions, input polarity, reset, oscillator, ROM format and
audio output before choosing a model. Do not infer an ISA from the product
year or manufacturer alone.

If a fixed-function IC is identified, consider a QOM peripheral with GPIO
input, virtual-clock timing, audio output, reset and migration tests. If an
MCU is identified, first check for a compatible existing CPU core and its
peripheral coverage; otherwise a separate ISA implementation is needed.
Use synthetic test inputs, and keep firmware external. Do not attach the
device to a PC board unless a real board using that exact IC is documented.
