# G4 SPR 0 exception recovery

MPC7410/MPC7400 RISC Microprocessor Reference Manual, Rev. 2,
sections 2.3.2.4.3, 4.3.2, 4.3.4, 4.6.7 and table 4-6:
https://www.nxp.com/docs/en/reference-manual/MPC7410UM.pdf
https://manualzilla.com/doc/5961063/mpc7410-mpc7400-risc-microprocessor-reference-manual?page=105

SPR 0 (MQ on the 601) is undefined on the G4. Both mtspr and mfspr
must cause an illegal-instruction program exception. Raise the native
program exception directly for undefined 74xx SPRs instead of routing
via the server HV emulation exception. Preserve IP/ILE on exception
entry as specified by table 4-6; ME is preserved except on machine
check. Log the delivered SRR0/SRR1, vector and handler MSR with -d int.

The paired Mac OS 9 accesses at 0x00f113c0 and 0x00f113c8 are
historically reported even on installations that boot:
https://www.emaculation.com/forum/viewtopic.php?t=9518

Use -d guest_errors,int,in_asm -D sawtooth-spr.log to distinguish
translation diagnostics from actual exception delivery and recovery.
If the first exception is delivered but the guest never returns or
repeats the same SRR0, inspect its handler and saved return context.
Do not treat the warning alone as proof of the sole boot blocker.

Synthetic ROM tests cover the same write/nop/read pattern, low/high
exception vectors, exact saved PCs, SRR1 cause, handler MSR, unchanged
source/destination GPRs and return through rfi. This is not the guest's
actual ROM code. No unsupported MQ register or address-specific
workaround is introduced.
