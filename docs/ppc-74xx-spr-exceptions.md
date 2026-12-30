# PowerPC 74xx undefined SPR accesses

The MPC7400 User's Manual, sections on program exceptions and SPR
access, specifies an illegal-instruction program exception for invalid SPR
fields. SPR 0 is MQ on older POWER/601 implementations, not a G4 register.
The 74xx exception handler sets SRR1's illegal-instruction cause
(0x00080000) rather than its privileged-instruction cause (0x00040000).
Registered SPR permissions and other CPU families remain unchanged.

References:
- https://www.nxp.com/docs/en/reference-manual/MPC7400UM.pdf
- https://www.ibm.com/docs/en/aix/7.1.0?topic=set-mtspr-move-special-purpose-register-instruction

A Mac OS 9 guest can intentionally access SPR 0; the diagnostic alone is
not proof of a boot failure. Confirm SRR0, SRR1 and exception-handler
execution in a TCG trace before attributing the failure to this access.
