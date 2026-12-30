Meson-owned OpenBIOS bootstrap
==============================

The WHP build treats OpenBIOS as a firmware output in QEMU's Meson and Ninja
graph on every host.  The orchestration layer does not build firmware before
QEMU configuration, so only one part of the build owns ``openbios-ppc``.

Build graph
-----------

The ``whp_prepare_sources`` stage in
``scripts/whp-build/prepare-sources.bash`` runs
``scripts/whp-build/configure-openbios.bash`` to write a shell-quoted
configuration file at::

  BUILD_DIR/.whp-openbios-meson.env

``pc-bios/meson.build`` detects that file while configuring QEMU and defines the
``whp-openbios-ppc`` custom target.  Its output is::

  BUILD_DIR/pc-bios/openbios-ppc

The target runs ``scripts/meson-build-openbios.sh``.  That adapter owns this
sequence:

#. select or bootstrap the PowerPC ELF toolchain;
#. validate that all required prefixed tools exist;
#. build OpenBIOS with the selected cross-toolchain;
#. copy and validate the firmware at Meson's declared output path.

The custom target is part of the default graph when ``ppc-softmmu`` or
``ppc64-softmmu`` is selected. There is no checked-in PowerPC ROM fallback.
Use ``BUILD_OPENBIOS=1 ./build.sh`` if the ROM is required: auto mode can still
build QEMU without the firmware when its prerequisites are unavailable.
Such a core-only build needs an external PowerPC ROM, selected with
``-bios /absolute/path/to/openbios-ppc``.
It is marked stale deliberately: the adapter runs on each requested build, while
the underlying toolchain and OpenBIOS scripts use content and configuration
stamps to avoid expensive work when nothing changed.  This also means changes
to the generated configuration file are consumed without requiring a Meson
reconfiguration.

Nested build memory budget
--------------------------

Ninja counts the OpenBIOS adapter as one job even when it starts another
Make or CMake/Ninja build.  For mixed emulator and firmware targets, including
``all`` and combined i386/PowerPC builds, the adapter now uses one nested
worker.  The PowerPC LLVM link pool is capped to the same allocation.  This
also applies to direct Ninja and Make invocations unless explicitly given an
edge allocation by an outer scheduler.  The live ``JOBS`` setting is passed
through by the WHP launchers only for an isolated ``whp-openbios-ppc`` target;
installation and PGO builds with multiple targets retain the one-worker cap.
The generated firmware configuration no longer records a stale job count.

These are scheduling limits, not a hard bound on process RSS or internal
compiler/linker threads.  SeaBIOS already invokes fresh serial Make builds;
macOS QEMU links already share a one-link Meson pool.  An independent LLVM
bootstrap still has a substantial memory footprint even with one worker.

Host tools and portability
--------------------------

OpenBIOS and QEMU's Make compatibility layer require GNU Make.  The WHP
wrapper accepts ``gmake`` or ``make`` only after checking the program's
identity.  This matters on BSD-family hosts, where ``make`` normally names
BSD make; install GNU Make there or select it explicitly::

  MAKE_CMD=/path/to/gmake ./build.sh whp-openbios-ppc

If OpenBIOS is in ``auto`` mode and GNU Make is unavailable, the firmware
edge is declined without breaking an otherwise Ninja-capable QEMU build.
An explicitly requested OpenBIOS build fails early with a prerequisite error.

OpenBIOS uses ``xsltproc`` while ``switch-arch`` generates its make rules.  The
WHP adapter treats that program as a build-host tool rather than part of the
PowerPC cross-toolchain.  If ``xsltproc`` is already on ``PATH`` it is selected
automatically.  Hosts with a keg-only or otherwise nonstandard installation can
select it explicitly::

  OPENBIOS_XSLTPROC=/absolute/path/to/xsltproc ./build.sh whp-openbios-ppc

Only the selected executable's directory is added to the isolated OpenBIOS
``PATH``.  Package include/library search paths from QEMU's host build remain
removed, so locating the XSLT processor does not make the firmware inherit a
Homebrew, pkg-config, compiler, or linker search policy.

Apple Silicon also exercises a host-width-sensitive part of OpenBIOS: the
``forthstrap`` dictionary builder is a native host executable even while its
output targets 32-bit PowerPC.  The pinned PPC-Firmware source classifies
``aarch64`` as a 64-bit host so host pointers are not truncated.  The WHP host
portability test guards that source property in addition to the QEMU-side tool
handoff.

Firmware compatibility policy
-----------------------------

The default OpenBIOS handoff policy is ``compatible``.  It requires a 32-bit,
big-endian, executable PowerPC ELF whose loadable segments remain inside the
Mac99 PROM window.  The ELF entry is preferred when it points into a loadable
segment.  Otherwise the linked ``_start`` symbol remains an accepted entry
candidate.  The historical ``0xfff00100`` entry and ``0xfffffffc`` hard-reset
vectors are diagnosed when absent, but they are not universal linker-layout
requirements in compatibility mode.

Use the exact historical contract as an audit mode with::

  OPENBIOS_FIRMWARE_VALIDATION=strict ./build.sh whp-openbios-ppc

Strict validation requires ``_start`` at ``0xfff00100`` and requires loadable
segments to cover both the legacy entry and architectural hard-reset vectors.
It is intentionally opt-in so the build does not reject otherwise usable
firmware solely because its linker layout differs.

At runtime, the Mac99 machine starts both ELF and raw PROM images at the
historical reset vector ``0xfff00100``.  An ELF entry inside a loadable segment
does not establish that it is safe to enter at CPU reset: older OpenBIOS images
point to code that expects an initialized stack.  Firmware with a different
reset address requires an explicit override::

  qemu-system-ppc -machine mac99,firmware-entry=0xfff00200 ...

The override must remain inside the Mac99 PROM window.  Architecture,
endianness, image-size, and PROM-range checks remain mandatory in every mode.

Source modes
------------

The default build uses the pinned Binutils-GDB fork followed by the pinned GCC fork::

  ./build.sh

The LLVM-only lane remains available explicitly::

  POWERPC_TOOLCHAIN_COMPILER=clang \
  ./build.sh

To build binutils and GCC from their official Git repositories instead::

  POWERPC_TOOLCHAIN_COMPILER=gcc \
  POWERPC_TOOLCHAIN_SOURCE_MODE=git \
  POWERPC_TOOLCHAIN_FORCE_REBUILD=1 \
  ./build.sh

The official-Git adapter currently defaults to the maintained
``binutils_2.46-branch`` and ``releases/gcc-16`` branches.  It resolves each
branch to a full commit, exports a clean tree, creates commit-specific archives,
and records the result in::

  POWERPC_TOOLCHAIN_DIR/.whp-official-git-sources

For reproducible Git-source builds, pin both commits explicitly::

  POWERPC_TOOLCHAIN_SOURCE_MODE=git \
  POWERPC_TOOLCHAIN_COMPILER=gcc \
  POWERPC_BINUTILS_GIT_COMMIT=<40-digit-commit> \
  POWERPC_GCC_GIT_COMMIT=<40-digit-commit> \
  POWERPC_TOOLCHAIN_FORCE_REBUILD=1 \
  ./build.sh

A Git checkout differs from a release archive.  The adapter requires Bison and
Flex, runs ``contrib/gcc_update --touch`` on the GCC export, and removes the
GDB-only directories from the combined binutils-gdb export.  The PowerPC
bootstrap still validates canonical build, host, and target triplets, host-tool
versus target-tool routing, the installed sysroot, PowerPC ELF class, and
big-endian output.

``POWERPC_TOOLCHAIN_SOURCE_MODE`` does not select sources for the optional Clang
lane. The complete compiler and binary-tool stack comes from the LLVM submodule
pinned by QEMU. GNU source settings are written to the generated OpenBIOS
configuration when the GNU lane is selected (the default). The Meson edge passes the
selected lane into the standalone driver, and its cache tracks GNU bootstrap
script revisions. The standalone configuration stamp also tracks compiler
and linker versions to avoid reusing objects from a different toolchain.

Direct target
-------------

After QEMU has been configured, the firmware edge can be requested directly::

  gmake -C BUILD_DIR whp-openbios-ppc

A normal ``all`` build also requests it for the WHP ``ppc-softmmu`` profile.
The persistent PowerPC toolchain and source cache remain outside the disposable
QEMU Meson tree, so a clean QEMU reconfiguration does not discard them.

GNU target selection
--------------------

The default GNU firmware build uses ``POWERPC_TOOLCHAIN_TARGET=powerpc-none-elf``.
The same target name is used for both cross-toolchain bootstrap stages and
the installed tool prefix. The older GNU ``powerpc-elf`` alias remains selectable;
LLVM keeps its historical wrapper prefix. Do not assume an alias change fixes
firmware execution: both emit PowerPC ELF, and boot validation is required.

Pinned fork source mode
-----------------------

The GNU OpenBIOS default now builds the GCC fork at the QEMU
``toolchains/gcc`` gitlink, after the Binutils-GDB fork at
``toolchains/binutils-gdb`` is built and qualified.
Use ``POWERPC_TOOLCHAIN_SOURCE_MODE=release`` to select the previous
release compiler. GCC fork changes require an explicit gitlink advance;
the submodule branch tip and uncommitted edits are not build inputs.
The optional LLVM lane is unchanged. A complete firmware boot test
remains necessary to compare compiler behavior.
