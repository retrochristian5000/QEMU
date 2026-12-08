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
