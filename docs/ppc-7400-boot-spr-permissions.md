# MPC7400/7410 boot SPR permissions

References:
- MPC7410/MPC7400 RISC Microprocessor Reference Manual, Rev. 2,
  sections 2.1.5.2, 2.1.5.7.13, 2.3.2.4.3, tables 2-50, 2-60, 2-61.
  https://www.nxp.com/docs/en/reference-manual/MPC7410UM.pdf
- MPC7400 RISC Microprocessor User's Manual, sampled data address
  register and instruction exception descriptions.
  https://www.nxp.com/docs/en/reference-manual/MPC7400UM.pdf

PVR (287) and HID1 (1009) are read-only; supervisor writes execute
without changing their values. SDA (959) and USDA (943) are absent,
but supervisor boot writes are accepted without an exception.
No sampled-data storage is emulated. Retain invalid reads and
reject user writes. Other processor families are unchanged; the
MPC7450 does not provide the same SDA/USDA boot-write compatibility.

The existing SIAR write correction and implemented user aliases remain
unchanged. This is an access-semantics fix, not performance counting.
