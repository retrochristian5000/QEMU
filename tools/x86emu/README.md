# libx86emu integer execution reference

This optional standalone host tool checks a fixed corpus of ordinary x86
integer instructions against explicit architectural expectations. QEMU's
i386-linux-user regression executes the identical bytes with the identical
inputs and flag masks. Neither engine is treated as infallible. A difference
is a candidate for investigation, not a reason to change TCG automatically.

Build and execute the host reference from the source root:

    tools/x86emu/build-reference.sh build/x86emu-reference

The script fetches the independent upstream repository at exact commit
[ce81129c57fdfbf690bebc210a8db97d926cc5e7](https://github.com/wfeldt/libx86emu/commit/ce81129c57fdfbf690bebc210a8db97d926cc5e7).
It refuses mismatched pins or tracked modifications, compiles an explicit
source list without the ELF-specific upstream Makefile, and does not install
anything system-wide. The upstream license and notices remain in its checkout.
Native Darwin/arm64 build compatibility is not assumed.

The TCG test is test-i386-x86emu-integer, configured for -cpu 486, with no
guest libc. Both runners include tests/tcg/i386/x86emu-vectors.h.
The original 13 cases cover ADD, ADC, SUB, SBB, CMP, INC, DEC, XOR, SHL, SAR, XCHG
and the 16-bit operand override in a 32-bit code segment. Compare EAX,
ECX and architecturally defined arithmetic flags; undefined flags are masked.
The reference runs each fixed instruction sequence in a fresh emulator instance with
a one- or two-instruction limit, restricted emulated code memory and no I/O permissions.
No guest or firmware image is loaded. The flat protected-mode cache setup
does not validate descriptor loading, paging or privilege transitions.

The library does not implement a complete x86 CPU and does not replace TCG.
No x87, MMX, SSE, privileged execution, arbitrary guest replay, or memory
operand equivalence is claimed by this initial integer suite. Existing XED
decoding coverage is unchanged. The default QEMU build gains no dependency.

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
