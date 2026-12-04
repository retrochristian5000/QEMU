ISA I/O channel ready and port cycles
=====================================

The PC/XT and AT expansion connectors carry IOCHRDY. A responding
resource can pull this signal low to extend a bus cycle, then release
it when the transfer can finish. This is not the same as an FDC RQM
bit, UART status bit, DMA request, or an interrupt.

The current ISA bus is functional rather than cycle-accurate.
MemoryRegion and PortioList callbacks complete synchronously; neither
slot width nor a successful register access establishes electrical
readiness. PortioList gives an explicitly registered word callback
priority. If no word callback exists, its word fallback independently
decodes each byte in increasing address order, with an unhandled byte
reading as 0xff or ignoring writes. This fallback does not simulate
IOCS16# or count wait states.

A future timed implementation needs a board clock and timing policy,
a selected resource for the current transaction, a bounded ready
deadline, and a means of suspending/resuming the issuing CPU without
repeating side-effecting accesses. Memory cycles and DMA cycles need
their own contracts. Do not sleep or poll indefinitely under the BQL,
advance guest time independently of the accelerator, or reinterpret
guest device status as IOCHRDY. Reset, migration and replay need
explicit pending-transaction handling before enabling timed cycles.

References
----------

* IBM Personal Computer AT Technical Reference, March 1986, I/O
  channel signals (I/O CH RDY).
  https://bitsavers.trailing-edge.com/pdf/ibm/pc/at/6183355_PC_AT_Technical_Reference_Mar86.pdf
* Hardware Book, ISA connector and timing diagrams.
  https://www.hardwarebook.info/ISA
