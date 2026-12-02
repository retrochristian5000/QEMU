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
