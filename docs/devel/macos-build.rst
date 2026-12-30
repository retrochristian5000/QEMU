macOS host builds
=================

The WHP wrapper supports native Apple Silicon and Intel macOS builds. It keeps
four roles separate:

* the process architecture that runs the build;
* the architecture of the QEMU host executable;
* QEMU's emulation target, for example ``ppc-softmmu``; and
* firmware targets such as ``powerpc-elf``.

For the supported native build path the QEMU host architecture is derived from
the running process. There is no separate host-architecture override.

Entry point and SDK policy
--------------------------

Use the normal launcher::

  ./build.sh

Or use the native Zsh public entry (with Zsh on PATH)::

  ./build.zsh menuconfig
  ./build.zsh qemu-system-ppc

The Zsh launcher executes the shared first-stage build policy under Zsh's
sh emulation instead of asking ``/bin/sh`` to parse it. It resolves its
own checkout even through a symbolic link, preserves arguments and re-enters
the same launcher after source refresh or PGO generation. Its shebang uses ``/usr/bin/env -S zsh -f`` to select Zsh from PATH
and skip user startup files. On hosts with an older env lacking -S,
invoke ``zsh -f build.zsh`` explicitly. The system-wide ``/etc/zshenv`` remains Zsh's own
startup policy.

All build options, dependency ordering, target selection and cache identities
remain shared. This is not a way to run Bash-only scripts in Zsh, or a
workaround for a completely unusable system ``/bin/sh``: downstream POSIX
scripts and third-party build systems still need a working POSIX shell.
When the macOS frontend selects Zsh, the macOS wrapper is parsed directly
in Zsh's sh emulation; no intermediate system sh parses that wrapper.
Bash candidates invoked in POSIX mode (such as a symlink named sh)
are not accepted as the native Bash backend.

The independent Bash bootstrap prefers its pinned source tree's
Zsh POSIX-mode launcher on macOS. Configure, config.sub, config.status
and generated Makefiles use the same selected interpreter until the new
Bash is validated and published. Set WHP_BASH_BOOTSTRAP_SHELL to sh or
zsh to select the bootstrap interpreter explicitly (auto is the default).
This does not replace the subsequently built Bash or globally override sh.
Do not change the system shell dispatcher or its symlinks. The existing
``WHP_BUILD_SHELL`` option controls the later orchestration/backend selection
independently of the public first-stage interpreter.

The launcher selects the active Apple developer directory and SDK with
``xcode-select`` and ``xcrun`` unless ``DEVELOPER_DIR`` or ``SDKROOT`` is
supplied. It exports an absolute SDK path before selecting the native
compiler seeds so Cargo, bundled Ninja, LLVM and QEMU can use that SDK
from their own working directories. The build then enters
``scripts/macos-builder.sh`` automatically. The wrapper reads the macOS target
minimum/default/maximum from ``SDKSettings.json`` or ``SDKSettings.plist`` when
available. The automatic deployment target is the running macOS major/minor
version while that version is supported by the selected SDK. If the host is
newer than an explicitly selected older SDK, the automatic target is clamped
to the SDK's default deployment target instead of making the host version an
invalid minimum. A beta or newer SDK on an older host therefore keeps the host
runtime as the minimum so build-time executables remain runnable.

An inherited ``SDKROOT`` that points to an older SDK than the active SDK
of the same Xcode/CLT installation is rejected at the build entry point,
before native compiler seeds or LLVM configure. Unset ``SDKROOT`` to use the
active SDK. For deliberate older-SDK compatibility testing, set
``WHP_MACOS_ALLOW_OLDER_SDK=1``; the SDK still must belong to the selected
developer installation and pass header validation. A newer explicit SDK is
not rejected merely because the active SDK is older. If the active SDK is
unavailable, a valid explicit SDK remains usable. No other Xcode installation
is searched or selected automatically.

An explicit ``MACOSX_DEPLOYMENT_TARGET`` is never silently clamped. It must fit
the selected SDK's deployment range. If SDK deployment metadata cannot be read,
the SDK release version is used as the fallback default and its major/minor
release line supplies a conservative maximum. arm64 builds still require a
deployment target of macOS 11.0 or newer.

**Host I/O compatibility.**

The deployment target and SDK do not necessarily describe the runtime
availability of an API. The POSIX block backend and file I/O channels share
a positional-vector I/O boundary: the build checks for both ``preadv`` and
``pwritev``, and Darwin calls are guarded by runtime availability (macOS 11).
An older runtime uses the block backend's existing aligned-buffer
``pread``/``pwrite`` fallback; the optional file-channel positional-vector
methods are not advertised if unavailable. Normal modern deployments retain
the native vector calls. This does not extend the supported host OS range.

Physical CD/DVD discovery uses IOKit's documented null default port rather
than explicitly calling either ``IOMasterPort`` or its macOS 12 replacement
``IOMainPort``. The DVD-first search order is unchanged. A failed discovery
does not publish an uninitialized or stale iterator. For file discard,
SDKs without ``F_PUNCHHOLE`` use the existing unsupported-operation path;
a filesystem rejecting the command as unsupported disables the optimization,
while alignment errors and I/O errors remain visible. Neither change
modifies the guest's ATAPI protocol or ISO layout.

Xcode and standalone Command Line Tools are **alternative installations**:
full Xcode contains command-line compilers and SDKs without requiring a separate
``/Library/Developer/CommandLineTools`` package. If both are installed, the
active ``xcode-select -p`` choice is authoritative unless ``DEVELOPER_DIR``
explicitly selects another installation. The build validates that root
**before** looking up ``xcrun`` tools or SDKs and confines each lookup to the
same root. An existing ``SDKROOT`` must also belong to that installation.

If CLT or Xcode was removed after being selected, the build reports the
missing developer root rather than silently using the other installation.
Check ``xcode-select -p`` and point it to the **installed** alternative,
for example with ``sudo xcode-select --switch /Applications/Xcode.app``
or ``sudo xcode-select --switch /Library/Developer/CommandLineTools``
only if that path actually exists. For one command, an explicit
``DEVELOPER_DIR=/path/to/Xcode.app`` avoids modifying the system selection.
Automatic SDK discovery bypasses the ``xcrun`` lookup cache so that an
uninstalled SDK or a superseded but still installed SDK cannot be selected
from a stale lookup. The bypass is scoped to discovery; it does not clear
the system-wide cache or disable compiler caches.

After removing an SDK, clear stale ``SDKROOT`` if it references the removed
installation; the build never replaces an explicit SDK without permission.
For other stale Apple tool lookups, ``xcrun --kill-cache`` can refresh the
tool lookup cache. See https://keith.github.io/xcode-man-pages/xcrun.1.html.

The repository's ``comspecs/arm64e-apple-macosx.spec`` is a declarative
native ARM64e driver profile consumed by ``scripts/bootstrap_env.py``.
It expands the selected SDK and deployment target at build time and feeds
the macOS wrapper and shared dependency flag generation. It is not a GCC
``-specs=`` file or a Clang ``--config=`` file. It does not select a guest
architecture or override the independently selected LLVM host ABI.

The wrapper owns ``-isysroot`` and ``-mmacosx-version-min`` for C, C++,
Objective-C, and link flags. Do not duplicate those options manually in
``CFLAGS``, ``CXXFLAGS``, ``OBJCFLAGS``, ``CPPFLAGS``, or ``LDFLAGS``.

Explicit QEMU reconfiguration on Darwin uses Meson's ``--reconfigure``
and ``--clearcache`` together, including when no managed library is enabled.
This refreshes dependency lookups and cached compiler/run probes after an SDK
or system library change, even if the SDK path is unchanged. First-time
setup and ordinary Ninja incremental builds do not request this extra refresh.
The existing build directory is retained; this is not ``--wipe``.
See https://mesonbuild.com/Release-notes-for-1-3-0.html.

The SDL3 CMake bootstrap passes the selected SDK explicitly as
``CMAKE_OSX_SYSROOT`` and the resolved deployment target, when present,
as ``CMAKE_OSX_DEPLOYMENT_TARGET``. Both configure and Ninja install
receive the canonical ``SDKROOT``. The SDL cache identity includes the
deployment target and developer root; a changed target invalidates only
the affected SDL bootstrap. A standalone SDL invocation with no
deployment target retains the compiler's default. A pinned target
must not change during the launcher invocation.

The managed source-built CMake omits the curses interface and CPack
packaging executable, while retaining CMake and CTest. Set
``WHP_CMAKE_BUILD_CPACK=1`` to restore CPack in the managed source build.
The selected feature flags participate in the bootstrap cache identity,
so switching profiles creates a separate installation lane. Standalone
CMake builds retain CPack by default.

The native CMake bootstrap cache also records the launcher-provided
SDK numeric release, raw release, build identifier and developer root.
This prevents reuse after a reported SDK build change at an unchanged
path. Standalone invocations without those exported metadata variables
do not have the same full SDK identity evidence.

See https://cmake.org/cmake/help/latest/variable/CMAKE_OSX_SYSROOT.html
and https://cmake.org/cmake/help/latest/variable/CMAKE_OSX_DEPLOYMENT_TARGET.html
for the distinction between SDK selection and minimum runtime version.

The native LLVM bootstrap allows native seed Clang to report a Darwin kernel
triple, such as ``aarch64-apple-darwin25``, but **upgrades the configured
LLVM host/default triples** to versioned macOS product targets using the
validated deployment minimum (for example ``aarch64-apple-macosx26.0``).
Both ``aarch64-`` and ``arm64-`` seed spellings are recognized as ordinary
AArch64 on Apple macOS. Each C/C++ seed is upgraded independently after the
effective architecture, SDK, deployment and executable probes succeed; the
two resulting targets must agree. Ordinary ARM64 stays canonical
``aarch64-`` in the LLVM configuration. An ARM64e upgrade requires an
explicit ARM64e selection and successful PAC probes, never an architecture
name alone. ARM64e seeds are not silently downgraded to ARM64.
The raw seed identity remains recorded for diagnostics and cache provenance:
Darwin kernel releases are not used as macOS product versions. An *installed*
Clang or Clang++ that reports a **versioned Darwin kernel triple** may still
pass native LLVM admission if its normalized Apple macOS ABI matches the
configured deployment target and the installed compiler passes the existing
SDK, compiler-rt, Mach-O, C/C++ and Objective-C checks. Matching spelling
alone is insufficient. Unversioned installed targets, differing OS versions,
non-Apple vendors, simulator/iOS targets and different pointer-authentication
ABIs remain rejected. The LLVM CMake host/default configuration continues
to use explicit macOS product triples rather than kernel versions.

An explicit ``NATIVE_LLVM_MACOS_ARCH=arm64e`` selects
``arm64e-apple-macosx<deployment>`` as both configured triples, not the
ordinary AArch64 default. The existing C/C++ PAC, SDK, architecture,
compiler-rt and installed-toolchain probes must all pass. Other Darwin-family
vendors and iOS/Catalyst/simulator targets are not silently rewritten into
Apple macOS targets.

The menuconfig ``NATIVE_LLVM_MACOS_ARCH`` choice changes the **LLVM
compiler/debugger executable ABI**, not the QEMU host executable ABI.
Select the latter with **QEMU executable ABI (macOS)** under **Host
features** or override it for one run with ``WHP_MACOS_ARCH=arm64e``.
It defaults to the ordinary process architecture; changing LLVM to
``arm64e`` does not implicitly change QEMU to ``arm64e``. Non-auto QEMU
ABI selections require the macOS Bash runner. When the requests differ,
the build reports both before LLVM bootstrap. On non-macOS hosts, an
explicit macOS-only LLVM ABI or ASan validation request now fails rather
than being silently ignored; ``auto`` remains host-sensitive.

Native LLVM menu job-pool values ``auto``, including explicit one-run
environment overrides, resolve to the bootstrap defaults (macOS: two
compilers, one TableGen, two linker jobs; Linux: unlimited compile and
TableGen pools, two linker jobs). The parallelism settings are scheduling
controls, **not** ABI changes; the LLVM C++ standard, PCH policy, and
versioned macOS target remain part of the toolchain configuration/cache
contract.

Architecture and Rosetta
------------------------

Native Apple Silicon::

  arch -arm64 ./build.sh

An intentional Intel build under Rosetta::

  arch -x86_64 env MACOS_ALLOW_ROSETTA=1 ./build.sh

The process architecture selects the build directory and architecture flags.
Native Arm expects the Homebrew prefix ``/opt/homebrew``; Intel and Rosetta
builds expect ``/usr/local``. A nonstandard layout requires the explicit
``MACOS_ALLOW_MIXED_HOMEBREW=1`` escape hatch.

Universal binaries are not produced in one build tree. Build and test arm64
and x86_64 independently before combining artifacts.

Build-machine and host compilers
--------------------------------

``CC`` and ``CXX`` compile QEMU host objects. ``OBJC`` compiles Cocoa code.
``CC_FOR_BUILD`` and ``CXX_FOR_BUILD`` compile tools that execute during the
build, including firmware helpers and cross-toolchain host programs.

Apple Clang selected through ``xcrun`` remains the default. The QEMU artifact
and build-machine C/C++ pairs are independent. Either may explicitly select
a matching GNU GCC pair with ``MACOS_ALLOW_NONCLANG=1``; Objective-C remains
on Clang. For example, to build native helper programs with GCC while leaving
QEMU itself on Apple Clang::

  MACOS_ALLOW_NONCLANG=1 CC_FOR_BUILD=/path/to/gcc \
    CXX_FOR_BUILD=/path/to/g++ BOOTSTRAP_NATIVE_LLVM=0 ./build.sh

Use installed driver paths and a compatible native SDK, target ABI and
runtime. Explicit invalid choices fail instead of silently falling back.
The GCC path is experimental; artifact GCC selection disables the Clang LTO
default. The managed LLVM bootstrap is an explicit artifact-toolchain choice
and must be disabled when selecting a different artifact compiler.

The managed macOS Clang build enables crash backtraces and unwind tables
and installs the matching llvm-symbolizer. Updating an existing lean
managed toolchain rebuilds it once. This does not add debug information
or change the intended host or guest architecture. Set
NATIVE_LLVM_CRASH_BACKTRACES=0 to retain the lean macOS profile; on other
hosts the lean profile remains the default and the option can be set to 1
for diagnosis. If macOS already recorded a crash, the crashed thread in
the system crash report can be inspected without rebuilding anything.

Do not reuse native CC/CXX for embedded firmware. The independent CT1741
MCS-51 build uses SDCC; retain it as an independent toolchain even if LLVM
adds MCS-51 support. BCC, PCC and Open Watcom are candidate toolchains only
for roles whose language, instruction set, ABI, linker and image format they
actually support; they are not interchangeable QEMU C/C++ compilers.

Before QEMU configuration, ``scripts/verify-macos-toolchain.sh`` verifies the
effective compiler pipeline. It checks target triples, Clang resource paths,
compiler configuration files, representative C/C++/Objective-C links,
build-machine execution, and resulting Mach-O architecture slices.

Independent native Apple linker seed
------------------------------------

The optional ``seeds/Appleld.sh`` selects the native Apple Mach-O linker
from the active Xcode or Command Line Tools developer root. Its
``-v`` identity must describe Apple ld or ld64; GNU ld, LLD, recursive
seed adapters and unrecognized linkers are rejected. The identity parser
accepts the whitespace and optional build metadata of Apple ld and
ld-classic, and requires a numeric dotted project version. Discovery
reuses the native relocatable-object probe in ``seeds/ld.sh`` and verifies
that it returns the selected path, rather than duplicating compiler or
linker validation.

References:

* https://github.com/llvm/llvm-project/issues/109549
* https://developer.apple.com/forums/thread/805609 An explicit ``WHP_APPLE_LD_SEED`` selects
an installed Apple linker for this optional adapter only. Invalid
overrides and failed developer-tool selection do not fall back to PATH.

For example::

  ./seeds/Appleld.sh --check
  WHP_APPLE_LD_SEED=/usr/bin/ld ./seeds/Appleld.sh --print-ld

To hand a validated Apple linker to the generic build-machine selector::

  WHP_LD_SEED="$(./seeds/Appleld.sh --print-ld)" ./seeds/ld.sh --check

Ordinary invocations preserve arguments and do not repeat the native
compile/link probe. The adapter does not change ``LD``, the final Clang
linker policy, guest firmware linkers, the SDK, or the Mach-O ABI.
It neither installs nor builds a linker. The native probe validates
relocatable objects, not final executable linking or LTO compatibility.

Independent native Clang seed
-----------------------------

The optional ``seeds/clang.sh`` chooses an actual native Clang C frontend,
not any executable that happens to be called ``cc`` or ``clang``. It uses
the shared native probe with separate GNU C11 object generation, linking
and execution, plus an exact Clang frontend macro check. Object generation
must produce a nonempty file; a successful exit alone is insufficient.
The independent Clang seed requests this stricter probe without changing
generic C or C++ compiler admission requirements.

References: https://clang.llvm.org/docs/Toolchain.html and
https://clang.llvm.org/docs/LanguageExtensions.html.

On macOS, automatic selection remains inside the active Xcode/CLT developer
root and the exact validated SDK. Homebrew LLVM is an explicit choice, not
an accidental replacement for Apple Clang.

To request a separate native Clang for the existing ``cc.sh`` handoff::

  WHP_CLANG_SEED=/path/to/clang ./seeds/cc.sh --check

Clang also defines GNU compatibility macros such as ``__GNUC__``, so a
compiler-family probe must check the Clang signature first and must not treat
``__GNUC__`` alone as proof of GNU GCC. The optional ``--check`` diagnostics
of ``cc.sh`` and ``cxx.sh`` report the detected frontend signature as
``clang``, ``gnu-compatible`` or ``unknown``. A known C/C++ signature
mismatch produces a warning during the C++ check, not an automatic rejection:
Clang and GCC can deliberately share a Linux ABI, while target-specific C++
standard library, linker, ABI and LTO compatibility still require validation.
Unknown signatures are not rejected just for lacking GNU preprocessor flags.

The separate macOS **QEMU host compiler policy** is intentionally stricter.
Its C, C++, Objective-C and build-tool compiler checks inspect predefined
frontend macros, not just executable names or ``--version`` banners.
``__clang__`` identifies Clang even when its executable is called
``gcc``. The experimental ``MACOS_ALLOW_NONCLANG=1`` GNU GCC path
requires both ``__GNUC__`` without a Clang signature and an independent
GCC ``-v`` identification. Other GNU-compatible frontends remain
``unknown`` instead of being admitted as GNU GCC. This is a
conservative toolchain policy, not proof that two compilers share LTO,
C++ runtime, ABI, SDK or linker support.

``WHP_CLANG_SEED`` is optional and has lower precedence than the existing
``WHP_CC_SEED`` and ``CC_FOR_BUILD`` selections. Invalid explicit Clang
choices fail rather than falling back to another compiler. The selected
Clang C driver must have a usable paired C++17 driver if a later C++ stage
needs one; ``cxx.sh`` must not quietly fall back to unrelated Apple
Clang++ or GCC C++. The seed never changes QEMU's guest/target compiler,
``CPP``, or ``CONFIG_SHELL``.

Historical macOS shell boundaries
---------------------------------

Apple's default *login/interactive* shell is distinct from the interpreter
selected by a script's shebang. This historical inventory describes newly
created accounts, **not** an assertion of support for older macOS hosts.

.. list-table:: Historical shell defaults
   :header-rows: 1
   :widths: 25 18 42

   * - System release
     - Login shell
     - ``/bin/sh`` interpreter
   * - Mac OS X 10.0-10.1
     - ``tcsh``
     - Zsh 3.x; Bash cannot be assumed.
   * - Mac OS X 10.2 (Jaguar)
     - ``tcsh``
     - Bash 2.05 family.
   * - Mac OS X 10.3-10.4 (Panther/Tiger)
     - Bash
     - Bash 2.05 family.
   * - Mac OS X 10.5-10.14 (Leopard through Mojave)
     - Bash
     - Bash 3.2 family.
   * - macOS 10.15 (Catalina) and later
     - Zsh
     - A separate ``sh`` dispatcher can select Bash, Dash or Zsh;
       inspect the host rather than assume an implementation.

Upgraded accounts can retain an earlier login shell. Catalina's new-account
default does not turn ``#!/bin/sh`` or ``#!/bin/bash`` scripts into Zsh
scripts. On systems with the ``sh`` dispatcher, inspect
``/private/var/select/sh`` and test the actual ``/bin/sh``. Never
change that system selector as an incidental QEMU build step.

The WHP ``build.sh`` and ``seeds/*.sh`` launchers currently use the
repository's POSIX.1-2017-compatible subset; the Bash handoff requires a
capability-tested GNU Bash **3.2 or newer**. ``seeds/zsh.sh`` is optional,
not a replacement for POSIX sh or Bash; the new public Zsh launcher shares
the POSIX policy under explicit sh emulation. Stock Mac OS X 10.0-10.4 cannot be
assumed to satisfy the current Bash seed. A passing modern ``sh -n``
test or Zsh seed test is not evidence of runtime compatibility on those
historical systems. Do not relax the requirement or add speculative
legacy shims.

For a future historical port, record the actual OS patch level, PowerPC or
Intel architecture, ``/bin/sh`` behavior, Bash and Zsh versions, developer
tools, SDK and compiler. Exercise the first-stage POSIX script with that
host's real shell (parsing, quoting, arguments, ``test``, external
utilities, diagnostics and failure statuses), then separately test the
Bash handoff. Validate Python, Meson, LLVM, SDL and deployment-target
constraints independently before claiming support. This inventory changes
neither the project's minimum host version nor its existing build policy.

Historical references:

* `GNU Autoconf portability documentation
  <https://www.gnu.org/software/autoconf/manual/autoconf-2.70/autoconf.html>`_
  (the original Mac OS X ``sh`` was Zsh, replaced by Bash in 10.2);
* `GNU Bash maintainer notes
  <https://tiswww.case.edu/php/chet/bash/bashtop.html>`_
  (Bash 3.2 shipped from 10.5);
* `O'Reilly Mac OS X shell history
  <https://www.oreilly.com/library/view/mac-os-x/059600818X/ch15s02.html>`_
  (new Panther accounts switched from ``tcsh`` to Bash);
* `Apple Terminal User Guide
  <https://support.apple.com/en-ie/guide/terminal/trml113/2.15/mac/27>`_
  and `Darwin sh(1) manual
  <https://keith.github.io/xcode-man-pages/sh.1.html>`_
  (modern login defaults and the selectable ``sh`` interpreter).

Shared executable POSIX startup
-------------------------------

All ``qemu-system-*`` binaries enter the common ``system/main.c`` and
``system/vl.c`` startup path, but each emulator still has target-specific
devices and machine initialization. The common ``qemu_init_exec_dir()``
helper also serves several QEMU host tools and resolves relocated firmware,
module and data paths.

On Darwin, the ``_NSGetExecutablePath()`` result may exceed
``PATH_MAX``. The helper now retries only oversized paths using the size
returned by dyld, resolves the executable's symlinks using
``realpath(path, NULL)``, and frees that temporary allocation. If dyld
or ``realpath`` cannot supply the canonical location, startup continues
through the existing ``argv[0]`` and configured bindir fallbacks rather
than returning with an unset directory.

POSIX startup and daemon job-control dispositions use ``sigaction`` with
initialized structures. The double-fork daemonization protocol and existing
close-on-exec pipe are unchanged; substituting ``posix_spawn`` here would
not preserve daemon semantics.

To verify the source contract without building the full host toolchain::

  python3 scripts/tests/test-system-posix-startup.py

On a native macOS build, smoke-test the exact emulator binary with
``--version`` and ``-machine help``, and verify that relocated module
and firmware lookups still succeed. Repeat with the same binary under a
symlinked path. These changes repair known path and signal-handling edge
cases, but **do not establish a wall-clock startup speedup**. Timing and
system-call tracing are required before claiming one.

TCG code cache and macOS memory measurement
-------------------------------------------

The fork budgets automatic system-mode TCG cache size using both host and
guest RAM. A reserved JIT mapping does not consume its full size in resident
RAM. The two virtual addresses used by split-W^X can alias the same pages,
so their virtual sizes must not be added as physical memory consumption.

The existing QMP/RSS benchmark can report live code-cache occupancy, TB count
and TB flush count beside paused, running and peak process RSS::

  python3 scripts/bench-host-memory.py --qemu /path/to/qemu-system-ppc \
    --machine mac99 --guest-mib 256 --boot-seconds 5 --jit-stats

Compare the automatic policy with a smaller explicit code cache, keeping
guest RAM, virtual CPU count, split-W^X mode and workload identical::

  python3 scripts/bench-host-memory.py --qemu /path/to/qemu-system-ppc \
    --machine mac99 --guest-mib 256 --boot-seconds 5 --jit-stats \
    --tb-size 32

The ``--jit-stats`` option reads the experimental QMP ``x-query-jit``
interface; a missing or changed counter is an error, not a fabricated
measurement. JIT cache occupancy and TB flushes do not attribute all RSS
to TCG, measure macOS physical footprint or establish sustained throughput.
Compare repeated runs under a representative workload before changing
runtime cache sizing defaults.

Environment hygiene and build identity
--------------------------------------

The macOS wrapper removes inherited search variables that can silently redirect
headers, libraries, compiler helpers, CMake, pkg-config, or dynamic-loader
searches. It also removes the opposite-architecture Homebrew ``bin`` and
``sbin`` entries from ``PATH`` unless a mixed layout was explicitly allowed.

The build identity records the process architecture, SDK, deployment target,
compiler signatures, flags, dependency paths, LTO policy, and configure shell.
If that identity changes, the wrapper recreates only a WHP-owned QEMU build
tree. It refuses to delete an unrelated directory. Persistent firmware tools
remain outside the disposable QEMU Meson tree.

``MACOS_ALLOW_INHERITED_SEARCH_PATHS=1`` is an expert escape hatch for an
intentional external search environment. ``MACOS_AUTO_CLEAN=0`` converts a
required clean reconfiguration into an error instead of automatically
recreating the owned build directory.

Lean Bash bootstrap
-------------------

The managed Bash fork is built as a noninteractive host shell. QEMU needs the
resulting executable, not the Bash manuals, translations, or loadable builtins,
so its bootstrap copies only the tested ``bash`` binary rather than running
the recursive upstream ``make install`` target. The prior installed Bash
remains available during compilation; the replacement is staged with a
rollback path if publication fails. The existing executable, ABI and
``MACHTYPE`` runtime checks still gate publication.

If ``JOBS`` is unset, this small host-tool bootstrap uses at most two make
jobs (or one on a single-core host) instead of using every logical CPU.
An explicit positive ``JOBS`` value remains authoritative. This budget is
independent of native LLVM compile, TableGen, and linker pools.

The pinned Bash source is taken from a Git archive, not from a potentially
dirty checkout. Its extraction now streams the archive directly from Git
rather than retaining the complete tar in Python's memory; Git errors are
spooled to a temporary file and failed extractions remove their partial
workspace. This reduces peak *bootstrap* memory use without changing the
resulting shell binary. The archive-extraction regression test includes an
8 MiB source file and checks peak Python allocations.

Darwin uses the macOS system allocator: the Bash fork selects it for Darwin,
and the managed bootstrap explicitly passes ``--without-bash-malloc``.
This is an allocator compatibility safeguard, not a claim that Bash has no
runtime memory leaks. Runtime heap behavior on arm64 and arm64e still requires
native macOS profiling; the streaming change affects source extraction only.

Bash POSIX descriptor duplication
---------------------------------

The pinned WHP Bash fork now prefers ``fcntl(F_DUPFD_CLOEXEC)`` when it
saves the shell's private, buffered script-input descriptor. On hosts that
support the command (including modern macOS), a single descriptor-duplication
operation sets ``FD_CLOEXEC`` atomically instead of using the historical
``F_DUPFD`` followed by ``F_SETFD``. This also avoids one ``fcntl``
call on successful saves. A kernel that rejects the command with ``EINVAL``
and systems without the constant retain the old two-step path. An
explicitly supplied destination fd still receives the traditional
close-on-exec handling.

Only this private script descriptor is changed. Bash pipelines, coprocesses,
job control, ordinary shell redirections, and the double-fork/QEMU daemon
path retain their established descriptor inheritance rules. In particular,
``pipe2`` is not adopted blindly on Darwin, where it is not uniformly
available. The ``toolchains/bash`` gitlink remains authoritative; the
native macOS Bash bootstrap workflow runs the fork's
``tests/whp-posix-fd.sh`` smoke test with the actual built Bash after
checking the selected ARM64e ABI.

The smoke test detects changed script and pipeline behavior but cannot by
itself establish an atomicity race or benchmark wall-clock startup.
Do not claim a boot-time gain without repeated native measurements.

Link-time optimization
----------------------

``QEMU_HOST_LTO`` controls LTO for QEMU's Meson-built host artifacts. Native
Apple Silicon enables it by default. Do not place raw ``-flto`` or related LTO
linker options in global compiler or linker flags; those flags could leak into
firmware helpers or nested toolchain builds.

In menuconfig, **LTO mode (ThinLTO or full)** selects
``QEMU_HOST_LTO_MODE=auto|thin|full``. The default ``auto`` preserves
the previous behavior: Darwin prefers ThinLTO, other hosts retain Meson's
default full-LTO mode. Explicit ``thin`` selects ``b_lto_mode=thin``;
explicit ``full`` selects Meson's ``b_lto_mode=default`` and disables
the ThinLTO cache. Either explicit mode enables the host LTO toggle if
that toggle is ``auto``; choosing a mode while LTO is disabled is an
error. The selected compiler and linker must support that mode. This
does not enable LTO in firmware or native LLVM bootstrap stages.

When LTO is enabled on Darwin, ``configs/meson/darwin.txt`` defaults to
``b_lto_mode=thin`` and ``b_thinlto_cache=true``. Both the Bash and portable
build entries limit ``b_lto_threads`` to the established macOS job budget.
When LTO is not explicitly disabled, both entries also set
``backend_max_links=1`` to prevent simultaneous host link operations from
multiplying that budget. Ordinary non-LTO builds retain the existing link
scheduler. This limits concurrent link jobs, not the aggregate number of
linker and compiler worker threads; measure wall time and memory pressure
before tuning the compile power profile.
Meson still owns compilation and linking: do not inject ``-flto=thin``
globally, and do not infer that the option is enabled merely because ThinLTO
mode and caching appear in the native file. Check ``b_lto`` in Meson's
``meson-info/intro-buildoptions.json`` to verify actual activation.

``scripts/verify-macos-lto.sh`` compiles separate translation units using
the selected LTO mode, indexes one with the selected ``AR`` and ``RANLIB``,
then links through that archive with the selected compiler/linker pipeline.
It checks the Mach-O architecture, executes the result, and records the
actual ``LTO_MODE`` and archive tools in ``.whp-macos-lto``. This catches
mismatches where a full-LTO preflight passes but ThinLTO archive extraction
fails (or vice versa). A failed preflight signals an incompatible
compiler/archive/linker combination, not permission to inject raw flags.

ThinLTO's cache primarily helps **incremental** re-links; a clean link still
runs the optimization backends. The cache belongs to the owned Meson build
tree and is not a substitute for keeping the selected Clang, archiver, and
Mach-O linker coherent.

Shared native LLVM host toolchain (experimental)
-----------------------------------------------

The WHP native LLVM bootstrap can optionally generate the aggregate
``libLLVM`` dynamic library and Clang's ``libclang-cpp`` for host tools.
This is different from ``BUILD_SHARED_LIBS=ON``, which generates many
component DSOs and is discouraged by LLVM's distribution documentation.
The supported, explicit trial is::

  NATIVE_LLVM_SHARED_TOOLCHAIN=1 BOOTSTRAP_NATIVE_LLVM=1 \
    ./build.sh qemu-system-ppc

The default is ``NATIVE_LLVM_SHARED_TOOLCHAIN=0``; existing static LLVM
toolchains retain their *exact prior schema-12 cache marker* and therefore
do not rebuild merely because the option was introduced. With ``1``,
the native LLVM/Clang CMake graph uses ``LLVM_BUILD_LLVM_DYLIB=ON``,
``LLVM_LINK_LLVM_DYLIB=ON``, ``CLANG_LINK_CLANG_DYLIB=ON``,
``LLVM_DYLIB_COMPONENTS=all``, and ``BUILD_SHARED_LIBS=OFF``.
The two dynamic library components are included in the same installed
distribution as Clang, LLD, compiler resources, and platform runtimes.

The bootstrap validates that installed ``libLLVM`` and
``libclang-cpp`` are present (``.dylib`` on macOS, ``.so`` on ELF
hosts). On macOS it also checks the installed Clang binary's actual
``libclang-cpp`` load command. LLVM's own CMake helpers provide
relative runtime search paths (``@loader_path/../lib`` or
``$ORIGIN/../lib``). The shared libraries and their binaries must stay
together; moving just ``clang`` or ``ld64.lld`` without the matching
libraries breaks execution. The program still builds cross-target objects
and firmware images with their existing ABI-specific policies; a host
shared-library option does not turn guest binaries into shared libraries.

**Benchmark before adopting this profile by default.** A combined DSO may
reduce duplicated LLVM code in multiple tools, but adds a large library link
and dynamic-loader startup dependencies. Compare installed size, clean link
time, incremental link time, process startup, resident memory and QEMU guest
execution separately. It does not repair the Mach-O LLD
``__asan_globals_required`` symbol problem, which has its own targeted
linker/runtime probe above. To return to the original static profile, set
``NATIVE_LLVM_SHARED_TOOLCHAIN=0``; existing incremental CMake objects
are retained, while the installed toolchain distribution is regenerated
for the requested linking policy.

Shared SDL3 host library
------------------------

The pinned SDL3 fallback (``toolchains/sdl``) now builds a **shared**
``libSDL3`` library instead of a static-only archive. CMake uses
``SDL_SHARED=ON``, ``SDL_STATIC=OFF``, and a versioned bootstrap cache
identity; stale static-only cache entries are rebuilt in place. The
bootstrap verifies that a loadable ``.dylib``, ``.so``, or ``.dll``
was installed before recording success. ``BOOTSTRAP_SDL=auto`` continues
to prefer a suitable system SDL3 before trying the pinned fallback.

QEMU links dynamically through its existing SDL3 Meson/pkg-config dependency.
For private fallback builds, the QEMU host link receives build-tree-relative
``@loader_path`` (macOS) or ``$ORIGIN`` (ELF) runtime paths for emulators
and one-directory-deep loadable modules. Build/test processes also receive
the fallback prefix's dynamic-library search path. This is not a general
promise that an installed QEMU executable will find SDL3 after deleting the
private build tree: package the shared library alongside the executable or
depend on a compatible system SDL3 runtime for redistributed binaries.

Dynamic linking avoids embedding the SDL3 archive in every linked consumer
and may save space or rebuilding work, but does not guarantee higher TCG
execution speed. Measure runtime separately from binary size and link time.

When linking SDL3 with WHP's native Mach-O ``ld64.lld``, a newer Clang may
report an undefined symbol such as
``_objc_msgSendClass$shouldMonitorBackgroundEvents$_OBJC_CLASS_$_GCController``.
The SDL GameController backend reads and writes this class property in
``src/joystick/apple/SDL_mfijoystick.m``. The symbol is a compiler-emitted
Objective-C class-message stub that the selected linker must synthesize,
**not** a missing GameController implementation or SDL export.

The WHP native ``ld64.lld`` has not yet been verified to synthesize class
stubs, while Clang can emit them. QEMU already disables the unsupported
optimization for its own Objective-C compilation, but its macOS wrapper runs
**after** the SDL bootstrap. The pinned SDL fork's CMake build compiles Apple
``.m`` files through its C target using ``-x objective-c``, so merely
setting ``CMAKE_OBJC_FLAGS`` would not protect those sources. The SDL
fork now has an opt-in ``SDL_OBJC_NO_CLASS_SELECTOR_STUBS`` CMake setting,
which adds ``-fno-objc-msgsend-class-selector-stubs`` to its ``.m`` sources
only. QEMU enables that setting **only with its managed Mach-O LLD**, and
pins the corresponding SDL commit in ``toolchains/sdl``. Apple ``ld`` and
ordinary C source compilation remain unaffected. The bootstrap cache
identity tracks the linker and mitigation selection so incompatible old SDL
objects are not reused. If the linker gains the required support, retire the
opt-out after a direct Objective-C compilation-and-link test.

Darwin AddressSanitizer global-link validation
----------------------------------------------

Clang's Mach-O AddressSanitizer instrumentation emits
``__DATA,__asan_globals`` metadata and calls
``__asan_register_image_globals``. The final executable must link via
the **selected Clang driver** with ``-fsanitize=address`` so that the
matching ``libclang_rt.asan_osx_dynamic.dylib`` is selected. Defining
a dummy ``__asan_globals_required`` or allowing unresolved symbols
would conceal a broken compiler/runtime/linker pairing rather than repair it.

The WHP build runners pass ``QEMU_HOST_OPTIMIZATION`` as Meson's optimization
level for QEMU host C, C++, and Objective-C. The default and ``auto`` select
QEMU's ``-O2`` baseline, including when reusing a build directory previously
configured for ``-O3``. This setting does not retune firmware, the compiler
bootstrap, or Apple ld's separate linker options.

QEMU's host build strips inherited optimization and sanitizer overrides from
``CFLAGS``, ``CXXFLAGS``, and ``OBJCFLAGS`` after firmware preparation,
including negative ``-fno-sanitize=...`` settings and frame-pointer overrides.
The selected ``QEMU_ASAN=1`` profile then applies its instrumentation through
Meson to C, C++, and Objective-C host sources. Do not put sanitizer policy in
``CPPFLAGS`` or force ``-fsanitize=address`` into ``LDFLAGS``: use
``QEMU_ASAN=1`` so the Clang driver links the matching runtime.

WHP's native LLVM bootstrap now offers a focused ASan probe. It is enabled
automatically for ``QEMU_ASAN=1`` and can also be requested directly
with ``NATIVE_LLVM_VALIDATE_ASAN=1``. The probe:

#. verifies the selected Clang's own dynamic ASan runtime exists;
#. compiles a real ASan-instrumented global and checks the resulting
   Mach-O object's ``__asan_globals`` section;
#. links the object with that same Clang driver and the selected Mach-O
   linker (``ld64.lld`` or Apple ``ld``);
#. if ``ld64.lld`` fails on ``__asan_globals_required``, compares the
   identical Clang/link invocation using Apple ``ld`` to isolate a
   linker implementation problem from a runtime/SDK mismatch.

A probe failure stops **only the requested ASan validation**. It does
not invalidate or delete an otherwise usable incremental native LLVM
installation, nor does it force a full LLVM rebuild. For a direct diagnostic
on the installed compiler without starting QEMU, run::

  python3 scripts/verify-native-asan-darwin.py \
    --clang /path/to/llvm/bin/clang \
    --readobj /path/to/llvm/bin/llvm-readobj \
    --arch arm64 --sdkroot "$(xcrun --sdk macosx --show-sdk-path)" \
    --deployment-target 15.0 --use-lld

Replace the SDK/deployment target with those of the actual build.
For AddressSanitizer, omit ``--use-lld``: the WHP profile still selects
Apple ``ld`` for this runtime contract, including ARM64e. The probe does
not claim to repair the missing symbol; its output identifies whether the
next code change belongs in Clang instrumentation, compiler-rt distribution,
or Mach-O LLD.

ARM64e AddressSanitizer runtime admission
-----------------------------------------

ARM64e ASan cannot be approved just because Clang emitted
``__DATA,__asan_globals`` or Apple ``ld`` linked an executable. On Darwin,
ASan relies on the Clang-linked
``libclang_rt.asan_osx_dynamic.dylib`` and dyld. The pinned LLVM
compiler-rt also has ARM64e-specific test deployment logic. Do not
silently substitute an unrelated runtime or assume ARM64 and ARM64e
sanitizer compatibility without executing instrumented code.

``scripts/verify-native-asan-darwin.py`` retains the original
``__asan_globals_required`` link diagnostic. Use ``--execute``
to add two ARM64e C++ runtime checks after the metadata link, or
``--runtime-only`` to run them without needing ``llvm-readobj``.
The checks:

#. verify that Clang and Clang++ select the same compiler-rt resource;
#. require the dynamic Darwin ASan runtime to exist;
#. link and execute an instrumented C++ callback using the requested
   ``-arch``, checking the ARM64e PAC ABI macros when appropriate;
#. run a separate instrumented heap-out-of-bounds case and require
   a nonzero exit **and** an actual AddressSanitizer report;
#. clear inherited ``DYLD_*`` variables during execution so a user's
   injection/fallback search paths cannot conceal dyld resolution errors.

For a direct check with Apple's toolchain::

  python3 scripts/verify-native-asan-darwin.py \
    --clang "$(xcrun --find clang)" \
    --clangxx "$(xcrun --find clang++)" \
    --arch arm64e \
    --sdkroot "$(xcrun --sdk macosx --show-sdk-path)" \
    --deployment-target "$(sw_vers -productVersion | cut -d. -f1,2)" \
    --runtime-only

An explicit ``WHP_MACOS_ARCH=arm64e QEMU_ASAN=1`` host build now
requires that runtime test to pass **before** expensive firmware or QEMU
compilation. Default ASan builds remain on arm64 in auto mode, and ASan
continues to use Apple ``ld`` rather than the experimental Mach-O LLD
lane. The bootstrap also runs the execution test when explicitly
validating an ARM64e native LLVM compiler with
``NATIVE_LLVM_VALIDATE_ASAN=1``.

The separate ``asan-arm64e-runtime.yml`` workflow uses ordinary ARM64 as
a control before testing ARM64e with Apple's Clang. A positive result
establishes the tested macOS/compiler-rt/runtime combination; it does
not prove that every ASan-instrumented QEMU module or coroutine works.
Leave compiler-rt's PAC signal-context handling intact without evidence
for an ISA-level modification.

ARM64e host auto-detection
---------------------------

On Apple Silicon, ``WHP_MACOS_ARCH=auto`` (the default) now retains
ordinary ``arm64``, matching the normal native LLVM/LLDB bootstrap.
Intel processes retain ``x86_64``. The mere presence of a FAT archive,
an ARM64e compiler option, or CPU pointer-authentication support does not
change an entire build's ABI.

``WHP_MACOS_AUTO_ARM64E=1`` explicitly enables capability-based promotion
from arm64 to ARM64e. The selected C and C++ drivers must compile, link
**and execute** an authenticated indirect call, with the selected linker
also passing its ARM64e capability checks. When any optional probe fails,
the whole build falls back to ordinary arm64 *before compilation starts*.
Without the opt-in no speculative ARM64e probing is required.
AddressSanitizer and UBSan continue to use arm64 in automatic mode.

The selected linker also participates in opted-in detection: Mach-O LLD
may select arm64e only with ``WHP_ARM64E_USE_LLD=1`` and a successful
authenticated-fixup probe. Explicit ``WHP_MACOS_ARCH=arm64`` disables
promotion. Explicit ``WHP_MACOS_ARCH=arm64e`` retains the
compile/link-only development override, but it does not prove that
the resulting QEMU executable can launch or that its TCG runtime passes.
The macOS runtime and TCG smoke tests remain necessary validation.

Apple A18 Pro CPU-profile evidence
----------------------------------

The pinned LLVM fork names ``apple-a18-pro`` separately from ``apple-a18``.
The A18 Pro has an independent ISA feature list, rather than inheriting
future A18 or M4 changes. This is provisional and is **not** evidence of
matching pipeline latencies, cache sizes, or availability of every optional
Armv9.2-A extension.

The A18 Pro cache-cost estimate is 128 bytes, based on published descriptions
of its L2 cache topology. The profile audit reports Darwin ``hw.cachelinesize``
on A18 Pro and flags contradictions. This estimate does not modify the guest
cache model, page size, instruction availability or the provisional pipeline
schedule. Native measurements are still needed for performance comparisons.

Native QEMU tuning recognizes both arm64 and arm64e host architecture
spellings. When the selected compiler reports ``apple-a18-pro``, it tests
``-mtune=apple-a18-pro`` under the selected ABI, SDK and deployment target.
If unsupported, it tries ``-mtune=native`` or retains portable tuning.
It never falls back to ``-mcpu=native`` on either ARM64 host spelling.
The target triple continues to describe the ABI and OS, not the CPU model.

For explicit A18 Pro ISA selection use ``-mcpu=apple-a18-pro`` instead of
an unrestricted generic Armv9.2-A ``-march`` override. Native ISA selection
can use ``-march=native`` when the actual compiler and host are validated.
ARM64e requires an Armv8.3-A or newer base and PAuth in this fork. Apple
compiler-rt's SME2 assembly probes ``-march=armv8.3-a+sme2`` first and the
legacy spelling ``-march=armv8.3a+sme2`` only if necessary. Both probe
PAuth and SME2 instructions without an overriding assembler directive.
These flags are local to the SME2 runtime, not a global A18 Pro policy.
See https://clang.llvm.org/docs/PointerAuthentication.html.

The managed native LLVM build suppresses implicit Clang configuration files
via ``CLANG_NO_DEFAULT_CONFIG=1`` (where supported by the compiler), foreign
Apple deployment variables, inherited assembler and compiler/linker
launchers, and CMake's Apple Silicon host processor override. The selected
native SDK and deployment target are exported after validation, including
for runtime sub-builds. Explicit native seed selections, developer root,
and native dependency search prefixes remain available. This does not change
ordinary Clang use outside the bootstrap. See
https://clang.llvm.org/docs/UsersManual.html and
https://cmake.org/cmake/help/latest/envvar/CMAKE_APPLE_SILICON_PROCESSOR.html.

Compiler-rt compile-only CMake probes now preserve quoted compiler and SDK
paths, original source semicolons and multi-argument flags. They parse the
native command template before inserting individual arguments, and reject
a zero exit status without a fresh object. This remains compatible with
CMake 3.20 and does not raise LLVM's minimum requirement. The isolation CI
exercises the helper fetched at the recorded LLVM gitlink, without compiling
the LLVM tree. See
https://cmake.org/cmake/help/v3.20/command/separate_arguments.html
and https://cmake.org/cmake/help/v3.20/command/cmake_parse_arguments.html.

Compiler-rt builtin capability checks also store a per-result input
fingerprint beside each internal CMake cache entry. The fingerprint covers
the probe text, helper revision, compiler path/version and file metadata,
flags, target, sysroot, Darwin architecture and deployment target, SDK
metadata, and relevant environment settings. Unchanged results (including
negative results) are reused. Old internal entries without fingerprints
are refreshed; explicit non-INTERNAL cache overrides are preserved. This
does not delete the global CMake cache or compiled objects. In-place changes
that preserve compiler file metadata, or changes to individual SDK headers,
may still require a clean reconfigure. See
https://cmake.org/cmake/help/book/mastering-cmake/chapter/CMake%20Cache.html.

Darwin native CPU feature discovery reads modern ``hw.optional.arm.FEAT_*``
keys first. Only a missing key permits a documented legacy alias; an explicit
zero or malformed report cannot be overridden by an alias. FPAC requires
separate positive FPAC and PAuth reports. The portable mapping tests do not
require Apple hardware. See XNU's ``bsd/kern/kern_mib.c`` and
``osfmk/arm/arm_features.inc``:
https://github.com/apple-oss-distributions/xnu.

LLVM's ``apple-a18-pro`` now selects a separate
``AppleA18ProModel`` rather than the Apple A7-era ``CycloneModel``.
The new scheduling model is deliberately incomplete: it does not inherit
Cyclone's integer, floating-point, or branch resource reservations and
per-opcode latencies. Its coarse values (issue width 6, buffer 192, load
latency 4, misprediction penalty 16) are **temporary Cyclone-derived
assumptions**, not measured A18 Pro properties. Code-generation and runtime
performance must be compared against the previous model before attempting
to promote complete scheduling or claim a performance improvement.

Apple's public CPU Optimization Guide identifies ISA feature queries and
SME as relevant to Apple silicon; per-chip instruction and latency details
in the guide require additional developer access. Apple's public XNU SME
documentation says its implementation does not expose ordinary non-streaming
SVE and does not currently implement ``FEAT_SME_FA64``. Apple's arm64e
guidance also distinguishes ordinary PAC from the newer PAuth_LR / arm64e.x1
contract. Do not add these features just because the CPU implements
Armv9.2-A or an earlier arm64e ABI.

To audit the pinned LLVM source against the feature-policy guard and collect
Darwin sysctl observations on an A18 Pro host, run::

  python3 scripts/tests/test-apple-a18-pro-profile.py

The script fails if the current pinned profile unexpectedly enables an
unverified feature or an A18 Pro host explicitly reports a required ISA
feature as unavailable. Unknown sysctls are recorded as unknown, not zero.
The source check requires an initialized ``toolchains/llvm-project``
submodule; ``--hardware-only`` permits a runtime-only report. The CI
source check does not substitute for execution tests on actual A18 Pro
hardware.

References: Apple's ``Apple Silicon CPU Optimization Guide`` and
``Preparing your app to work with pointer authentication``, plus Apple
XNU ``doc/arm/sme.md``.

AArch64 ``-march`` on native macOS
---------------------------------

Clang's ``-march`` chooses **instruction-set features**, not the Darwin
Mach-O architecture or calling convention. Select ordinary ``arm64`` or
``arm64e`` through the target triple / Apple ``-arch`` first;
``-march=armv8.3-a`` cannot turn an ordinary ARM64 object into an ARM64e
object. The existing arm64e guard rejects an architecture/CPU that lacks
the pointer-authentication ISA required by that ABI.

For a host-local AArch64 build, ``-march=native`` and
``-mcpu=native`` detect the running CPU. The pinned LLVM fork treats
FP and Advanced SIMD (NEON) as native macOS ARM64 baseline features even
when their optional-feature ``sysctl`` keys are absent on older macOS
releases. Truly optional extensions remain dependent on successful
host detection, rather than guessed on. CPU identification and tuning
still require actual on-device validation.

Before enabling NEON-backed host hashing, the native LLVM bootstrap
compiles an optimized NEON intrinsic with the selected seed C/C++
compiler, SDK, deployment target and Mach-O architecture. A syntax-only
check is insufficient; the output must be a nonempty single-slice object.
The final installed Clang pair must also pass this test before reuse or
publication. A seed that cannot emit NEON objects uses the existing
portable hash path without raising the ISA baseline. A separate A18 Pro
CI probe compiles BF16 dot-product objects in C and C++, inspects the
arm64e slice and checks the emitted instruction. It never runs the A18
Pro-specific code on an unrelated host.

For deterministic toolchain builds, prefer an explicit model such as
``-mcpu=apple-a18-pro`` instead of ``-march=native`` when the build
may run on a different host. The current Apple A18 Pro CPU model does
**not** imply ordinary non-streaming SVE. A generic
``-march=armv9.2-a`` can request architecture-default SVE features
which the Apple A18 Pro does not provide. Do not silently equate
Armv9.2-A with the A18 Pro's supported runtime ISA; use a verified
CPU-specific profile or explicit feature overrides, and test the
compiled code on the actual target.

LLVM Mach-O inspection with llvm-otool
------------------------------------

The pinned LLVM source defines ``llvm-otool`` as an ``llvm-objdump``
symlink with an otool-compatible argument parser. The WHP Darwin native
LLVM distribution includes this entry point alongside ``llvm-objdump``.
It does not compile a second disassembler or independently verify LLVM's
Mach-O decoder. Inspect a linked executable using::

  "$NATIVE_LLVM_DIR/bin/llvm-otool" -h ./qemu-system-ppc
  "$NATIVE_LLVM_DIR/bin/llvm-otool" -l ./qemu-system-ppc
  "$NATIVE_LLVM_DIR/bin/llvm-otool" -t -v -mcpu=apple-a18-pro ./qemu-system-ppc
  "$NATIVE_LLVM_DIR/bin/llvm-otool" -chained_fixups ./qemu-system-ppc
  "$NATIVE_LLVM_DIR/bin/llvm-otool" -dyld_info ./qemu-system-ppc

The ``-mcpu=`` option configures the disassembler; it does not verify the
running machine's ISA capabilities or change the target of the original
build. Not every Mach-O file has chained fixups or dyld rebases. For the
ARM64e-authenticated relocation fixture, the WHP LLD probe checks the
versioned pointer format using both LLVM command interfaces when
``llvm-otool`` is installed, while the existing ``llvm-objdump``
metadata decoder still validates PAC keys and discriminators.

Native LLVM lean tool profile
-----------------------------

The managed native LLVM build defaults to ``NATIVE_LLVM_LEAN_TOOLS=1``
(``LLVM_WHP_LEAN_TOOLS=ON`` in CMake). It skips llvm-stress, llvm-reduce,
opt-viewer, clang-diff, clang-import-test, llvm-exegesis, llvm-diff,
llvm-cfi-verify, llubi and llvm-ir2vec (including their tool-private libraries),
which are not part of the managed compiler distribution. Explicitly named
components in a custom LLVM distribution remain available; a requested
ir2vec Python binding is also retained. It also skips opt-viewer's Python package
probes. Clang, LLD, the selected target backends, TableGen, archive tools,
profile tools, and the required compiler runtimes are not removed.

Set ``NATIVE_LLVM_LEAN_TOOLS=0`` to restore the ordinary tool configuration.
This setting is included in the installed-toolchain marker and the CMake
cache guard. Standalone LLVM configurations remain unchanged unless the
profile is explicitly requested.

Nested LLVM runtime builds
--------------------------

The managed native LLVM build limits each nested Ninja runtime/builtins build
to one worker, because the parent Ninja already allocates it a scheduler
slot. This avoids unbounded core usage while the compiler's main build is
running. Set ``NATIVE_LLVM_EXTERNAL_PROJECT_JOBS`` to a positive integer to
allow more child workers when explicitly budgeting CPU and RAM. This changes
build scheduling, not the installed compiler ABI.

Native LLVM CodeGen library size
--------------------------------

Set ``NATIVE_LLVM_CODEGEN_OPTIMIZE_SIZE=1`` when bootstrapping the native
compiler to optimize the central ``LLVMCodeGen`` library for size rather
than speed. The fork uses ``-Os`` with Clang/GCC and ``/O1`` with
MSVC-compatible compilers in optimized configurations. All CodeGen sources,
passes and target backends remain enabled. PCH reuse from this component
is disabled to avoid mismatched optimization-dependent macros.

The default remains ``0`` until archive-size and compiler-throughput
measurements on the full toolchain establish the trade-off. The selected
profile is included in the installed toolchain identity and persistent
CMake cache validation, so switching it requires reconfiguration and
rebuilding affected objects. This option does not change the optimization
level of code produced by Clang.

Native LLVM precompiled headers
-------------------------------

The pinned LLVM fork defines a real ``LLVMSupport`` precompiled header and
reuses it in eligible C++ targets. ``NATIVE_LLVM_PCH=auto`` (the default) enables
PCH for native macOS LLVM builds when the host C++ compiler is Apple Clang or
LLVM Clang 18+, including when ``sccache`` is selected. Linux and other hosts
retain PCH disabled by default. ``NATIVE_LLVM_PCH=0`` explicitly disables
PCH; ``NATIVE_LLVM_PCH=1`` requests it even outside the automatic profile.

A saved ``.whpconfig`` entry of ``NATIVE_LLVM_PCH=n`` remains an explicit
opt-out after this change; select ``auto`` in ``menuconfig`` to activate the
new default without overwriting user preferences.

When PCH is enabled together with ``sccache``, the native LLVM bootstrap
keeps ``CMAKE_C_COMPILER_LAUNCHER=sccache`` but clears
``CMAKE_CXX_COMPILER_LAUNCHER``. PCH generation and every LLVM C++ compile
(including PCH consumers) bypass sccache; this avoids unsupported cache reuse
and preserves C-object caching. It does **not** enable C++ sccache hits for
LLVM in PCH mode. With PCH disabled, both C and C++ retain sccache. The QEMU
build's separate cache launcher is unaffected. The bootstrap forces
``LLVM_CCACHE_BUILD=OFF`` so LLVM's legacy compile-launch rule cannot
override the per-language CMake launchers. With ``ccache``, LLVM adds Clang's
``-fno-pch-timestamp`` option for reproducible PCH inputs.

The chosen ``CMAKE_DISABLE_PRECOMPILE_HEADERS`` value belongs to both the
installed-toolchain marker and the CMake configuration identity, so switching
PCH policy reconfigures the existing Ninja graph rather than silently reusing
incompatible objects. To verify that PCH is *actually* generated, inspect the
native LLVM ``build.ninja`` for ``cmake_pch`` rules; a CMake OFF value alone
cannot establish a performance improvement. PCH adds initial build work,
memory and disk use, so benchmark clean and incremental builds before
claiming a speedup.

Bundled Ninja ARM64e admission and reuse
---------------------------------------

The pinned Ninja host helper chooses ``arm64e`` in
``NINJA_MACOS_ARCH=auto`` mode only when its selected C++ compiler
exposes the pointer-authentication ABI and a compiled indirect-call
probe has the ``arm64e`` Mach-O slice **and executes successfully**.
Otherwise Apple Silicon retains the ordinary ``arm64`` fallback.
An explicit ``NINJA_MACOS_ARCH=arm64`` remains authoritative, and an
explicit ``arm64e`` request must pass the active runtime probe.

For an unchanged, already-installed automatic ``arm64e`` Ninja,
``scripts/ensure-ninja.py`` first verifies the exact bootstrap marker,
Mach-O slice and actual executable, then reuses that binary without
compiling and linking another temporary probe. A stale marker, wrong
slice or failed execution restores the normal admission path. The
bootstrap does not modify the pinned Ninja submodule, invoke a new
linker policy or change any QEMU build jobs.

The bundled-Ninja workflow tests the direct ``posix_spawn`` lane, the
shell fallback and a no-op incremental build when its selected binary
is ``arm64e``. These checks establish runtime behavior, **not** a
wall-clock performance advantage over ``arm64``.

Incremental LLVM builds and Ninja scheduling
-------------------------------------------

The pinned WHP Ninja fork can prioritize the longest remaining dependency
chains using previous command durations from ``.ninja_log``. The native LLVM
distribution build enables this scheduler hint by default when it invokes
CMake/Ninja; a clean build has no timing history, so it retains the normal
depth-based priorities. Ninja parallel job limits, LLVM compile/link pools,
and the installation cache identity are unchanged.

To compare the old and new scheduling policy, set
``NATIVE_LLVM_CRITICAL_PATH_TIMES=0`` to disable the hint or
``NATIVE_LLVM_CRITICAL_PATH_TIMES=1`` to enable it. The default ``auto``
requests the hint, which only compatible Ninja versions use. The setting only affects
build scheduling, not the generated machine ABI. System Ninja binaries that
lack the WHP extension ignore ``NINJA_CRITICAL_PATH_TIMES``. This is a
potential incremental-build speedup, not a verified wall-clock improvement;
measure before adopting a tighter job limit or changing the LLVM cache.

LLVM ar / ranlib ARM64e archive and ABI integrity
-----------------------------------------------

The native build-tool ``seeds/ranlib.sh`` remains independent from
QEMU's host ``RANLIB`` and target archive tools. An indexer named ``ranlib``
might be GNU binutils, LLVM's ``llvm-ranlib`` (often an ``llvm-ar`` symlink
with different invocation semantics), or Apple's native tool. ``--check``
reports the implementation as ``gnu``, ``llvm`` or ``unknown``; verbose
selection also records it without contaminating ``--print-seed`` stdout.
Known GNU/LLVM ``ar``–``ranlib`` mismatches are warnings after an actual
native-object index/link/run check, not automatic failures. **Those checks
do not certify LTO**: GCC's GIMPLE/plugin archives and LLVM bitcode need
their respective archive and linker support. Passing GNU ``--plugin`` to
an LLVM-selected ``ranlib`` is rejected explicitly; GNU-selected indexers
still receive that option unchanged.

LLVM's ``llvm-ar`` packages object files, while ``llvm-ranlib`` builds
the archive symbol index consumed by the linker. A normal successful archive
command does **not** establish that all members use the same Mach-O ABI.
Unlike ``llvm-lipo``'s fat-archive slice validation, a regular archive
may contain both plain ``arm64`` and ``arm64e`` members. Such mixing
is not automatically a defect in ``llvm-ar``; it is a reason to validate
the actual members before admitting an ARM64e QEMU static library.

The WHP regression compiles two signed ARM64e Mach-O objects without an
Apple SDK. It builds Darwin-format archives using the selected LLVM
``llvm-ar`` and ``llvm-ranlib``, then checks that member bytes are
unchanged, the CPU type is ARM64, the subtype is the versioned
``0x80000002`` (ARM64e pointer-authentication ABI version 0), and the
BSD ``__.SYMDEF`` symbol index points to the actual defining members.
It checks deterministic output, updates a member and reindexes it, then
deliberately mixes an ``arm64`` member and corrupts an index offset to
ensure both faults are rejected by the independent reader.

Run the SDK-independent test with the pinned toolchain::

  python3 scripts/tests/test-llvm-ar-arm64e.py \
    --clang "$NATIVE_LLVM_DIR/bin/clang" \
    --ar "$NATIVE_LLVM_DIR/bin/llvm-ar" \
    --ranlib "$NATIVE_LLVM_DIR/bin/llvm-ranlib"

On a real Mac, add ``--sdkroot "$SDKROOT"``,
``--deployment-target "$MACOSX_DEPLOYMENT_TARGET"`` and
``--objdump "$NATIVE_LLVM_DIR/bin/llvm-objdump"``. The extended check
links an executable with **Apple ld** and confirms that both indexed
members are extracted and the final Mach-O subtype survives. It deliberately
does not execute the image: runtime eligibility for third-party ARM64e
binaries is a separate macOS policy issue.

The native macOS workflow validates the pinned libisofs dylib with
``lipo -archs``, its Mach-O install name, and a linked and executed consumer.
The separate archive tests still exercise indexed symbol resolution and
must not be interpreted as permission to mix ARM64 and ARM64e.

Private libisofs CPU tuning
---------------------------

A managed GLib source build already receives QEMU's selected host C flags.
The earlier libisofs bootstrap deliberately uses its own compiler flags. To
tune a private libisofs build for an A18 Pro with a compiler that supports
the CPU name, use::

  BOOTSTRAP_LIBISOFS=1 WHP_BOOTSTRAP_RUNTIME_PREFIX=0 \
    WHP_LIBISOFS_MTUNE=apple-a18-pro ./build.sh

This setting passes only ``-mtune=<CPU>`` to libisofs. The selected compiler
must accept it with the actual arm64 or arm64e SDK and deployment flags;
an unsupported CPU is an error, not permission to change the ISA or ABI.
Changing or removing the flag invalidates libisofs reuse, not the firmware
or toolchain caches. Default and shared-prefix libisofs builds keep their
existing baseline.

Compiler-rt static archive ABI isolation
----------------------------------------

The Clang resource directory contains Darwin static runtime libraries
named ``libclang_rt*.a``, including builtins ``libclang_rt.osx.a``.
These are distinct from dynamic ASan/UBSan runtimes. A universal archive
must preserve a consistent Mach-O ABI within each architecture slice.

The pinned compiler-rt CMake macro labels builtin and cc_kext lipo inputs
from their explicit ``LIB_ARCH`` rather than an ambient ``arch`` variable.
The installed-runtime audit ``scripts/tests/compiler_rt_archive_abi.py``
checks the static archives during native toolchain validation. It verifies
FAT32/FAT64 descriptors against the actual BSD/Darwin archive members
and catches mixed unversioned/versioned ARM64e userland objects.
Only the required builtins library must contain the selected host ABI;
optional static runtimes are inspected without requiring optional slices.
Kernel-extension cc_kext archives have separate ABI requirements.

LLVM issue 141171 documents an ARM64e archive combining subtypes
``0x00000002`` and ``0x80000002`` that failed ``llvm-lipo``.
The auditor reports the offending member without rewriting objects.
SDK-independent regression checks are available with::

  python3 scripts/tests/test-compiler-rt-static-archive-abi.py

ARM64/ARM64e universal Darwin archive composition
----------------------------------------------------

The pinned LLVM fork supports FAT32/FAT64 **universal libraries** through
``llvm-lipo``. The ``llvm-ar`` and ``llvm-ranlib`` commands operate on
each ordinary Darwin archive separately; they do not merge or update the
outer universal container. A universal ``.a`` sent directly to either tool
now produces an explicit ``llvm-lipo -thin <architecture>`` diagnostic
without changing its bytes. Storing arbitrary data as an ar member is
not the same as constructing a linkable multi-architecture archive.

Build separate, indexed archives for each architecture before combining::

  llvm-ar --format=darwin rcs libarm64.a arm64.o
  llvm-ar --format=darwin rcs libarm64e.a arm64e.o
  llvm-lipo -create libarm64.a libarm64e.a -output libuniversal.a
  llvm-lipo libuniversal.a -thin arm64e -output libselected.a
  llvm-ar t libselected.a

The pinned LLVM regression ``llvm/test/tools/llvm-lipo/arm64e-fat-archive.test``
checks FAT32 and FAT64 output, independent per-architecture ranlib indexes,
exact extracted bytes, ``llvm-nm --arch`` symbol selection, and rejection
of mixed-ABI members in a single archive. The existing QEMU ARM64e archive
smoke checks the same workflow with installed LLVM tools when passed
``--lipo`` and ``--nm``. This does not authorize mixing ARM64e pointer
authentication and ordinary ARM64 code inside one archive slice.

Universal input ABI selection and fallback
------------------------------------------

Resolve the QEMU host output ABI first and keep it unchanged during the
entire compile/archive/link stage. FAT32 and FAT64 files are containers
of independently built slices: prefer the exact requested architecture
and validate the inner Mach-O subtype. Do not combine ARM64, ARM64e and
x86_64 object members inside one thin archive or one linked output.

An ARM64e output may use an ordinary ARM64 *dynamic library* as a
compatibility fallback if it lacks an ARM64e slice. This exception
does not apply to objects or static archives, and there is no reverse
ARM64-to-ARM64e fallback. Unsupported versioned PAC ABIs, x1 variants
and malformed FAT headers are errors, not reasons to change output ABI.

Rosetta builds are a separate opted-in x86_64 host process and build
directory (``MACOS_ALLOW_ROSETTA=1``); they do not authorize linking
x86_64 objects into ARM64 outputs. Build and validate each ABI before
combining executable outputs with ``llvm-lipo``.

LLD FAT32/FAT64 static archive selection
---------------------------------------

The pinned ``ld64.lld`` selects ARM64e static archive slices by exact
Mach-O CPU subtype and extracts symbols lazily from the selected archive's
index. Unlike an ARM64 *dylib*, an ARM64 static archive is never an ARM64e
fallback; its object relocation and pointer-authentication ABI are different.
Mixing both types in a regular ``.a`` does not produce a universal archive.

The LLVM regression ``lld/test/MachO/arm64e-static-archive.s`` covers
FAT32 and FAT64 indexed archives, exact ARM64/ARM64e extraction,
authenticated chained fixups, and rejection of a FAT64 table falsely
claiming that an ordinary ARM64 archive is ARM64e. The existing QEMU
``scripts/tests/test-lld-fat-arm64e.bash`` exercises the same cases
with pinned ``ld64.lld``, ``llvm-lipo``, ``llvm-ar``, and
``llvm-ranlib`` on macOS CI. It also retains dylib fallback tests.

LLVM nm on ARM64/ARM64e universal Mach-O
--------------------------------------------

A FAT32 or FAT64 Mach-O file has an architecture table outside its embedded
Mach-O objects. Both plain ``arm64`` and ``arm64e`` use CPU type
``0x0100000c``; their **CPU subtypes** distinguish them. The pinned LLVM
reader now rejects an ARM64 slice whose FAT table subtype disagrees with the
embedded Mach-O header, after masking the capability/version byte. A malformed
arm64e-labeled entry must not expose plain arm64 symbols.

For symbols from a universal binary, explicitly select the **QEMU target
ABI** rather than relying on ``llvm-nm``'s host-architecture default::

  "$NATIVE_LLVM_DIR/bin/llvm-nm" --arch=arm64e --defined-only \
    --extern-only /path/to/target-universal-macho

Use ``--arch=arm64`` for the ordinary arm64 target, not for ARM64e. An
explicit missing architecture is an error; it must not silently fall back to
another slice. The pinned LLVM regression
``llvm/test/tools/llvm-nm/AArch64/macho-fat-arm64e-subtype.test``
covers exact per-slice output and deliberately mislabeled FAT32/FAT64 objects
without requiring the macOS SDK. This checks Mach-O metadata integrity, not
pointer-authentication runtime execution.

ARM64e Clang++ flags and authenticated virtual dispatch
----------------------------------------------------------

Do not accept an arm64e Mach-O header as proof that all C++ calls obey
the pointer-authentication ABI. Clang++ permits the explicit
``-fno-ptrauth-calls`` opt-out: a C++ virtual-call object still reports
ARM64, subtype ``0x80000002`` (arm64e ABI v0), but the virtual branch
becomes ordinary ``BR`` or ``BLR`` instead of authenticated
``BRAA`` or ``BLRAA``. That mismatch can break callers of signed
virtual-table function pointers even though ``llvm-objdump`` and
``llvm-lipo`` classify the object as arm64e.

In explicit WHP ``WHP_MACOS_ARCH=arm64e`` builds,
``whp_macos_audit_arm64e_codegen_flags`` rejects
``-fno-ptrauth-calls`` and the related C++ vtable and type-info vtable
opt-outs, as well as ``-fptrauth-function-pointer-type-discrimination``, in
``CC``, ``CXX``,
``OBJC``, ``CFLAGS``, ``CXXFLAGS``, ``OBJCFLAGS``,
``CPPFLAGS``, and ``LDFLAGS`` before managed flags are appended.
Even signed pointers become incompatible across translation units if
their authentication discriminators differ. Clang documents function-pointer
type discrimination as a separate ABI; the standard arm64e function-pointer
schema does not use it. The explicit negative option is therefore compatible
with this standard policy. Explicit arm64e selection requires both C and C++
compile/link probes, without executing the probe binaries.
The ordinary ``arm64`` lane is unaffected. Return-address signing
policy is separate from this C++ authenticated-indirect-call requirement;
do not infer that ``-fno-ptrauth-returns`` has the same effects.

Token checks and the ``__has_feature`` probe cannot see every override.
``-Xarch_arm64e -mcpu=generic`` survives the CPU-tuning strip (the
``-Xarch_`` operand is kept) and ``-Xclang -target-feature -Xclang -pauth``
names no ``ptrauth`` option; both leave the feature macros on, yet Clang
fails with "Cannot select AUTH_CALL" at the first indirect call. QEMU's
configure passes ``CPPFLAGS`` to the C, C++ and Objective-C arguments
alike, so ``whp_macos_verify_arm64e_language_abi`` also compiles an
indirect-call probe for each language with ``CPPFLAGS`` plus its own flags
and requires the signed pointers and authenticated calls that the plain
arm64e target emits. Return signing is not compared. Errors name
``CPPFLAGS`` whenever it is set.

The pre-build policy regression exercises the **production** guard,
including all eight input sources and both CPU families::

  python3 scripts/tests/test-arm64e-clangxx-flag-guard.py

The installed toolchain's object test compiles real ARM64e C++ virtual
calls both at ``-O0`` and ``-O2``, with and without the opt-out,
checks the Mach-O subtype, and disassembles the resulting signed or
unsigned branch. It also checks Clang++'s effective Darwin ``-arch``
selection against a conflicting initial ``-target`` and verifies the
selected architecture's Mach-O header and C++ virtual-call instructions.
The symbol filter is tested independently, so a typo in its regular
expression cannot silently invalidate the PAC regression. This prevents a false pass from a correct subtype
alone::

  python3 scripts/tests/test-arm64e-object-emission.py \
    --clang "$NATIVE_LLVM_DIR/bin/clang" \
    --clangxx "$NATIVE_LLVM_DIR/bin/clang++" \
    --objdump "$NATIVE_LLVM_DIR/bin/llvm-objdump"

The LLVM bootstrap itself continues using clean, pinned Release flags
(``-O2 -DNDEBUG``), no inherited CXXFLAGS, and the existing Apple
linker fallback. This is an ARM64e **code-generation flag** boundary,
not evidence of a flaw in LLVM's Mach-O writer or a claim that macOS
will execute an arbitrary third-party ARM64e executable. Compiler
driver configuration and response files also require scrutiny when
they are allowed from external inputs.

ARM64e LTO C++ symbol-name preservation
---------------------------------------

LLVM LTO resolves global symbols by their Mach-O linker-visible name,
but the same linker symbol can have two IR spellings. For example,
``@_Z6symboli`` and the verbatim ``@"\01__Z6symboli"`` both map to
``__Z6symboli``. With a reference processed before its prevailing
definition, overwriting the recorded IR name could hide the mismatch
and let ThinLTO internalize a still-needed hidden definition.

The pinned shared LTO engine now compares the old and incoming IR names
before replacing the prevailing IR spelling. A mismatch keeps the symbol
externally resolvable without changing ARM64e PAC metadata, object
subtypes, or the ban on cross-ABI bitcode inputs.

The LLVM lit fixture and QEMU macOS LLD workflow verify this symbol
through regular LTO, ThinLTO, reversed module order and lazy extraction
from an indexed bitcode archive. Every linked Mach-O retains ARM64e
userland ABI version 0. Run the pinned smoke test with::

  bash scripts/tests/test-lld-arm64e-lto-symbols.bash \
    "$NATIVE_LLVM_DIR/bin/ld64.lld" "$NATIVE_LLVM_DIR/bin/opt" \
    "$NATIVE_LLVM_DIR/bin/llvm-readobj" "$NATIVE_LLVM_DIR/bin/llvm-objdump" \
    "$NATIVE_LLVM_DIR/bin/llvm-ar" "$NATIVE_LLVM_DIR/bin/llvm-ranlib"

Weak and COMDAT conflicts, distributed ThinLTO and independent cache
invalidation still need separate coverage; this is a targeted symbol
identity fix, not proof that every ARM64e LTO feature is complete.

ARM64e LTO input ABI isolation
----------------------------

The pinned LLVM fork enforces the Darwin ARM64/ARM64e pointer-authentication
ABI boundary in both the modern ``llvm-lto2`` and legacy ``llvm-lto``
ThinLTO interfaces. It also distinguishes the metadata-only
``arm64e.x1`` subtype from ordinary ``arm64``: a boolean
``isArm64e()`` check alone cannot detect that mismatch. Tests reverse the
order of input modules to ensure neither frontend merges incompatible bitcode.

QEMU's existing ``scripts/tests/test-lld-arm64e-thinlto.bash`` runs both
frontends with the pinned LLVM tools and continues to verify native ARM64e
object subtypes, pointer-authenticated relocations, signed indirect calls and
ThinLTO cache reuse. The ``arm64e.x1`` tests reject incompatible metadata
before attempting code generation; they do not assert x1 execution support.

ARM64e Mach-O LLD authenticated import linking
----------------------------------------------

The pinned ``ld64.lld`` implements ARM64e authenticated-pointer
relocations and USERLAND24 chained fixups, but its ability to *link* is
distinct from Apple's willingness to execute a third-party arm64e image.
WHP therefore keeps Apple ld as the native arm64e default and admits
Mach-O LLD only with explicit ``WHP_ARM64E_USE_LLD=1`` and a real
link-only PAC capability test. Do not automatically promote LLD based on
its version or the existence of ``ld64.lld`` alone.

The shared ``scripts/whp-build/arm64e-lld-probe.bash`` previously
validated four authenticated **local rebases** and authenticated indirect
call generation. That does not test dyld's imported-symbol binding path.
The probe now builds an ARM64e producer dylib plus a consumer dylib
containing four local authenticated rebases and four authenticated
**imported binds**, covering IA, IB, DA and DB keys, 16-bit discriminator
values and address-diversity bits. It checks the imported symbol and the
USERLAND24 chained-pointer format, then runs the pinned LLVM fork's
existing ``lld/test/MachO/Inputs/arm64e-auth-metadata.py`` decoder
against the *linked Mach-O bytes*, including eight-byte chain-next
fields and bind/rebase markers. It also links a branch to the imported
function and disassembles ``__TEXT,__auth_stubs``: the branch must
pass through a ``BRAA x16, x17`` authentication stub rather than
an unsigned ARM64 ``BR``. A failing or missing decoder, or an
unauthenticated import stub, prevents LLD selection; Apple ld remains
available for the default host build.
No ABI version, code-signing policy or executable-runtime acceptance is
inferred from a successful link-only test.

The macOS CI workflow now includes a portable source/Bash-syntax guard::

  python3 scripts/tests/test-arm64e-lld-binding-policy.py

After building the pinned native compiler, that workflow also runs the
real ARM64e LLD probe as a **nonfatal capability diagnostic**. It does
not silently turn on ``WHP_ARM64E_USE_LLD``. Explicit LLD selection in
``macos-arch-policy.bash`` still requires the same strict test to pass.
A diagnostic failure cannot mark a working Apple-linked Clang toolchain
incomplete. The macOS CI marker check also distinguishes the current
macOS default ``clang;lld;lldb`` project list from a deliberately
LLDB-disabled ``clang;lld`` build.

Bash startup hooks and LLVM bootstrap dependency isolation
-----------------------------------------------------------

WHP's native LLVM producer runs through the POSIX
``scripts/bootstrap-native-clang.sh`` launcher into the managed Bash
implementation. Bash's ``--noprofile`` and ``--norc`` switches do **not**
block ``BASH_ENV`` for a noninteractive script. An inherited startup hook
can exit or change flags *before* the LLVM bootstrap has had an opportunity
to clear QEMU's CFLAGS/CXXFLAGS/CPPFLAGS/LDFLAGS. An exported
``SHELLOPTS``, ``BASHOPTS``, ``ENV``, or ``POSIXLY_CORRECT`` can
likewise change shell parsing/execution behavior. These are shell startup
controls, not intentional native LLVM build inputs.

The POSIX launcher now invokes Bash with a clean startup environment,
removing only those five controls while preserving selected
``SDKROOT``, ``MACOSX_DEPLOYMENT_TARGET``, build compilers, CMake/Ninja
paths and the explicit toolchain ABI configuration. Bash's cached executable
probe and ``MACHTYPE`` identity check apply the same cleanup so that a
healthy pinned Bash does not get misdiagnosed and rebuilt because an
unrelated user shell hook exited nonzero.

WHP's host-tools selection previously accepted any Bash reporting version
3.2 or newer. It now also executes the feature contract already used
inside ``scripts/ensure-bash.py``: indexed arrays, arithmetic, and
process substitution. A version-compatible Bash built without these
features must not be published as ``WHP_BUILD_BASH`` or exported as
``CONFIG_SHELL`` to the downstream CMake/Autoconf tools. Explicit
``WHP_BUILD_BASH`` still takes precedence when selected, but the
ordinary native LLVM launch protects itself from startup hooks.

The targeted regression exercises a **real** Bash startup failure,
the managed Bash cache/identity probes, the production host shell
qualification function, and the production POSIX native LLVM wrapper
with a fixture toolchain, without recompiling LLVM::

  python3 scripts/tests/test-native-llvm-bash-dependencies.py

One real macOS CI blocker was distinct from the compiled toolchain:
``test-native-llvm-install-validation.py`` created its fake required
tools as symlinks to ``/bin/true``. The macOS runner did not provide
that executable at the assumed location, so ``test -x`` failed on the
fake ``ld.lld`` and the test reported a missing tool **before LLVM
was even built**. The fixture now creates one executable shell stub
inside its own temporary prefix and uses relative symlinks to it,
checking their executability before entering the production
``usable()`` function. The real LLVM install still requires the
complete LLD and LLVM tool distribution; this corrects a false
negative in the hermetic fixture, not the production completeness
rules. The failure was visible in macOS Actions job 121014389238
(run 40141572202), at the installed-toolchain linker-validation step.

The next CI host-dependency issue involved Libtool's archive-tool
selection test. The resolver used ``Path(cc).resolve().parent``, which
canonicalized Clang's invoked path. On macOS, a temporary executable
created under ``/var/folders/...`` can resolve to
``/private/var/folders/...``; the chosen ``llvm-ar`` was therefore
in the correct installation but had a different *spelling* from the
path used to select the compiler. LLVM multicall/symlink tools should
not have their invoked paths rewritten unnecessarily. The resolver
now tries a Clang sibling beside the invoked path first, then the
canonical bin directory as a fallback for real symlinked compilers.
Unqualified Clang names resolve through PATH before the sibling
search. Explicit AR overrides and the separate GCC/non-LLVM fallback
policy remain authoritative. A regression covers both a symlinked
bin-directory alias and PATH-only Clang selection.

This is separate from missing-library diagnostics. The current lean LLVM
profile deliberately sets ``LLVM_ENABLE_ZLIB=OFF``,
``LLVM_ENABLE_ZSTD=OFF``, and ``LLVM_ENABLE_LIBEDIT=OFF``. It also
disables LLDB Python and LZMA; those optional libraries should not be
invented as causes of a native compiler failure. An explicit Windows
manifest-merger request can still force native libxml2 detection, and
required Git, CMake, Ninja, Clang and macOS SDK failures remain fatal.
The staged install, ABI checks and incremental CMake/Ninja graph are
unchanged. Passing this shell regression is **not** a completed
native macOS LLVM or ARM64e runtime validation.

Native LLVM installation versus linker capability
-------------------------------------------------

The managed native LLVM bootstrap first completes the ``distribution`` build
and then installs it under a temporary ``DESTDIR``. Only after Clang and
Clang++ compile host-ABI objects and the installed tools pass usability checks
does WHP replace the live toolchain. A failure never publishes that partial
installation; the existing LLVM CMake/Ninja tree remains available for an
incremental retry.

The old usability check mixed two different linker contracts: native macOS
runtime validation and the optional Mach-O LLD capability. On ``arm64``
(not ``arm64e``) it forced ``-fuse-ld=lld`` for both UBSan and Objective-C
Cocoa framework links. That could reject an otherwise working native Clang
and compiler-rt distribution when the fork's ``ld64.lld`` could not yet
handle a newer Apple SDK. The bootstrap already had an independent probe
before selecting Mach-O LLD for the LLVM build; the usability check must not
silently override that choice.

The required native macOS UBSan and Cocoa probes now use the installed Clang
driver's normal **Apple linker** selection. The UBSan probe resolves the
**installed Clang resource directory**, requires the matching Darwin UBSan
compiler-rt dylib and verifies its exact Mach-O architecture with the
installed ``llvm-lipo``. For an explicit ``arm64e`` bootstrap, an ``arm64``-only
runtime is a precise ABI failure, not a reason to silently change the
compiler target. QEMU's default ``WHP_MACOS_ARCH=auto`` policy likewise
keeps ``QEMU_UBSAN=1`` on ordinary ``arm64``, matching the native LLVM
bootstrap default. An explicit ``WHP_MACOS_ARCH=arm64e`` plus UBSan
requires the selected Clang's runtime to contain an ``arm64e`` Mach-O slice
before QEMU configuration, not a fallback to Apple Clang or arm64. The
linker probe now compiles an actual instrumented signed
overflow expression to exercise sanitizer handler references; it is still a
link-only check, not evidence that a third-party arm64e binary can execute.
They still require the correct
macOS SDK, architecture, deployment target, installed ``libLTO.dylib``,
compiler-rt runtime linking and libobjc/framework resolution. The ``ld64.lld``
executable must still exist; explicit LLD use retains the independent
capability checks. Windows cross-object/link validation, backend coverage,
and the opt-in ASan check are unchanged. This fixes the overly strict
*linker selection*, not the completeness rules for required artifacts.

Missing required executables, Windows COFF/MinGW probe failures, and UBSan
link failures now report which check failed rather than only the final
``staged WHP native LLVM toolchain is incomplete`` message. UBSan compiler
diagnostics are preserved in the failure output, while temporary probe files
are deleted. A genuine failed UBSan or Cocoa test is still fatal.

The focused regression extracts the real bootstrap usability function and
runs it against a deliberately constrained fake Clang that rejects
``-fuse-ld=lld``; it covers both ``arm64`` and ``arm64e``, missing
required tools, and a failed UBSan link::

  python3 scripts/tests/test-native-llvm-install-validation.py

This fixture cannot establish that a full real Apple SDK/LLD toolchain builds.
The normal native macOS CI path remains the integration verification gate.

Avoiding repeated LLVM CMake configuration
-------------------------------------------

Native LLVM retains its generated Ninja build tree between interrupted builds,
source updates and failed installation checks. If CMake was successfully
configured previously, the bootstrap now compares the current CMake executable
and version, compiler versions, configuration arguments and relevant discovery
environment against a marker stored alongside ``CMakeCache.txt`` and
``build.ninja``. When these match, it avoids an extra CMake configuration
pass. Ninja still regenerates its build graph automatically when tracked CMake
inputs change, including changes to LLVM's ``CMakeLists.txt`` files.

The marker is not the installed-compiler ABI marker: neither an incomplete
installation nor an interrupted build invalidates reusable object files. A
failed configure removes the reuse marker, and an explicit
``NATIVE_LLVM_FORCE_REBUILD=1`` retains the existing forced clean/reconfigure
behavior. When discovery inputs change outside the recorded policy, removing
``.whp-native-llvm-cmake-config`` from the LLVM build directory forces the
next incremental invocation to configure again without cleaning its objects.

The ``distribution`` build and staged ``install-distribution`` remain
separate on purpose. Compilation failures must not trigger installation, and
the staged toolchain still passes its ABI/runtime checks before publication.
Skipping redundant CMake configuration saves a potential setup pass, not the
underlying LLVM C++ compilation or linking work.

Compiler-rt iPhoneOS SDK detection in native macOS builds
---------------------------------------------------------

The WHP native LLVM bootstrap builds ``compiler-rt`` for **macOS**, with
``compiler-rt`` builtins and runtimes configured as separate CMake projects.
The macOS host compiler and sanitizer libraries do not require iPhoneOS,
iPhoneSimulator, watchOS, tvOS or xrOS SDKs. Lack of an iPhoneOS SDK is
therefore not itself a build defect.

Compiler-rt's ``cmake/base-config-ix.cmake`` previously called
``find_darwin_sdk_dir(HAS_IOS_SDK "iphoneos")`` and emitted
``iOS SDK not found! Building compiler-rt without iOS support.`` even
when ``COMPILER_RT_ENABLE_IOS=OFF`` had been explicitly requested.
The fork now skips that SDK discovery and warning when iOS is disabled.
Unspecified iOS support retains automatic SDK detection; an explicit
iOS-enabled cross-target build retains its previous probe behavior.

The native macOS bootstrap sends ``-DCOMPILER_RT_ENABLE_IOS=OFF`` through
**both** ``BUILTINS_CMAKE_ARGS`` and ``RUNTIMES_CMAKE_ARGS``. The
runtime-only flags still enable macOS sanitizers, libFuzzer and profiling.
The selected ``MacOSX.sdk``, ``CMAKE_OSX_ARCHITECTURES``, deployment
target and ARM64e policy are unchanged. The updated LLVM gitlink contains
the fork fix; existing CMake/Ninja graphs remain incremental.

Run the focused policy test from an initialized LLVM submodule::

  python3 toolchains/llvm-project/compiler-rt/cmake/tests/ios-sdk-option-isolation.py

It executes the production CMake option block with a mocked SDK locator
for six explicit/automatic iOS configurations, including when the iPhoneOS
SDK is missing. Native Apple Silicon runtime compilation and published
sanitizer tests still require a real macOS SDK and build environment.

LLVM CMake syntax versus SDK and dependency failures
---------------------------------------------------

The pinned LLVM fork's ``compiler-rt/cmake/base-config-ix.cmake`` used
an unquoted ``EXISTS`` operand for the Darwin SDK path. In CMake,
unquoted expansion can split a path containing a semicolon into multiple
list arguments. Instead of diagnosing SDK availability, configuration
then fails with ``Unknown arguments specified``. Quote the full
``OSX_SYSROOT`` value inside the ``if(NOT OSX_SYSROOT OR NOT EXISTS
"...")`` expression. This is CMake argument parsing, not an arm64e
or linker defect.

The pinned LLVM fork now contains a standalone syntax and SDK-path test::

  python3 toolchains/llvm-project/compiler-rt/cmake/tests/darwin-sysroot-condition.py

It extracts and executes the **real** compiler-rt SDK condition with
existing paths, paths with spaces and semicolons, a missing path, and an
empty path. A negative control using the unquoted form must fail. The
test also lexically parses LLVM's main CMake file, host configuration
file and two compiler-rt files without executing a full project or
requiring macOS. The compiler-rt Darwin CI workflow runs it on Ubuntu.
This parser test does not validate actual compiler/library discovery,
which is exercised separately by native macOS CMake/Ninja CI.

A failure of the fork's GitHub ``CMake on multiple platforms`` workflow
at ``Set up job`` does not prove CMake configuration failed: no CMake
command ran in that job. The native QEMU bootstrap's staged toolchain
remains subject to its real compiler-rt, SDK, linker and ABI checks.
Do not loosen those validation boundaries to accommodate a syntax
failure; correct the expression and preserve the incremental Ninja
build graph.

LLVM CPPFLAGS and cached global compiler flags
---------------------------------------------

The native LLVM bootstrap deliberately unsets inherited ``CPPFLAGS``,
``CFLAGS``, and ``CXXFLAGS``. CMake does not automatically consume
``CPPFLAGS`` as a compilation flag; setting it in the outer QEMU shell
therefore does not speed up the LLVM compiler build. The native Release
profile already passes ``-DNDEBUG`` explicitly in both C and C++ flags.

CMake does, however, retain global ``CMAKE_C_FLAGS`` and
``CMAKE_CXX_FLAGS`` from older configurations. The bootstrap clears
these cached fields explicitly and keeps all native LLVM C/C++ optimization
flags in its controlled Release profile. This prevents stale QEMU or host
preprocessor definitions and instrumentation switches from changing ABI
assumptions on later incremental compilations.

The earlier C/C++ cleanup invalidated the old schema-12 LLVM installation
marker. The current installation marker is schema 14; its explicit flag
identity determines whether an existing staged toolchain remains reusable.
An identity change does not by itself delete the persistent LLVM Ninja tree.
These are correctness and reproducibility repairs, not demonstrated
CPPFLAGS-based compilation speedups.

LLVM x86 SSE4.2 and non-x86 assembler isolation
-----------------------------------------------

The WHP LLVM host toolchain enables ``AArch64;X86;PowerPC`` backends
together. Backend selection is **not** a license to pass x86-only instruction
flags into the host compiler on Apple Silicon or PowerPC. QEMU's own
``-msse4.2`` Meson setting is scoped to an ``x86_64`` **host**
and does not govern LLVM's embedded compilation targets.

The native LLVM bootstrap already clears C/C++ flag caches and uses
``-O2 -DNDEBUG`` for Release. It now also unsets inherited ``ASMFLAGS``
and explicitly empties ``CMAKE_ASM_FLAGS`` and
``CMAKE_ASM_FLAGS_RELEASE`` on every CMake configure. This closes a
separate stale-assembly-cache path through which old ``-msse4.2``
flags could enter a non-x86 LLVM build graph. The new values are included
in the installed-toolchain marker and CMake configuration identity, so a
changed policy reconfigures the existing tree without a general reset.

Run the targeted check::

  python3 scripts/tests/test-native-llvm-isa-boundary.py

The test checks the QEMU host-only guard and LLVM bootstrap boundaries,
then (when CMake and Ninja are installed) reproduces a poisoned assembly
CMake cache and verifies that the generated Ninja commands lose
``-msse4.2`` after reset. It does not claim the previously installed
WHP LLVM compiler was actually contaminated. A native arm64e build and
compile-command audit remain required to confirm the live generated graph.

LLDB incomplete Clang expression ownership on macOS
--------------------------------------------------

``NATIVE_LLVM_ENABLE_LLDB=auto`` enables LLDB for the managed macOS native
LLVM host build. Apple's libc++ diagnoses a C++ ``std::unique_ptr<T>``
deletion when the owning constructor, destructor or ``reset()`` is
instantiated in a translation unit where ``T`` is only forward-declared.
An error mentioning ``sizeof(_Tp) >= 0`` and
``lldb_private::ClangExpressionDeclMap`` is this source-level
incomplete-type issue, **not** evidence that the macOS SDK or Apple ABI is
wrong. Do not disable the static assertion or alter SDK headers.

The pinned LLVM fork already moved the ``ClangUserExpressionHelper`` owner
lifetime out of the header. The second owner,
``ClangUtilityFunctionHelper``, also held a
``unique_ptr<ClangExpressionDeclMap>`` with an inline ``reset()`` and an
implicit destructor. Both lifetime operations, and the constructor, now
reside in ``ClangUtilityFunction.cpp`` after the complete declaration-map
include. The adjacent ``ClangFunctionCallerHelper`` similarly owns a
forward-declared ``ASTStructExtractor``; its constructor and destructor
are now defined in ``ClangFunctionCaller.cpp``, which includes that type.
These are ordinary out-of-line C++ definitions, with no new macOS-only
branches or layout changes.

A separate diagnostic, ``unknown type name 'ClangPersistentVariables'``,
came from ``ClangUserExpression.h`` storing a
``ClangPersistentVariables *m_clang_state`` pointer without declaring the
plugin-local class. The LLVM fork now forward-declares that type alongside
``ClangExpressionDeclMap`` and ``ClangExpressionParser`` in
``namespace lldb_private``. Only ``ClangUserExpression.cpp`` needs to
include the complete ``ClangPersistentVariables.h`` definition for casts
and member calls; adding the full header to the public expression header
would increase dependencies and obscure the actual include contract. This
repair does not change the member layout or the LLVM/macOS ABI.

Run the fork's quick source contract check after initializing the submodule::

  python3 toolchains/llvm-project/lldb/scripts/test-declmap-incomplete-lifetime.py

The native macOS bootstrap performs the actual Clang/LLDB compile when LLDB
is enabled; the upstream fork also has an opt-in native macOS LLDB smoke
workflow. A source-contract check is not proof that Apple's complete SDK
build passes. Preserve the incremental Ninja tree on failure and examine the
first compiler instantiation stack to distinguish a remaining incomplete
owner from a stale object, header or CMake configuration.

ARM64E_X1 Mach-O subtype and Apple SDK macro collision
-----------------------------------------------------

The Apple Mach-O SDK uses ``#define CPU_SUBTYPE_ARM64E_X1
((cpu_subtype_t) 12)`` while LLVM models the same subtype as the
``CPU_SUBTYPE_ARM64E_X1 = 12`` enum member in
``llvm/BinaryFormat/MachO.h``. Both denote **the same numeric subtype**;
the SDK's ``cpu_subtype_t`` cast is not a conflicting architecture code.
However, including ``mach/machine.h`` first can cause the preprocessor
to replace LLVM's enum member name with a cast expression, breaking C++
compilation.

Apple's Xcode 27 ``mach/machine.h`` adds related subtype-family
definitions, not merely ``ARM64E_X1``. They include
``CPU_SUBTYPE_ARM64_X1=3``, ``CPU_SUBTYPE_ARM64_MAX=20``, and the
function-like ``CPU_SUBTYPE_HAS_ARM64E(subtype)`` and
``CPU_SUBTYPE_HAS_ARM64X1(subtype)`` classification macros. The MAX
constant is the reserved upper bound, **not an executable CPU subtype**.
The two family tests differ: arm64e (2) belongs only to the PAC family,
plain arm64.x1 (3) only to the X1 family, and arm64e.x1 (12) belongs to
both. Mask the upper capability byte before classifying; this preserves
the existing arm64e ABI-v0 encoding ``0x80000002``.

The LLVM fork now models those metadata constants and exposes the two
SDK-equivalent helpers within ``llvm::MachO``. LLDB's
``lldb/Host/SafeMachO.h`` undefines all five colliding Apple macro
spellings before including LLVM's header, including the function-like
ones. This does **not** authorize arm64e.x1 code generation; LLVM still
rejects arm64e.x1 object emission until its PAuth_LR and unwind ABI
requirements are supported. The rule remains: include required Darwin
system headers **before** ``SafeMachO.h`` when a translation unit
needs both. Subsequent SDK includes that redefine these macros must
also be guarded.

The fast regression extracts the actual CPU subtype enum and helper
definitions from the pinned LLVM header and compiles them through the
real LLDB wrapper with simulated Xcode 27 macros. It first verifies that
direct inclusion with the colliding macros fails, then checks that the
wrapper compiles and correctly classifies both subtype families::

  python3 toolchains/llvm-project/lldb/scripts/test-safemacho-arm64e-x1.py

The opt-in LLVM fork macOS host smoke compiles the **real** Apple SDK
``mach/machine.h`` against the **real** LLVM Mach-O header and checks
the SDK and LLVM helper semantics. Missing SDK macros are injected only
for this compile test on older SDKs. LLVM's
``llvm/unittests/BinaryFormat/MachOTest.cpp`` also covers family
classification, PAC capability-bit masking, and the unchanged ABI-v0
subtype. None of these tests establishes runtime execution of an x1
binary or changes WHP's selected macOS host ABI.

Clang ARM64e ``__PTRAUTH__`` predefinition
---------------------------------------------

Clang's documented arm64e feature contract uses ``__arm64e__``,
``__PTRAUTH__``, and ``__has_feature(ptrauth_calls)``.
``__PTRAUTH__`` indicates support for pointer-authentication intrinsics
and qualifiers; ``ptrauth_calls`` indicates that indirect control-flow
transfers are authenticated. Historically the pinned upstream Apple
AArch64 macro path defined ``__arm64e__`` and the legacy
``__PTRAUTH_INTRINSICS__`` spelling but did not emit ``__PTRAUTH__``
itself. WHP's native LLVM ABI admission requires the documented name,
so this could reject a usable ARM64e compiler before even reaching the
Mach-O linker.

The fork now emits ``__PTRAUTH__=1`` **only** under the existing
``Triple.isArm64e()`` branch, adjacent to the legacy macro. It does not
enable PAC on plain ``arm64`` or force the unsupported
``arm64e.x1`` code-generation lane. Its Clang preprocessor test compiles
the same feature assertions in C and C++ for both ``arm64e`` and
``arm64``; the QEMU macOS workflow also checks predefines emitted by
the **installed pinned Clang and Clang++**, not just the build source.
This is macro/ABI admission alignment, not proof that a final binary
is executable or that a linker produces correct authenticated fixups.

Clang++ flag validation on Apple Silicon
----------------------------------------

Native LLVM bootstrap C++ flags are intentionally separate from QEMU's
host-object ``CXXFLAGS``. The LLVM Release profile uses ``-O2 -DNDEBUG``
for both C and C++; it does not add CPU-native tuning by default. This keeps
the installed compiler reproducible across machines with the same host
architecture without assuming they use the same CPU microarchitecture.
The bootstrap still tests the requested Mach-O ``-arch``, ``-isysroot``,
and ``-mmacosx-version-min`` together for C and C++ when admitting an
Apple ``arm64e`` build.

``NATIVE_LLVM_CXX_STANDARD=26`` accepts the compiler's ``-std=c++26``
or historical ``-std=c++2c`` spelling only when the ``__cplusplus``
macro reports the corresponding language mode. It does not imply complete
implementation of all C++26 library or language features. CMake is still
configured with ``CMAKE_CXX_STANDARD=26`` and
``CMAKE_CXX_STANDARD_REQUIRED=ON``.

QEMU's ``QEMU_HOST_CPU_TUNING=native`` mode deliberately uses
``-mtune=<detected CPU>`` on AArch64 rather than ``-mcpu=native``.
Its C, C++, and Objective-C probes now consume the managed Mach-O target
arguments, rejecting malformed architecture/SDK tuples. For arm64e, a
custom ``-mcpu=`` replaces the CPU that ``-arch arm64e`` implies; a CPU
without pointer authentication still compiles an empty program, then stops
signing returns and crashes Clang at the first authenticated indirect call.
The tuning is therefore also compiled into a probe with an indirect call
and must keep every kind of signing, authenticated call and authenticated
return that the untuned arm64e compile emits. Optional Mach-O
LLD input-prefetch workers are deliberately omitted from global configure
linker flags; the normal Ninja/LLVM job budgets remain in effect. These
are build-policy checks, not instructions to add ARMv9.2-A or
ARM64e-specific ISA extensions globally.

Run the isolated regression checks using::

  python3 scripts/tests/test-native-llvm-cxx-flag-probes.py
  python3 scripts/tests/test-host-cpu-tuning.py
  bash scripts/tests/test-host-cpu-tuning.bash
  python3 scripts/tests/test-macos-lld-clangxx-flags.py

Apple dyld: ARM64e rebases, binds and runpaths
------------------------------------------------

Apple's open-source dyld separates rebases within an image from binds to
symbols in other Mach-O images. Authenticated ARM64e chained pointers
add PAC key, diversity and address-diversity metadata. The WHP Mach-O LLD
probe checks the four PAC keys in authenticated **rebases**, while the
existing LLD fixture validates chained authenticated binds. Neither
metadata check by itself proves that dyld accepts and executes a linked
process on the selected macOS release.

On macOS, run the native load/link test::

  bash scripts/tests/test-darwin-dyld-arm64e.bash arm64 apple
  bash scripts/tests/test-darwin-dyld-arm64e.bash arm64e apple

After explicitly building a compatible Mach-O LLD, its own runtime lane is::

  WHP_DYLD_LLD_DIR=/absolute/path/to/llvm/bin \
    bash scripts/tests/test-darwin-dyld-arm64e.bash arm64e lld

The test builds a separate dynamic library with a global function pointer,
links its client through ``@rpath``, then builds a QEMU-style late-loaded
module with a *different* private dylib dependency, reachable only through
the module's ``@loader_path/../plugin-private/lib`` runpath. Reusing
the executable's already loaded dylib would give a false positive. It
verifies ``LC_RPATH``,
``LC_LOAD_DYLIB`` (via ``otool -L``) and ``LC_ID_DYLIB``, then relocates
the executable and both libraries to a path containing spaces. With
``DYLD_LIBRARY_PATH`` and ``DYLD_FALLBACK_LIBRARY_PATH`` unset,
dyld must still resolve the direct call, imported pointer, both
``dlopen`` calls, ``dlsym`` and their indirect calls. A non-zero result
is an unresolved runtime failure, not a reason to silently accept the
earlier static LLD probe.

The final QEMU macOS build adapter no longer reintroduces the private SDL3
directory through ``DYLD_FALLBACK_LIBRARY_PATH`` after sanitation. QEMU
and its modules already receive ``@loader_path/deps/sdl3/lib`` and
``@loader_path/../deps/sdl3/lib`` runpaths, and the SDL3 dylib uses an
``@rpath`` install name. Keep the bootstrap-only host-library environment
separate; a binary that works only with a DYLD_* override is not a verified
relocatable QEMU binary.

References: Apple dyld ``include/mach-o/fixup-chains.h`` and
``dyld/Loader.cpp``, and Apple's *Run-Path Dependent Libraries* and
*Embedding nonstandard code structures in a bundle* documentation.

Apple ld64 flag compatibility: chained fixups
---------------------------------------------

Apple's public ``ld64`` source distinguishes ``-fixup_chains`` (force on)
from ``-no_fixup_chains`` (force off), with force-on taking precedence if
both appear, regardless of argument order. Apple's
``ld::supportsChainedFixups`` target-version table sets the default macOS
boundary at **12.0**. The pinned WHP ``ld64.lld`` used to assume macOS
13.0 and interpret conflicting options using the last flag. Both
differences have been corrected in the LLVM fork.

This change affects ordinary ARM64's default dynamic-linker load commands.
It does **not** relax the ARM64e requirement for PAC-compatible chained
fixups: ``-no_fixup_chains`` alone remains an error on ARM64e; an explicit
``-fixup_chains`` overrides the negative flag even when it appeared first.
A macOS 11 ARM64 build defaults to classic ``LC_DYLD_INFO_ONLY``; an
ordinary macOS 12 ARM64 dylib defaults to ``LC_DYLD_CHAINED_FIXUPS``.

On a macOS host with the lean LLD test toolchain, compare Apple ``ld``
with the pinned ``ld64.lld`` using the exact same ARM64 object file::

  bash scripts/tests/test-macos-ld64-fixup-flags.bash \
    /path/to/llvm/bin/ld64.lld /path/to/llvm/bin/llvm-objdump

The comparison exercises macOS 11/12 default behavior, both explicit
flags, and both conflicting-flag orders; it is wired into the existing
``lld-arm64e-auth.yml`` CI lane, which builds LLD once. The upstream
LLD Lit tests separately guard ARM64e mandatory PAC fixups.

Not all Apple ld flags are equivalent to LLD merely because an option
exists in ``Options.td``. For example, Apple documents
``-fixup_chains_section_vm`` for static/preload outputs; treating it as
an alias for dynamic dylib chained fixups would be incorrect. Keep that
special format outside this change until a verified writer and tests exist.
Likewise, do not claim ``-mac_public_arm64e`` compatibility based solely
on compiler-rt probing the flag. The test validates linker metadata,
not a fully successful dyld load or code-signing contract.

Sources: Apple ``ld64/src/ld/Options.cpp``,
``ld64/src/ld/ld.hpp``, and Apple's ``ld(1)`` option reference.

ARM64e LLD development lane
---------------------------

The pinned LLVM Mach-O LLD implements authenticated ARM64e relocations and
chained fixups. The ordinary QEMU ARM64e build still uses Apple ``ld``
until the full C/C++/Objective-C/TCG runtime path is verified. To select
LLD *explicitly* for a non-ASan ARM64e experiment::

  WHP_MACOS_ARCH=arm64e WHP_ARM64E_USE_LLD=1 \
    BOOTSTRAP_NATIVE_LLVM=1 ./build.sh qemu-system-ppc

``QEMU_HOST_LINKER=lld``, also available in menuconfig, selects the same lane.

This is a developer option, **not** an unconditional ARM64e default. It validates
``-arch arm64e`` with Clang, the actual Clang and Clang++ linker selection,
and an authenticated ``ARM64_RELOC_AUTHENTICATED_POINTER`` link through the
installed ``ld64.lld``, checking its chained-fixup pointer format using
``llvm-objdump``. A trivial ``main()`` link is not sufficient. The
native LLVM bootstrap can also reuse a previously installed ARM64e-capable
LLD when this option is enabled; otherwise it preserves Apple ``ld``.

An explicit ARM64e LLD request requires the managed native LLVM compiler
and cannot be combined with ``QEMU_ASAN=1`` or ``QEMU_ASAN=y``.
A failed capability probe must stop the requested QEMU host link rather
than silently substituting Apple ``ld``. The shared probe only links an
ARM64e dylib; it does not prove runtime compatibility or TCG correctness.
The separate macOS CI workflow ``lld-arm64e-auth.yml`` runs a focused
native link check before this lane can be promoted.

Profile-guided optimization (PGO)
---------------------------------

``QEMU_HOST_PGO=off|on`` is an opt-in host-only setting exposed
through menuconfig and both WHP build adapters. Its default is ``off``;
the adapters pass Meson's ``-Db_pgo=<mode>`` to the QEMU build. It does
not instrument OpenBIOS, SeaBIOS, LLVM's native bootstrap, or other
out-of-tree toolchain preparation. Use a stable compiler, architecture,
optimization level and LTO configuration across both PGO passes.

For LLVM/Clang, ``QEMU_HOST_PGO=on`` automatically selects ``generate``
when there is neither a nonempty ``default.profdata`` nor any nonempty
``pgo-raw/*.profraw``. The public ``build.sh`` automatically starts a
``QEMU_HOST_PGO=generate`` build of the same requested targets, without
running the normal test suites or installation during the intermediate pass.
The direct portable Python core performs the same generate pass in process,
without repeating its build-environment preparation. Both preserve the
existing build tree and any prior profile files.

**Generation is not training.** The instrumented QEMU must execute
representative guest workloads before ``use`` is meaningful. To make all
three stages automatic, set ``QEMU_PGO_TRAIN_SCRIPT`` in menuconfig (Host
features) or override it in the environment with an **executable script**
that boots/exercises the generated QEMU binary. The default ``manual`` keeps
the manual training workflow. Relative script paths resolve from the source
checkout; invalid paths are rejected before the instrumented build. The
saved PGO policy stays ``on`` while the generate pass temporarily overrides it.
Legacy saved ``generate`` and ``use`` settings migrate to ``on`` in memory;
explicit environment stage overrides remain available for diagnostics.
The script receives the requested
targets as arguments and the following environment variables:

- ``WHP_PGO_BUILD_DIR``: the validated build directory holding the
  instrumented emulators.
- ``LLVM_PROFILE_FILE``: ``$BUILD_DIR/pgo-raw/%m-%p.profraw``, using
  LLVM module/process substitutions to keep raw profile files distinct.

If a training script is configured, ``use`` generates, trains, verifies
that nonempty profiles exist, merges them with the selected compiler's
``llvm-profdata``, and runs the final ``b_pgo=use`` build. If no script
is configured, the first PGO-enabled invocation builds the instrumented
emulator but **stops with clear instructions** rather than pretending a
version check or an untrained boot is representative. Run that emulator on
the normal guest workloads with ``LLVM_PROFILE_FILE`` set, exit cleanly
to flush the raw data, then repeat the build with ``QEMU_HOST_PGO=on``. The next
invocation will skip generation and use the collected profiles.

On either path, existing indexed profiles are reused. Newer nonempty raw
profiles are merged automatically into ``default.profdata``. A failed
merge preserves an older indexed profile and stops the build. Clang, host
ABI, LTO and source revision compatibility still matter; an incompatible
profile is not repaired by manufacturing artificial training traffic.
Meson itself does not merge Clang's raw profiles; see
``scripts/whp-build/pgo-profile.py`` for the validated merge.


Use an identical ``off`` baseline for benchmarks (same host ABI, compiler,
LTO, optimization level, guest image, QEMU options and test machine), and
compare repeated **guest execution** times, not instrumented training times.
Keep raw profiles and merged profile data in the owned build directory;
do not commit generated profile files to the source tree. Clang's indexed
profile format is distinct from GCC's ``.gcda``/profile-use workflow;
the steps above are for LLVM/Clang. PGO is experimental until native macOS
link/runtime and representative TCG speedup tests succeed.

Native linker seed family and plugin diagnostics
-----------------------------------------------

The bootstrap ``seeds/ld.sh`` chooses a **build-machine linker**, not the
QEMU target/final executable linker. It verifies a real native relocatable
object via ``-r``; on macOS it keeps the selected Apple ``ld`` from the
same Xcode/CLT installation rather than automatically switching to LLD.
An explicit ``WHP_LD_SEED`` takes precedence over ``LD_FOR_BUILD``;
conflicting nonempty selections produce a warning on stderr.

Use ``/bin/sh seeds/ld.sh --check`` to see the selected executable and
its reported implementation: ``gnu-bfd``, ``gnu-gold``, ``llvm-elf``,
``llvm-macho``, ``apple-macho`` or ``unknown``. The linker executable
name alone does not imply GNU compatibility. For LLD the executable's
``ld.lld`` versus ``ld64.lld`` invocation name selects ELF versus
Mach-O behavior; preserving that final name is important when LLD is
installed as a symlink. The unchanged ``--print-ld`` prints only the
executable path for build scripts. The family classification is diagnostic:
only actual native-object linking admits the seed.

Older ELF ``ld.lld`` versions explicitly advertise that GNU ``-plugin``
is ignored. The adapter now rejects a plugin request **only when the
selected LLVM ELF linker's own help reports that behavior**. It does not
reject GNU BFD/gold or newer LLD implementations that advertise plugin
support. No static archive, native link probe, or version banner alone
establishes GCC GIMPLE versus LLVM bitcode LTO compatibility. The build's
Clang driver, SDK, archive tools and target-specific final-link checks
remain independent.

LLD-specific LDFLAGS
--------------------

The macOS wrapper keeps Apple ``ld`` and LLVM ``ld64.lld`` flag policies
separate. ``-Wl,-dead_strip`` is supported by both. The Apple-style
``-Wl,-O2`` is not automatically added when the managed Mach-O LLD linker
is active: LLD's ``-O`` option is documented as an output-size option,
not the same Apple linker optimization contract.

``-Wl,--read-workers=N`` is an optional Mach-O LLD input-prefetch
extension, not a portable CMake or Meson linker option. The native LLVM
bootstrap no longer puts it in any ``CMAKE_*_LINKER_FLAGS`` setting, and
the macOS QEMU wrapper does not append it to exported ``LDFLAGS``.
An inherited worker flag is rejected before QEMU configuration starts.
For compatibility, a nonzero ``NATIVE_LLVM_READ_WORKERS`` setting
produces a warning and is ignored; ``0`` remains a no-op. Use
``LLVM_PARALLEL_LINK_JOBS``, Ninja ``-j``, and the established build
job budget to limit parallel work, without changing individual linker
command syntax.

The WHP LLVM fork's Mach-O ``ld64.lld`` now recognizes the compatibility
spellings ``-threads`` (retain the default parallel linking policy) and
``-threads=N`` (alias for ``--threads=N``). The LLVM option parser uses
the existing positive-integer validation and ThinLTO default for the numeric
alias; this is not a second threading implementation.

The WHP Clang Darwin driver forwards ``-flto-jobs=N`` to Mach-O LLD as
``--threads=N``, rather than incorrectly passing ``-threads=N`` through
the linker's ``-mllvm`` backend option. It also recognizes raw
``-threads``, ``--threads``, and their ``=N`` variants for LLD links.
Apple ``ld`` retains its existing LTO backend forwarding.

The macOS QEMU wrapper accepts both raw and ``-Wl,`` spellings, normalizing
raw forms to ``-Wl,--threads[=N]`` before probing the selected native LLD.
Older linker builds and Apple ``ld`` are rejected by a link probe;
malformed ``-Wl,-threads,N`` and ``-Xlinker -threads`` are not accepted.
Use the build's established job budget rather than assuming that bare
``-threads`` limits concurrency. The option is distinct from input prefetch
``--read-workers=N`` and from Meson's ``b_lto_threads`` setting.

The native LLVM bootstrap independently probes whether the previously
installed ``ld64.lld`` can produce and run a native executable without
warnings. It selects LLD based on that probe, not on optional input-prefetch
flags. Its CMake cache guard rejects stale linker flags from a prior
configuration so an earlier ``--read-workers=2`` setting cannot survive
an incremental rebuild. These rules protect both the QEMU host link and
the LLVM bootstrap; they do not imply that all linker arguments are
interchangeable between ELF ``ld.lld`` and Mach-O ``ld64.lld``.

Cocoa multi-monitor and multi-head windows
------------------------------------

The native Cocoa backend now opens a separate ``NSWindow`` for each
additional graphical QEMU console present at display initialization.
Each head has its own ``DisplayChangeListener``, keyboard state, Cocoa view,
Metal rendering state (when available), and windowed/fullscreen lifecycle.
The original window remains the primary display; text consoles remain in
the existing View menu. Closing an extra window hides that guest head
without stopping the VM, and the Window menu can reopen it.

Physical macOS monitors and guest graphics heads are separate concepts.
``NSScreen screens`` provides host display placement, not extra guest
graphics hardware. When two or more physical monitors are connected, the
additional graphical windows start on other host displays. Additional
guest heads still require hardware exposing multiple QEMU consoles (for
example a suitable multi-output guest graphics device). With one physical
monitor, multiple guest windows share the host desktop.

Monitor movements and resize callbacks update the active head's host
screen geometry and refresh metadata. A disappearing ``NSScreen`` does not
make the UI dereference a null screen. Guest-head creation after the Cocoa
backend has initialized, automatic guest-desktop positioning, and the
behavior of multiple simultaneous fullscreen Spaces require separate
native macOS runtime validation. This is *not* a claim that a single-head
virtual graphics card becomes a multi-head card.

Dynamic QEMU modules
--------------------

``QEMU_HOST_MODULES`` controls QEMU's existing loadable-module layer. Its
default is ``auto``; on macOS WHP resolves that to ``--enable-modules`` so
optional backends and devices that QEMU already marks as module-safe are emitted
as Mach-O ``.dylib`` modules and loaded through GLib/GModule and dyld instead of
being folded into every emulator executable. Explicit ``QEMU_HOST_MODULES=0``
keeps the monolithic behavior, while ``1`` requests modules on any QEMU host
where they are supported.

This policy does not turn QEMU's internal staging archives into public shared
libraries. Core implementation layers such as QOM, TCG, the target library, and
the current Cocoa/AppleGFX Metal path remain linked into the emulator. Existing
module boundaries include host audio backends such as CoreAudio, optional UI and
block backends, USB host/redirect support, and several display devices.

Named emulator builds also request Meson's ``modules`` alias when that target
exists. This is necessary because a targeted ``qemu-system-*`` Ninja build does
not otherwise traverse unrelated build-by-default module targets. The normal
build-tree ``qemu-bundle`` supplies the same relocated module layout used before
installation.

Useful overrides
----------------

``MACOS_ALLOW_ROSETTA``
  Permit an x86_64 process translated on Apple Silicon.

``MACOS_ALLOW_MIXED_HOMEBREW``
  Permit a nonstandard Homebrew layout.

``MACOS_ALLOW_INHERITED_SEARCH_PATHS``
  Preserve externally supplied compiler/library search paths intentionally.

``MACOS_AUTO_CLEAN``
  Control whether a changed macOS build identity recreates the owned QEMU
  build tree automatically.

``MACOS_VERIFY_TOOLCHAIN``
  Enable compiler and Mach-O identity probes. It defaults to ``1``.

``MACOS_ALLOW_NONCLANG``
  Permit an explicitly selected non-Clang QEMU C/C++ compiler pair after the
  same architecture and link checks.

``MACOS_ALLOW_COMPILER_CONFIG``
  Permit an automatically loaded Clang configuration file when intentional.

``QEMU_HOST_LTO``
  Enable or disable QEMU host LTO without leaking the policy into firmware.

``QEMU_HOST_LTO_MODE``
  Select ``auto``, ``thin``, or ``full`` through menuconfig. Defaults to
  the original host policy; explicit modes require LTO to be enabled.

``QEMU_HOST_MODULES``
  Select dynamic QEMU modules. ``auto`` enables them on macOS, ``1`` forces
  them on supported hosts, and ``0`` keeps module-capable code built in.

``CC``, ``CXX``, ``OBJC``
  QEMU host compiler roles.

``CC_FOR_BUILD``, ``CXX_FOR_BUILD``, ``STRIP_FOR_BUILD``
  Build-machine tool roles used by helper and firmware stages.

``SDKROOT``, ``DEVELOPER_DIR``, ``MACOSX_DEPLOYMENT_TARGET``
  Apple SDK and deployment policy.

Diagnostics
-----------

Compiler identity is recorded in ``.whp-macos-toolchain`` and LTO capability in
``.whp-macos-lto``. Both signatures participate in the main WHP configuration
stamp. When a macOS build fails, classify the first divergence as SDK,
architecture, compiler, dependency search, linker/LTO, QEMU configuration, or
firmware/toolchain before changing unrelated build variables.
