AMD hardware lineage
====================

Advanced Micro Devices hardware is tracked independently of ATI Technologies.
The acquisition closed on October 24, 2006 and took effect on October 25.
Ownership is not an instruction-set, register-interface or PCI identity
equivalence.

Native AMD development tracks
-----------------------------

* x86 processors: Am286, Am386, Am486, Am5x86, K5, K6, Athlon,
  Duron, Sempron, Opteron and their successors.
* Arithmetic: Am9511 and Am9512 are independent arithmetic processors,
  not x87 instruction implementations. Integrated x87 and 3DNow! belong
  to the corresponding CPU generation.
* Audio: Am78C201 and Am78C202 InterWave. GF1 compatibility provides
  a possible shared implementation path, not InterWave identity.
* Networking: LANCE and PCnet.
* Platform logic: AMD-750, AMD-760, AMD-8111 and AMD processor
  memory controllers, HyperTransport and IOMMU implementations.

The original AMD PCI vendor namespace is 1022h. CPU vendor strings
such as AuthenticAMD are separate from PCI identities. Existing
AMD CPU, PCnet and IOMMU models remain unchanged.

Intel x86 ancestry and AMD extensions
------------------------------------

The 1982 Intel/AMD technology exchange agreement and its 1984
amendment covered second sourcing of Intel x86 products. AMD released
the Am386 in March 1991. Subsequent AMD implementations retain the
software-visible x86 instruction set without necessarily sharing Intel
microarchitecture, timing or undocumented behavior. K5 and K6 are
independent processor designs; K6 also has NexGen ancestry. The ATI
acquisition is not an instruction-set generation boundary.

Track instruction provenance independently of CPU vendor:

* Intel-originated common x86: 8086 integer instructions, 286 protected
  mode, 386 32-bit operations, x87, MMX and SSE generations. Actual
  availability is determined per CPU model, not manufacturer alone.
* AMD-originated extensions: legacy SYSCALL/SYSRET, original 3DNow!,
  enhanced 3DNow!, AMD64 and SVM. These are distinct feature and
  execution-mode gates. Opteron introduced AMD64 in April 2003;
  later Intel 64 implementations share much of this ISA.
* Model-specific behavior: CPUID signatures and leaves, MSRs,
  exception ordering, reserved encodings, x87 corner cases and
  documented errata. Do not infer these from ISA ancestry.

For TCG, retain common translation and SoftFloat paths when the
architectural behavior is identical. Select a different behavior
only with evidence from the affected model and a regression test.
Use CPUID feature bits, execution mode and architectural control
registers where the specification requires them, and vendor/family/
model discrimination only for documented differences. Do not use
the 2006 acquisition date, host CPU vendor or compiler target as an
opcode gate.

The existing K6-2 and K6-III profiles and their CPUID/x87 tests
provide a starting point. Original and enhanced 3DNow! already
have distinct feature checks in both TCG decoder/emitter tracks.
A complete pre-2006 AMD opcode inventory, silicon errata audit and
cross-vendor execution test matrix remain future work.

References:

* `Advanced Micro Devices, Inc. v. Intel Corp., 9 Cal.4th 362
  (1994) <https://caselaw.findlaw.com/court/ca-supreme-court/1774101.html>`_,
  technology exchange and Am386 history.
* `AMD-K6 Processor Data Sheet
  <https://device.report/m/9c8fd8f3fa53954f8de1c69258befb340d25b6a658397b971287ecb3e4123ac9>`_,
  x86 compatibility and legacy SYSCALL/SYSRET.
* `AMD 2003 annual report (filed March 9, 2004)
  <https://ir.amd.com/financial-information/sec-filings/content/0001193125-04-037179/d10k.htm>`_,
  Opteron and AMD64 introduction.
* `GCC x86 options
  <https://gcc.gnu.org/onlinedocs/gcc-13.1.0/gcc/x86-Options.html>`_,
  processor feature groupings.

Legacy accumulator semantics
----------------------------

AMD's K6-2E data sheet, publication 22529B/0, section 3.1,
figure 7 and table 3, identifies AX as EAX bits 15:0,
AH as bits 15:8 and AL as bits 7:0. The generic and original-x86
TCG translators already use partial-register deposits for byte and
word writes. No distinct AMD register storage is needed for these
architecturally shared semantics.

The accumulator regression in
``tests/tcg/i386/system/amd-accumulator.S`` checks byte/word MOV,
AL/AH exchange, CBW/CWDE/CWD, byte and word MUL/DIV, SAHF/LAHF,
DAA and XLAT. It verifies preservation of unaffected register bits
and the documented results of implicit accumulator operations.
The system targets select both Enhanced Am486DX4 profiles, both
K6 profiles and the Intel 486 comparison profile. This is coverage
of defined instruction results, not a claim of vendor-specific
differences or cycle accuracy. I/O, exception paths, real-mode
execution and AMD64 RAX semantics require separate coverage.

Reference: `AMD-K6-2E Processor Data Sheet, 22529B/0, January 2000,
page 24 <https://www.amd.com/content/dam/amd/en/documents/archived-tech-docs/datasheets/22529.pdf#page=42>`_.

AMD-756 ISA bridge foundation
-----------------------------

The AMD-756 peripheral bus controller (AMD-750 chipset) has a
PCI-to-ISA function with vendor/device ID 1022:7408. It incorporates
8259-compatible interrupt controllers, 8237-compatible DMA controllers
and an 8254-compatible timer. Its IDE, power management and USB
functions are distinct PCI functions.

The helper in ``hw/isa/amd756-isa.h`` decodes the programmable bus clock
and Type F DMA channel selections. Publication 22548B/0, August 1999,
section 5 clock descriptions and table 8 identify clock control at
function 0 offset 42h. With bit 3 clear, PCLK/4 is forced; with bit 3
set, bits 2:0 select PCLK divided by 3, 2, 4, 6, 5, 10, 12, or OSC/2.
The register summary labels 42h reserved, conflicting with the clock
description. The helper follows the latter for calculation only;
PCI configuration exposure requires revision-specific confirmation.

Table 13, section 5.10.6, identifies Type F DMA control at offset 45h.
Bits 0:6 select channels 0, 1, 2, 3, 5, 6 and 7 respectively; bit 7
enables the line buffer. Channel 4 is the cascade, not a data channel.
The unit test checks all 256 control byte values.

These helpers are not a registered PCI bridge, DMA engine or timing
model. They do not change Intel PIIX, VIA or generic ISA behavior.
Future integration must implement PCI-to-ISA decode, interrupt
routing, DMA arbitration, ROM decode, reset and migration. The
Am79C960 and Am79C961 ISA Ethernet controllers need distinct bus
interfaces rather than PCI PCnet identities.

Reference: `AMD-756 Peripheral Bus Controller Data Sheet, 22548B/0
<https://static6.arrow.com/aropdfconversion/294ec654c099401a5ad996d19b423e729247ea63/22548.pdf>`_,
tables 8, 13 and 42.

Acquired technology
-------------------

Geode has a separate National Semiconductor/Cyrix ancestry.
ATI-originated graphics and southbridges are tracked in
:doc:`ati-lineage`. Later integrated products can combine these
lineages; classify their individual functions by the documented
hardware interface. Do not infer a PCI vendor ID from the CPU brand
or the date of a system's sale.

This inventory is a research classification, not a claim that every
listed chip is emulated. Preserve existing QOM names, machine ABI
and migration compatibility. New models require register evidence,
implementation and appropriate tests.

Reference: `AMD acquisition filing, October 30, 2006
<https://ir.amd.com/financial-information/sec-filings/content/0001193125-06-217735/d8k.htm>`_.
