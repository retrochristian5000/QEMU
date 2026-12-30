# SeaBIOS GNU toolchain default

The automatic SeaBIOS lane now discovers GNU GCC and GNU binutils capable of
producing freestanding ELF32/i386 objects. It checks actual 16-bit compilation
and an ELF relocatable link; a Clang executable named gcc is not sufficient.

On macOS/ARM, install an x86 ELF cross suite and put its bin directory on PATH,
or pass its complete prefix:

```sh
BUILD_SEABIOS=1 SEABIOS_CROSS_COMPILE=/path/to/bin/i386-none-elf- ./build.sh
```

Use `BOOTSTRAP_I386_TOOLCHAIN=1` to explicitly select the existing managed
LLVM firmware bootstrap. An explicitly supplied cross prefix remains an
override. With `BUILD_SEABIOS=auto`, the existing shipped-ROM fallback
remains available if no usable GNU suite is found; explicitly requesting
firmware instead fails with a diagnostic. GNU discovery does not build or
download GCC or binutils. The host compiler, Win9x toolchain, OpenBIOS and
GRUB bootstrap policies are unchanged.

The existing SeaBIOS build stamps track the selected cross tools; a change
from LLVM to GNU invalidates the affected firmware build state. No guest ABI,
ROM sizes or machine profiles are changed.

## x86 target identities

The managed LLVM suite installs all four bare-metal prefixes
`i386-none-elf-`, `i486-none-elf-`, `i586-none-elf-`, and
`i686-none-elf-` in the same installation. The compiler, preprocessor
and assembler select their CPU baseline from the invoked prefix, while
all object tools share the little-endian ELF32/EM_386 ABI. Managed
SeaBIOS continues to select i386 by default. The GNU discovery probe
also accepts common short and canonical vendor spellings of these targets;
a name alone is never sufficient to establish firmware compatibility.

## Firmware metadata policy

Source builds default to `BIOS_DEBUG_INFO=0` (`-g0`) and suppress both
compiler unwind-table modes. To opt into compiler debug information, run
`BUILD_SEABIOS=1 BIOS_DEBUG_INFO=1 ./build.sh`. This selects a source build
rather than a prebuilt bundle and saves the setting for later Meson/Ninja
invocations. Older firmware configuration files default to no debug info.
The firmware compiler probe owns `CFLAGSWHOLE`; host overrides are not
forwarded by the managed firmware wrapper. Host QEMU debug settings and
SeaBIOS runtime debug logging are independent of this policy.

The managed SeaBIOS Make invocation sets `SCCACHE_BYPASS=1` for the
pinned WHP sccacher fork, which invokes the compiler directly without
starting or contacting its daemon. It also sets `SCCACHE_NO_CACHE=1`
and `SCCACHE_DIRECT=false` for launchers without the new bypass support.
The normal cross compiler is already unwrapped. These request-local
controls do not stop the shared daemon or disable host QEMU caching.
The firmware fingerprint includes the native compiler behind an explicit
sccache or ccache launcher, not just the launcher binary.

## Build the pinned GNU x86 cross suite

Run `./build.sh menuconfig`, open **Firmware → x86 cross-toolchain (SeaBIOS)**,
enable **Bootstrap pinned GCC + Binutils for SeaBIOS**, and select a GNU
bare-metal x86 cross target (default `i386-none-elf`). Leave the SeaBIOS LLVM
bootstrap at auto or n and the ROM provider at auto or source. This is an
opt-in paired build of Binutils and GCC, not a host compiler installation.
Both the Python and POSIX shell menus save the same settings. The portable
Python-only build core does not execute this Bash firmware adapter.

The same staged GNU Binutils/GCC engine used for PowerPC now supports the
32-bit bare-metal targets `i386-none-elf`, `i486-none-elf`,
`i586-none-elf` and `i686-none-elf`. Each target has its own install and
work directories. GCC uses the selected architecture as its default; the
SeaBIOS CPU profile still passes its explicit guest architecture flags.

```sh
BUILD_SEABIOS=1 BOOTSTRAP_I386_GNU_TOOLCHAIN=1 ./build.sh
BUILD_SEABIOS=1 BOOTSTRAP_I386_GNU_TOOLCHAIN=1 I386_GNU_TOOLCHAIN_TARGET=i586-none-elf ./build.sh
# Standalone, with an absolute optional I386_GNU_TOOLCHAIN_DIR:
I386_GNU_TOOLCHAIN_TARGET=i686-none-elf ./scripts/bootstrap-i386-gnu.sh
```

The bootstrap exports the QEMU-pinned GCC and Binutils-GDB revisions, builds
Binutils first, and then installs a freestanding C compiler (not a hosted
libc, libgcc runtime, C++ compiler or debugger). Its checks require
little-endian ELF32/i386 and a compiler-driven relocatable link of a
16-bit-mode object. An explicit GNU bootstrap forces source firmware builds;
it cannot be combined with the LLVM bootstrap or an external cross prefix.
Automatic discovery and the existing LLVM opt-in remain unchanged.

## Firmware ISA baseline

The ordinary ROM still uses `BIOS_CPU=i386`, regardless of the selected
GNU compiler's default architecture. The firmware also supports explicit
`BIOS_CPU=i486`, `i586`, and `i686` profiles, independently of ROM layout.
The 386 profile uses a 386-compatible byte-swap sequence; newer profiles
may use BSWAP. Emulator shadow/SMM cache flushes test the running CPU's
EFLAGS.AC capability before using WBINVD. This does not imply that every
386 machine has SMM or that the complete BIOS has been validated on a 386.

For isolated profile experiments, use a separate output/build root so
a tuned firmware image does not replace the ordinary ROM set.
