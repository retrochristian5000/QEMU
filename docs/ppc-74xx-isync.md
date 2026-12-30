# G4 isync context synchronization

References:
- MPC7400 User's Manual, synchronization and user-level cache
  instructions, table 2-49:
  https://www.nxp.com/docs/en/reference-manual/MPC7400UM.pdf
- MPC7410/MPC7400 Reference Manual, section 2.3.2.4:
  https://www.nxp.com/docs/en/reference-manual/MPC7410UM.pdf
- IBM isync instruction description:
  https://www.ibm.com/docs/en/aix/7.2.0?topic=set-isync-ics-instruction-synchronize-instruction

isync is a user-accessible context synchronization instruction. Check
pending local TLB invalidations on 74xx in both privilege states. This
is defensive coverage alongside the existing mtmsr/rfi synchronization,
not proof that the normal boot sequence still has a pending invalidation.
For a local-only check, mask off the global-only flag before calling
the helper. Preserve global synchronization, other models' privilege
gate, the existing memory barrier and translation-block exit.

The synthetic ROM tests run a RAM function, enter problem state, replace
its instruction with the dcbst/sync/icbi/isync sequence, and run it
again. QEMU's existing store-driven TB invalidation is retained. The
tests cover the instruction synchronization sequence, not a forced
pending TLB flag in problem state or a changed hash32 PTE. No physical
cache simulation or whole-TB-cache flush is introduced.
