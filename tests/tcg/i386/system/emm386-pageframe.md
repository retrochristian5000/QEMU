# EMM386-style Pentium system regression

The emm386-pageframe system test models the paging operation underlying
EMS page-frame mapping. A 16 KiB linear window at D0000h is backed by
two distinct banks, using four 4 KiB PTEs per bank and INVLPG for each
updated mapping. Thirty-two deterministic iterations warm translations,
switch banks, check each page, write across an internal page boundary,
verify the backing bank and ensure the other bank is unchanged.

The system harness builds and runs three variants:
emm386-pageframe (Pentium P54C), emm386-pageframe-mmx (Pentium MMX),
and emm386-pageframe-novme (P54C with VME disabled).
The paging test never enters VM86 and does not require VME.

Related existing tests: vme-flags, vme-cpuid, pvi-flags, cr3-tlb,
a20-tlb, interrupt-gates and iret-legacy. These cover complementary
virtual interrupt and translation mechanisms. XED, Unicorn and
libx86emu do not serve as the authority for this system-level test.

No Microsoft binary is redistributed, and no disk image is accessed.
This is a synthetic regression, not proof that EMM386.EXE or Windows
98 boots correctly. Full guest execution and timing remain unverified.
