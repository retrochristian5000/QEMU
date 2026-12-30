# PowerPC 74xx SIAR access

Motorola MPC7400 RISC Microprocessor User's Manual, Rev. 0,
section 2.1.3.1.3 (page 2-22), identifies SIAR (SPR 955) as a
supervisor register accessible through both mtspr and mfspr.
Section 2.1.3.1.4 identifies USIAR (SPR 939) as its read-only alias.

https://www.nxp.com/docs/en/reference-manual/MPC7400UM.pdf
https://pccomponents.com/datasheets/MOT-MPC7400.PDF

The shared 74xx registration now permits supervisor writes of a 32-bit
value. User SIAR permissions and USIAR write restrictions are unchanged.
This fixes the register access contract, not automatic performance
event sampling. Other processor families are outside this change.

The Mac OS 9 diagnostic at 0x00f168c8 is also reported historically;
its presence alone does not establish the reason for a failed boot.
