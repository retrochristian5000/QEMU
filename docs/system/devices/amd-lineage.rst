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
