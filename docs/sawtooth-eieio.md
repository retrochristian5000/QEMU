# Sawtooth eieio and device handoff

References:
- MPC7400 User's Manual, section 2.3.5.2, table 2-49 (p. 2-65):
  https://www.nxp.com/docs/en/reference-manual/MPC7400UM.pdf
- IBM eieio instruction description:
  https://www.ibm.com/docs/en/aix/7.1.0?topic=set-eieio-enforce-in-order-execution-io-instruction

The existing trans_EIEIO emits TCG_MO_ALL | TCG_BAR_SC for G4.
The POWER9 store-forwarding hint is gated by PPC2_ISA300.
System TCG retains memory barriers even with a single vCPU; the
AArch64 backend emits a full inner-shareable DMB for this mask.
There is no demonstrated missing CPU barrier in this path. Preserve
it: eieio is not a general device-completion or DMA-drain instruction.

The new guest ROM tests configure the DEC 21154 and KeyLargo through
UniNorth CFA0/CFA1 using byte-reversed PCI accesses and eieio between
selector and data operations. They map the MacIO BAR and check VIA
Port A latch/direction/write readback for PMU and CUDA. These tests
exercise actual guest TCG MMIO, unlike direct QTest device accesses.
They are functional ordering/readback tests, not a weak-memory litmus
test or a simulation of posted bus transactions.

A missing Mac OS logo does not establish that eieio is defective.
The default pci_vga_init currently uses the main PCI root, not the
Sawtooth AGP root. Verify the actual configured VGA device, firmware
display package, framebuffer BAR and native driver handoff separately.
No device topology, barrier strength, DMA timing or firmware changes
are introduced in this audit.
