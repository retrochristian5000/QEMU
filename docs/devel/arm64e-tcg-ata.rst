ARM64e TCG and legacy x86 disk reads
===================================

The Apple arm64e ABI is distinct from generic ARM64 with PAUTH hardware.
The native AArch64 backend strips helper addresses before BL/BLR, while
generic TCG retains callable C function pointers (including TCI).
C-to-JIT entry is signed with the ordinary function-pointer key and
zero discriminator; the generated prologue signs LR with the B key
before changing SP and restores SP before RETAB. X18 is reserved.
Do not use the broad __PTRAUTH__ macro to select a platform ABI.

The macOS CI lane now runs a standalone x86 ROM against a disposable
patterned IDE disk using REP INSW and REP INSD, with nonzero high
halves of ECX/EDI, zero-count REP, and a destination at guest 3FFEh.
Both split-W^X modes and instruction-counting modes are checked.
This exercises actual port helpers and a split guest-page store.
The 16 KiB-aligned guest boundary is not a guarantee of host physical
page alignment. This bypasses SeaBIOS and LILO to isolate TCG/IDE;
it is not a real LILO boot or a benchmark.

References:
- https://clang.llvm.org/docs/PointerAuthentication.html
- https://developer.apple.com/documentation/xcode/writing-arm64-code-for-apple-platforms
