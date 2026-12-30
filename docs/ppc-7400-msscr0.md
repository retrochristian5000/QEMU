# MPC7400/7410 MSSCR0

Reference: MPC7410/MPC7400 RISC Microprocessor Reference Manual,
Rev. 2, section 2.1.5.3, table 2-8 (pages 2-19 to 2-20),
and section 3.5.2 (page 3-38).
https://www.nxp.com/docs/en/reference-manual/MPC7410UM.pdf

MSSCR0 (SPR 1014) retains control bits 0-7. Bit 8 (DL1HWF)
initiates a data-cache flush and clears upon hardware completion.
TCG does not model dirty L1 cache lines, so completion is immediate.
Preserve read-only EMODE and ABD (bits 10-11) across guest writes.
Reserved bits read back zero after a write. Supervisor permissions
remain unchanged. The existing reset straps are unchanged; the
physical Sawtooth MPX configuration requires a separate board audit.
No cache coherence protocol, timing or snoop simulation is added.
MPC745x/e600 have different layouts and are intentionally unchanged.
Old migration streams may contain stale read-only bits from the
previous unrestricted storage implementation.

The TCG tests exercise reset readback, control writes, attempts to
change straps and reserved bits, a flush polling loop and clearing
the controls on both 7400 and 7410.
