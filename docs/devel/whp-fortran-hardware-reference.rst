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

X86 timestamp counter (TSC)
---------------------------

Run the optional native Fortran comparison::

  python3 scripts/tests/test-x86-tcg-tsc.py
  python3 scripts/tests/test-tsc-fortran.py

The reference uses wide integers to compute floor(elapsed_ns * kHz /
1000000), modulo 2**64, and the RDTSC offset and EDX:EAX result.
It extracts both C helpers and supplies synthetic clock values. It covers
configured frequencies, unconfigured/non-TCG fallback, high frequencies,
clock bounds, fractional ticks, unsigned wraparound and offset addition.
A negative elapsed virtual-clock value is treated as outside the valid
clock domain and clamped to zero for configured TCG scaling only. This
is a defensive policy, not a claim that normal VM clocks go negative.
No changes are made to the historical fallback source, migration format,
MSR handling, instruction permission checks or nested virtualization.
The synthetic test does not measure host scheduling or guest clock drift.

TCG integer constant folding
----------------------------

Run the host-only numerical reference::

  python3 scripts/tests/test-tcg-fortran.py

The test compares the optimizer's signed and unsigned division/remainder
switch arms and result-width normalization against a wide-integer Fortran
oracle. It includes 32/64-bit bounds, upper-bit truncation, sign extension,
zero divisors, minimum signed values divided by -1, and seeded random inputs.
The C harness enables UBSan with recovery disabled. The original optimizer
handled zero divisors but could perform overflowing signed division or
remainder in the host compiler. The new helper widens i32 operands and
avoids the unrepresentable i64 quotient.

The TCG operation contract still defines division by zero and signed
quotient overflow as undefined (see tcg-ops.rst). The chosen folded values
are arbitrary nontrapping representatives, not new guest instruction
semantics. Guest frontends remain responsible for architecturally required
exceptions. Runtime helpers, TCI and JIT backends are not altered or
validated by this isolated test. No Fortran runtime is linked to QEMU.

SoftFloat significand shifts
---------------------------

Run the native Fortran comparison::

  python3 scripts/tests/test-softfloat-fortran.py

The oracle independently moves individual bits of a 128-bit integer,
recording discarded bits for right-shift jamming. The C harness extracts
shift128Left, shift128Right and shift128RightJamming from the real header
and runs them with undefined-behavior sanitizer recovery disabled. It
covers nonnegative counts through INT32_MAX, every single-bit position,
word boundaries and deterministic random cases. Left shifts of 128 or
more bits now produce zero instead of executing an oversized host shift.
Negative shift counts remain outside the helper contract.

The reference complements, not replaces, Berkeley TestFloat and tests/fp.
It checks significand mechanics, not whole floating-point operations,
IEEE rounding modes, exception flags, target-specific NaN propagation,
or the reachability of oversized shifts in a guest instruction. It is
not linked into the QEMU executable.
