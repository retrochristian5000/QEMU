OpenBIOS PowerPC firmware profiles
==================================

All firmware profiles are ELF32 big-endian PowerPC executables. They
differ in CPU compatibility, not in the host byte order.

* ``openbios-ppc`` (pan): retains mixed 32/64-bit startup and exception
  handlers for the existing Mac99 compatibility path.
* ``openbios-ppc32-be``: compiles out the mixed-width startup and exception
  paths for 32-bit processors such as the MPC7400/7410.

When the source OpenBIOS build is enabled, Meson builds and installs both
baseline ROMs and CPU-tuned pan variants. Each uses a separate object
directory and output cache; builds share the toolchain sequentially.

Automatic CPU selection
-----------------------

For ``g3beige``, ``mac99``, ``powermac3_1`` and ``40p``, QEMU selects the
default firmware from the realized guest processor family. The same
choice applies to CPU aliases and the machine's default CPU:

* G3 (740/750 and related models): ``openbios-ppc-tuned-750``.
* Early G4 (7400/7410): ``openbios-ppc-tuned-7400``.
* Later G4 (7450/74xx derivatives): ``openbios-ppc-tuned-7450``.
* G5 (970/970FX/970MP, built for the PPC64 system target):
  ``openbios-ppc-tuned-970``.
* Other processors, including the 604 baseline: ``openbios-ppc``.

The tuned variants retain the generic pan firmware ISA and startup
compatibility; tuning does not select the strict PPC32 profile. If a
matching ROM is not installed, QEMU warns and uses the generic pan image.
If a ROM is found but invalid, QEMU reports a loading error instead of
silently falling back. An explicit ``-bios`` or machine firmware setting
always takes precedence, including an explicit ``-bios openbios-ppc``.
Other PowerPC platforms with different firmware are unaffected.

To compare the two on Sawtooth, keep the same guest configuration and
select one firmware explicitly::

    -bios openbios-ppc
    -bios openbios-ppc32-be

For a standalone build use ``OPENBIOS_PPC_PROFILE=ppc32-be`` with
``scripts/build-openbios.bash``. If overriding the build directory or output,
give each profile a separate path. The default diagnostics identify the
profile, and the build checks the generated configuration and reset-vector
symbol before publishing the ROM.
