# Downloadable SeaBIOS ROMs

The QEMU repository publishes GNU-built ROM bundles from GitHub Actions.
A bundle key includes the committed QEMU roms tree (including the SeaBIOS
gitlink and QEMU ROM configuration files) and the publisher/consumer code.
No latest-release lookup is used. Each bundle has a manifest, SHA-256
checksums, exact firmware source pin and validated ROM sizes. The HTTPS
release is trusted as a publisher; checksums are not independent signatures.

The normal Bash build uses the following providers:

- `SEABIOS_PROVIDER=auto` (default): use a verified cached or downloadable
  bundle first, then try the existing local build. If BUILD_SEABIOS is also
  auto and local preparation fails, retain the existing shipped-ROM fallback.
- `SEABIOS_PROVIDER=github`: require the matching cached or downloaded bundle.
- `SEABIOS_PROVIDER=source`: use the local firmware build without fetching ROMs.

`QEMU_DOWNLOAD_DEPENDENCIES=0` disables new bundle downloads but permits
validated cached bundles. For an offline source build, initialize required
submodules and install tools before disconnecting, then run:

```sh
BUILD_SEABIOS=1 SEABIOS_PROVIDER=source QEMU_DOWNLOAD_DEPENDENCIES=0 ./build.sh
```

Custom firmware toolchain/optimization choices and GRUB/hybrid ISO builds
use source mode. The bundle covers the standard 128/256 KiB BIOS, microvm,
440BX alias, IDE option ROM, nine VGA ROMs and the separate CT1741 MCU ROM.
Optional Pentium variants, GRUB and user-supplied controller dumps are not
downloaded. No source-tree ROM is overwritten; verified files are staged in
the build directory using the existing Meson outputs and install targets.

The CI release includes the pinned SeaBIOS source archive with its license
notices; the QEMU release tag identifies the corresponding QEMU ROM build
rules, configurations and IDE option ROM source. CI publishes only after
all ROMs pass the packaging checks.

## Pinned controller firmware compiler

CI initializes the nested `roms/seabios/toolchains/sdcc` gitlink and builds
the MCS-51 host compiler, assembler, linker, runtime and makebin from that
revision. It does not install the distribution's SDCC package. The SeaBIOS
pin transitively identifies SDCC; the release includes its exact source
archive and revision link. A compiler failure prevents publishing a new
bundle. It does not change the local x86-only source-build requirements.

For a local source build using the same SDCC fork:

```sh
git submodule update --init roms/seabios
git -C roms/seabios submodule update --init toolchains/sdcc
sdcc_bin=$(roms/seabios/scripts/bootstrap-sdcc.sh "$PWD/build/whp-sdcc")
PATH="$sdcc_bin:$PATH" SEABIOS_PROVIDER=source ./build.sh
```

The dedicated prefix is outside SeaBIOS. For offline builds, initialize the
nested dependency and install its host prerequisites before disconnecting.
The existing system-SDCC path remains available.
