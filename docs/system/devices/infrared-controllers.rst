National Semiconductor infrared controllers
==========================================

The Windows driver label "IBM Fast Infrared Port" is a research lead,
not a unique silicon identifier. Archived National Semiconductor driver
inventories include IBM and IBM ThinkPad labels and the PC87108,
PC87308, PC87338 and PC87560 controller families. The ThinkPad 560X is
reported to use a PC87108 in the historical Linux Infrared HOWTO.
Driver archives disagree on the mapping of IBM-branded labels to PnP
identifiers; recover the actual Windows 98 INF before assigning an ID.

PC87108A register core
---------------------

The PC87108A (August 1998 datasheet) supports legacy UART operation,
Sharp-IR, IrDA SIR, MIR, FIR and consumer IR. SIR reaches 115.2 kbit/s,
MIR 576 kbit/s or 1.152 Mbit/s and FIR 4 Mbit/s. UART compatibility
does not imply that a normal 16550 implements these modes.

The initial reusable bank helper in ``include/hw/char/pc87108-bank.h``
implements section 3.1.4 and table 4. The bank-select register and
line-control register share offset 3. Writes with BKSE clear update both;
writes with BKSE set update only the bank selector. Bank 3 provides
a read-only line-control shadow. Reserved selectors are reported as
invalid to the caller, not mapped to an arbitrary implemented bank.

The standalone unit test covers all 256 selector values and all
line-control values against all bank-select writes. No guest-facing
device has been registered. In particular this helper does not implement
device identification, the automatic fallback on legacy divisor access,
extended-mode control, DMA, IRQs, FIFO size changes, frame CRCs,
optical signaling or a remote IrDA backend.

Implementation plan
-------------------

* Reuse the serial core for compatible UART functions, without claiming
  that UART register offset 3 always has 16550 semantics.
* Implement controller-specific configuration and module identification,
  including the distinction between PC87108 and PC87108A and integrated
  Super I/O variants.
* Validate ISA I/O ownership and IRQ/DMA routing before exposing any
  firmware or PnP identity. Do not create an independent conventional
  COM port on the same resources.
* Model SIR and framed MIR/FIR transfers separately; implement DMA,
  interrupt conditions and optical peer delivery before advertising
  functional fast infrared support.

References
----------

* `National Semiconductor PC87108A datasheet, August 1998
  <https://weble.upc.edu/asig/crs/datasheets/PC87108.pdf>`_,
  sections 2.4-2.9, 3.1.4 and 3.4.2, table 4.
* `Historical Linux Infrared HOWTO
  <https://linuxdocs.org/HOWTOs/Infrared-HOWTO/infrared-howto-s-low-level-drivers.html>`_.
* `Archived National Semiconductor Windows driver inventory
  <https://www.driverguide.com/driver/detail.php?driverid=1386222>`_.
