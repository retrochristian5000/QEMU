# MOS6522 Port A

Rockwell R6522 VIA datasheet, printed pages 2-38 through 2-40:
https://www.princeton.edu/~mae412/HANDOUTS/Datasheets/6522.pdf

ORA retains all eight output bits regardless of DDRA. The effective pin
state continues to use the existing external input representation.
Register 15 accesses the same data without clearing CA interrupt flags.
Register 1 acknowledges CA1 and non-independent CA2 interrupts.
PMU/CUDA have no implemented Port A board callback; ordinary data writes
need no such callback. CA2 handshake/pulse output and external input
latching remain incomplete. Port B protocol behavior is unchanged.

The optional mos6522/ora migration subsection preserves hidden latch
bits; older streams reconstruct the latch from their effective pin
value. Migration to older binaries with the new subsection is not
guaranteed. Test both PMU and CUDA as well as Quadra VIA consumers.
