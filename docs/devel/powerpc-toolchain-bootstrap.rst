PowerPC cross-toolchain bootstrap
================================

The WHP firmware path can bootstrap a small ``powerpc-elf`` toolchain for
OpenBIOS. The GNU lane builds the binary utilities required by firmware and a
freestanding C compiler without target operating-system headers or runtime
libraries. The Clang lane uses LLVM tools throughout and does not bootstrap
GNU binutils.

The default implementation is the GNU lane, using
``scripts/bootstrap-powerpc-toolchain.sh`` with Binutils before GCC.
The optional LLVM-only lane is selected explicitly with
``POWERPC_TOOLCHAIN_COMPILER=clang``.

Machine identities
------------------

Keep build, host, and target separate:

* ``build`` is the machine performing the bootstrap;
* ``host`` is the machine that runs ``powerpc-elf-gcc`` and binutils; and
* ``target`` is ``powerpc-elf``, the format emitted for OpenBIOS.

On native Apple Silicon, build and host canonicalize to
``aarch64-apple-darwin...`` even though Apple tools and ``uname`` use the name
``arm64``. The bootstrap normalizes that spelling and validates it with each
source tree's ``config.sub`` before compilation. The short target alias
``powerpc-elf`` may canonicalize to ``powerpc-unknown-elf`` while retaining the
installed ``powerpc-elf-*`` program prefix.

Build stages
------------

The GNU dependency order is intentional::

  validate host compiler and SDK
  download and verify binutils
  extract and configure binutils
  build and stage binutils
  assemble/link a PowerPC smoke object
  download and verify GCC
  prepare pinned GCC prerequisites
  configure and build GCC
  validate the complete staged cross-toolchain
  install atomically

GCC does not start until staged binutils can assemble and relocatably link a
32-bit big-endian PowerPC ELF object. This keeps a binutils failure from being
hidden by later compiler work.

Shell and environment policy
----------------------------

The public build selects one GNU Bash executable with ``WHP_BUILD_BASH``.
``CONFIG_SHELL`` is derived from that selection and is reused by nested
binutils/GCC configure recursion; there is no separate toolchain-shell knob.

The bootstrap clears target-tool, compiler-search, library-search, pkg-config,
and related variables that could leak from QEMU, Homebrew, or an earlier cross
toolchain. Build-machine C/C++ roles come from ``CC_FOR_BUILD`` and
``CXX_FOR_BUILD``. Host ``ar``, ``nm``, ``ranlib``, and ``strip`` are resolved
for the current machine rather than inherited accidentally.

On Darwin the host programs are Mach-O executables, so the selected SDK,
deployment target, and process architecture are applied to host compilation.
Apple Clang receives ``-arch`` plus the SDK/deployment flags. A deliberately
selected Darwin GNU GCC is validated by its target triplet and output Mach-O
slice rather than being treated as if ``-arch`` could change its configured
architecture.

Source policy
-------------

Release archives are the default. They already contain generated Autoconf and
Makefile inputs, so an ordinary bootstrap must not run ``autoreconf`` over the
source trees. If generated build files are intentionally changed, use the
release-specific Autotools versions in a separate regeneration workflow.

``MAKEINFO=true`` suppresses documentation generation because Texinfo output is
not required for the firmware compiler. It must not be used to hide accidental
Autoconf or Automake regeneration.

The optional official-Git source mode is selected by
``POWERPC_TOOLCHAIN_SOURCE_MODE=git`` and must resolve source revisions before
the normal bootstrap begins. Source URLs, refs, and explicit commit pins remain
provenance controls rather than aliases for build-state variables.

Darwin host libraries
---------------------

The toolchain does not inherit QEMU's Homebrew pkg-config search path. The
intentional Darwin exception is the ``libz`` supplied by the selected Apple
SDK. The pinned binutils/GCC release trees contain an old bundled zlib whose
legacy macOS compatibility macros conflict with current SDK declarations, so
Darwin configuration uses ``--with-system-zlib`` without adding Homebrew
package discovery.

Binutils contract
-----------------

The release bootstrap configures binutils for ``powerpc-elf`` with a narrow
firmware-oriented feature set. It disables GDB, gdbserver, gprofng, gold, NLS,
shared support, the simulator, and warnings-as-errors; it enables static
support and disables zstd. Darwin additionally uses the selected SDK zlib.

The completed stage must provide ``as``, ``ar``, ``ld``, ``nm``, ``objcopy``,
``objdump``, ``readelf``, ``strip``, and ``ranlib``. Smoke validation checks
that the produced object and relocatable link identify as 32-bit big-endian
PowerPC ELF before GCC may run.

GCC contract
------------

The GCC stage builds only the C frontend required for OpenBIOS. It targets
``powerpc-elf``, defaults to a PowerPC 604 CPU, uses freestanding/newlib-like
assumptions without target headers, disables multilib, threads, shared target
libraries, LTO and unrelated runtime libraries, and installs the compiler stage
rather than a complete hosted target runtime.

During GCC construction the staged ``powerpc-elf-*`` binutils are bound
explicitly through ``AS_FOR_TARGET``, ``LD_FOR_TARGET``, ``AR_FOR_TARGET``,
``NM_FOR_TARGET``, and the corresponding target-tool variables. Apple or
Homebrew tools later in ``PATH`` must never become the target assembler or
linker.

LLVM-only Clang toolchain
-------------------------

This lane is opt-in on every host. Its implementation and firmware
contract are host-independent. Set ``POWERPC_TOOLCHAIN_COMPILER=clang``
to select it instead of the default GNU lane.

The WHP LLVM fork is pinned by the QEMU git submodule at
``toolchains/llvm-project``. The gitlink is the revision authority; derived
LLVM source caches are not independent revision pins. An offline build requires
the submodule to be initialized already, and tracked LLVM changes must be
committed before QEMU advances the submodule pointer.

Shared native LLVM (no second LLVM build)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

When ``BOOTSTRAP_NATIVE_LLVM=1`` has completed, ``build.sh`` exports
``WHP_SHARED_LLVM_DIR`` for the firmware build. The native LLVM distribution
already contains ``AArch64;X86;PowerPC`` targets and ELF LLD. The optional
PowerPC Clang bootstrap therefore **reuses the same installed executables**
through an absolute ``powerpc-elf/llvm`` symlink. Only the target-specific
``powerpc-elf-*`` compatibility interfaces and their smoke checks are run.
No second LLVM CMake build, LLVM source-cache clone, or standalone LLD build
is performed.

The shared path checks the QEMU LLVM gitlink against the native bootstrap
marker, verifies the PowerPC backend and ELF32 big-endian linking, and uses the
same qualified archive, assembler, symbol, and strip stages as the standalone
firmware lane. An invalid explicit shared LLVM path is a hard error: silently
building an unrelated second compiler would hide the original problem.

If ``BOOTSTRAP_NATIVE_LLVM=0`` (or no shared executable set was selected),
the existing standalone PowerPC LLVM bootstrap remains available and preserves
its own independent CMake/Ninja cache. A forced PowerPC toolchain rebuild with
shared LLVM regenerates the firmware wrappers without deleting or rebuilding
the shared native compiler. To rebuild the underlying native LLVM, use its
separate ``NATIVE_LLVM_FORCE_REBUILD`` switch.

OpenBIOS continues to consume the GNU-style ``powerpc-elf-`` interface. The
migration publishes compatibility entry points while changing the underlying
implementation one stage at a time:

* ``powerpc-elf-gcc`` routes target compilation and generated assembly through
  WHP Clang and its integrated assembler;
* ``powerpc-elf-ld`` routes the normal firmware link through LLD;
* ``powerpc-elf-ar`` and ``powerpc-elf-ranlib`` route archive creation and
  indexing through ``llvm-ar`` and ``llvm-ranlib``;
* ``powerpc-elf-nm`` routes symbol inspection through ``llvm-nm``;
* OpenBIOS does not require or publish a separate ``powerpc-elf-as`` command;
  its assembly rule invokes the compiler driver with ``-x assembler``; and
* ``powerpc-elf-strip`` routes the firmware strip through ``llvm-strip`` after
  structure-preservation checks.

GNU ``libsframe`` implements the encoder and decoder for ``.sframe`` sections,
a compact stack-unwinding format. Current GNU BFD source calls that API while
parsing, merging, and writing those sections, so disabling ``libsframe`` alone
does not provide a sound smaller BFD foundation. OpenBIOS neither generates nor
consumes SFrame in this lane. Because Clang IAS, LLD, and the qualified LLVM
utilities cover every firmware operation, the Clang foundation does not build
GNU BFD, ``libsframe``, or any other GNU binutils component.

Older cached ``as``, ``objcopy``, ``objdump``, and prefixed ``readelf`` entry
points are removed. Firmware validation uses the pinned ``llvm-readelf``
directly, and no private ``*.bfd`` fallback is retained. The separate GCC lane
continues to use its complete GNU binutils contract.

The LLD smoke link checks the OpenBIOS-critical linker interface and requires a
32-bit big-endian PowerPC executable whose entry, reset/vector geometry, and
load segments remain inside the Power Mac PROM window with no dynamic loader.
The strip smoke test uses an OpenBIOS-shaped PowerPC ELF and requires
``llvm-strip`` to preserve ELF identity, entry point, load geometry, and
allocatable code bytes while removing the symbol table.

The compiler/LLVM foundation, LLD, archive, symbol, and strip stages keep
separate markers so a policy change in one stage cannot be hidden by an
otherwise-current cache. ``POWERPC_TOOLCHAIN_SOURCE_MODE`` controls only the
GNU GCC lane; the Clang lane always comes from the QEMU LLVM submodule gitlink.

Cache and path policy
---------------------

``POWERPC_TOOLCHAIN_DIR`` is the public toolchain location. Work and download
cache directories are derived from it by the build system rather than exposed
as independent configuration choices. Incremental builds reuse a toolchain
only when its marker matches the current source, host, shell, SDK, and tool
policy and its installed executables still pass usability checks.

Force a new bootstrap with::

  POWERPC_TOOLCHAIN_FORCE_REBUILD=1 ./build.sh whp-openbios-ppc

The GNU bootstrap marker schema is ``18`` and the LLVM-only foundation schema is
``11``. A schema or input change invalidates older cached toolchains instead of
trying to reinterpret them. LLVM stages maintain their own marker schemas
alongside the foundation marker.
The GNU marker records the resolved C/C++ compiler command path, version
and reported target, plus SDK path, SDK settings checksum when available,
and deployment target. Release-source extraction stamps now record the
verified archive SHA-256; an old empty stamp or changed digest causes
re-extraction of that managed workspace only. Installed-cache reuse does
not require Autotools or network tools. MPFR/MPC pins remain part of the
math identity; source generation is repeated on a cache miss.

Validation boundary
-------------------

A green QEMU host build does not by itself validate the firmware toolchain when
``BUILD_OPENBIOS=0`` or ``BOOTSTRAP_POWERPC_TOOLCHAIN=0``. Full firmware
validation requires the selected compiler and its integrated assembler, linker,
and strip stages to pass their smoke checks, then OpenBIOS must build, pass ELF
validation, and boot under the intended QEMU PowerPC machine.

Failure classification
----------------------

``validating host compiler and SDK``
  Treat this as a host ABI, compiler, SDK, architecture, or shell-policy
  problem.

``configuring and building binutils``
  Inspect ``build-binutils-<version>/config.log`` first. Do not proceed to GCC
  until the assembler/linker stage is understood.

``validating staged binutils``
  The tools installed but failed the PowerPC ELF smoke contract.

``preparing GCC prerequisites``
  A pinned prerequisite download or source-preparation step failed. Gzip is needed only if the GCC helper must decompress an unextracted ``.tar.gz`` prerequisite; it is not a root requirement for the XZ source archives or for cached installations.

``configuring and building GCC``
  Inspect ``build-gcc-<version>/config.log`` and verify that staged target tools
  are the ones actually selected.

LLVM tool stage failure
  Inspect the stage-specific marker and smoke directory. Each tool is
  qualified against the required PowerPC/OpenBIOS contract before its
  target-prefixed entry point is published.

``validating complete PowerPC toolchain``
  The compiler installed but failed target, endianness, sysroot, or executable
  checks.

The reported first failing stage is the diagnostic boundary. Do not repair a
later stage until the earlier one is proven correct.

Explicit GNU target
-------------------

The GNU lane now defaults to ``powerpc-none-elf``, with identical target
aliases passed to Binutils and GCC and a target-specific installation and
work directory. The historical ``powerpc-elf`` GNU alias remains selectable
with ``POWERPC_TOOLCHAIN_TARGET=powerpc-elf``. LLVM retains its historical
public ``powerpc-elf-`` wrapper prefix and uses the bare-metal triple internally.
The selected alias is recorded in OpenBIOS configuration and output-cache
identity; no Linux target is accepted. Explicit external cross-prefixes remain
supported. A new target requires its own qualification and firmware boot test.

Pinned GCC fork
---------------

OpenBIOS defaults to ``POWERPC_TOOLCHAIN_SOURCE_MODE=fork`` with GNU
the exact Binutils-GDB and GCC gitlinks at
``toolchains/binutils-gdb`` and ``toolchains/gcc``. The bootstrap exports committed files into its own
revision-specific work directory, refreshes generated-file timestamps,
and checks the C++14 host and Bison/Flex requirements. It does not alter
or build inside the GCC checkout. The fork's prerequisite helper retains
its own checksums and package choices. The selected revision is part of
both compiler and firmware cache identities. Use ``release`` to retain
GCC 14.2.0, or ``git`` for the separate upstream Git adapter. LLVM
remains opt-in. The GNU core's direct standalone release default remains
for older callers; OpenBIOS passes fork mode explicitly.


Pinned Binutils-GDB fork
------------------------

Fork mode uses the combined repository at
``https://github.com/retrochristian5000/binutils-gdb`` and exports the
exact committed tree to an isolated, revision-specific work directory.
The Binutils revision participates in the installed toolchain marker
and Meson ROM cache. Bison and Flex are resolved before either GNU
source build. The Bison seed supplies a native executable: ``BISON`` uses
that executable directly, while ``YACC`` appends ``-y`` so Automake parser
rules receive ``y.tab.c`` and ``y.tab.h``. Binutils is configured for
the same freestanding target as GCC, staged, and qualified before GCC
starts. The release fallback
still uses the verified Binutils 2.44 and GCC 14.2.0 archives.

The combined source retains GDB, gdbserver and simulator code. The
firmware bootstrap continues to pass ``--disable-gdb``,
``--disable-gdbserver`` and ``--disable-sim`` to avoid adding debugger
dependencies to a ROM build. A separate debugger build must provide
its own host prerequisites, including the pinned GDB's C++17 requirement.
The GDB source pin does not imply a built or validated debugger.


Little-endian PowerPC research tools
-----------------------------------

The canonical GNU spelling is ``powerpcle-none-elf``, not
``powerpcel-none-elf``. The pinned GCC configuration selects
rs6000/sysv4le.h and Binutils selects the powerpc_elf32_le_vec BFD
target. Enable ``BOOTSTRAP_POWERPCLE_TOOLCHAIN=y`` in menuconfig
(or =1 in the environment) for an independent, opt-in GNU fork
bootstrap. The default install directory is a sibling named
powerpcle-none-elf beside the OpenBIOS toolchain prefix; override
it with POWERPCLE_TOOLCHAIN_DIR. POWERPCLE_TOOLCHAIN_FORCE_REBUILD=1
forces only that toolchain to rebuild. OpenBIOS retains its existing
big-endian target and its own compiler/provider controls.

The GNU bootstrap checks ELF32, PowerPC machine identity, expected
byte order and C pointer size. It validates assembler and linker
outputs as well as compiler and linked outputs. It does not force an
endian flag to hide a misconfigured target. The LE toolchain is
freestanding ELF, not the Windows NT PE/COFF ABI. The pinned BFD
configuration lists powerpcle-*-pe and powerpcle-*-winnt* as obsolete;
PE restoration and guest/firmware validation remain separate work.
No Windows NT guest support is claimed by the compiler bootstrap.


Minimal cross-Binutils installation
-----------------------------------

Both GNU PowerPC byte-order targets use the same lean Binutils stage.
NLS remains disabled, as do GDB, gdbserver, the simulator, gold and
gprofng. Instead of building and installing the entire top-level
tree, GNU Make requests ``all-gas all-binutils all-ld`` and
``install-gas install-binutils install-ld``, with normal upstream
dependency edges. Standalone gprof is not a requested component.
``INFO_DEPS=``, ``MANS=`` and ``man_MANS=`` suppress the Automake
documentation targets in addition to the existing ``MAKEINFO=true``
setting. The ordinary component install rules preserve linker scripts
and required libraries and plugin data. BFD, libopcodes, libiberty,
libctf and libsframe remain available where the selected tools need
them. Build-time generated headers are not documentation and remain
enabled. Full upstream builds from the pinned source remain possible
outside this lean firmware bootstrap; no source files are removed.
The marker schema change invalidates previously installed bootstrap
toolchains so they are rebuilt using this component selection.


Lean GCC firmware compiler
--------------------------

The PowerPC GNU bootstrap already selects C alone, disables LTO and NLS,
and uses all-gcc and install-gcc rather than building every target library.
It now explicitly disables target libstdc++ and rejects an installation
containing a target g++ or c++ executable. Native C++ remains mandatory for
building modern GCC itself; this is distinct from the target frontend.
The pinned GCC fork accepts --no-gettext in its prerequisite helper and
WHP_GCC_DOCS=no in its compiler Makefile. Fork mode uses both controls,
retaining GMP, MPFR and MPC plus the host parser generators, and avoiding
implicit GCC Info/man generation and installation. Explicit documentation
targets and ordinary GCC builds retain their upstream behavior. The
release and upstream Git comparison modes retain their existing
MAKEINFO=true policy and do not require the fork-only controls.
This is a compiler-only bootstrap: no target libc, C++ runtime or libgcc
archive is built here. OpenBIOS supplies its own runtime as appropriate;
other consumers requiring libgcc must qualify it separately.

Host math prerequisites
-----------------------

GCC's checked-in configure scripts are generated with Autoconf 2.69.
The fork's ``config/override.m4`` requires that exact maintainer version;
normal builds use the shipped scripts rather than regenerating with the
managed host Autoconf. The two obsolete ``AC_TRY_COMPILE`` calls in
``config/acx.m4``'s C boolean probes now use ``AC_COMPILE_IFELSE`` and
``AC_LANG_PROGRAM`` without changing cache keys or probe bodies. An isolated
Autoconf 2.72 comparison produced identical generated scripts and successful
C probes; complete GCC regeneration under 2.69 remains unverified.
MPFR and MPC have their own source-generation requirements.

The libstdc++ maintainer source uses ``LT_INIT([dlopen])`` with a local
``LT_OPTION_DEFINE`` preserving the existing Newlib, Picolibc, AVR libc
and headerless-target exclusions. Do not replace this with unconditional
dlopen probing or overwrite GCC's bundled Libtool macros with host copies.
An isolated Autoconf 2.72 / GNU Libtool 2.5.4 fixture compared the old and
new probe results for all five configurations, with identical outcomes
and no obsolete-macro warning in the replacement. This is not full GCC
regeneration: checked-in configure scripts and the 2.69 version lock
remain unchanged pending a complete maintainer-toolchain validation.

The shared GCC Libtool macro now reads the native ``/etc/ld.so.conf`` only
when canonical build and host triples agree. This prevents the build
machine's loader paths from entering a cross-library configuration.
The C++ whole-archive capability check uses the selected ``LD`` rather
than rediscovering a linker through the compiler. Isolated shell fixtures
passed four native/cross triple cases and two selected-linker cases.
The generated GCC configure scripts still require regeneration using the
exact maintainer Autoconf version; normal builds using the shipped scripts
will not yet exercise these macro changes. Same-triple custom sysroots
and full native Mach-O/PE link behavior require separate validation.

GCC fork mode defaults to ``POWERPC_GCC_MATH_MODE=fork`` unless a native
math prefix is explicitly supplied. MPFR and MPC are exported from the
QEMU ``toolchains/mpfr`` and ``toolchains/mpc`` gitlinks, then regenerated
with native Autoconf, Automake, GNU M4 and GNU Libtool (``glibtoolize``
on macOS). MPFR uses ``autogen.sh --initial`` with the seeded Autoreconf
executable, preserving tracked documentation via ``autoreconf -i``. It
checks the generated Makefile templates, Autotools support files and
executable configure script before exposing the source to GCC. Only the
private work tree is modified. GCC
downloads its checksum-verified GMP archive, skips the MPFR and MPC
archives, and builds native GMP, MPFR and MPC in that order. The offline
prerequisite regression intentionally exercises missing archives; expected
failures are checked separately from live downloader diagnostics. The real
fork-mode downloader reports its skip flags and must preserve both pinned
source links before GCC configure. Both fork
revisions are in the toolchain and OpenBIOS cache identities. A missing
pin or source-generation tool fails explicitly rather than switching
providers. Both forks require GMP >= 5.0.0; MPC requires MPFR >= 4.1.0.
Both libraries now collect GMP compiler and flags from one successful
preprocessor invocation before compiler selection. Unexpanded or incomplete
metadata is rejected; empty expanded CFLAGS remain valid. The QEMU regression
``scripts/tests/test-gcc-gmp-metadata.sh`` exercises the pinned source probes
with generated configure scripts, without compiling the math libraries.
The M4 expansion regression ``scripts/tests/test-math-m4-expansion.sh``
checks that MPC's complex-number probe does not overwrite an outer macro,
that its Git revision is determined at configure time only for an actual
source checkout, and that MPFR's M4sugar pthread callback preserves expansion
of both default and explicit actions. Exported sources retain provenance
through the QEMU gitlinks, not an unrelated enclosing Git repository.
The quote regression ``scripts/tests/test-math-configure-quoting.sh``
checks that each pinned source has one configuration body, generates complete
configure scripts from clean Git exports, parses them with POSIX sh and
exercises MPFR's directory quoting. The host math bootstrap also rejects a
malformed generated configure before linking it into GCC.

MPC now shares MPFR's Automake 1.13 minimum for maintainer-source
regeneration. It declares its macro directory with ``AC_CONFIG_MACRO_DIRS``
instead of ``ACLOCAL_AMFLAGS``, requires ``AM_PROG_AR`` before ``LT_INIT``,
and retains the ``win32-dll`` option. Autoconf 2.69 remains the declared MPC
minimum. Isolated old/new fixtures passed autoreconf, out-of-tree configure,
local macro discovery, and make check with shared-only and static-only
libraries under Autoconf 2.72, Automake 1.17 and Libtool 2.5.4. These are
not full MPC or native macOS build results; older tool versions remain
unverified.

The MPFR and MPC maintainer configuration and Makefile sources use
``LT_INIT([win32-dll])`` and retain supported Libtool link flags. Neither
pinned tree carries generated Libtool macros or scripts. The bootstrap
regenerates those inputs with its selected GNU libtoolize. MPC optional
logging now checks ``dlfcn.h`` and uses ``AC_SEARCH_LIBS([dlsym], [dl])``
so a separate libdl is linked only when needed. A standalone Autoconf
2.72 fixture passed the native lookup (no extra library), a cached -ldl
lookup, cached missing-symbol and missing-header rejection, and disabled
logging. The cached cases exercise control flow, not actual foreign-host
linkers. Full MPC logging builds and native Darwin execution are untested.
MPFR's supported Libtool calls and existing pin remain unchanged.


Release mode (or an explicit math prefix) defaults to
``POWERPC_GCC_MATH_MODE=auto``. This mode probes
native GMP, MPFR and MPC together using the host C++ compiler, headers,
linker and a runnable executable. On macOS it checks Homebrew's gmp, mpfr
and libmpc prefixes before the compiler's default paths. A successful probe
skips GCC's prerequisite downloader and uses the installed libraries.
Otherwise the existing bundled-source fallback is retained. Set
``POWERPC_GCC_MATH_MODE=system`` to require installed libraries, or
``POWERPC_GCC_MATH_MODE=bundled`` to force the existing source build.
``POWERPC_GCC_MATH_PREFIX`` explicitly selects a common native prefix and
fails if that installation cannot be used. The toolchain marker includes
the selected paths and reported runtime versions. These libraries are host
compiler dependencies, not PowerPC firmware dependencies; they must remain
available for the resulting compiler to run.

For standalone GCC fork builds, ``contrib/download_prerequisites --no-math``
skips the three math archives while leaving other optional package choices
unchanged. ``--no-mpfr`` and ``--no-mpc`` skip their respective archives
when separately supplied sources are available. GCC configure still validates the installed
prerequisites when system libraries are selected.
