# G4 mtmsr context transitions

Reference: PowerPC RISC Microprocessor Family Programming Environments
Manual (June 2003), sections 2.3.18, 4.4.2.1 and instruction description
on page 528.
https://www.ece.lsu.edu/ee4720/doc/powerpc3264.pdf
https://manuals.plus/m/11d1ba9e693a10cbd5c6636542d09b80a9618206dedfb7d0d3ed159de2ddbc9b

Hash32 TLB invalidations may be deferred until a synchronizing event.
The translator's isync only checks deferred invalidation in supervisor
state. A full 74xx mtmsr can change PR before the next isync, leaving
the previous local invalidation pending. Complete pending local
invalidations before the full MSR store. This is conservative early
synchronization, not a new unconditional TLB flush. Keep the existing
L=1 and other CPU-family paths unchanged; global synchronization still
requires its existing mechanism.

The regression ROM also verifies the documented EE behavior: when a
DEC interrupt is pending, enabling EE takes it before the next
instruction, with the next address saved to SRR0. It is separate
coverage, not a direct test of stale hash32 mappings. Further tests
should exercise changed PTEs and PR/IR/DR transitions.

LE changes remain blocked by mtmsr pending an audit of older PowerPC
little-endian address munging, including code fetch and data access.
The 2003 32-bit mtmsr encoding has no L operand, but reserved fields
have boundedly undefined behavior on original silicon; no new
invalid-encoding exception policy is introduced here.
