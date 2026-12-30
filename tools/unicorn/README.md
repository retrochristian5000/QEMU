# Unicorn x86 execution reference

Optional standalone execution reference using Unicorn 2.1.4,
pinned to [8028ec436f2d9376525352dd38ed9ed6b9f6be10](https://github.com/unicorn-engine/unicorn/commit/8028ec436f2d9376525352dd38ed9ed6b9f6be10).
Unicorn is derived from QEMU CPU emulation; agreement with current TCG
is not independent architectural proof and shared defects are possible.
The separate upstream checkout retains its license and notices.

    tools/unicorn/build-reference.sh build/unicorn-reference

This verifies the exact dependency commit, refuses tracked modifications,
builds only the x86 backend via CMake, and runs the reference. Darwin
uses the native arm64 or x86_64 slice rather than the upstream universal
default. Set CC before the initial CMake configure, CMAKE to select
the CMake executable, and JOBS for parallelism. Use a single-config
CMake generator for the script. Native macOS compilation is not yet verified.

The same fixed 41 vectors in tests/tcg/i386/x86emu-vectors.h are used by
Unicorn, libx86emu and test-i386-x86emu-integer under QEMU TCG.
The Unicorn reference selects UC_MODE_32 and UC_CPU_X86_486, creates
a fresh engine per vector, maps private code memory, removes write
permission after loading, and executes one or two instructions with a timeout.
It checks EAX, ECX, defined EFLAGS bits and the final instruction pointer
against the explicit expectations. It does not load arbitrary binaries,
firmware or VM images or map host devices. The default QEMU build
and existing XED and libx86emu tools are unchanged.

Run the existing libx86emu reference separately:

    tools/x86emu/build-reference.sh build/x86emu-reference

Run test-i386-x86emu-integer using the configured i386-linux-user
TCG test harness. An engine failure or mismatched state is a diagnostic
candidate. These tests do not establish descriptor, paging, interrupt,
privilege, floating-point or full CPU-generation correctness.

## EFLAGS boundary and synchronization coverage

The shared corpus now has 41 vectors: 13 original, 23 additional
single instructions and five two-instruction sequences. New cases cover
ADC/SBB carry and borrow boundaries, same-register SBB, immediate-zero
optimizations, partial registers, effective zero shift/rotate counts,
rotate-through-carry, SAHF/LAHF, CLC/STC/CMC and signed IMUL.
The sequence cases test lazy flag producer/consumer behavior without
intervening flag reads. Only defined flag bits are asserted; IMUL
checks CF and OF, not its undefined arithmetic flags.

Inspired by Unicorn's pinned cc_helper_template.h and its EFLAGS
regressions. The 28 new expected results were checked on native x86
in 64-bit mode using the equivalent legacy integer encodings; the
freestanding 32-bit guest source compiled, but native 32-bit execution
was unavailable in that environment. Emulator execution remains to be
verified. No production flag helper replacement is justified by these
reference checks alone.

## Base Intel MMX comparison

The reference also runs ten fixed MMX vectors on UC_CPU_X86_PENTIUM2,
using the same instruction bytes and expected 64-bit results as the
freestanding test-i386-mmx-reference guest. The vectors cover PMADDWD
wraparound and self-aliasing, full-width variable shift counts, and
signed/unsigned saturation. All ten expected results were checked on
native x86-64 hardware using the legacy MMX encodings. A standalone
UBSan reproducer diagnosed the original signed PMADDWD sum overflow
and the unsigned replacement produced 0x80000000 without that diagnostic.
Full QEMU and Unicorn builds and execution remain unverified.

The Unicorn runner initializes MMX registers using guest MOVQ loads,
executes one fixed operation, stores the result with MOVQ and executes
EMMS. It uses separate code and data pages, explicit little-endian
encoding and a five-instruction budget. The 41 integer cases remain
unchanged; libx86emu does not participate in MMX testing.
