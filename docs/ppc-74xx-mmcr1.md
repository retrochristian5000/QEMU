# PowerPC 74xx MMCR1 selector fields

- MPC7410/MPC7400 RISC Microprocessor Reference Manual, Rev. 2,
  section 2.1.5.7.3, figure 2-13 and table 2-17:
  https://www.nxp.com/docs/en/reference-manual/MPC7410UM.pdf
- MPC7450 RISC Microprocessor Family Reference Manual, figure 2-46
  and table 2-41:
  https://www.nxp.com/docs/en/reference-manual/MPC7450UM.pdf
- e600 PowerPC Core Reference Manual, MMCR1 register description:
  https://www.nxp.com/docs/en/reference-manual/E600CORERM.pdf

MMCR1 (SPR 956) holds two five-bit event selectors on MPC7400/7410
(PMC3, PMC4), and two additional selectors on MPC745x/e600 (PMC5,
five bits; PMC6, six bits). PowerPC manuals number bits from the MSB.
Use masks 0xffc00000 and 0xfffff800 respectively. Reserved bits are
modeled as zero on writes, rather than retaining arbitrary guest data.
The six-counter choice is independent of the MPC7400 L2CR selection.

UMMCR1 (SPR 940) retains its read-only alias of MMCR1, and the
supervisor-only write permission of MMCR1 remains unchanged.
No event counting, overflow interrupts, or sampling is implemented
by this change. Existing migration layout is unchanged; old snapshots
may retain legacy reserved bits until the next MMCR1 write.
