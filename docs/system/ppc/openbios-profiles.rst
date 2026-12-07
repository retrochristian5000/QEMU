OpenBIOS PowerPC firmware profiles
==================================

Both firmware profiles are ELF32 big-endian PowerPC executables. They
differ in CPU compatibility, not in the host byte order.

* ``openbios-ppc`` (pan): retains mixed 32/64-bit startup and exception
  handlers for the existing Mac99 compatibility path.
* ``openbios-ppc32-be``: compiles out the mixed-width startup and exception
  paths for 32-bit processors such as the MPC7400/7410.

When the source OpenBIOS build is enabled, Meson builds and installs both
ROMs. The strict profile uses a separate object directory and output cache;
the builds share the PowerPC toolchain and run sequentially. The default
machine firmware name remains ``openbios-ppc`` until the dedicated ROM
has been boot-tested.

To compare the two on Sawtooth, keep the same guest configuration and
select one firmware explicitly::

    -bios openbios-ppc
    -bios openbios-ppc32-be

For a standalone build use ``OPENBIOS_PPC_PROFILE=ppc32-be`` with
``scripts/build-openbios.sh``. If overriding the build directory or output,
give each profile a separate path. The default diagnostics identify the
profile, and the build checks the generated configuration and reset-vector
symbol before publishing the ROM.
