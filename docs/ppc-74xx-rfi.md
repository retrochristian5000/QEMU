# G4 rfi interrupt endianness

References:
- MPC7410/MPC7400 RISC Microprocessor Reference Manual, Rev. 2,
  section 4.3, especially 4.3.2 and 4.3.4:
  https://www.nxp.com/docs/en/reference-manual/MPC7410UM.pdf
- MPC7400 User's Manual, table 2-2 (SRR1 bit 15, address parity):
  https://www.nxp.com/docs/en/reference-manual/MPC7400UM.pdf
- MPCFPE32B Programming Environments Manual, Rev. 2, section 4.4.1:
  https://bitsavers.trailing-edge.com/components/motorola/PowerPC/2001_MPCFPE32B_PowerPC_Programming_Environments_Manual_Rev_2.pdf

SRR1[15] contains exception information rather than saved ILE. On
74xx rfi, preserve the current MSR[ILE] instead of copying this bit.
Other implemented saved MSR fields retain their existing handling;
do_rfi still aligns SRR0, clears POW, flushes pending local TLB
invalidations, clears the reservation and exits the translation block.
Other exception models and rfid are unchanged.

Add runtime logging of restored NIP/MSR and source SRR0/SRR1 under
-d int. The tests exercise both ILE states, deliberately opposite
SRR1 bit 15 values, VEC restoration, RI, ME, and unaligned SRR0.
The tests keep LE clear, and do not assert that legacy little-endian
instruction/address mapping is implemented. This is not evidence of
successful Mac OS exception recovery until runtime testing.
