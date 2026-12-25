IA32 EFI-first compatibility firmware
====================================

The historical IA32 OVMF platform and CSM were present together in
edk2-stable202311. The current ``roms/edk2`` pin lacks those components.
The separate ``roms/edk2-csm`` pin enables an isolated experiment, without
downgrading the maintained EFI platform. The historical firmware is not
appropriate as a security-maintained general purpose default.

Build the compatibility firmware from its pinned sources::

    git submodule update --init roms/edk2-csm roms/seabios
    git -C roms/edk2-csm submodule update --init -- \
        BaseTools/Source/C/BrotliCompress/brotli \
        MdeModulePkg/Library/BrotliCustomDecompressLib/brotli \
        CryptoPkg/Library/OpensslLib/openssl \
        MdePkg/Library/BaseFdtLib/libfdt \
        MdePkg/Library/MipiSysTLib/mipisyst
    bash scripts/build-efi-csm.bash build/efi-csm

These are the pinned IA32 OVMF and BaseTools dependencies; unrelated
historical unit-test repositories are not needed by this build.

The script compiles SeaBIOS as CSM16, not as a standalone BIOS, and
embeds it into IA32 OVMF. No firmware binary is committed. Native EFI
and legacy boot tests are separate and run against the same generated
firmware. Secure Boot is disabled in this compatibility lane.

The new machine profile uses this image by default::

    qemu-system-i386 -M q35-efi-csm -L build/efi-csm

For persistent EFI variables, copy the generated variables template to a
private per-VM file and supply code and variables as pflash backends.
This is an experimental profile; the original Q35 and i440FX machines
keep their existing SeaBIOS default. A user can still explicitly pass
``-bios bios-256k.bin`` to select standalone SeaBIOS.

Modern OVMF remains independent, and native Intel Mac OS X boot also
requires Apple-specific platform compatibility beyond standard EFI.
