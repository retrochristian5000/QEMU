# Intel XED runtime observer

This optional runtime integration adds `-d xed` to x86 TCG. Both
translators emit a record immediately after ordinary instruction decoding,
before the instruction end is published. The observer consumes the mode,
stack width, linear PC, decoded length and already-consumed bytes. It does
not reread guest memory or execute guest instructions. Original 8086
decoding and unusual real-mode defaults are excluded.

The XED observer is a separate Apache-2.0 executable, not linked into
GPLv2 QEMU. It requires no plugin or test guest. The normal build is
unchanged; even `-d all` does not opt in.

Build from the source root (Unix-like hosts):

    tools/xed/build-observer.sh build/xed-runtime

The script fetches only the explicitly requested dependency repositories,
checks exact commit IDs, and does not overwrite existing checkouts. Set
`XED_KIT` to use an independently installed host-compatible static kit.
`CC`, `PYTHON` and `JOBS` can be set explicitly. The default pins are:

- [XED v2026.08.23](https://github.com/intelxed/xed/commit/0bcb6237345c5066726dcc08b3d87928df3b5b26)
- [mbuild v2026.08.23](https://github.com/intelxed/mbuild/commit/1b437e409221a2b5703b4d8896baa20d43e4ba1a)

For build details see https://intelxed.github.io/build-manual/.
Native Darwin arm64 kit availability must be verified independently.

For an existing guest, add `-accel tcg -d xed -D xed-runtime.log` to
the normal QEMU invocation, optionally restricting the address range with
`-dfilter`. Then run:

    build/xed-runtime/xed-observer < xed-runtime.log

The observer can also consume a live stream via the emulator's stderr
when `-D` is omitted, but logs and guest output sharing stderr should be
considered when choosing the transport. Each record is self-describing
so firmware mode switches do not require separate runs. Decode errors or
length differences are diagnostic candidates, not proof of a TCG bug:
faulting instructions, vendor extensions and custom CPUID feature overrides
are not modeled by this comparison. Missing bytes are reported separately.
No records, malformed records, unavailable bytes or candidates produce
a nonzero observer exit status. QEMU retains all execution authority.

The existing standalone XED tests and address generation checks are
unchanged. No direct library linking or guest-semantic changes are made.

License background:
https://www.gnu.org/licenses/license-compatibility.html

## Pentium opcode checks

Run the Pentium, SSE and x87 chip matrices after compiling the observer:

    build/xed-runtime/xed-observer --selftest

It checks both acceptance and rejection of CPUID, RDTSC, CMPXCHG8B,
EMMS, PADDB, CMOVZ, SYSENTER, FXSAVE, ADDPS and ADDPD in 32-bit mode.
Pentium Pro is an independent P6 reference, not an MMX superset.
The expected boundaries follow the pinned XED chip definitions:
https://github.com/intelxed/xed/blob/0bcb6237345c5066726dcc08b3d87928df3b5b26/datafiles/xed-chips.txt

For a controlled guest using the P54C model:

    qemu-system-i386 -accel tcg -cpu pentium-v2 -d xed -D pentium.log ...
    build/xed-runtime/xed-observer --chip pentium < pentium.log

For the historical QEMU Pentium (P55C), use --chip pentium_mmx.
The unversioned QEMU alias must be checked against the active machine's
CPU version. For Pentium II and III use --chip pentium2 or --chip pentium3.
Pentium Pro and Pentium 4 are also available as reference profiles even
where QEMU does not provide an exact corresponding named CPU model.

The profile is explicit: it applies to every record in the selected log
and is not inferred from the CPU name or CPUID overrides. No --chip
retains unrestricted decoding. Chip rejection is a diagnostic candidate,
not evidence that TCG incorrectly executed the instruction: an instruction
which correctly raises #UD can also produce a translation record.
The matrix exercises XED only, not guest execution or exception delivery.

## Legacy SSE opcode checks

The build script also runs 161 fixed SSE checks (23 encodings across
seven XED profiles). To run only this matrix:

    build/xed-runtime/xed-observer --selftest-sse

The profiles are pentium2 (negative baseline), pentium3 (SSE),
pentium4 (SSE2), prescott (SSE3), merom (SSSE3), penryn (SSE4.1)
and nehalem (SSE4.2). These are Intel reference profiles, not claims
that every corresponding QEMU model exposes the same CPUID bits.

The matrix checks opcode identity, length, chip availability, explicit
memory operand width and effective address width. It includes the four
mandatory-prefix variants of ADD and MOV, load/store forms, address
override, HADD, PSHUFB, PTEST, ROUND, PCMPGTQ and CRC32. CRC32 is an
SSE4.2 feature but operates on integer registers, not XMM registers.

For a runtime log captured with -d xed from a compatible guest model:

    build/xed-runtime/xed-observer --chip penryn < sse.log

The runtime path continues to compare instruction length and chip
availability only. The metadata assertions in the fixed matrix are
independent XED reference checks; they do not compare TCG's operand
widths or actual memory accesses yet. No SSE arithmetic, MXCSR,
exception handling, or guest state changes are made by this observer.

## Intel x87 checks

The build selftest includes 348 x87 checks: 29 encodings, six Intel
profiles (i386fp, i486, pentium, pentiumpro, pentium4, prescott),
and 16- and 32-bit protected-mode decoding. Run separately with:

    build/xed-runtime/xed-observer --selftest-x87

Check instruction identity, length, chip support, memory operand width,
address width and read/write direction. The matrix covers 80-bit real
and packed BCD, integer conversions, control words, 80387-era
transcendental/remainder and unordered comparison instructions,
P6 conditional moves and EFLAGS comparisons, and all three SSE3
FISTTP operand sizes. XED groups early x87 instructions under X87,
so i386fp is the earliest tested reference, not proof of 8087/80287
instruction availability. No AMD-specific or undocumented aliases are
asserted. See the pinned xed-isa.txt and xed-chips.txt:
https://github.com/intelxed/xed/blob/0bcb6237345c5066726dcc08b3d87928df3b5b26/datafiles/xed-isa.txt
https://github.com/intelxed/xed/blob/0bcb6237345c5066726dcc08b3d87928df3b5b26/datafiles/xed-chips.txt

The i386 TCG FISTTP execution regression also checks 16-bit stores
and truncation under all four x87 rounding-control settings.
XED does not evaluate x87 numerical results, stack state, exception
priority or control-word behavior. These require guest execution tests.

## Pentium II opcode and state checks

Run the 56-case P6 boundary matrix (14 encodings, four Intel profiles):

    build/xed-runtime/xed-observer --selftest-pentium2

This compares Pentium MMX, Pentium Pro, Pentium II and Pentium III
for MMX, P6 conditional operations, SYSENTER/SYSEXIT, FXSAVE/FXRSTOR
and the absence of SSE before Pentium III. SSE2 is a negative control.
The full build selftest includes this matrix.

The freestanding i386-linux-user test test-i386-pentium2 checks CPUID
feature bits, MMX packed addition, FXSAVE/FXRSTOR tag and data
preservation, EMMS and subsequent x87 execution. It runs with
-cpu pentium2 and does not rely on a modern guest libc. Exit codes
1 through 4 identify CPUID, tag, MMX data and x87 failures respectively.
It does not test privileged SYSENTER execution or exception delivery.
XED remains an independent decoding reference, not a numerical model.

## Intel i486 checks

Run 63 fixed checks (21 encodings across i386fp, i486 and pentium)
in 32-bit protected mode:

    build/xed-runtime/xed-observer --selftest-i486

The matrix checks the 486 instruction boundary, including BSWAP,
CMPXCHG, XADD, CPUID, INVD, WBINVD, INVLPG and RSM, plus MOV as
a positive baseline and RDTSC, RDMSR, WRMSR and CMPXCHG8B as
Pentium-only controls. XED's CPUID support represents a later 486
reference, not every early 486 stepping. Memory widths are checked
for the byte, word and dword integer forms. Privilege and SMM
requirements are not tested by decode.

The separate freestanding i386-linux-user test test-i386-i486 runs
with QEMU's -cpu 486 (not -cpu i486). It checks BSWAP, XADD overflow
and carry, locked word XADD, successful/failed CMPXCHG and partial
accumulator preservation. Exit codes 1, 2 and 3 identify BSWAP,
XADD and CMPXCHG failures. No privileged instructions are executed.
The full observer build selftest includes the i486 matrix.

## 32-bit protected-mode MOV metadata

Run the 128-case reference matrix (16 encodings, four Intel chip
profiles, two stack widths):

    build/xed-runtime/xed-observer --selftest-pm32

Ordinary MOV register/memory forms 88-8B in 32-bit protected mode
now also emit XEDPM records when -d xed is enabled. Both decoders
capture their own decoded address width, memory operand byte count
and direction after operand validation. Records use the bytes already
consumed by TCG. The standalone observer compares these fields to XED
in legacy32 mode using the recorded stack width. XEDLIVE records remain
backward compatible. XEDPM records are counted separately; an unavailable
or mismatching record fails the observer. A log with no XEDPM records
does not establish that this comparison ran.

The matrix includes 66/67 overrides, SIB, displacement-only and
FS/GS override examples. It checks instruction identity and widths
and direction, not the actual SIB arithmetic, segment base, descriptor
permissions or paging. Stack width is independent of code and operand
size. This is a translation-time comparison, not a record of actual
memory transactions or guest execution. No guest semantics change.
