# PowerPC 74xx mtmsr and SPR instruction diagnostics

References:
- Motorola, Programming Environments Manual, core instruction
  description of mtmsr (page 528):
  https://manuals.plus/m/11d1ba9e693a10cbd5c6636542d09b80a9618206dedfb7d0d3ed159de2ddbc9b
- Motorola AN2540, synchronization requirements for mtmsr[ME]:
  https://www.nxp.com/docs/en/application-note/AN2540.pdf
- MPC7400 User's Manual, section 2.3.5.1: mftb/mfspr opcode alias:
  https://www.nxp.com/docs/en/reference-manual/MPC7400UM.pdf

The 74xx full mtmsr form must allow writes to MSR[ME]. The old
translator unconditionally preserved ME. Permit ME changes on
the 74xx exception model while keeping other models, the limited
L=1 form, and the existing LE/S handling unchanged. The latter
fields and instruction endianness need a separate audit.
The existing hreg_store_msr path still applies the CPU MSR mask.

Extend the paired SPR0 exception QTests to toggle ME, verify ME
preservation and RI clearing on exception entry, and check restoration
of RI and ME via rfi. Include raw opcode and problem-state flag in
invalid SPR translation diagnostics, without changing the exception.
SPR0 stays undefined on G4. The mftb/mfspr shared handler is intentional
on MPC7400/7410 and remains unchanged.

These are CPU architectural corrections and diagnostics, not evidence
that the host TCG backend generated the wrong machine code or that
Mac OS 9.2.2 has booted successfully.
