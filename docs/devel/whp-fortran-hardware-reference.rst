Fortran reference checks for hardware arithmetic
=================================================

Fortran is an optional native test oracle, not an emulator runtime
dependency. The first reference checks binary Intel 8253/8254 output and
next-edge timing against independent wide-integer absolute tick arithmetic.
Run from the QEMU source tree::

  python3 scripts/tests/test-i8254-irq-timing.py
  python3 scripts/tests/test-pit-fortran.py

Set WHP_HOST_FC to a native Flang or GNU Fortran command supporting
selected_int_kind(38), and WHP_HOST_CC to the native C compiler when needed.
The reference runner extracts the actual C timing helpers rather than
reimplementing the emulator. No guest image or firmware is modified.

The comparison covers the existing binary timing semantics, including
mode aliases, odd periods, zero reload, gate behavior for modes 2/3,
exact edge rounding and signed clock bounds. It is not a hardware trace
and does not establish correctness of BCD counting, deferred reloads,
gate-trigger sequencing or full CPU/FPU behavior. The negative deadline
value -1 retains its existing meaning as the no-transition sentinel.

The production implementation stays in C and computes the next delay
from the fractional PIT tick relative to the current/load epoch, avoiding
an intermediate unbounded nanosecond conversion. Other numerical devices
can adopt a separate reference as warranted without linking Fortran into
the QEMU executable.
