.. _whp-dependency-ledger:

WHP dependency ledger
=====================

Purpose
-------

This ledger records dependencies that influence the WHP QEMU build.  It exists
to keep the bootstrap graph, QEMU's Meson/Ninja graph, firmware graph, and
editable source forks from being flattened into one ambiguous list.

A dependency belongs here when it is one of the following:

* a top-level git submodule pinned by QEMU;
* a host tool needed before QEMU can configure;
* a library or generator consumed by QEMU's configure/Meson/Ninja graph;
* a dependency required by one of the pinned submodules; or
* a conditional edge whose activation can change build order.

Independent source projects and licensing
-----------------------------------------

Purpose and licensing boundary
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Git submodules are a dependency acquisition and revision-pinning
mechanism. The parent records the source repository and exact commit
for each project. These references are intended to make obtaining the
sources needed for a build straightforward, not to merge every
dependency into QEMU's implementation or place them under one license.
Projects with different licenses may be registered as dependencies
when their intended acquisition and use are permitted by their terms.
A license difference alone is not grounds to reject a genuinely
independent build tool or source reference.

GPLv2 sections 0 and 2 distinguish running a program and aggregating
independent works from distributing a work based on the GPL program.
See https://www.gnu.org/licenses/old-licenses/gpl-2.0.html and the
FSF's guidance at
https://www.gnu.org/licenses/old-licenses/gpl-2.0-faq.html.
Whether a particular integration constitutes a combined work depends
on its substance, not on Git paths, repository boundaries or who
performs the download.

Automatic dependency acquisition
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

For dependencies whose intended role and license conditions have been
reviewed, automatic Git downloads are the normal convenience when
the selected build stage requires missing sources and its download
policy permits network access. Do not impose a separate manual clone
requirement solely because a dependency uses a different license.

Keep each checkout separate and use the recorded gitlink by default.
Remote branch refreshes remain explicit development operations.
Do not fetch unused optional projects merely because they are listed
in ``.gitmodules``. Reuse suitable existing sources and caches. Respect
the owning stage's download restrictions and preserve local changes.
If a required source cannot be obtained, identify the dependency,
repository, revision and applicable download setting in the error.
The existing configure download option and source-update controls
have different scopes; neither is described as a global offline
switch. See :doc:`whp-build-orchestration` for their behavior.

Automatic downloading does not override access restrictions or
license-specific conditions. Where separate affirmative acceptance
or authorization is required, obtain it before the affected action;
do not treat a build invocation as acceptance of unrelated terms.
Ordinary permitted source fetching need not introduce additional
manual license confirmation steps.

Review by actual dependency role
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Classify each dependency by what the build actually does with it:

* Independent build-machine tools and generators: fetch, build and
  execute under their respective terms. A different tool license
  does not automatically determine the license of the resulting
  QEMU executable. Review generated output that incorporates
  copyrighted material from the tool.
* Source references and test fixtures: fetch when selected; do not
  copy their implementation into QEMU or include them in runtime
  packages by default.
* Linked host libraries and incorporated code: review the actual
  linkage, file-specific licenses, relevant exceptions and combined
  artifact before enabling distribution. Separate repositories or
  dynamic linking alone do not resolve incompatibility.
* Guest firmware and explicitly bundled runtime programs: assess
  their actual relationship to QEMU and applicable distribution
  obligations. Independent programs may be distributed together
  when their respective terms permit it.

For new dependencies, record the source URL, pinned revision,
applicable license information, intended role, acquisition conditions
and any planned linking or distribution. Retain copyright notices,
license texts and source histories in their own repositories. For
distributions, provide required notices, corresponding source or
source offers as applicable; a reference URL alone is not necessarily
sufficient. Do not publish an artifact with unresolved applicable
license incompatibility. Obtain qualified license advice if necessary.

This policy supports automatic dependency acquisition without
relicensing any project, amending QEMU's license or declaring all
possible combinations legally permissible.

Apple Libc source reference (optional)
-------------------------------------

The independently maintained Apple Libc fork is recorded at
``toolchains/apple-libc``, initially pinned to
``71bbe350ab79eef58113991d817ccc6165061a64`` (Libc-1752.100.10).
The current pin includes the independently tested radix-64 arithmetic
correction at ``32e683b7c3f88fb8982c1a052be8e1c79d91b1d0``.
It is a source reference for Darwin ABI, headers and libc implementation
research, not an admitted host runtime or a QEMU guest dependency.
Normal builds do not initialize this optional source tree. Fetch the
recorded revision explicitly when needed::

  git submodule update --init --checkout -- toolchains/apple-libc
  git -C toolchains/apple-libc rev-parse HEAD

Use the parent gitlink rather than an arbitrary branch tip. The existing
submodule reconciliation policy applies to initialized checkouts; preserve
local changes and attached development branches.

The fork contains ``APPLE_LICENSE`` (APSL 2.0); individual files may carry
other notices. Keep its source, modifications, copyright notices and
licensing in the separate repository. Submodule separation is source
organization, not an exemption from either license. The Free Software
Foundation considers APSL 2.0 incompatible with the GPL; see
https://www.gnu.org/philosophy/apsl.html. This is a compatibility concern
requiring review, not a determination that all uses of the fork are
prohibited. Fetching this source for its approved reference and test
role is distinct from incorporation or redistribution. Do not copy the
covered code into QEMU, include it in QEMU distribution artifacts, or
link an independently built replacement into QEMU without an explicit
license and compatibility review. Preserve any applicable source
availability and notice obligations when externally deploying covered code.

This registration does not change SDKROOT, compiler include or link flags,
bootstrap ordering, installation, dyld configuration, or system libraries.
Darwin Libc is only one component of LibSystem; other runtime components,
kernel interfaces, SDK headers and ARM64e ABI requirements remain.
A future experimental build needs a private prefix and independent
compile/link/runtime verification before it can be admitted as a provider.

Experimental libsamplerate playback
-----------------------------------

``samplerate`` is a conditional host library, not a managed source fork
or a firmware dependency. The Meson ``libsamplerate`` feature is disabled
by default; ``--enable-libsamplerate`` requires version 0.2.2 or newer
and a successful streaming API link check with the selected host compiler.
An explicitly requested library must not silently disappear at configure
time. The library is linked only into the system audio source set and its
optional unit test.

The experimental path converts ordinary mixed playback voices with
unequal guest and host sample rates using ``SRC_SINC_FASTEST``. Equal-rate
playback, capture, capture-monitor resampling, mixing-engine=off and
record/replay retain the existing mixer. Each voice owns its converter;
guest DMA accounting uses actual consumed frames, and the host ring
advances only by actual generated frames. On voice deactivation, the
converter drains before another active stream uses it. An abrupt voice
close or format reinitialization can discard pending filter history, just
as it can discard the old mixer's pending samples. Runtime converter
errors report a warning and fall back to linear interpolation, with a
possible discontinuity; the same input is never counted twice.

This first opt-in implementation affects all ordinary mixed playback
voices in the experimental build. It does not add a guest device setting
or change the SB16 DSP, DMA, IRQ, firmware, or disk configuration. Full
SB16 playback, guest IRQ timing, small-buffer behavior, stop/resume,
ARM64e linkage, and CoreAudio latency must be verified before promoting
it to the default. Use a separate build directory for the comparison.

macOS external prefix policy
----------------------------

An installed Homebrew manager's reported ``--prefix`` is not required
to match the conventional ``/opt/homebrew`` (arm64) or
``/usr/local`` (x86_64) spelling. A custom absolute prefix, including
one containing spaces, is allowed without setting
``MACOS_ALLOW_MIXED_HOMEBREW=1``. Only the *opposite architecture's
conventional prefix* requires that explicit compatibility override.
The build still validates the selected manager, native toolchain, SDK,
architecture and actual library capabilities at their owning boundaries;
a directory path is not evidence of ABI compatibility.

The macOS hygiene stage now preserves explicit ``HOMEBREW_PREFIX``,
``WHP_BREW_SEED`` and ``WHP_HOMEBREW_BREW`` selections instead of
replacing them with an available default Homebrew, and does not
automatically introduce Homebrew under the MacPorts/system provider.
An incompatible explicit prefix must reach provider validation and fail,
not be silently substituted. This relaxes external provider placement,
**not** the managed QEMU library ownership checks or Apple SDK isolation.
``scripts/tests/test-macos-homebrew-prefix-policy.bash`` covers this
boundary without installing packages or rebuilding toolchains.

Read-only Homebrew build-tool inventory
--------------------------------------

``/bin/sh seeds/brew.sh --audit-tools`` reports the selected Homebrew
manager and the availability of relevant build-tool formulae without
installation, linking, upgrading, downloading, or changing a QEMU build.
Each row separates an installed executable (``installed:/path``),
a missing formula (``missing``), an installed formula lacking the
expected binary (``incomplete``), and a nonselected/unavailable
Homebrew provider (``unavailable``).

It also reports native ``PATH`` candidates as ``unverified:/path``
or ``absent``. Native presence is **not** proof of GNU capabilities;
the existing M4, Bison, Texinfo, sed, and install seed adapters continue
to check functional requirements for their respective consumers. This
opt-in inventory covers GNU M4, Bison, GNU Texinfo, GNU sed, GNU install,
pkg-config, Autoconf, Automake, Gawk, CMake and Ninja. A missing item
does **not** automatically imply that the corresponding optional
feature must be built, and no Homebrew installation is attempted.
Selected MacPorts/system providers are not silently replaced. Invalid
explicit Homebrew locks fail rather than being mistaken for an absent
formula. ``scripts/tests/test-brew-seed.py`` exercises missing,
incomplete, available, and provider-specific results in the Ubuntu and
macOS Autoconf CI matrix.

Build-time seeds versus installed toolchain components
--------------------------------------------------

Use ``seeds/makeinfo.sh`` to resolve an existing **GNU Texinfo** executable
for host-side source generation. The POSIX seed accepts
``WHP_MAKEINFO_SEED`` before ``MAKEINFO``, then searches installed
``makeinfo`` (or ``texi2any``). It checks GNU identity and verifies an
actual Texinfo-to-Info conversion before printing ``--print-seed`` or
forwarding commands. An invalid explicit choice fails without falling back.
``WHP_AUTOMAKE_MAKEINFO_SEED`` is an Automake-only override forwarded to
the generic seed by ``ensure-automake.py`` only when ``WHP_AUTOMAKE_DOCS=1``.
The managed Automake installation is tool-only by default; it does not probe
makeinfo or generate Info manuals, man pages, or the amhello example archive.
No managed Texinfo source bootstrap is introduced; the seed only admits an
existing build-machine tool.

Separate three installation roles instead of expanding the final QEMU
prefix implicitly:

* **Build-only generators** such as makeinfo, Autoconf, Automake, sed and Perl
  belong to the host toolchain or ``BUILD_DIR/deps`` as applicable. Their
  existence does not require copying binaries or manuals to QEMU's runtime
  install prefix. GNU Make and PowerPC Binutils/GCC intentionally use
  ``MAKEINFO=true`` on selected no-documentation bootstrap paths; do not
  override those paths with an unconditional documentation dependency.
* **Runtime QEMU artifacts** and explicitly enabled QEMU install features
  belong in QEMU's configured install prefix. Documentation generation is
  not itself evidence that a program must be shipped there.
* **Optional developer/debugger tools** have a distinct installation and
  validation contract. The existing native LLVM bootstrap uses
  ``NATIVE_LLVM_ENABLE_LLDB`` (auto enabled on macOS) and installs both
  ``lldb`` and ``liblldb`` in the *LLVM toolchain prefix*, where QEMU's
  ``scripts/whp-lldb-autodebug.py`` can use an explicitly selected
  debugger. This does not copy the debugger into the final QEMU prefix.
  Any later bundled debugger distribution needs an explicit opt-in,
  runnable debugger and shared-library validation, and a size/licensing
  review rather than an automatic dependency copy.

Native build-tool prefix discovery
----------------------------------

The optional ``WHP_NATIVE_TOOL_PREFIX`` selects an **absolute** directory
containing build-machine executables; when unset, the scanner checks
``BUILD_DIR/deps``. Both ``PREFIX/bin/tool`` and
``PREFIX/tool/bin/tool`` layouts are supported. An explicit relative prefix
is an error. This is separate from QEMU's runtime installation prefix and
from target sysroots.

The POSIX ``scripts/whp-build/native-tool-prefix.sh`` can be sourced by
the host bootstrap or run as a read-only inventory::

  BUILD_DIR=/absolute/path/to/build /bin/sh \
      scripts/whp-build/native-tool-prefix.sh --audit

The inventory recognizes Bash, Ninja, ``which``, CMake and pkg-config.
Its ``candidate (unverified)`` label deliberately does not certify version,
native ABI, source revision, or usability. Host-tool consumers retain their
own admission checks. Current build integration uses prefix candidates for
Bash and Ninja only; ``which`` remains a portable independent seed and the
CMake/pkg-config consumers are unchanged.

An explicit ``WHP_BUILD_BASH`` or ``NINJA_CMD`` retains authority, and
``BOOTSTRAP_BASH=1`` or ``BOOTSTRAP_NINJA=1`` still requires the managed
fork. On macOS the default auto policy continues to try managed Bash and
Ninja before prefix fallback; the managed Bash bootstrap retains its
revision/SDK/ABI-keyed cache validation. On other hosts, auto also checks an
existing managed Bash rather than ignoring it in favor of a usable seed.
The launcher selects Bash before managed Perl and Autotools. Bash builds
with a POSIX configure shell, the selected C compiler and Make, and the
validated native archive pair. The Bash cache records the paths and
content hashes of both tools. Changing PATH after seed selection cannot
substitute a different archiver or indexer for that build.

Prefix scanning does not install packages, copy system binaries, change
ownership, or prepend an unverified prefix to ``PATH``. Reuse the
per-build ``deps`` directory and the separately managed Ninja cache where
possible; do not move either cache implicitly or ship build-only tools in
QEMU's runtime installation prefix.

Optional managed runtime dependencies in the QEMU prefix
---------------------------------------------------------

By default managed GLib, GTK and PulseAudio are installed into hashed
private prefixes under ``BUILD_DIR/deps``. Their build directories remain
under ``BUILD_DIR/bootstrap``. QEMU links against the selected providers;
deleting the build directory can therefore break an installed QEMU. The
private SDL3 under ``BUILD_DIR/deps/sdl3`` follows the same rule: QEMU
finds it relative to the binary inside the build tree, and through its
absolute path once installed.

For a native Linux or macOS build with a writable QEMU install prefix, set
``WHP_BOOTSTRAP_RUNTIME_PREFIX=1`` (Build behavior in menuconfig), or in
the environment before invoking
``build.sh`` (with the desired prefix configured), or before running
``configure --prefix=/absolute/path``. Managed GLib, GTK, PulseAudio, SDL3
and libisofs selected by their respective bootstrap policies instead
install directly into the normal ``PREFIX/lib``, ``PREFIX/bin``,\n``PREFIX/include`` and ``PREFIX/share`` directories. The cache identity\nand intermediate build directories remain under ``BUILD_DIR/bootstrap``.
SDL3 and libisofs install shared libraries and do not inspect or delete
unrelated shared libraries.
Auto mode still prefers a usable host provider; selecting the forced fork
ensures a managed installation. GTK and PulseAudio still consume the
validated managed GLib, not a system copy. Existing source pins and loader
probes are preserved. The default layout is unchanged.

This option writes dependency installations during configure, even when
QEMU's own installation is disabled. It is not compatible with DESTDIR,
cross/static builds, or a symlinked prefix. Use a user-writable location;
do not elevate privileges for the bootstrap. It is not a relocatable
bundle, does not package system or Homebrew dependencies, and does not
copy build-only tools into the final prefix. Keep the prefix outside the
build directory if it must survive removal of the latter. Use a dedicated
QEMU prefix: a single build tree owns the shared\ninstallation, and provider upgrades replace the installed version in place.\nExisting unmanaged provider pkg-config files are rejected. This is not a\ngeneral package manager or a complete collision/rollback mechanism. Old\nhashed provider directories from the previous layout are not removed.
New shared prefixes keep the owner record, provider claims and lock in
a sibling directory, ``<prefix-parent>/.whp-runtime-state/<prefix-name>``.
All build trees targeting the same prefix use the same location. If the
prefix itself is writable but its parent does not allow creation of a new
sibling state directory, the build uses the legacy in-prefix state layout.
An existing external state directory is never bypassed. Do not run older
build scripts against a prefix using the new layout. Existing prefixes
with in-prefix ownership
files or locks keep using them; QEMU neither moves nor deletes them.
Per-library install-validation markers, such as
``.whp-libisofs-bootstrap``, remain beside the installed libraries.
The running QEMU executable does not need either kind of bookkeeping.
Distribution licensing remains the distributor's responsibility.

Optional Bash in the final QEMU installation prefix
--------------------------------------------------

Build-machine seeds are not QEMU runtime files, but an installed Bash can be
useful for **host-side** scripts that prepare emulator arguments, generate
configuration files, or launch QEMU. This is an explicit exception to the
build-only dependency rule, not an implicit copy of all bootstrap tools.

Set ``INSTALL_AFTER_BUILD=1`` and ``INSTALL_RUNTIME_BASH=1`` (also available
in the Build behavior menu) to install the validated, managed Bash from
``BUILD_DIR/deps/bash`` after QEMU's own install completes::

  BOOTSTRAP_BASH=1 INSTALL_AFTER_BUILD=1 INSTALL_RUNTIME_BASH=1 ./build.sh

The optional result is ``PREFIX/bin/bash``. The installer refuses to
replace an unrelated or externally modified ``bash`` executable. No
system-wide Bash installation is changed. Invoke an emulator-configuration
script explicitly::

  "$HOME/.local/whp-qemu/bin/bash" --noprofile --norc \
      ./my-emulator-setup.bash

An installed host Bash does **not** run scripts inside a guest and is not
automatically a QEMU command-line configuration parser. Scripts may construct
QEMU arguments, produce a QEMU ``-readconfig`` file in QEMU's format, or
call installed emulator binaries. The current managed Bash is intentionally
lean: its build profile disables some interactive features (including aliases
and Readline). It is suitable only for scripts whose required features have
been validated; full interactive Bash packaging is a separate decision.

The installer validates the managed cache marker, host identity, required
Bash syntax, and macOS arm64e subtype when applicable. An unrelated or
externally changed destination is never overwritten. Windows standalone
``bash.exe`` bundling is unsupported because its POSIX runtime DLLs must also
be packaged. A portable build can install this option only if a compatible
managed Bash was previously bootstrapped in the same build tree.

Distributors must also satisfy the bundled Bash fork's applicable license
and corresponding-source obligations; copying a binary is not a complete
redistribution package. Dynamic runtime dependencies must be checked on the
actual distribution host before claiming a relocatable or self-contained
installation. Ordinary QEMU installation remains unchanged by default.

GNU Make source Autoconf compatibility
------------------------------------

The WHP Make fork and its QEMU gitlink must agree on declared Autoconf and
Automake minima: ``configure.ac`` matches the versions in
``bootstrap.conf`` (currently Autoconf 2.72, Automake 1.16.5).
The legacy Make-specific ``gl/m4/acinclude.m4`` timestamp probe now uses
``AC_COMPILE_IFELSE`` rather than obsolete ``AC_TRY_COMPILE``, and
its network-library detection reports cache hits with ``AC_MSG_RESULT``
rather than the obsolete ``AC_FD_MSG`` descriptor. The Make helper checks
these source contracts before generating Autoconf output. These corrections
remove real obsolescence warnings; they are distinct from the previously
repaired macOS SDK/libSystem handoff. Source/gnulib caches remain keyed to
their pinned revisions, without clearing them to mask failures.

GNU Make native SDK handoff
----------------------------

On macOS, a compiler that links a bootstrap probe with explicit
``-isysroot`` is not proof that GNU Make's later Autoconf ``configure`` and
no-Make ``build.sh`` steps inherit the SDK. The managed Make helper validates
the selected Xcode/CLT root and exports the same ``SDKROOT`` through compiler
selection, configure, and the build stage, rather than falling back to an
unrelated developer root. A compile/link/execute probe using the sanitized
configure environment catches missing libSystem before source generation.
The configured-tool marker includes ``SDKROOT`` so output from a different
SDK cannot be reused. Target compiler/linker flags and Autoconf cache
variables remain isolated.

The gitlink recorded by the QEMU commit is authoritative.  A branch named in
``.gitmodules`` is discovery metadata, not permission to build an arbitrary
branch tip.

LLVM fork-to-QEMU pin propagation
---------------------------------

An LLVM source repair is not integrated into the WHP QEMU bootstrap merely
because it was pushed to ``retrochristian5000/LLVM`` ``main``.  At the end of
each LLVM fork edit round, update ``toolchains/llvm-project`` to the intended
published LLVM commit and push the corresponding QEMU gitlink commit to
``master`` in the same round.  A local gitlink change or an unpushed commit
does not complete the handoff.

Before advancing the pin, verify that the LLVM commit exists on the fork and
is a fast-forward descendant of the current gitlink.  Do not overwrite local
submodule changes, silently switch to ``main`` at build time, force-push a
rewound gitlink, or rebuild unrelated toolchains.  Record the target LLVM SHA
and the resulting QEMU SHA; verify the remote ``master`` tree still contains
that exact gitlink.  If the update cannot be pushed, report it explicitly as
an unintegrated LLVM repair rather than calling the bootstrap fixed.

QEMU's bootstrap initializes absent LLVM sources at the recorded gitlink
and advances an initialized detached checkout only when the pin is a proven
fast-forward descendant.  A newer local descendant is retained and its actual
commit is recorded in bootstrap cache identities; divergence or incomplete
history fails without moving the checkout.  Bootstrap never uses
``--remote`` or silently rewrites the parent gitlink.  Publishing a new
pin still requires an explicit, separately pushed QEMU gitlink commit;
compiler and LLDB success requires separate compilation and test evidence.

Current LLVM pin handoff
~~~~~~~~~~~~~~~~~~~~~~~~

The LLVM gitlink advances from ``af1b3f705d166035bb85385f1fdaaf8e98371c06``
to ``38478b487dcb39b753eb03945dd0f6d15cc8120d``, a verified fast-forward of
13 commits. This includes GNU-style Clang prefix and library search
handling, i586 firmware target and linker compatibility changes, and
Mach-O LLD relocation and output-layout corrections. The source commit
is published on the LLVM fork's ``main``. Native build and regression
results are separate from successful pin propagation.

Dependency states
-----------------

``root``
  A host capability that must exist before the WHP can bootstrap replacements,
  for example a primitive shell, Git, a host compiler, an SDK/libc, or GNU
  Make for projects whose bootstrap path requires it.

``managed``
  A dependency whose source is pinned as a QEMU submodule and which has a WHP
  bootstrap or firmware path.

``graph``
  A dependency or artifact owned by QEMU configure, Meson, Ninja, or GNU Make.
  WHP preparation may describe the edge but must not build the artifact early.

``conditional``
  A real edge that is active only for a feature, host, firmware, or submodule
  build profile.

``planned``
  Source is present and intentionally retained for a future direct consumer,
  but the current production QEMU graph does not link it.

Required dependency guard policy
--------------------------------

This ledger is the dependency inventory and classification authority; it is
not a second source of immutable commit gates.  The parent Git gitlink records
the reproducible baseline, while an initialized checkout may use a newer
*provable descendant*.  Its effective HEAD supplies build/cache identity.
A published gitlink update remains required when integrating source changes.

Apply checks at the owning boundary, without repeating equivalent guards in
each downstream consumer:

* ``root``: require a working host capability, such as a compiler that can
  compile and link.  Prefer actual capability checks over redundant exact
  version or Git revision gates; a missing root blocks only its consumers.
* ``managed``: use common submodule reconciliation once to prove ancestry,
  recover bounded shallow history, and preserve newer descendants.  Downstream
  build stages must not introduce separate ``HEAD == gitlink`` or bare
  ancestry tests.  Verify only source interfaces and ABI actually consumed.
  The pre-Python POSIX ``whp_git_submodule_prepare`` helper distinguishes
  Git ``merge-base --is-ancestor`` exit status 0 (yes), 1 (no), and errors
  (abort). Pinned-object inspection uses Git cat-file batch-check records,
  not cat-file -e exit codes (which may return 128 for a missing object).
  Only an explicit missing record permits one online pin fetch, followed
  by reinspection. A failed query or wrong object type never triggers fetch
  or checkout. ``test-submodule-ancestor-status.py`` exercises
  these cases offline alongside descendant preservation and forward updates.
* ``graph``: let QEMU configure, Meson, or Ninja resolve the dependency;
  do not impose a duplicate pre-configuration source pin check.
* ``conditional``: check only when the feature or target is enabled.
  Failure of an unrelated optional dependency must not stop a required path.
* ``planned``: do not initialize or block normal builds for inactive sources.

Preserve guards against checkout rewinds, unexpected worktrees, overwriting
local edits, and unverified ancestry.  Do not bypass real compiler, linker,
ABI, checksum, or source-interface failures.  Incomplete ancestry is
unverified, not proof of divergence: history recovery must not move HEAD.
Report the failing dependency and active consumer rather than globally
rejecting unrelated build stages.

Top-level submodule registry
----------------------------

``Editable`` means the submodule URL points at a WHP-owned
``retrochristian5000/*`` fork.  External projects remain pinned and may be
patched through QEMU when necessary, but their upstream repository is not owned
by the WHP account.

.. list-table::
   :header-rows: 1
   :widths: 28 22 10 40

   * - Path
     - Source
     - Editable
     - Current role / dependency notes
   * - ``roms/seabios``
     - ``X86-Firmware``
     - yes
     - x86 firmware; WHP i386 toolchain edge; GRUB edge is conditional.
   * - ``roms/SLOF``
     - qemu-project SLOF
     - no
     - PowerPC firmware source; upstream-owned build prerequisites.
   * - ``roms/ipxe``
     - qemu-project iPXE
     - no
     - network option ROM source; built only when selected by QEMU firmware targets.
   * - ``roms/openbios``
     - ``PPC-Firmware``
     - yes
     - PowerPC firmware; depends on the WHP PowerPC compiler/binutils-replacement lane.
   * - ``roms/qemu-palcode``
     - ``Alpha-Firmware``
     - yes
     - Alpha PALcode source; not on the default i386/PPC build path.
   * - ``roms/u-boot``
     - qemu-project U-Boot
     - no
     - firmware source for selected machines; upstream-owned prerequisites.
   * - ``roms/skiboot``
     - qemu-project skiboot
     - no
     - POWER firmware source; conditional on matching targets.
   * - ``roms/QemuMacDrivers``
     - qemu-project QemuMacDrivers
     - no
     - Macintosh ROM/driver inputs; firmware/data edge.
   * - ``roms/seabios-hppa``
     - qemu-project seabios-hppa
     - no
     - HPPA firmware source; target-conditional.
   * - ``roms/u-boot-sam460ex``
     - qemu-project u-boot-sam460ex
     - no
     - Sam460ex firmware source; target-conditional.
   * - ``roms/edk2``
     - qemu-project edk2
     - no
     - UEFI firmware source; some selected builds also require ``iasl`` and bzip2.
   * - ``roms/edk2-csm``
     - TianoCore edk2-stable202311
     - no
     - Historical IA32 EFI + CSM compatibility build, isolated from modern
       EDK2. Not a security-maintained default for general-purpose guests.
   * - ``roms/opensbi``
     - qemu-project opensbi
     - no
     - RISC-V firmware source; target-conditional.
   * - ``roms/qboot``
     - qemu-project qboot
     - no
     - lightweight x86 firmware source; target-conditional.
   * - ``roms/vbootrom``
     - qemu-project vbootrom
     - no
     - firmware source; target-conditional.
   * - ``tests/lcitool/libvirt-ci``
     - libvirt-ci
     - no
     - dependency metadata and CI tooling; not a runtime QEMU dependency.
   * - ``toolchains/llvm-project``
     - ``LLVM``
     - yes
     - native and cross compiler family; bootstrap must start from an already usable host compiler.
   * - ``toolchains/wine``
     - ``water`` (Wine)
     - yes
     - Wine 11.16 fork; ``planned`` Windows API/PE validation and cross-development layer. Normal source already carries ``configure``; basic build requirements include GNU Make, flex, bison, a host compiler, and platform development headers/tooling.
   * - ``toolchains/xen``
     - ``xen``
     - yes
     - Xen source/toolstack fork; ``planned`` managed source for QEMU's existing Xen backend. Current production discovery still enters through the feature-gated ``xencontrol`` pkg-config dependency rather than an unconditional Xen source build.
   * - ``toolchains/grub``
     - ``grub``
     - yes
     - conditional SeaBIOS/EFI and hybrid-image helper.
   * - ``toolchains/ninja-builder``
     - ``ninja-builder``
     - yes
     - host Ninja fallback; requires Python plus a host C++17 compiler.
   * - ``toolchains/sccacher``
     - ``sccacher``
     - yes
     - Optional pinned sccache compiler-cache helper; requires Cargo and Rust >= 1.91. When native LLVM PCH is on, the provenance-checked managed fork caches C++ PCH consumers by content; unverified system launchers are bypassed for C++. PCH producers remain uncached. Set ``SCCACHE_PCH_PRODUCER_BYPASS=1`` to skip daemon startup for recognized explicit Clang PCH producers; ordinary consumers retain caching. See the pinned `sccacher configuration <https://github.com/retrochristian5000/sccacher/blob/70ecf5676e8fbba6b0dbf02063d0b587802bd637/docs/Configuration.md>`__. The QEMU cache policy remains separate.
   * - ``toolchains/meson``
     - ``Meson``
     - yes
     - Default WHP Meson fork for new QEMU configurations, invoked through the selected virtual-environment Python and pinned by gitlink. Explicit ``WHP_MESON_PROVIDER=venv`` retains the Meson wheel; saved provider selections are preserved. The fork requires Python >= 3.10.
   * - ``toolchains/fast-linker``
     - ``fast-linker``
     - yes
     - mold-derived optional linker; CMake plus C/C++; disabled for Darwin Mach-O.
   * - ``toolchains/python-runtime``
     - ``Python``
     - yes
     - Python >= 3.9 fallback; POSIX bootstrap requires a host C compiler and GNU Make. The independent ``seeds/python.sh`` selects installed Python before source or managed Python exists; it never bootstraps itself.
   * - ``toolchains/libffi``
     - ``libffi``
     - yes
     - Optional native libffi 3.8.2 source for POSIX CPython's ctypes.
       The MIT-style license and separate build-tool license remain with
       the dependency; its gitlink is a download reference.
       ``WHP_BOOTSTRAP_PYTHON_LIBFFI=1`` builds the pinned fork before
       CPython using installed Autotools and GNU Make; it never calls
       Python-dependent managed Autotools. Alternatively,
       ``WHP_PYTHON_LIBFFI_PREFIX`` selects installed headers and
       a PIC static archive from an absolute prefix. The provider is
       scoped to host Python and is not a QEMU guest library.
   * - ``toolchains/readline``
     - ``readline``
     - yes
     - Optional GNU Readline 8.3 source (GPLv3), pinned independently.
       Managed POSIX Python can select an installed shared Readline prefix
       or its existing system Readline/libedit provider; no automatic source
       build or mandatory QEMU runtime linkage.
   * - ``toolchains/pkgconf``
     - ``PKGCONF``
     - yes
     - Pinned optional native metadata tool source (pkgconf 3.0.0).
       Explicit Meson build after native compiler, Python and Ninja are
       available; the installed tool can be selected by the existing
       pkg-config seed adapter. No automatic provider replacement.
   * - ``toolchains/make``
     - ``make``
     - yes
     - Managed GNU Make host tool behind an explicit seed-Make boundary. Automake/Autoconf generate the maintainer inputs, the helper pins gnulib exactly, GNU Make's ``build.sh`` compiles the managed binary without recursive Make, and downstream consumers use the promoted executable.
   * - ``toolchains/git``
     - ``git-tools``
     - yes
     - Managed Git fork behind an explicit seed-Git boundary. Seed Git still obtains QEMU and materializes the fork; only an HTTPS-capable managed build may replace it for later remote/submodule work.
   * - ``toolchains/sdl``
     - ``SDLosaurus``
     - yes
     - SDL3 shared-library fallback (dylib/so/DLL), built by CMake + Ninja + the QEMU host C compiler. Static SDL3 archive output is disabled; QEMU retains normal pkg-config discovery.
   * - ``toolchains/jack``
     - ``jack``
     - yes
     - JACK client library for QEMU; Python/Waf + C/C++.  Full macOS server builds have a conditional Aften edge.
   * - ``toolchains/zlib``
     - ``ZLIB``
     - yes
     - Managed static zlib has two explicit roles: an isolated Git-bootstrap
       prefix built with ``CC_FOR_BUILD`` before managed Git, and an artifact
       prefix for QEMU/libisofs resolved after compiler promotion. Both use the
       same pinned source materialized through the seed-Git boundary.
   * - ``toolchains/aften``
     - ``aften``
     - yes
     - A/52 (AC-3) encoder; CMake + C compiler + threads/libm.  AArch64 uses scalar C today; arm64e is a distinct Apple ABI selection.
   * - ``toolchains/libisofs``
     - ``libisofs``
     - yes
     - Darwin ISO metadata path; GNU Make + GNU Libtool + host C compiler; pkg-config is used for discovery/probes.
   * - ``toolchains/libtool``
     - ``libtool``
     - yes
     - Managed GNU Libtool host-tool fallback for Autotools consumers. The Git maintainer tree bootstraps from GNU Make, Autoconf/Automake, Help2man, Texinfo, xz, and its pinned gnulib/bootstrap submodules; it does not consume an existing Libtool.
   * - ``toolchains/bash``
     - ``bash``
     - yes
     - Bash fallback for WHP orchestration; host C compiler + GNU Make. The WHP
       profile is non-interactive and omits Readline/history plus other unused
       interactive/network/debug subsystems while retaining build-script syntax.
   * - ``toolchains/automake``
     - ``automake``
     - yes
     - Managed Automake/aclocal fallback. Its Git bootstrap consumes the
       validated seed sed plus Perl, Autoconf/autom4te, and seed GNU Make.
       By default it excludes Automake's own Info, man pages and amhello
       distribution example while preserving auxiliary files and macro data.
       ``WHP_AUTOMAKE_DOCS=1`` enables documentation, at which point
       ``ensure-automake.py`` validates GNU Texinfo via ``seeds/makeinfo.sh``
       before source reconciliation and records the provider in the marker.
       The example package can then require gzip and other distribution tools.
       TeX, yacc, and lex remain optional test-path tools. Automake bundles
       its own Help2man script.
   * - ``toolchains/autoconf``
     - ``autoconf``
     - yes
     - Managed Autoconf/autom4te/autoheader/autoreconf suite. Its Git bootstrap
       self-hosts Autoconf from the pinned source but consumes Automake/aclocal,
       GNU M4, Perl, seed GNU Make, and the validated seed sed.
   * - ``toolchains/sed``
     - ``sed``
     - yes
     - Managed GNU sed host tool. Its maintainer-source bootstrap is downstream
       of Automake and a validated host sed seed, then the installed GNU sed is
       promoted ahead of managed Git, Bash, and later Autotools consumers.
   * - ``toolchains/gnu-m4``
     - ``GNU-M4``
     - yes
     - Managed GNU M4 source; Autoconf consumes a validated GNU M4
       provider. Retain the independent seed until promotion.
   * - ``toolchains/gettext``
     - ``GNU-gettext``
     - yes
     - Optional managed Darwin libintl runtime; host-tool source for future
       autopoint, msgfmt, msgmerge and xgettext. Keep installed host tools
       until a full native tool bootstrap is validated.
   * - ``tests/whp-drivers``
     - ``WHP-Drivers``
     - yes
     - Conditional driver integration and validation source; not a
       mandatory host-tool or runtime dependency.

GNU gettext source boundary
--------------------------

The pinned ``toolchains/gettext`` checkout is a maintainer source tree,
not a release tarball. It does not include a generated top-level configure.
The upstream ``autopull.sh`` stages gnulib and additional tree-sitter sources;
``autogen.sh`` generates Autotools inputs and can modify the gnulib checkout.
Do not invoke these scripts in the developer worktree or assume that QEMU
configure download permission authorizes every auxiliary fetch. The managed runtime bootstrap stages an isolated source copy, validates nested pins
and uses the HTTPS gnulib URL and admitted native
Autoconf, Automake, M4, sed, Make and other required tools. The new gitlink
is lazy and does not make gettext a universal build prerequisite.

GNU Make and GNU sed already consume a selected ``AUTOPOINT``; QEMU GTK
localization uses ``xgettext`` and the Meson i18n module. GLib may need
libintl separately: validating the host gettext executables does not prove
that a target library has the required ABI. Do not promote an untested
gettext binary or libintl into those consumers.

To acquire just the recorded gettext source when needed::

  git submodule update --init --checkout -- toolchains/gettext

This initializes the parent gitlink without recursively downloading auxiliary
sources or changing the tracked revision. The optional native runtime stage is separate from the full translation-tool build.

Managed gettext runtime ordering
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

On macOS, ``BOOTSTRAP_GETTEXT=1`` stages the pinned fork and its exact
gnulib gitlink in a private checkout after the native LLVM selection,
GNU Libtool handoff and archive ABI validation. This stage generates only
gettext-runtime, configures the runtime parent, and builds and installs its
intl subdirectory. It does not run autopull or fetch tree-sitter parsers.
A GNU Bison 3.0+ seed is required for the maintainer source. The exact
header and dylib must pass architecture and native link/run probes before
the prefix is exported as ``WHP_GLIB_GETTEXT_PREFIX`` for managed GLib,
GTK and PulseAudio. An explicitly supplied prefix conflicts with force
mode. Build provenance includes the fork and gnulib revisions, SDK and
ABI, flags and selected tools. The default remains disabled; the earlier
Make and sed stages retain independent autopoint seeds, and Bash still
disables NLS. Full gettext translation tools remain separate work.

If managed Git was requested, the gettext-enabled build follows this
runtime stage. With native LLVM enabled, the validated host Git seed
acquires compiler sources and managed Git is built only once, after LLVM
and optional gettext; there is no early managed Git/zlib gate. Without
native LLVM, the early profile remains independent of gettext. The late
profile uses the selected native compiler and, on macOS, its exact linker
without replacing CC_FOR_BUILD for other early tools. It uses the exact
pinned libintl header and dylib, verifies the Mach-O load command, and
installs in a separate ``deps/git-gettext`` prefix. An existing
``deps/git`` remains separate from the localized tool. Translation
catalog generation is separate from Git's runtime libintl interface;
the late managed profile does not require msgfmt. Only an HTTPS-capable
late Git replaces the earlier network Git. Forced mode rejects a late
local-only Git; automatic mode retains the verified network Git.
Both stages share the selected iconv provider. An external GNU libiconv
installation is optional; its header and library contents participate in
cache identity when selected. The SDK provider has a separate cache identity.

Managed GTK and PulseAudio translation catalogs are disabled by default.
Set ``WHP_TRANSLATION_CATALOGS=1`` to build their translated message catalogs
using an available native GNU ``msgfmt``. This switch is independent of
``BOOTSTRAP_GETTEXT``: libintl does not require msgfmt and is not disabled by
this catalog policy. GLib's existing NLS-disabled profile and Bash's
``--disable-nls`` remain unchanged. Standalone GTK and PulseAudio retain
translation catalogs by default. When changing catalog settings, use a
fresh shared installation prefix if old installed catalogs must be absent;
no existing translations are deleted. The flag and selected msgfmt identity
participate in managed consumer cache keys.

Header provenance and dependency-interface checks
-----------------------------------------------

The native compiler seeds already compile and link basic build-machine C/C++
headers. On macOS, the selected SDK is also checked by
``scripts/whp-build/macos-developer-tools.sh``. Do not copy system headers
into QEMU or let native build-tool probes consume guest/cross headers.

A working binary alone does not prove its development interface. A dependency
probe must establish three separate facts with the intended QEMU artifact
compiler, SDK and effective package metadata:

* The selected pkg-config module exists and meets its required version.
* Its public header compiles with that module's include flags.
* The resulting object links with that module's library flags; an optional
  zero-argument function reference checks a particular exported symbol.

``scripts/whp-build/header-audit.py`` provides an explicitly requested
post-bootstrap diagnostic; it is not a seed binary, package installer, or
unconditional new build gate. Use the intended ``CC``, ``PKG_CONFIG``,
``SDKROOT`` and compilation/link flags in the environment. For example::

  python3 scripts/whp-build/header-audit.py --package glib-2.0 --min-version 2.66.0 --header glib.h --function g_get_monotonic_time

  python3 scripts/whp-build/header-audit.py --package pixman-1 --header pixman.h --function pixman_version_string

The tool distinguishes metadata, header-compilation, and linking failures.
Pass ``--static`` only when the actual consumer uses static linking. Missing
optional dependencies remain optional. For system libraries without pkg-config
metadata, including macOS zlib, use Meson's system dependency detection or
the relevant managed-library build rather than inventing metadata.

Generated configuration/QAPI headers are owned by their code generators and
Meson/Ninja dependency edges. LLVM, Perl, firmware, and other managed
subprojects must check headers with their own selected compiler and SDK, not
an unrelated QEMU-host package probe. A successful probe does not establish
a complete emulator build. Run the focused local fixture with::

  python3 scripts/tests/test-header-audit.py -v

Linux-only headers and host-feature detection
---------------------------------------------

A Linux UAPI header being visible is not the same as the host implementing
the Linux kernel feature. In particular, a third-party ``-I`` or sysroot
may expose ``linux/falloc.h``, ``linux/blkzoned.h``,
``linux/rtnetlink.h``, or ``sys/prctl.h`` while building on macOS.
The ``meson.build`` checks for Linux filesystem, storage, Netlink and
process-control feature macros now require ``host_os == 'linux'`` before
probing their headers. Similarly, L2TPv3 requires a Linux host because
``net/l2tpv3.c`` includes ``linux/ip.h`` and uses Linux-specific
socket interfaces. An explicit L2TPv3 request on another host must fail
rather than silently selecting a backend requiring Linux UAPI.

Keep existing platform separation intact:

* KVM, VFIO, vhost-kernel, AF_XDP, async-teardown, Linux U2F hidraw,
  Linux net/tap, userfaultfd and Linux block-interface code must not
  migrate into macOS/FreeBSD source lists solely because a header exists.
* ``standard-headers/linux/`` represents shared guest/protocol definitions
  in many places (for example VirtIO), not always Linux host APIs.
* FreeBSD's libinotify-kqueue can legitimately supply inotify interfaces.
  Keep capability detection for ``CONFIG_INOTIFY1``, rather than applying
  a blanket Linux-only rule to every Linux-origin API.
* The top-level ``linux-headers`` system include directories stay restricted
  to Linux host builds. Host macOS must use the selected Apple SDK and any
  separately validated third-party development interfaces.

``scripts/tests/test-linux-header-probes.py`` records these static
source/feature-gate contracts; passing it does not replace a genuine
Linux and macOS Meson configure/compile matrix. Verify the native macOS
build separately, including Homebrew include paths, to detect unexpected
Linux UAPI headers shadowing the selected SDK.

FreeBSD and Darwin header boundaries
-----------------------------------

Darwin has BSD ancestry, but it is not a FreeBSD kernel or userspace ABI.
Preserve the broad ``CONFIG_BSD`` grouping for code that truly shares BSD
interfaces, and use ``CONFIG_FREEBSD`` / ``host_os == 'freebsd'`` for
FreeBSD-specific implementations. For example, ``sys/event.h`` and
``kqueue()`` are valid in the Darwin exit-with-parent implementation,
while FreeBSD's ``sys/procctl.h`` is selected only on FreeBSD.

The current ``bsd-user`` Meson implementation only provides a
``bsd-user/freebsd/meson.build`` host directory, which requires
FreeBSD-specific ``libprocstat``, ``libkvm``, and syscall headers.
An explicit BSD-user target on Darwin/other BSD hosts now fails with a
FreeBSD-host requirement; the default-target mode skips it. The early
``have_bsd_user`` check must agree so an excluded target does not
prematurely activate ``subdir(host_os)``.

The shared ``block.c`` translation unit did not use any declarations
from its ``CONFIG_BSD`` header block (``sys/disk.h``,
``sys/queue.h``, ``sys/ioctl.h``), so the dead include block and
sole ``HAVE_SYS_DISK_H`` Meson probe were removed. Do not replace
these with fabricated compatibility headers. Real platform block-device
ioctls remain in ``block/file-posix.c``, under its OS-specific guards.

For the macOS PTY backend, ``chardev/char-pty.c`` now selects the
selected SDK's ``util.h`` before testing generic ``HAVE_PTY_H``.
That prevents a third-party ``pty.h`` from shadowing Darwin's normal
``openpty()`` declaration. FreeBSD/DragonFly ``libutil.h``, other
BSD ``util.h``, and non-BSD ``pty.h`` paths are preserved.

``sys/ioccom.h`` is not treated as FreeBSD-exclusive: it is a
capability-tested BSD-family ioctl declaration also used on Darwin.
Likewise, do not narrow ``CONFIG_BSD`` globally or disable BSD
``kqueue`` support. The source regression is
``python3 scripts/tests/test-freebsd-host-boundaries.py -v``;
this is not proof of a native macOS/FreeBSD compile or runtime test.

Dependency directory discovery without fixed-prefix assumptions
---------------------------------------------------------------

An executable's installation path does **not** prove where its companion
development files live. A missing hard-coded directory is not evidence
that the dependency is unavailable. Conversely, locating one file does
not prove the complete interface or a compatible architecture.

* GNU Make's source-generation path now discovers real ``pkg.m4``
  beside the selected ``pkg-config``/``pkgconf`` executable (including
  its symlink target), in validated inherited ``ACLOCAL_PATH``
  directories, and in the selected Automake ``aclocal --print-ac-dir``
  directory. This supports independently installed macro packages,
  wrappers and nonstandard-but-valid prefixes without walking arbitrary
  directories or fabricating missing macros. Absent ``pkg.m4`` still
  fails before GNU Make source generation. Malformed, nonexistent or
  relative inherited ``ACLOCAL_PATH`` entries remain invalid; the
  generated-source cache marker still records the effective path.
* A private managed library may install its ``.pc`` metadata in
  ``lib/pkgconfig``, ``lib64/pkgconfig``, FreeBSD's
  ``libdata/pkgconfig``, or the standard ``share/pkgconfig``.
  The QEMU zlib, SDL3, JACK and libisofs handoff scans now recognize
  all four within their **selected managed prefixes**; macOS restoration
  still requires the matching ``.pc`` file and bootstrap marker and
  rejects inherited prefixes outside the current build tree.
* Neither relaxation permits headers or linkable libraries from a
  different target ABI, a second Apple SDK, an unrelated Homebrew Cellar
  keg, or a stale foreign submodule checkout. Native compile/link and
  SDK checks remain separate required evidence.

Use ``python3 scripts/tests/test-make-gnulib-cache.py`` and
``python3 scripts/tests/test-macos-managed-library-metadata.py -v``.
The Linux/macOS fixture workflow
``.github/workflows/dependency-directory-layouts.yml`` runs those
checks without rebuilding Make, SDL3 or any other fork. It verifies
directory discovery and rejection rules, not a complete native build.

Known bootstrap and library edges
---------------------------------

The current host-side order is intentionally split from the QEMU artifact
graph.  A compact view is::

  primitive host tools / SDK / compiler
      |
      +--> seeds/cc.sh native C seed
      |      +--> Python fallback
      |      +--> GNU sed / bootstrap-zlib / Git / Bash / SDL host builds
      +--> seeds/cxx.sh native C++17 seed -> Ninja / JACK / native LLVM
      |
      +--> seed Git
      |      +--> QEMU source checkout/update
      |      +--> pinned WHP zlib source -> bootstrap zlib (seed C + seed Make)
      |      +--> pinned WHP Git fork
      |             +--> managed full Git (HTTPS-capable, needs bootstrap zlib) -> later submodules
      |             +--> managed local Git -> local repository operations only
      |
      +--> Python >= 3.9
      |      +--> Bash fallback
      |      +--> Ninja fallback
      |
      +--> CMake
      |      +--> optional mold
      |
      +--> GNU Make seed
      |      +--> Python POSIX fallback
      |      +--> Git-bootstrap zlib (after seed Git, before Autotools)
      |      +--> Automake / Autoconf maintainer stages
      |               |
      |               +--> pinned WHP Make fork
      |                       |
      |                       +--> managed GNU Make
      |                               +--> GNU sed
      |                               |      +--> managed Git
      |                               |              +--> Ninja (native C++17)
      |                               |              +--> Bash
      |                               +--> WHP Libtool bootstrap
      |                                       |
      |                                       +--> libisofs
      |
      +--> optional native LLVM (pinned toolchains/llvm-project)
             |
             +--> installed compiler prefix / marker / ABI smoke
             |      +--> cache hit: reuse Clang, LLD, libLTO and runtimes
             |      |       (no LLVM-specific CMake/Ninja/archive admission needed)
             |      |
             |      +--> cache miss / changed compiler or CMake identity
             |             +--> independent host CC/CXX + SDK + system linker
             |             +--> CMake seed + selected Ninja + host Python
             |             +--> native ar/ranlib pair (before llvm-ar exists)
             |             +--> pinned LLVM CMake graph
             |                    +--> host TableGen / generated headers
             |                    +--> LLVM AArch64/X86/PowerPC backends
             |                    +--> Clang + LLD + libLTO
             |                    +--> Darwin compiler-rt ExternalProjects
             |                    |      +--> builtins (indexed archives)
             |                    |      +--> runtimes (sanitizers, profile)
             |                    |      +--> matching macOS SDK and ABI
             |                    +--> optional LLDB / shared libraries
             |             +--> staged install -> ABI/runtime/link smoke
             |                    +--> publish or preserve old prefix
             |
             +--> QEMU host compiler (resolved prefix)
             |      +--> artifact zlib
             |      +--> SDL3 host library
             |      +--> JACK client library
             |      +--> Libtool-configured downstream archives
             |             +--> libisofs
             |
             +--> firmware cross-toolchain lanes
             +--> Windows PE/COFF cross targets
                       |
                       +--> Wine execution/API validation (planned)

  When native LLVM is disabled, SDL3/JACK fall back to the seed build-machine
  compiler so portable/non-LLVM builds retain their existing preparation path.

  GNU Make + flex + bison + host/platform development headers
      |
      +--> pinned WHP Wine fork (planned)

  QEMU configure -> Python venv/Meson -> Meson dependency resolution
                 -> Ninja artifacts -> GNU Make test/firmware umbrella

Python is earlier than QEMU configuration because configure creates and uses
the QEMU Python virtual environment.  Ninja is also required before normal
Meson configuration.  A native WHP LLVM build is optional and must not become
a prerequisite for bootstrapping the compiler that is needed to build LLVM
itself.

Native LLVM build stages and ARM64e ABI boundaries
-------------------------------------------------

The pinned LLVM fork is an optional QEMU compiler producer, not a mandatory
root dependency for Git, GNU Make, Python, or QEMU's Meson configuration.
An existing installation must pass its marker, C/C++ target checks,
resource-header probes, native backends and compiler-rt ABI validation.
Only a cache miss needs LLVM-specific CMake, Ninja and archive admission.
Never bootstrap the first LLVM build using its own unfinished Clang or ar.

``toolchains/cmake`` is a pinned fork with an independent source bootstrap.
``WHP_CMAKE_BUILD_PCH=1`` opts the managed CMake source build into its
existing C++ precompiled headers; the default ``0`` preserves the ordinary
build. The choice is part of the managed cache identity. It accelerates the
second-stage CMake build only, not the initial shell bootstrap or downstream
compiler invocations. The pinned CMake fork excludes its debugger protocol
header from the C++ PCH when the debugger is disabled. See the pinned
`CMake source <https://github.com/retrochristian5000/CMake/blob/1123858f42cc3de8c1e43788ab231f74d03dbd96/Source/CMakeLists.txt#L1108>`__.
No measured speedup is assumed; compare cold builds with identical job limits.

``BOOTSTRAP_CMAKE=auto`` uses installed CMake >= 3.20 first, ``1`` selects
its fork even when a system CMake exists, and ``0`` disables the fallback.
Selection stays lazy so an installed LLVM cache hit does not need CMake at
all. The fork's managed CMake cache is keyed to source revision, native C/C++
and GNU Make identity, macOS SDK, deployment target and build-machine ABI;
cross-target flags and CMake toolchain variables are not inherited.

On a managed CMake source-build cache miss, the bootstrap now compiles one
C object and one C++17 object with the selected **build-machine**
compilers, links them together using the selected C++ driver and executes
the resulting host program. This checks the actual C/C++ ABI boundary
before building the fork, including a selected macOS SDK when applicable.
A valid installed CMake cache remains reusable without repeating the
probe. If the link or execution fails, the diagnostic includes each
driver's reported target triple when available, but does not treat
differently spelled Darwin-kernel and macOS-product triples as an
automatic ABI mismatch. This is separate from LLVM's host/default target
triple policy and cannot retarget guest executables.


The CMake host seed now accepts an existing **executable path containing
spaces** as a single path, including a custom native prefix or a build
cache directory with whitespace. Only a bare command *name* containing
whitespace is rejected as an invalid command string; executable, version,
and explicit-provider validation are unchanged. The regression tests cover
valid and missing paths, reject multiword command names, and configure a
minimal downstream CMake project through a real CMake executable in such a
prefix. They do not claim a full source build of the CMake fork succeeds
with a whitespace-bearing build tree.

CMake's forked source retains recognized ``--no-qt-gui`` and
``--no-debugger`` bootstrap switches and the ``CMAKE_USE_OPENSSL`` and
``BUILD_TESTING`` cache variables used by this bootstrap. Newer CMake
releases can offer opt-in strict warning categories, but an opt-in
warning is not proof of a downstream failure. Preserve actual CMake
configure and compiler diagnostics; do not apply blanket warning
suppression to mask version, SDK, target, or unused-option errors.

On a rebuild, LLVM's native CMake graph generates TableGen sources and
builds AArch64/X86/PowerPC backends, Clang, LLD and libLTO from the same
QEMU gitlink. On macOS, compiler-rt builtins and runtimes are distinct
ExternalProjects. LLVM's CMake runtimes graph already orders builtins
before runtimes and supplies Clang, llvm-ar/ranlib, llvm-lipo and
llvm-libtool-darwin as preceding toolchain dependencies. The native
distribution must also install llvm-libtool-darwin: a successful nested
build alone does not place it in QEMU's installed compiler prefix.

LLVM's initial configure output can report ``compiler-rt project is
disabled`` even when compiler-rt is active. That status describes the
``LLVM_ENABLE_PROJECTS`` list, not the separate runtime graph. On macOS,
WHP selects ``LLVM_ENABLE_RUNTIMES=compiler-rt`` and
``LLVM_INCLUDE_RUNTIMES=ON``; this builds compiler-rt using the newly built
Clang and orders its builtins before sanitizer and profiling runtimes. Do
not add compiler-rt to both lists or bypass a missing runtime merely to
silence the project-status message. Check the CMake cache, the builtins
and runtimes targets, and the installed Clang resource directory before
diagnosing a failure. On Linux and dedicated cross/firmware compiler
bootstraps, runtime generation is not currently selected; promote it
only if the target's actual link or instrumentation contract requires
a compatible runtime, with architecture-specific validation.

Both ExternalProjects inherit CMAKE_OSX_SYSROOT, CMAKE_OSX_ARCHITECTURES
and CMAKE_OSX_DEPLOYMENT_TARGET; otherwise the builtins archive may
contain ordinary arm64 objects despite an arm64e output request.
Installed libclang_rt.osx.a must contain the requested native ABI;
FAT archive labels alone never certify their inner object subtypes.

The dedicated macOS ARM64e CI lane sets NATIVE_LLVM_MACOS_ARCH=arm64e.
The general-purpose auto setting continues to select ordinary arm64
on Apple Silicon, avoiding unintended changes to QEMU host ABI.
LLVM_ENABLE_LTO=OFF describes the LLVM toolchain's *own* build flags,
not whether its installed Clang and LLD can produce and consume LTO.
That downstream capability requires matched libLTO, symbol indexing,
and separate ThinLTO/Mach-O authentication regression checks.

Optional LLDB integrations, zlib/zstd compression, libxml2/llvm-mt and
compiler caches must not become unconditional prerequisite nodes.

Native LLVM transitive dependency inventory
---------------------------------------------

The LLVM submodule at ``toolchains/llvm-project`` is an independent source
repository. The actual QEMU consumer is
``scripts/bootstrap-native-clang.bash``, not every project or optional
dependency supported by upstream LLVM. This inventory records *capabilities*,
their existing QEMU provider, and which build lane activates them; it does not
declare all listed tools mandatory QEMU roots.

.. list-table::
   :header-rows: 1
   :widths: 19 27 25 29

   * - LLVM dependency / capability
     - Active boundary
     - Existing QEMU provider
     - Status / next action
   * - Host C and C++17-or-newer compiler, linker, native headers
     - LLVM's initial CMake configure and compiler build
     - ``seeds/cc.sh``, ``seeds/cxx.sh``, host SDK/toolchain selection
     - Required seed; never bootstrap LLVM with its own unfinished compiler.
   * - Native archiver and archive indexer
     - Only if installed LLVM is unusable and a source rebuild is needed
     - ``seeds/ar.sh``, then ``seeds/ranlib.sh``, both validated
       with native objects; pin to ``CMAKE_AR`` and ``CMAKE_RANLIB``
     - Apple, GNU Binutils or preinstalled LLVM tools may qualify; the
       unfinished ``llvm-ar`` and ``llvm-ranlib`` may not be
       prerequisites of their own first build.
   * - CMake
     - LLVM configure on a cache miss or source/configuration change
     - Validated ``seeds/cmake.sh`` selects an existing host CMake
     - Required capability for LLVM rebuild; ``seeds/cmake.sh`` selects
       an installed host CMake or lazily bootstraps ``toolchains/cmake``
       using native C/C++ and GNU Make, independently of LLVM.
   * - Ninja
     - LLVM compilation and distribution install
     - ``toolchains/ninja-builder`` or admitted host Ninja
     - Required build executor; reuse the selected installation.
   * - Python
     - QEMU bootstrap scripts and selected LLVM generators/utilities
     - ``toolchains/python-runtime`` or validated host Python
     - Shared bootstrap capability; do not create a second Python environment
       solely for LLVM.
   * - Git and basic host utilities
     - Pin/revision verification, staging and shell orchestration
     - Selected seed/managed Git; shell, sed, mkdir, mv, rm, ln, mktemp
     - Active script preflight requires these utilities. No duplicate fork
       merely to satisfy LLVM.
   * - Xcode/CLT and macOS SDK
     - Native macOS compiler/linker tests and compiler-rt
     - ``macos-developer-tools.sh``, ``xcrun``, ``sw_vers``
     - Host-provided platform capability, not a Git submodule; verify the
       macOS SDK and native ABI without admitting an iOS SDK.
   * - compiler-rt
     - Native macOS runtime artifacts
     - LLVM's own ``compiler-rt`` runtime sources
     - Enabled on macOS; no independent QEMU third-party library bootstrap.
   * - zlib and zstd
     - Optional LLVM compression support
     - QEMU zlib fork; QEMU's separate zstd dependency discovery
     - Both explicitly OFF in this native LLVM configuration; neither is
       a required LLVM bootstrap edge. Do not build them early for LLVM.
   * - libxml2
     - ``NATIVE_LLVM_WINDOWS_MANIFEST=1`` selects ``llvm-mt``
     - No LLVM-specific managed source provider recorded
     - ``LLVM_ENABLE_LIBXML2=FORCE_ON`` in this optional lane. An
       external development library is required here; record a provider
       decision before adding or rebuilding any source.
   * - LLDB optional integrations
     - ``NATIVE_LLVM_ENABLE_LLDB`` (auto enables on macOS)
     - LLDB is part of the pinned LLVM source tree
     - LLDB Python, SWIG, Lua, libedit, curses, LZMA, libxml2,
       Tree-sitter and protocol-server integrations are explicitly OFF.
       They must not be promoted into LLVM roots merely because LLDB is built.
   * - Compiler cache
     - Native LLVM C/C++ object compilation when opted in
     - Admitted ``ccache`` or pinned ``toolchains/sccacher``
     - Optional accelerator; cache correctness and PCH restrictions take
       precedence over saving compile time.

LLVM's source-level build configuration may support additional optional
packages, but the QEMU-selected ``LLVM_ENABLE_PROJECTS``,
``LLVM_ENABLE_RUNTIMES``, CMake flags and host platform determine which
ones are active. Before declaring a missing dependency, confirm an actual
configure/build consumer and whether a validated installed toolchain can
already be reused. The LLVM project's own source files and QEMU's recorded
gitlink remain separate authorities; never fetch an unrelated branch tip
or force a rebuild solely to populate this documentation.

GNU Binutils and native LLVM bootstrap boundary
-----------------------------------------------

GNU Binutils supplies overlapping program names (``ar``, ``ranlib``,
``as``, ``ld``, ``nm``, ``objcopy``, ``objdump``,
``readelf``, ``strip``), but a name alone does not prove a GNU
provider or compatible object format.  The *current native LLVM build*
needs an archive-creation/indexing capability **before** LLVM can
compile its own ``llvm-ar``/``llvm-ranlib``.  Its existing QEMU
``seeds/ar.sh`` and ``seeds/ranlib.sh`` already test actual native
objects, archive contents, symbol indexes and linked executables.
The public build launcher admits one native pair before Python and
other compiled bootstraps can alter PATH, exporting ``AR_FOR_BUILD`` and
``RANLIB_FOR_BUILD`` separately from target ``AR`` and ``RANLIB``.
The executable's parent directory is resolved physically (for example
a Homebrew opt link), but the leaf name is preserved for multicall
tools. A failed locked provider does not silently fall back. Independent
standalone automatic forwarding also applies the native admission test.

After an installed LLVM cache miss, reuse the admitted root pair by
default and validate it with the actual bootstrap compiler. Only a
deliberate specialized provider request changes that pair. Standalone
LLVM bootstraps without a root admission still use compiler-family
preference and capability checks. Pass exact paths as ``CMAKE_AR`` and
``CMAKE_RANLIB``; the CMake argument signature detects changes. LLVM-specific
admission is not repeated on successful installed-toolchain cache hits.

For an explicitly requested pre-LLVM source-built Mach-O archive pair,
set ``BOOTSTRAP_NATIVE_BINUTILS=1`` on Apple Silicon macOS. The archive
producer does not require native LLVM, although LLVM can consume its pair. The default ``WHP_NATIVE_BINUTILS_ARCH=arm64e`` requires
a native runnable arm64e host compiler and tools. The optional producer
exports the pinned Binutils-GDB gitlink into a private work tree, uses
the already admitted independent CC/CXX, ar/ranlib and GNU Make, and
builds only the Binutils component for the generic AArch64 Mach-O
reader. Its ar and ranlib must preserve authenticated ARM64e member
bytes, rebuild the Darwin symbol index, link and run an ARM64e
executable with the selected SDK before promotion. The launcher also
validates the ordinary build-machine archive/link path before other
consumers receive the pair. Normally Bash uses the independent archive
pair first. The selected Bash then runs the native Binutils build before
managed Perl, Autotools, GNU sed, Make, Ninja, CMake and sccacher.

When a validated independent Python exists and the pinned CPython build
is explicitly requested, an independent Bash seed runs Binutils before
CPython. Bash then builds with that promoted pair and the launcher checks
it again without rebuilding Binutils. Without a host Python, CPython must
use the root pair because archive verification requires Python.
Subsequent host tools receive the native archive paths and CMake receives
explicit cache arguments. Re-entry restores the independent root pair for
rebuilding Binutils, while the final LLVM artifact tools remain separate.
It does not replace the Apple linker or publish GNU GAS, strip or
objcopy on PATH. The plain arm64 host build can independently verify
ARM64e archive contents and linking without claiming ARM64e execution.
The separate PowerPC/i386 ELF cross-toolchain still validates its
guest object format, and each installed tool must be a runnable thin
ARM64e Mach-O when that host ABI is requested.

On **Darwin**, Apple/Xcode CLT native ``ar``, ``ranlib`` and the
Clang-selected Mach-O linker satisfy the normal first-stage capability;
do not substitute ELF ``ld.bfd`` for Apple ``ld``.  The CMake Darwin
``libtool`` executable is not GNU Libtool.  Existing installed
``ld64.lld`` is adopted only if its native executable/authenticated
relocation probes pass.  On **Linux**, working native GNU Binutils and
LLVM replacements may both be valid, but any GNU LTO ``--plugin``
contract remains distinct from LLVM-native LTO and is not established
by an ordinary archive test.  The selected LLVM bootstrap currently
sets ``LLVM_ENABLE_LTO=OFF``.

Additional ``nm``, ``objcopy``, ``objdump``, ``readelf``,
``as``, ``ld`` and ``strip`` dependencies must be traced to
their actual invoked options and ABI before gaining bootstrap status.
The LLVM distribution produces LLVM equivalents of many of these:
an output is not its own input.  Preserve native build-tool variables
(``CMAKE_AR``, ``CMAKE_RANLIB``, ``LD_FOR_BUILD``) separately
from PowerPC target tools (``AR_FOR_TARGET``, ``LD_FOR_TARGET``).

The **conditional PowerPC GCC** lane in
``scripts/bootstrap-powerpc-toolchain.bash`` really does compile GNU
Binutils first.  It verifies the target ``as/ar/ld/nm/objcopy/
objdump/readelf/strip/ranlib`` installation before starting cross-GCC.
Its existing installed-cross-toolchain reuse check is earlier than the
GNU Binutils download and build, and should remain so.  GNU Binutils
is therefore a *conditional cross-toolchain source dependency*, not a
universal native LLVM prerequisite or a reason to introduce a new
fork before demonstrating a missing provider.

The GCC fork lane pins GNU MPFR and MPC at ``toolchains/mpfr`` and
``toolchains/mpc``. Both are native host compiler prerequisites
(LGPL-3.0-or-later), not QEMU guest or runtime dependencies. The existing
GCC prerequisite downloader supplies GMP; the pinned MPFR and MPC sources
are regenerated with native Autotools in the private build tree only.
System and release math remain explicit alternatives. See
``powerpc-toolchain-bootstrap.rst`` for mode selection.

GMP remains an independent source-provider candidate: the PowerPC fork
lane explicitly disables MPFR and MPC downloads but retains the GCC GMP
archive acquisition. There is no top-level GMP gitlink. Any future GMP
fork lane must preserve the bundled and system alternatives and validate
native arithmetic library compatibility before building MPFR, MPC or
GCC. Do not treat GMP as an executable seed or a mandatory QEMU runtime
library.

LLVM deeper seed-candidate scan
------------------------------

This scan follows the current QEMU native-LLVM configuration, not every
optional feature supported by upstream LLVM. Evidence: LLVM's
llvm/cmake/config-ix.cmake, llvm/CMakeLists.txt, clang/CMakeLists.txt,
lld/CMakeLists.txt, lldb/CMakeLists.txt, compiler-rt/CMakeLists.txt,
and QEMU's scripts/bootstrap-native-clang.bash.

* CMake: actively required for LLVM configuration; ``seeds/cmake.sh``
  now admits an existing CMake >= 3.20 with explicit override precedence.
  Missing CMake may now be built from ``toolchains/cmake`` using native
  C/C++ and GNU Make, rather than the not-yet-built LLVM toolchain.
* Ninja: required executor; QEMU already selects NINJA_CMD and its
  managed ninja-builder fork. Reuse this authority before adding a seed.
* Python3: actively discovered by LLVM and Clang through CMake; compiler-rt
  also probes Python3 and retains an old Python2 fallback. Audit forwarding
  the selected QEMU Python as Python3_EXECUTABLE before creating another
  interpreter selection or treating Python2 as required.
* Apple developer tools: xcrun, SDK and native linker discovery
  are macOS capabilities supplied by Xcode/CLT. System product identity
  comes from the installed OS via ``/usr/bin/sw_vers -productVersion``
  with compatibility version reporting disabled, not from Xcode or
  Clang. The native LLVM bootstrap reports the full system triple and
  separately constructs its deployment triple from the selected ABI and
  deployment minimum. An xcrun seed wrapper may
  help maintain coherent identity, but it is not a source-fork dependency.
* Apple libtool: Darwin compiler-rt includes CMake UseLibtool for archive
  handling. Do not confuse the Apple developer-tool executable with the
  GNU Libtool fork tracked under toolchains/libtool. Check actual commands
  before considering a Darwin-specific selector.
* C library and SDK facilities: LLVM probes Threads (required), dl, rt,
  iconv and Backtrace, among others. A probe is not proof that an additional
  standalone source package is necessary on every host.
* Feature-only packages: zlib, zstd, libedit, FFI, ICU, curl, httplib and
  Z3 are probed under feature guards. The current native LLVM bootstrap
  explicitly disables zlib, zstd, libedit, FFI and Z3; do not elevate
  inactive or opportunistic probes into mandatory bootstrap roots.
* Perl and LLDB binding tools: Clang looks for Perl when its tests are
  enabled; QEMU disables Clang tests. LLDB Python/SWIG, Lua, curses,
  libedit and other optional integrations are disabled by QEMU's LLDB
  profile. Existing seeds/perl.sh is not a missing LLVM root here.
* TableGen: llvm-tblgen and clang-tblgen are generated by LLVM's own
  build graph, not external package seeds to download separately.

Future seed decision gate: record the active consumer, host/target ABI,
minimum working capability, known host provider, source/cache identity
and earliest valid dependency order. Do not create a managed fork or
repeat a build merely because a CMake probe names a dependency.

GNU Coreutils utility provider boundary
--------------------------------------

Coreutils is a collection of executable providers, **not** a single
unconditional QEMU dependency.  GNU Coreutils supplies programs such as
``cp``, ``install``, ``mkdir``, ``mv``, ``rm``, ``ln``,
``chmod``, ``mktemp``, ``sort``, ``head``, ``tail``, ``wc``,
``stat``, ``readlink``, ``realpath``, ``date``, ``cksum``,
``nproc``, ``timeout``, and ``env``.  Native BSD/macOS
implementations may provide the same command names with different
options or behavior.  Homebrew and MacPorts can supply the GNU programs
with ``g`` names and ``gnubin`` aliases.  A GNU package being
installed does not mean that its executable is the one on ``PATH``.

.. list-table:: Active Coreutils capabilities by first QEMU consumer
   :header-rows: 1
   :widths: 23 26 33 18

   * - Consumer / phase
     - Commands or capabilities
     - Selection / failure handling
     - Classification
   * - ``build.sh`` before seed Git/source refresh
     - ``cp`` ordinary, ``-R`` and ``-p``; ``install``
       directory, data and executable modes; ``mktemp -d``,
       ``mkdir``, ``cat``, ``ls -ld``, ``rm``
     - Existing ``seeds/cp.sh`` and ``seeds/install.sh`` run
       behavioral probes and lock a single implementation.  Native
       absolute paths and ordinary names take priority; ``gcp`` and
       ``ginstall`` are last-resort candidates.  Explicit
       ``WHP_CP_SEED`` / ``WHP_INSTALL_SEED`` may choose GNU
       implementations but must still pass the existing probe.
     - ``root`` capabilities, not GNU-only roots
   * - Source generation/managed bootstrap
     - ``mkdir``, ``ln``, ``mv``, ``rm``, ``mktemp``,
       ``touch``, ``basename``, ``dirname``, ``sort``,
       ``cksum``, ``chmod``
     - Record the *first real call*, selected executable, supported
       options, and whether the call occurs before a cache hit.
       Reuse a passing system utility; source rebuilds introduce
       additional edges only when selected.
     - Consumer-scoped host capabilities
   * - LLVM/firmware and configure preparation
     - ``mktemp``, ``mkdir``, ``rm``, ``ln``,
       ``mv``, ``cksum``; optional ``nproc``
     - The LLVM bootstrap explicitly requires ordinary utilities.
       ``nproc`` is *optional* in ``prepare-build.bash`` and
       ``configure-openbios.bash``, which also probe macOS
       ``sysctl`` (and where applicable ``getconf``).
       No GNU ``nproc`` build gate is justified.
     - Active lane or optional probe
   * - Other utilities / option-sensitive features
     - ``readlink -f``, ``realpath``, ``stat -c``,
       ``sort -V``, ``date -d``, ``install -D``,
       ``timeout``
     - Do not assume GNU-specific options work on macOS.  Require
       them only when a source call is found in an active lane;
       prefer portable syntax or an already selected Python
       implementation when appropriate.  The managed Autoconf
       helper explicitly avoids requiring external ``realpath``.
       Python ``subprocess`` timeouts do not require a GNU
       ``timeout`` executable.
     - Candidate edges; **not** universal roots

Keep source families separate: ``grep``, ``sed``, ``gawk``,
``find``/``xargs``, ``tar``, GNU Make and GNU Bash do **not**
come from the Coreutils package.  ``test``, ``[``, ``echo``
and ``printf`` may be shell builtins: their use does not prove
a need for an external Coreutils executable.  The project's pinned
GNU Gnulib source used by GNU Make is not an installed Coreutils suite.

Do not prepend Homebrew/MacPorts ``gnubin`` globally: replacing every
utility implicitly could change file permissions, copying, parsing, and
firmware/SDK semantics mid-bootstrap.  The root ``cp``/``install``
adapters are already pinned by the earliest ``build.sh`` stage.
Add further provider selection only after identifying a concrete
broken command/capability and its earliest consumer, with a targeted
portable regression test.  No Coreutils source fork or build is
currently needed on the normal path.

Managed pkgconf source provider
-------------------------------

The ``toolchains/pkgconf`` gitlink tracks the separate WHP PKGCONF fork.
The full Meson build needs Meson >= 0.61 and a native C compiler;
it installs pkgconf, libpkgconf, headers and pkg.m4. The lite Makefile
lacks cross-compilation support and must not replace target pkg-config.
The normal QEMU build still uses its selected installed provider.

For an explicit native build, initialize the pinned checkout, then use a
private prefix. Set NATIVE_PC_DIRS to the validated native metadata search
directories for the chosen system or package manager (not target sysroot
directories) before configuring::

  git submodule update --init -- toolchains/pkgconf
  : "${NATIVE_PC_DIRS:?set validated native pkg-config search directories}"
  pc_prefix="$PWD/build/host-tools/pkgconf"
  meson setup build/pkgconf-build toolchains/pkgconf \
    --prefix="$pc_prefix" --libdir=lib --wrap-mode=nodownload \
    -Ddefault_library=static -Dwith-pkg-config-dir="$NATIVE_PC_DIRS"
  meson compile -C build/pkgconf-build
  meson install -C build/pkgconf-build
  WHP_PKG_CONFIG_SEED="$pc_prefix/bin/pkgconf" /bin/sh seeds/pkg-config.sh --check

The explicit check uses a temporary synthetic .pc file to validate version
constraints and compiler/linker flag queries independently of ambient target
metadata paths. Use the validated executable as ``WHP_PKG_CONFIG_SEED`` for
native build-machine discovery. For native-only builds the caller may also
select it as ``PKG_CONFIG``; never overwrite a target-specific wrapper or
replace the selected package manager's metadata search directories.
Autotools consumers that require pkg.m4 can use the installed
``share/aclocal`` directory. The managed source is not a universal root
dependency; an automatic bootstrap/menu policy is deferred until its
earliest consumers and provider path isolation are tested.

External host-tool edges by active consumer
------------------------------------------

The submodule registry covers managed source, not every executable invoked
by a bootstrap script. Classify external dependencies at their active consumer
boundary; a root for one build lane is not automatically a universal QEMU root.

.. list-table::
   :header-rows: 1
   :widths: 19 27 54

   * - Classification
     - Consumer
     - Required capability / behavior
   * - ``root`` (normal configuration)
     - QEMU configure and Meson
     - Python, native compiler, Ninja, and pkg-config-compatible dependency
       discovery. The ``pkg-config.sh`` seed's *early host-tool* fallback
       does not make pkg-config optional once QEMU configuration requires it.
       The default pinned Meson fork needs Python >= 3.10, even though the
       fallback Python bootstrap accepts >= 3.9.
   * - ``conditional``
     - PowerPC GCC/binutils **source rebuild**
     - GNU Make; tar with ``.tar.xz`` extraction support; bzip2, gzip, Perl,
       ln, mv and rm; curl **or** wget for downloads; shasum **or** sha256sum
       for checksum validation. Source extraction and GCC's
       ``contrib/download_prerequisites`` belong to this rebuild lane.
       Reusing a validated installed PowerPC toolchain does **not** require
       these rebuild-only tools. Early host identity probes remain separate.
   * - ``conditional``
     - OpenBIOS / SeaBIOS preparation
     - GNU Make and Git for selected firmware source preparation. Auto mode
       can disable that firmware lane on failure without blocking core QEMU;
       explicit enablement reports an error instead.
   * - ``conditional``
     - IA32 EFI GRUB source/LLVM expansion
     - GNU Make plus tar, mktemp, cksum, awk and Git for its helper; CMake
       and source generators are needed when rebuilding the optional toolchain.
       Homebrew auto-install is not a universal core QEMU prerequisite.
   * - ``conditional``
     - macOS toolchain and LTO manifests
     - ``cksum`` and ``awk`` sign verification manifests when
       ``MACOS_VERIFY_TOOLCHAIN=1`` or ``QEMU_HOST_LTO=1``, respectively;
       these checks do not apply to disabled or unrelated host lanes.
   * - ``conditional``
     - Optional mold linker
     - CMake and native C/C++ linking only if mold preparation is selected;
       mold is not a universal linker or a Darwin Mach-O prerequisite.

A missing-tool preflight alone does not establish a universal dependency.
Check whether the tool is used before or after a validated cache hit, which
feature activates it, and whether failure is fatal, a fallback or a deliberate
skip. Do not promote download or source-generation tools into the common root.

QEMU-native configure/Meson dependency cross-check
---------------------------------------------------

This is a QEMU ``11.0.92`` source audit, not another WHP bootstrap stage.
Its evidence is ``meson.build``, ``pythondeps.toml``,
``rust/Cargo.toml``, ``meson_options.txt``, and
``tests/lcitool/projects/qemu-minimal.yml``, checked against upstream
*The QEMU build system architecture* and *Setup build environment*.
The latter's package list describes a CI environment, **not** a list of
independently mandatory tools for every macOS profile.  Library discovery
belongs to QEMU's Meson graph; WHP seeds only provide missing host tools
at their owning consumer boundary.

.. list-table:: Source-backed gates and earliest valid consumers
   :header-rows: 1
   :widths: 20 34 22 24

   * - Feature / gate
     - Source-backed requirement
     - First consumer
     - Ordering / failure rule
   * - Core libraries
     - GLib >= 2.66.0 through ``glib-2.0`` pkg-config metadata and
       ``zlib`` are required in ``meson.build``.  The GLib
       ``sizeof(size_t)`` sanity check also checks the selected
       target-library ABI.
     - QEMU Meson dependency resolution
     - Fatal when missing or ABI-incompatible.  Select the appropriate
       host/target provider before QEMU configure; do not force unrelated
       compiler or firmware rebuilds.
   * - macOS language frontend
     - ``add_languages('objc', required: true)`` is active on Darwin,
       even without selecting a Cocoa display.  The existing ``OBJC``
       and SDK selection must work, not merely name an executable.
     - Selected macOS compiler/SDK before QEMU Meson
     - OS-conditional root capability, **not** a new independent managed
       compiler or a cross-target ``OBJC_FOR_BUILD`` substitute.
   * - Graphics and GLib extensions
     - ``pixman >= 0.21.8`` is probed for system emulators/tools
       and required by selected display features; ``gmodule-export-2.0``
       or ``gmodule-no-export-2.0`` is required only for the relevant
       modules/plugins configuration.
     - QEMU Meson feature checks
     - Auto-probes may disable a feature; explicit feature enablement
       must fail clearly.  No universal pixman or gmodule seed.
       SDL2 display and the experimental SDL3 video core both require
       Pixman (``ui/meson.build``); ``meson.build`` gates both probes
       accordingly. SDL3 audio remains independent of Pixman.
       SDL2_image is conditional on the SDL2 display backend; SDL3
       does not replace SDL2 for the registered display frontend.
   * - GIO code generator
     - ``gio-2.0`` may activate ``gdbus-codegen`` and
       ``gio-unix-2.0`` discovery.  The code generator is a distinct
       executable, not the ``pkg-config`` metadata package.
     - Meson when GIO support is selected/found
     - Keep feature-conditional; do not require the generator for every
       QEMU build.
   * - Python environment groups
     - ``pythondeps.toml`` separates ``[meson]``, ``[meson-rust]``,
       ``[tooling]`` (including ``pycotap`` independently of Meson),
       ``[docs]``, ``[docs-modern]``, and ``[functests]``. The selected interpreter
       and its build-tree ``pyvenv`` own the installed modules.
     - QEMU configure creates venv before Meson
     - Never infer Python modules from unrelated ``pip`` or ``PATH``
       installations.  The WHP Meson fork requires Python >= 3.10,
       while the QEMU baseline accepts Python >= 3.9.
   * - Rust-enabled system targets
     - ``rust/Cargo.toml`` requires Rust >= 1.83.0.  Meson checks
       native and target ``rustc``, ``rustdoc``, and
       ``bindgen`` >= 0.60.0; ``rustfmt`` is optional.
       Cargo workspace/lock metadata describes crate sources, but Cargo
       is not thereby a universal QEMU configure executable.
     - QEMU Meson only for selected Rust support
     - ``rust=auto`` can disable unsupported Rust; explicit enablement
       must report missing tools.  This is independent of optional
       sccache's higher Rust minimum (>= 1.91).
   * - Documentation and tests
     - The ``[docs]`` group preserves compatibility with older Python and
       installed documentation providers; explicit online documentation builds
       on Python >= 3.12 use ``[docs-modern]``, matching the Read the Docs pins.
       ``[functests]`` adds ``pygdbmi``. Neither is a
       prerequisite for building the ordinary emulator.
     - QEMU venv when the respective feature/suite is used
     - Delay these packages until the active documentation or testing
       profile needs them; do not globally install to repair a QEMU core
       library failure.
   * - Firmware and compression
     - ``iasl`` is an ACPI/firmware tool.  The ``bzip2`` executable
       unpacks selected EDK2 blobs; separately, optional ``libbz2``
       supports block compression.  They are three distinct edges.
     - Selected firmware/feature graph after target selection
     - Do not make missing firmware utilities into universal
       pre-LLVM prerequisites or confuse ``bzip2`` with ``libbz2``.
   * - Package-manifest transitive inputs
     - ``tests/lcitool/projects/qemu-minimal.yml`` also includes
       ``libffi``, flex, bison, sed, tar and other build-environment
       packages.  Their presence in the CI recipe alone does not prove a
       direct unconditional QEMU Meson dependency.
     - Their actual compiler, library or firmware consumer
     - Treat transitive and source-generation inputs as conditional until
       the active source/configuration proves otherwise.

The intended boundary order is::

  host shell / Git / SDK / C, C++, Objective-C capabilities
    -> seed and managed host tools (only when required by the active lane)
    -> chosen QEMU compiler, Python and library discovery provider
    -> QEMU configure -> selected Python -> build-tree venv -> Meson
    -> Meson core checks and selected optional feature checks
    -> GNU Make / Ninja artifacts -> target-specific firmware and tests

Keep ``WHP_MACOS_DEPENDENCY_PROVIDER`` and its QEMU-only
``pkg-config`` wrapper **after** independent firmware/toolchain bootstrap
preparation but **before** ``whp_configure_build``.  The host/target
``pkg-config`` variables must not be conflated.  The actual ordered
execution remains in ``builder.bash``: this ledger describes edges, not
a second executable schedule.  There is no evidence in this audit that
QEMU's present bootstrap stages need a global reorder.

Optional forked PCRE2 provider for GLib
--------------------------------------

``toolchains/pcre2`` pins the WHP PCRE2 repository at the 10.49 release,
the same version as GLib's existing Meson fallback. It stays separate from
LLVM, libisofs and the QEMU runtime prefix. Normal builds still use their
installed provider or the existing checksummed GLib fallback; the fallback
keeps its Apple SLJIT patch.

To select the forked provider explicitly, build PCRE2 with the same native
compiler, SDK, architecture and deployment target as GLib. For example,
from the QEMU source root (pass platform-specific CMake settings as needed):

.. code-block:: sh

   git submodule update --init --checkout -- toolchains/pcre2
   pcre2_prefix="$PWD/build/pcre2-private"
   pcre2_visibility='-DPCRE2_EXP_DECL=extern -DPCRE2_EXP_DEFN=extern'
   cmake -S toolchains/pcre2 -B build/pcre2-private-build \
       -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$pcre2_prefix" \
       -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_SHARED_LIBS=OFF \
       -DPCRE2_STATIC_PIC=ON -DPCRE2_SUPPORT_JIT=OFF \
       -DCMAKE_C_FLAGS="${CFLAGS:+$CFLAGS }$pcre2_visibility"
   cmake --build build/pcre2-private-build
   ctest --test-dir build/pcre2-private-build --output-on-failure
   cmake --install build/pcre2-private-build
   export PKG_CONFIG_PATH="$pcre2_prefix/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
   pkg-config --variable=pcfiledir libpcre2-8
   BOOTSTRAP_GLIB=1 WHP_BOOTSTRAP_RUNTIME_PREFIX=0 ./build.sh

Check that ``pcfiledir`` reports the private directory above and GLib's
Meson configuration finds ``libpcre2-8`` via pkg-config. This example
uses PCRE2's interpreter, not optional SLJIT, and links the position-independent
archive into GLib. The two export definitions retain the compiler's
hidden visibility for the archive's PCRE2 symbols, so the shared GLib
library does not expose a second PCRE2 ABI. The example does not install
a PCRE2 shared library into QEMU's runtime prefix. On Apple hosts, a custom
arm64e GLib build must also use arm64e objects here
(``CMAKE_OSX_ARCHITECTURES=arm64e`` with the matching SDK and minimum macOS
version).

Pinned GLib bootstrap prerequisites and early consumers
------------------------------------------------------

The recorded ``toolchains/glib`` gitlink points at the editable WHP
``retrochristian5000/Glib`` fork.  Its pinned source currently identifies
itself as GLib 2.89.3 (development series), with Meson >= 1.4.0 and a
C11-capable host compiler. QEMU's ``meson.build`` independently requires
``glib-2.0 >= 2.66.0``. The optional ``scripts/ensure-glib.py`` stage runs
from configure as an independent host-library stage after the final native
compiler, SDK, Python, Meson and Ninja are selected, but before QEMU Meson
machine-file generation and DTC reconciliation. The default remains ``BOOTSTRAP_GLIB=0`` (installed
provider); ``auto`` keeps a usable installed provider and otherwise builds
the fork; ``1`` explicitly selects the fork and fails if it cannot be built.

For a specifically requested GLib *source* build, trace these roles:

* **Build tools:** native C/SDK, Python 3, Meson >= 1.4.0, Ninja and
  pkg-config; also a usable thread and iconv provider.  GLib's
  ``meson.build`` disables strict aliasing for correctness.
* **Library inputs:** libffi >= 3.4.8, PCRE2 >= 10.42 and zlib.
  The baseline admits libffi's ARM64 pointer-authentication corrections
  and retires the older PCRE2 floor. The checksummed Meson fallbacks
  are libffi 3.8.0, PCRE2 10.49 and zlib 1.3.2 (matching the QEMU zlib
  fork's current source version). The Apple SLJIT compatibility patch
  remains applied. Newer libffi 3.8.2 has upstream ABI fixes but lacks
  a verified WrapDB package at this review; do not treat the fallback
  as the latest upstream release. Existing system zlib remains eligible
  when a managed artifact zlib was not selected.
  GVDB is a required GLib Meson subproject.  Its ``subprojects/``
  contains upstream wrap fallbacks for libffi, PCRE2, zlib and GVDB;
  missing wrap sources are possible network/download edges, not permission
  to fetch them silently during offline bootstrap.
* **Required platform providers:** threads and iconv on non-Windows hosts;
  libc gettext/intl or a compatible libintl provider, with the pinned
  proxy-libintl fallback. Disabling NLS only disables translation catalogs,
  not the runtime gettext interface. Native math, realtime, dynamic loader,
  resolver and atomic libraries are used as platform/compiler probes require.
  Darwin builds can use Objective-C/Objective-C++ and Apple Foundation,
  CoreFoundation, AppKit and Carbon frameworks; these are SDK dependencies,
  not additional source checkouts. Windows has its own iconv and Win32
  library paths.
* **Optional production edges:** Linux libmount >= 2.23 and libselinux >= 2.2,
  xattr (libc or an external provider), file-monitor backends (including
  libinotify on supported BSD paths), and Bash completion. Keep GIO's
  filesystem, security and monitor capabilities under upstream selection
  rules. Sysprof capture >= 3.38 has a pinned Git fallback; libelf >= 0.8.12
  or a compatible native libelf supports the gresource inspection utility.
  Neither is needed by the managed QEMU host profile, which explicitly
  disables both and OSS-Fuzz. Standalone GLib defaults remain independent.
* **Build-only/developer edges:** native Python generates headers and GDBus
  code; preserve the installed gdbus-codegen and its Python modules for
  QEMU's D-Bus consumers. GObject Introspection >= 1.80 (g-ir-scanner and
  the pkg-config dependency) itself depends on GLib. Disable GIR generation
  to break that cycle. GI-Docgen >= 2026.1 has a Git wrap for API reference
  builds, and docutils (rst2man/rst2html5) serves documentation.
  Translation generation uses GNU gettext tools; DTrace/SystemTap are
  optional instrumentation. Tests may use dbus-1 >= 1.2.14, dbus-daemon,
  xmllint, msgfmt, Valgrind, objcopy, ld, platform libutil and lint tools.
  The managed profile disables tests, installed tests, documentation,
  man pages, NLS, DTrace, SystemTap, introspection and OSS-Fuzz.
* **Remaining compiled components:** ``subdir('girepository')`` is
  unconditional in the audited GLib fork, even with introspection disabled.
  It builds the bundled CMPH sources (23 C files), internal static
  libraries, GIRepository shared library and typelib utilities. These are
  not additional network dependencies but do add build/install work. No
  direct QEMU GIRepository package consumer was found in repository search.
  Do not remove public libraries or tools before a separately validated
  opt-out exists. GLib also builds GThread, resource/schema compilers,
  GIO tools and GSettings; these are distinct from optional wrap downloads.
* **Cache boundary:** the managed helper fingerprints its exact Meson
  profile. A profile change cannot reuse an installation built with
  different feature settings. The download permission itself remains
  independent of the cache identity.
* **Source-of-truth distinction:** pinned ``meson.build``,
  ``meson.options`` and wrap files outrank legacy ``INSTALL.md``
  wording about a ``configure`` script.

Known QEMU fork consumers of GLib are separated by phase:

#. **Before QEMU configure, conditional:** ``MACOS_ENABLE_GTK=1``
   makes ``builder.bash`` source ``macos-gtk-environment.bash``
   and run ``verify-macos-gtk.sh``.  The GTK 3 pkg-config and
   compile/link checks transitively require compatible GLib/GObject/GIO
   in the Homebrew GTK provider.  This does not require compiling the
   pinned GLib fork and must not silently replace Homebrew's libraries.
#. **Inside QEMU Meson, required:** GLib >= 2.66 is queried through
   ``glib-2.0.pc``; ``gmodule-export-2.0`` and
   ``gmodule-no-export-2.0`` are selected for relevant
   modules/plugins options.  The selected target/host ABI is checked.
#. **Inside QEMU Meson, native generator:** a selected Hexagon target
   with ``hexagon_idef_parser`` enables native Flex/Bison >= 3.0
   and ``dependency('glib-2.0', native: true, static: false)``.
   Cross builds therefore need build-machine GLib distinct from the
   eventual QEMU executable's GLib.
#. **Downstream artifacts:** Meson-selected libvhost-user, plugins,
   and Rust bindings can also use GLib; they are not predecessors of
   the first QEMU Meson configuration.

The audited native LLVM, managed Git, GNU Make, Python, Ninja, SDL3,
JACK client, Perl/Autotools and firmware bootstrap paths show no
**unconditional** earlier GLib requirement.  Recheck actual active
consumers if those forks or profiles change.  Do not infer absence
from generic repository search alone.

The managed fallback is ordered **after** independent Git/compiler/SDK,
Meson/Ninja/Python and artifact zlib, but **before** QEMU's own Meson
machine-file generation, DTC preparation and dependency probes.
The currently independent SDL3, JACK and libisofs bootstrap stages do not
consume the private GLib prefix. If a source-built GTK or PulseAudio
GLib main-loop adapter is added, it must be scheduled after the selected
GLib provider and consume its matching pkg-config metadata; do not make
that adapter a prerequisite of GLib. The existing installed GTK provider
is independent and an explicitly forced private GLib plus explicit GTK
is rejected before the Bash frontend's GTK probe. It uses the selected Meson, including the configure
``pyvenv`` when that provider was explicitly chosen. The shared GLib
installation lives under ``BUILD_DIR/deps/glib/<identity>``; no global
installation is performed. The helper checks package origin, generated
headers, link/run compatibility and loaded library paths. Its identity
includes the actual pinned GLib/GVDB commits, compiler flags, SDK, tools
and available host dependency metadata. The outer incremental configure
stamp also records libffi, PCRE2 and zlib pkg-config inputs. A changed
provider or replacement of a standard development library filename forces
validation even if its version and pkg-config path did not change.
Missing source submodules can be
initialized only when configure permits downloads. Missing libffi, PCRE2,
and zlib pkg-config providers are deferred to the pinned Meson wraps;
Meson receives ``default`` or ``nodownload`` according to the same QEMU
configure policy. Offline builds may use existing wrap sources and caches,
but cannot fetch missing sources. A validated installation with the same
identity can be reused under either policy. The fork currently supports native shared-library Linux
and macOS builds only; cross/static builds must use the normal provider.

For an explicit fork build from the normal entry point::

  BOOTSTRAP_GLIB=1 MACOS_ENABLE_GTK=0 ./build.sh

For a diagnostic build with GLib's atomic, thread, conversion, regex, closure and signal tests enabled::

  BOOTSTRAP_GLIB=1 WHP_GLIB_TESTS=1 MACOS_ENABLE_GTK=0 ./build.sh

The test profile has a separate cache identity and runs the six native
tests before installation and before writing the completion marker.
A per-identity advisory lock excludes concurrent bootstrap writers;
a busy cache reports an error instead of overlapping an existing build.
Inherited C++, Objective-C and Objective-C++ tool settings also contribute
to the cache identity. Artifact zlib is resolved before GLib; later
Homebrew/MacPorts discovery appends defaults after existing dependency
overlays. Managed GLib rejects a missing or different pkg-config zlib
when an artifact prefix was selected. The outer QEMU configure identity
includes the artifact prefix and GLib diagnostic test switch so incremental
builds cannot skip the required preparation stage.
On native macOS, managed GLib discovers gettext using the already selected
Homebrew executable and its formula-specific prefix. An explicit
``WHP_GLIB_GETTEXT_PREFIX`` may select another installation. The resolved
header and dylib paths, sizes and modification times enter both the
outer configure identity and managed GLib cache identity. The GLib fork
accepts ``-Dwhp_gettext_prefix=...``, links the exact libintl dylib and
checks the gettext family of functions before building. A missing
Homebrew installation retains normal Meson intl discovery; a selected
incomplete provider fails clearly. No package installation, global
compiler flag changes or forced Homebrew linking is performed. NLS catalog
generation remains disabled in the managed lightweight profile; the
gettext runtime dependency is separate.

The managed GLib build does not generate precompiled headers. Explicit
external PCH flags in shared compiler commands or flags are rejected before
they reach Meson on the source-build path. On Darwin, a C precompiled header
cannot be reused by GLib's Objective-C Cocoa files, whether or not sccache
is enabled. Ordinary textual forced includes and the cache policy are unchanged.

The normal lightweight build remains unchanged. Managed builds reject
explicit external GLib include, library and runtime search paths in
compiler flags and search environments. QEMU-only extra flags are
checked and used for the admission probe, not passed into the GLib
source build. The probe checks both header origins and loaded library
paths, including when installed and managed GLib have identical versions.
Generic host search paths for unrelated dependencies remain supported.
A directly signaled
child or status 139 (possible wrapped SIGSEGV) aborts provider fallback
and cache repair, reporting the failed command; ordinary probe failures
retain the previous recovery behavior.

Or from an existing native configured build directory, run configure
with its normal arguments and ``BOOTSTRAP_GLIB=1``. GTK auto-selection is
disabled when using the private fork; explicitly enabled GTK is rejected
because an independently installed GTK may load the system GLib.
QEMU verifies the selected GLib/GModule/GIO pkg-config prefixes and
selects the matching gdbus-codegen. The private installation uses an
absolute runtime path and must be retained while using its QEMU build.
Switching providers clears cached Meson dependency results without
deleting build outputs. No guest firmware or VM disk is changed.

Pinned Meson source boundary
---------------------------

The WHP fork at ``toolchains/meson`` is available for controlled Meson
development.  It is a lazily initialized, gitlink-baselined source tree,
not an unconditional dependency build or a replacement on ``PATH``.

QEMU defaults to the WHP Meson fork for new configurations.
QEMU's own virtual-environment Python invokes ``toolchains/meson/meson.py``
directly, without installing a separate Meson wheel.  The explicit
``WHP_MESON_PROVIDER=venv`` compatibility option installs and uses
``pyvenv/bin/meson``.  Existing saved ``.whpconfig`` selections remain
authoritative; a saved ``venv`` selection is never silently migrated.  The fork is initialized from the exact
``toolchains/meson`` gitlink only when downloads are enabled.  An initialized
checkout at a newer descendant is preserved, while divergent or unverifiable
history and local source edits cause an explicit failure, never a reset or
branch switch.  The selected Python from QEMU's existing ``pyvenv``
runs ``toolchains/meson/meson.py``; no duplicate Python environment is
created.  The fork reports development version ``1.12.99`` and requires
Python >= 3.10, whereas the default QEMU Python selection accepts >= 3.9.
The selected provider is retained by ``config.status``.
The menuconfig ``QEMU Meson provider`` choice maps to
``WHP_MESON_PROVIDER=fork|venv``.  Incremental configuration identity
tracks the provider and the effective Meson checkout commit; existing fork
checkouts are verified for source edits and ancestry even when configuration
is otherwise up-to-date. Changing providers requests reconfiguration without
wiping existing build outputs.

Use the explicit venv provider to compare DTC wrap and incremental
configuration behavior in isolated or already compatible build trees.
Changing providers does not repair Git checkout failures in
``scripts/ensure-dtc-subproject.py``, which runs before Meson setup.  Never
wipe an incremental build directory to switch providers, and do not infer
successful end-to-end integration from Meson version selection alone.

To inspect the exact source when needed, use
``git submodule update --init toolchains/meson``.  The configured
``branch = master`` in ``.gitmodules`` is discovery metadata only; the
QEMU gitlink determines the revision and must never be replaced by an
unreviewed branch tip.

Core QEMU dependencies represented by the minimal CI/build metadata include
GLib/gmodule, zlib, pixman, libffi, and libfdt in addition to the shell,
compiler, Python, Meson, Ninja, pkg-config, and basic build utilities.  The WHP
GLib fork is pinned at ``toolchains/glib`` so QEMU has a repository-owned GLib
source alongside the system/package-manager dependency path.  The
full ``tests/lcitool/projects/qemu.yml`` profile adds feature-gated libraries
such as ALSA, GTK, GnuTLS, libcurl, libiscsi, libnfs, libslirp, libssh,
libusb, PipeWire, PulseAudio, SDL, SPICE, zstd, and others.  Those optional
libraries stay feature-gated rather than becoming WHP bootstrap roots.

Xen source boundary
-------------------

QEMU already carries native Xen accelerator, backend, bus, device, and PVH
integration.  Its Meson dependency probe currently enters through
``dependency('xencontrol', method: 'pkg-config')``, so Xen remains a
feature-gated QEMU graph edge rather than a host bootstrap root.

The WHP-owned ``toolchains/xen`` gitlink records the editable Xen source
lineage without changing that production dependency contract yet.  The
submodule is therefore ``planned``: it is pinned source/provenance for a
future managed Xen toolstack/library build, but normal QEMU configuration may
continue to consume a compatible externally prepared Xen installation.

Routine QEMU source refresh must not materialize Xen merely because the
gitlink exists.  A future Xen bootstrap helper must initialize the exact
``toolchains/xen`` gitlink lazily when Xen support is selected, and it must
publish the resulting headers/libraries through the same pkg-config-facing
boundary QEMU already understands rather than bypassing Meson dependency
resolution.

WHP shell interpreter boundary
------------------------------

The universal programming standard's POSIX Shell (``sh``) and Bash
(``bash``) profiles are separate language contracts. In this QEMU fork,
WHP-owned ``*.sh`` launchers, seeds and POSIX modules use the widely
deployed POSIX.1-2017 shell subset; ``*.bash`` implementations use GNU
Bash (minimum 3.2 for the WHP build path). A Bash implementation may use
``[[ ... ]]``, arrays, ``local``, process substitution and
``pipefail``, but those constructs must not enter a POSIX launcher.
Conversely, ``$(...)``, ``$((...))``, ``printf``, ``case`` and
ordinary shell functions remain valid POSIX syntax, not Bash features.

The scope is WHP-owned scripts, not arbitrary upstream QEMU sources or user
filenames. The canonical build subset is
``scripts/whp-build/shell-inventory.bash``; first-stage programs under
``seeds/*.sh`` and shared ``scripts/whp-build/*.sh`` modules are also
checked. The lightweight regression
``scripts/tests/test-shell-dialect-contract.py`` runs ``sh -n`` for
these POSIX paths and ``bash -n`` for inventoried Bash paths; it rejects
Bash-only constructs in seed implementations. Sourced modules may have no
shebang; a launcher with one must declare the correct interpreter. These
checks establish syntax and interpreter intent, not cross-host runtime
compatibility or complete security validation. Preserve explicit error
checks, safe quoting, caller statuses and the sh-to-Bash handoff.

Root seed adapter namespace
---------------------------

Only host-tool seed adapters live under the repository-root
``seeds/`` directory, including ``awk.sh``, ``grep.sh``,
``sed.sh``, ``git.sh``, ``cc.sh``, ``cxx.sh``, ``cpp.sh``,
``ld.sh``, ``pkg-config.sh``, ``m4.sh``, ``cp.sh``, ``ln.sh``,
``brew.sh``, ``chmod.sh`` and ``install.sh``. Their explicit invocation is
``./seeds/<tool>.sh``; the root ``build.sh`` remains QEMU's public
build entry.  The implemented ``cp``, ``chmod``, ``install``, and ``ln``
literal-command bridges under ``scripts/whp-build/seed-bin/`` select
one tested host implementation each before source refresh. The
``install`` seed selects the executable used by bootstrap install
commands; it does not install QEMU or replace Automake's ``INSTALL``.

The generic ``seeds/chmod.sh`` admits a native host permission utility
before source refresh. It verifies numeric and symbolic modes, recursive
permission changes, symlink isolation and nonzero failure status in a
private temporary directory. ``WHP_CHMOD_SEED`` is authoritative; native
BSD/macOS and GNU implementations are accepted, with ``gchmod`` as a
fallback. The locked ``seed-bin/chmod`` bridge forwards arguments without
repeating the probe or changing umask or requested modes. Invalid or
recursive providers fail closed. No GNU-only flags are emulated and no
source file modes are changed by admission. Regression coverage is in
``scripts/tests/test-chmod-seed-adapter.bash``.

The optional ``seeds/objcopy.sh`` selects an installed GNU or LLVM
objcopy; no LLVM/Binutils build or global PATH change is performed.
``WHP_OBJCOPY_SEED`` is authoritative; native selection also accepts
``OBJCOPY_FOR_BUILD``. ``--print-seed`` (or ``--print-objcopy``) and
``--check`` compile a native object through ``seeds/cc.sh``, strip debug
information, and link/run the resulting object. Native admission does not
certify guest ELF/PE support. Set both absolute
``WHP_OBJCOPY_PROBE_OBJECT`` and ``WHP_OBJCOPY_PROBE_BINARY`` fixture
paths to test firmware conversion with ``-O binary`` and exact byte
comparison instead; the guest object is never executed. An explicit
invalid provider fails without fallback. Forwarding requires the selected
path in ``WHP_OBJCOPY_SEED`` and avoids repeated functional probes;
prefer calling the admitted executable directly for large builds.
Existing firmware cross-toolchain selectors remain authoritative, and the
seed does not rewrite ``OBJCOPY``, target prefixes or build order.
``scripts/tests/test-objcopy-seed.sh`` covers native and i386 ELF
admission, invalid overrides, recursion, mismatch and argument forwarding.

The generic ``seeds/ln.sh`` probes relative symlinks, dangling
symlinks, ``ln -sf`` replacement of a regular file, and true
hardlink aliasing before locking ``WHP_LN_SEED``. The PowerPC LLVM
archive and strip bootstraps create literal ``ln -s`` links; the
shared seed-bin PATH routes them to one validated native executable
without repeatedly probing on each link. Native macOS/BSD and GNU
Coreutils implementations are both supported, with ``gln`` as an
optional fallback. Invalid explicit overrides and recursive adapters
fail closed. ``ln.sh`` does not change Autoconf/Libtool's ``LN_S``
variables or assume nonportable ``-T``, ``-n``, or ``-h``
replacement flags. The ``test-ln-seed-adapter.bash`` regression
checks link behavior, path routing, shell syntax, and provider rejection.

The optional ``seeds/BB[.sh`` selects a **BusyBox multicall**
executable with a functioning ``[`` applet. It does not replace the
generic external ``seeds/[.sh`` adapter, the shell builtin ``[``, or
the independent ``test`` command. The explicit
``WHP_BB_BRACKET_SEED`` override fails closed; normal discovery accepts
only a usable BusyBox provider and never substitutes a generic
standalone bracket executable. Admission verifies BusyBox identity,
the ``[`` applet inventory, matching true/false predicates, and
syntax-error statuses when the final ``]`` is missing or malformed.
The ``--print-seed`` output identifies the multicall executable,
which must be invoked as ``busybox [ expression ]``, not as a bare
shell ``[``. The ``--check`` mode reports optional ``-ef``
support without requiring it on older BusyBox releases. This seed
does not download BusyBox, mandate it on macOS, or add a dependency
to QEMU's native source bootstrap. The fast CI regression checks
adapter recursion, implementation separation, functional predicates
and the rejection of version-banner-only impostors.

The optional ``seeds/brew.sh`` selects an *installed* Homebrew command
before the macOS dependency-provider stage. Explicit ``WHP_BREW_SEED``
and downstream ``WHP_HOMEBREW_BREW`` choices must agree, and
``HOMEBREW_PREFIX`` constrains the validated prefix. No implicit
network download, formula install, or Homebrew bootstrap is performed.
Deliberate ``brew.sh install <formula>`` calls are permitted; installed
artifacts are then checked by the existing host probes. This package
manager is not ``install.sh``, ``pkg-config.sh`` or a MacPorts
alias. The existing formula inventory and one-shot configure-refresh
mechanism retain ownership of dependency changes.

The C preprocessor bridge selects the validated native C compiler driver
and invokes it with ``-E`` (and the selected macOS ``-isysroot``).
``CPP_FOR_BUILD`` is always the callable ``seeds/cpp.sh`` bridge, not a
bare Clang/GCC driver that might compile instead of preprocessing. An explicit
``CPP_FOR_BUILD`` naming a native compiler is admitted via ``WHP_CPP_SEED``,
then normalized to that same bridge; command strings such as ``clang -E``
are rejected because the bridge itself adds ``-E``. Conflicting explicit
``WHP_CPP_SEED`` and ``CPP_FOR_BUILD`` choices fail closed. The native
compiler used for host preprocessing is recorded separately, and target
``CPP`` (including cross-firmware preprocessors) remains untouched. Seed
links and native compiler checks stay bound to the source tree when the bridges
are invoked through symlinks. The ``test-cpp-seed-contract.py`` regression
checks actual driver arguments in both ordinary and SDK-root handoffs.
Old root-level adapter entrypoints are intentionally absent; callers, tests,
and CI use the namespaced paths.

The native ``m4.sh`` seed selects **generic M4**: it accepts explicitly
requested ``WHP_M4_SEED`` or ``M4`` without fallback and otherwise tests
``m4``, ``gm4`` and ``gnum4`` on PATH. It verifies traditional portable
``changequote``, ``define`` and ``dnl`` builtins; a working BSD M4 is a
valid generic provider but cannot satisfy a GNU-only Autotools requirement.

The distinct ``gnum4.sh`` seed is the required GNU M4 provider for Autoconf,
Libtool and libisofs. It accepts ``WHP_GNUM4_SEED``/``GNUM4`` before legacy
``WHP_M4_SEED``/``M4``, failing closed for every invalid explicit choice.
On macOS it checks Homebrew GNU M4 kegs before PATH implementations.
Admission requires GNU M4 >= 1.4.16, working ``patsubst`` expansion,
Autoconf-compatible traces and a frozen-state check. Both seeds reject
recursive adapters and preserve executable paths containing spaces or
apostrophes. Generic M4 identity is never promoted as GNU M4. These host
tools serve source generation, not unconditional QEMU runtime requirements.

The native ``pkg-config.sh`` seed selects a usable ``pkg-config`` or
``pkgconf`` executable for build-machine dependency detection. Explicit
``WHP_PKG_CONFIG_SEED``, ``PKG_CONFIG_FOR_BUILD``, and ``PKG_CONFIG``
are honored in that order; invalid explicit choices fail without falling back
to an unrelated package manager. The seed does not alter the package search
database, Meson target flags, or Homebrew's existing output-normalizing
wrapper. Host-tool preparation selects it only after the dependency provider
has been chosen, and retains the prior optional fallback when no
pkg-config implementation is installed.

Build variable ownership
------------------------

Keep the build-machine tools, QEMU host artifacts and guest firmware
separate. A QEMU guest target is not the host ABI of the emulator.

* ``BUILD_DIR`` holds generated files and bootstrap work; ``PREFIX`` is
  the installation destination. ``WHP_RUNTIME_INSTALL_PREFIX`` opts
  eligible runtime dependencies into that destination.
* ``CC``, ``CXX`` and ``OBJC`` select artifact compiler commands;
  ``CC_FOR_BUILD``, ``CXX_FOR_BUILD`` and ``OBJC_FOR_BUILD`` select
  compilers for programs executed on the build machine.
* ``CFLAGS``, ``CXXFLAGS`` and ``OBJCFLAGS`` carry language-specific
  compilation options; ``CPPFLAGS`` carries preprocessor options.
  ``LDFLAGS`` carries linker options, including driver ABI selectors
  where required; Autotools uses ``LIBS`` for library names.
  Do not propagate QEMU-only language standards or LTO into bootstraps.
* ``PKG_CONFIG`` and ``PKG_CONFIG_PATH`` address host dependency
  metadata; ``PKG_CONFIG_FOR_BUILD`` and ``PKG_CONFIG_PATH_FOR_BUILD``
  address build-machine discovery. MacPorts supplies a default native
  executable without replacing an explicit native override. An explicitly
  empty native search path is retained. ``PKG_CONFIG_LIBDIR`` replaces
  default metadata directories and ``PKG_CONFIG_SYSROOT_DIR`` adjusts
  paths for a sysroot; the QEMU configure fingerprint tracks both.
* ``CMAKE_PREFIX_PATH`` is a CMake package search input, not a compiler
  flag or installation destination. ``JOBS`` controls build parallelism;
  it is not an ABI or a compiler-cache directory setting.

See the upstream `Meson environment-variable reference
<https://mesonbuild.com/Reference-tables.html#environment-variables-per-machine>`_
and `GNU Automake manual
<https://www.gnu.org/software/automake/manual/automake.html>`_
for the underlying build-system conventions.

Bootstrap phase ordering
------------------------

The public launcher resolves ``BUILD_DIR`` and merges the saved configuration
with per-run overrides before validating ``BOOTSTRAP_NATIVE_LLVM`` and the
LLVM-dependent ``WHP_ARM64E_USE_LLD`` selection. Invalid values now fail
before PGO recursion, optional Git/Cargo cache preparation, Ninja/Bash
bootstrap, DTC reconciliation, or a native LLVM build. The linker option
remains irrelevant when native LLVM is disabled. This is an *early policy
check*, not a second compiler ABI probe.

The dependency execution order is host-tool roots, Bash handoff, bootstrap
zlib and managed host tools, optional compiler cache, Ninja, native LLVM
compiler promotion, Libtool tool handoff and archive revalidation, then
QEMU-linked zlib/SDL/JACK and libisofs. The non-LLVM portable path retains
its earlier seed-backed library preparation. Libtool's independent Darwin
linker choice must not overwrite the selected QEMU LLVM linker. Actual
compiler/SDK/ARM64e runtime checks still occur in their owning bootstrap
stages; moving those checks before their tools exist would be unsafe. The
focused phase-order test exercises the isolated POSIX preflight and asserts
that this sequence is preserved without deleting incremental build state.

Independent Python seed and bundled CPython bootstrap boundary
-------------------------------------------------------------

``seeds/python.sh`` is a **pre-managed-Python interpreter selector**.
It accepts an explicit ``PYTHON`` or ``WHP_PYTHON_SEED`` and fails
closed when the requested executable is missing or unusable. Native
host discovery preserves the original macOS architecture-aware Homebrew
paths, then ordinary ``python3``/``python`` PATH discovery, and the
Windows ``py`` launcher as a last-resort locator. Only a resolved
interpreter is returned; ``py`` itself is never passed to Meson.
The check executes isolated Python 3.9+ code and imports the standard
library ``venv`` module; a name, version banner, or recursive adapter
cannot qualify. The seed has no Git or compiler dependencies and does
not fetch/build Python, create venvs, or change global PATH.

The public ``build.sh`` now selects installed Python through that single
seed instead of maintaining a second provider search. It preserves
``WHP_PYTHON_BOOTSTRAP_SEED`` as the root when an installed Python is
admitted. ``BOOTSTRAP_PYTHON=auto`` reuses an installed interpreter,
``BOOTSTRAP_PYTHON=1`` promotes the pinned CPython source build when
``PYTHON`` was not explicitly supplied, and ``BOOTSTRAP_PYTHON=0``
rejects a missing interpreter. Without installed Python, the shell
``menuconfig`` remains usable before any source bootstrap, while a
normal build still reaches the existing ``scripts/bootstrap-python.sh``.
That builder owns the pinned Git revision, independent host C/GNU Make
roots, interpreter install health, cache identity, and rollback.
The bundled Python fork retains its 3.16 development version, updates
PCbuild OpenSSL source/binary tags to 3.5.9, and avoids compiling the
deprecated libffi closure call on modern non-Apple-SDK providers.
The pinned CPython macOS support helpers now prefer subprocess command
capture when available, reserve a private temporary directory in the early
bootstrap fallback, retry failed default SDK probes, and recognize terminal
``-arch`` arguments without requiring trailing whitespace. Legacy bootstrap
compatibility is retained; no new library is required.
CPython's 25 frozen-header rules (including getpath) now generate to a
sibling temporary file and compare contents with POSIX ``cmp`` before
replacing the header. Identical output retains its timestamp, avoiding
unnecessary downstream recompilation after freeze-tool relinks. The
Makefile rule generator emits the same recipes. Changed content still
invalidates consumers; a failed generator preserves the existing header.
Make may repeat the generation check if an unchanged header remains older
than a prerequisite. This does not change the conservative QEMU policy
for reusing build trees across native-source or build-system revisions.
CPython separates command-line help text and rendering into
``Python/config_help.c`` with a private header shared with ``initconfig.c``.
The native Makefile and PCbuild core and freeze-module projects list the new
translation unit. This reduces the initialization source by 377 lines and
isolates future help-text edits from its compilation. No public API or
library dependency is added. Native build validation and compile-resource
measurements remain outstanding; generated parser and AST sources are not
manually split.
CPython's M4 configuration helpers now isolate nested compiler and linker
probe flags using expansion-scoped save prefixes. The curses wide-character
probe uses the common helper, and Zstandard's fallback no longer injects
its compiler flags twice. Autoconf 2.72/GNU M4 1.4.19 passed the isolated
scope test; the checked-in configure was synchronized by targeted edits,
not a complete autoreconf run. Full regeneration and native builds remain
unverified. GNU M4 is a maintainer-time tool, not a new Python runtime
dependency.
CPython uses the canonical host OS to skip 19 Linux kernel UAPI header
checks and five associated direct feature probes on Apple targets, including
CAN constants, AF_ALG, PR_SET_VMA_ANON_NAME and the Linux getrandom syscall.
Linux, Android and other non-Apple systems retain the existing capability
probes; FreeBSD netlink, NetBSD CAN and portable socket/event headers remain
independently checked. This also avoids defining Linux UAPI features from
stray include paths or affirmative cached results on Apple hosts. The
isolated Autoconf 2.72 header policy test passed for eight simulated targets
under POSIX sh and Bash. The regenerated header sections match the checked-in
sections after whitespace normalization. Full autoreconf, native compilation
and elapsed-time measurements remain outstanding.
Its bootstrap checks zlib compression/decompression as well as tomllib
(which requires Python 3.11 or newer for this bundled-runtime check).
SDK and developer-root admission precede cache reuse, with SDK, deployment
and explicit pkg-config/libffi/zlib inputs recorded in the marker. The
managed GLib native machine file names the active Python interpreter and
its cache identity includes Python's executable and runtime version.
Installed Python seed policy remains separate.
The managed POSIX Python bootstrap isolates ambient compiler flags, including
``CFLAGS_NODIST``, ``LDFLAGS_NODIST``, ``EXTRA_CFLAGS``, ``OPT`` and
``ARCHFLAGS``. After configure records the selected ``CFLAGS``, ``CPPFLAGS``
and ``LDFLAGS`` in its Makefile, the launcher unsets those environment values
before compilation and installation to avoid appending them twice. Native
architecture flags remain separately recorded for compile and link commands;
ordinary CPython make-time overrides remain supported outside the managed
bootstrap. Cache schema 9 identifies this corrected handoff. Schema 10
also records explicit pkg-config, compiler search-path and standard-library
provider overrides (SQLite, compression, libffi, readline/editline, curses,
Tcl/Tk and others), distinguishing unset from explicitly empty values.
Changing one of these inputs invalidates reuse without forcing optional
libraries to be installed. This is input identity, not a content hash of
system libraries or pkg-config metadata; in-place provider upgrades may
still require a rebuild.

Python line editing is optional. Schema 11 records the effective
``WHP_PYTHON_READLINE`` backend (auto, default, readline, editline, no) and
``WHP_PYTHON_READLINE_PREFIX``. Auto disables line editing in POSIX host-tool
builds unless explicit provider flags or a prefix are supplied; default
preserves CPython's native discovery. Explicit selections must pass a
runtime backend check. Existing saved default selections remain valid.
``WHP_PYTHON_DBM=auto`` similarly disables native DBM modules in POSIX
builds unless explicit GDBM flags are supplied; default restores CPython's
native backend order and no disables it explicitly. PCbuild keeps its
native defaults. The disabled DBM policy is recorded in the cache identity.
``WHP_PYTHON_HOMEBREW_MPDEC=1`` (or y in menuconfig) opts into a direct
probe of an unlinked mpdecimal keg. By default no provider flags are injected
by this extra probe; CPython's ordinary discovery and explicit flags still work.
Neither policy disables SQLite, SSL, curses or compression modules.
For a local GNU Readline provider, initialize the pinned source and build
it separately with the native compiler and a suitable terminal library::

    git submodule update --init toolchains/readline
    mkdir -p build/readline-native
    cd build/readline-native
    ../../toolchains/readline/configure --prefix="$PREFIX" --enable-shared \
        --disable-static --with-curses --with-shared-termcap-library
    make -j2
    make install

Set ``PREFIX`` to an absolute writable native prefix before configuring.
From the QEMU root, select it with
``BOOTSTRAP_PYTHON=1 WHP_PYTHON_READLINE=readline WHP_PYTHON_READLINE_PREFIX="$PREFIX" ./build.sh``.
The explicit prefix must contain headers and a shared library in lib;
the bootstrap passes provider-specific include/link flags and a runtime
search path only to CPython. Do not combine it with explicit LIBREADLINE
flags. The source remains separately licensed; GPLv3 obligations for
distribution of linked binaries require separate review. The installed
library's in-place upgrades still require a rebuild; the registered pin
does not prove the identity of an independently installed library.

The installed runtime marker and the retained POSIX build-tree identity are
separate. A healthy runtime is reused even after unrelated launcher edits.
On a runtime cache miss, the default prefix's sibling ``.work/build`` can
reuse its successful configuration and native object files when the host,
compiler, SDK, library inputs, archive tools, source path and install prefix
match. Forward revisions containing only modifications to ``Lib/*.py``
(including subdirectories) or documentation may reuse the tree; Make is
told about changed Python sources explicitly, and CPython's Git build-info
object is refreshed. Native, configuration, generated-file, addition or
deletion changes, unavailable history and failed builds take the clean path.
Installation remains staged and health-checked, with rollback on failure.
The persistent tree consumes additional disk space. Custom work directories
and Windows PCbuild retain their one-shot behavior. Set
``WHP_PYTHON_BOOTSTRAP_CLEAN=1`` to bypass both caches (for example after
a library is replaced in place). The installed marker format is unchanged.

When a bundled Python build is needed, the launcher admits and publishes
its root Git before invoking it, even if source refresh was skipped.
Host-tool preparation reuses that selection. Installed-Python menuconfig
still does not require Git. The shared literal seed-bin directory is
published by the AWK phase only, and the later sed promotion starts from
the root sed admitted before Python.

Tests: ``scripts/tests/test-python-seed-adapter.bash``, plus the
existing no-Python menu/fallback and Windows launcher tests. The
``python-bootstrap-fallback.yml`` workflow runs the seed regression
before the bundled-Python checks. No second Python build stage exists.
Managed Perl fork and independent interpreter seed
-------------------------------------------------

The pinned ``toolchains/perl`` gitlink references the
``retrochristian5000/perl`` fork on ``main``. A working preinstalled Perl selected by ``seeds/perl.sh`` remains the
bootstrap root. The managed Perl stage now runs **before** managed
Automake/Autoconf, so their source-generation steps can use the validated
managed interpreter where available. The original interpreter remains
``WHP_PERL_BOOTSTRAP_SEED`` after promotion, avoiding any self-dependency.

Perl's generated ``Configure`` is question-driven when invoked without
options, but the managed build must never require a user to answer its
prompts. QEMU invokes it with ``-des`` (defaults, exit after configuration,
terse output), disconnects stdin from the terminal, and bounds the
configuration subprocess with a timeout. The pinned Perl source is currently
a development series (``PERL_VERSION=45`` in ``patchlevel.h``): its
default confirmation would otherwise **reject** that release, even under
``-des``. QEMU reads the staged source's ``PERL_VERSION`` before
Configure and explicitly supplies ``-Dusedevel`` only for odd-numbered
development series. Stable even-numbered series do not receive development
consent. Unknown source version formats fail rather than guessing.

The staged source tree is reconstructed on cache invalidation, so previous
``config.sh`` answers cannot silently become defaults for a different
revision or toolchain. The bootstrap marker schema changes when this
configuration policy changes. ``scripts/tests/test-perl-configure-unattended.py``
checks both development and stable option selection, noninteractive stdin,
failure propagation, and bounded configuration execution.

``scripts/ensure-perl.py`` reconciles the recorded submodule commit and
stages a Git archive under ``$BUILD_DIR/bootstrap/perl/source``, leaving
the source checkout alone. Perl's own generated POSIX ``Configure`` is
run with the native compiler and a private
``$BUILD_DIR/deps/perl`` prefix; its ordinary Makefile builds the
self-hosting miniperl/full interpreter. The install stage includes Perl's
matching core modules rather than promoting a binary alone. The final
``bin/perl`` must execute ``use strict``, ``warnings`` and
``Config`` and report the native host OS. Compiler/SDK/bootstrap-seed,
source revision and Make identities enter the incremental cache marker.

**Installed Perl CORE header contract:** A working ``bin/perl`` and
``Config.pm`` are not sufficient for later native Perl C/XS consumers.
Before writing the successful bootstrap marker, ``scripts/ensure-perl.py``
queries the installed interpreter's ``Config{archlibexp}`` and confirms its
``CORE`` directory resolves **inside** ``$BUILD_DIR/deps/perl``.
The managed prefix must contain ``EXTERN.h``, ``perl.h``, ``XSUB.h``,
``config.h`` and ``embed.h``. Header symlinks must also resolve within the
managed prefix. A test C translation unit includes the
public C/XS headers and is compiled to an object with the selected native
compiler, Perl's installed ``Config{ccflags}``/``Config{cppflags}`` and
the selected macOS SDK. A missing or incompatible native system/header
dependency is therefore reported at Perl promotion, not later when an
optional native Perl C/XS consumer is compiled. Installed Perl configuration is queried without inherited
``PERL5LIB`` or ``PERLLIB``, so the external seed cannot supply false
header provenance. The failing compile is logged under
``$BUILD_DIR/bootstrap/perl/header-compile.log``.

The same short header compilation runs when reusing a cached managed Perl
installation. A passing cached installation is **not** rebuilt; a broken
installed header fails clearly rather than being silently accepted. The
existing fingerprint schema remains unchanged, so adding this validation does
not force unrelated Perl/LLVM/toolchain rebuilds. The installed header probe
checks compilation, **not** Perl embedding or ``libperl`` linking:
``-Uuseshrplib`` is the intentional managed Perl build policy.
``seeds/perl.sh`` remains an interpreter-only bootstrap root: it does
not require the system Perl development headers needed by optional XS builds.
Run ``python3 scripts/tests/test-perl-core-headers.py -v`` for isolated
success, missing-header, wrong-prefix, and incompatible-header fixtures;
``managed-perl.yml`` runs them on Linux and macOS with the existing
native Perl build job.

Before managed Automake and Autoconf, ``BOOTSTRAP_PERL=auto`` attempts
this fork on macOS and keeps the original Perl seed on failure. ``BOOTSTRAP_PERL=1``
requires the managed interpreter; ``BOOTSTRAP_PERL=0`` disables
promotion. Auto on other supported hosts retains the original seed unless
explicitly forced. A successful build exports ``PERL``, promotes
``WHP_PERL_SEED``, and places the managed Perl directory ahead of PATH
for the later Autotools stages and other host consumers without changing
the independent root interpreter. The native Perl stage depends on seed
Git, seed Make, an existing C compiler, and the original Perl/AWK/sed
host tools, **not** the managed Autotools tools; moving it earlier does not
create an Autoconf/Automake/Perl cycle.

``scripts/tests/test-perl-bootstrap.py`` checks source pinning,
bootstrap order, interpreter semantics, and the preserved seed.
The QEMU Perl gitlink was initially advanced to fork commit ``462201979e87f7ee5c7012616c6511ec5039151d``,
which includes the two older ``configure.gnu`` updates and the
C-portability repair in ``Configure``: the ``getenv("PATH")``
NULL guard and bounded, NUL-terminated locale-name copy. It also
provides ``t/porting/configure_c_portability.t``. On a gitlink
change, ``SOURCE_REVISION`` changes the Perl bootstrap cache marker:
the managed Perl must rebuild from the new pinned source, without
a global toolchain reset. An already-initialized local Perl checkout
is reconciled by the established ancestry/dirty-tree protections.

``.github/workflows/managed-perl.yml`` exercises native builds on
macOS/Linux when CI runs and now runs the pinned fork's five
C-portability regression checks with the newly built interpreter.
It confirms the checked-out gitlink matches the QEMU tree and refuses
false-positive TAP output. A pushed gitlink is source integration, not
proof of runtime portability until both native CI runners pass.

Perl Configure platform-hint and effective-result audit
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The Perl fork uses **metaconfig** (``Configure``), not the GNU
``configure.gnu`` compatibility wrapper or Autoconf. The managed build
continues to call ``/bin/sh ./Configure -des``. The Perl fork's POSIX
shell control-flow repairs are separate: generated ``Configure`` now aborts
if ``UU`` cannot be created, entered or cleaned, rather than continuing in
the source checkout. Its portable-mode ``for`` loop also preserves tool
paths explicitly chosen with ``-D``/``-U``, including the admitted native
``ar``. Only automatically discovered tool paths are shortened to basenames.
This fixes a real Linux CI failure where ``config.sh`` contained ``ar='ar'``
despite QEMU having selected ``/usr/bin/ar``. The optional ``configure.gnu`` frontend processes its
original option count in a bounded ``while`` loop, rejects missing operands
and passes each quoted assignment directly (no ``eval``). QEMU's normal
managed bootstrap **does not switch** to that GNU-style frontend.
``t/porting/configure_shell_control_flow.t`` and the offline
``scripts/tests/test-perl-configure-control-flow.py`` cover these guards
without an interactive Configure run. It now provides
``-Dld=<selected native C compiler>`` as well as the existing explicit
``-Dcc``, ``-Dar``, ``-Dfull_ar``, and ``-Dranlib``, rather than
allowing a default ``ld`` driver to select another toolchain family.

Perl's regular ``Configure`` -> ``Makefile.SH`` -> ``make_ext.pl`` route
retains its legacy Makefiles rather than forcing every platform onto GNU Make.
The extension builder now treats a selected executable pathname with spaces
as one command, while preserving legacy ``MAKE="nmake -nologo"``-style
arguments. After miniperl is removed during cleanup, generated
``realclean.sh``/``veryclean.sh`` fallback scripts reuse that same selected
Make implementation even for ``Makefile.old``, quote all shell arguments and
fail closed when they cannot enter the intended extension directory. This
protects nonstandard native tool prefixes without bundling an extra Make
program or changing older platform Makefile dialects. QEMU validates these
boundaries before compilation with ``test-perl-makefile-compat.py``.

The updated ``hints/darwin.sh`` in the Perl fork confines historical
``/usr/include/stdint.h`` checking to Darwin 1.x, the obsolete
``-no-cpp-precomp`` probe to Darwin 1--8, and the broken
``poll()`` workaround to Darwin 8 (macOS 10.4). Modern Darwin must
allow Perl ``Configure`` to detect ``poll()`` normally against the
actual SDK. The hints now supply ``ranlib`` only when unset, leaving
explicit native indexers intact. The fork regression is
``t/porting/darwin_hints_portability.t``; the existing
``configure_c_portability.t`` remains distinct and unchanged.

After ``Configure`` completes, ``scripts/ensure-perl.py`` parses only
the required generated ``config.sh`` shell assignment values **as
text**: it does not source/evaluate that file. It confirms the actual
installation prefix, compiler, compiler-driven linker, archiver and
``full_ar`` agree with the selected native roots; Linux/FreeBSD/Darwin
host OS names remain distinct. Perl's archive probe may legitimately
implement ``ranlib`` as ``<selected ar> s`` or ``<selected ar> ts``,
but a foreign indexer is rejected. The selected bootstrap C/link flag
tokens must survive the OS hints and metaconfig probes; additive native
hints are allowed. ``scripts/tests/test-perl-configure-unattended.py``
has positive and negative cases, including malformed, duplicated,
wrong-prefix, foreign-tool and dropped-flag configurations.

The Perl cache fingerprint schema was raised for the new
compiler-driven-linker contract. This intentionally rebuilds *Perl only*
when needed; it does not reset LLVM, the native compiler, the seed Perl,
or unrelated source work. The pinned Perl gitlink has now advanced to fork commit
``28262752ac157036a5f614fde11621a857eea7e2``, which includes
these Darwin hints and the regression. The existing
``.github/workflows/managed-perl.yml`` checks it with the pinned source
on Linux and macOS when those jobs run. These source/static checks do
not establish a successful native macOS or FreeBSD full build.

Worktree identity and POSIX shell ``-ef`` compatibility
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The same-file ``test``/``[`` primary ``file1 -ef file2`` is standardized
by POSIX.1-2024, but earlier POSIX.1-2017 shell implementations do not
have to implement it. ``seeds/[.sh --check`` diagnoses the external
utility only; it does **not** qualify the current shell's builtin.
The shared Git worktree guard uses ``whp_same_directory`` to accept
identical path spellings without an extension, distinguish a genuinely
different filesystem object (status 1), and reject unsupported/error
conditions (status 2) without weakening the APFS/HFS+ inode safeguard.
Directory aliases are admitted only when the executing shell's ``-ef``
test proves they are the same object, or on Darwin when native BSD
``/usr/bin/stat -L -f '%d:%i'`` supplies matching device/inode identities.
The ``-L`` matters because BSD stat otherwise examines a symlink itself.
This fallback runs only when the executing shell lacks ``-ef``; malformed
or unavailable identity data fails closed rather than guessing from path
spellings. GNU ``stat -c`` is not assumed on macOS. The regression test
covers distinct and symlink-alias paths and checks Darwin's BSD stat
independently even when its shell supports ``-ef``.

Perl native dependency inventory (macOS and other Unix hosts)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Perl prerequisite ordering must distinguish **managed builds** from
**bootstrap roots**. The pre-Perl phase prepares bootstrap zlib when managed
Git is requested, while it *selects and validates* seed GNU Make, Git, C,
shell, Python, and on macOS xcrun/SDK. The pinned GNU Make fork cannot be
promoted here: its current maintainer-source build requires Automake and
Autoconf, which run after Perl. Forcing that promotion earlier would create
a new cycle. GDBM/DBM and other optional Perl extensions likewise should
not be built unconditionally. ``ensure-perl.py`` now verifies that the
selected GNU Make actually advertises GNU Make before reconciling Perl's
source, rather than trusting executable permission alone.

The ordering is deliberately two-level: ``build.sh`` selects the
independent AWK/cp/grep/sed/Git/Make/compiler and (on macOS) xcrun/SDK
roots before it sources ``host-tools.sh``. That stage prepares Git's zlib
if needed, then attempts managed Perl using its original Perl seed. Inside
``ensure-perl.py``, native compiler/SDK/Make and the independently
validated ``ar -> ranlib`` pair are checked **before** reconciling the
pinned Perl source. A missing archiver cannot cause an unnecessary source
fetch, and Perl never depends on the later managed Automake/Autoconf,
Gawk, Make, Ninja, Bash or LLVM promotions. This ordering does not add
extra archive probes to the hot-path shell launcher.


This inventory separates Perl's own requirements from QEMU's bootstrap
policy. It is not a request to install every tool or library listed below.

* **QEMU wrapper and source roots (mandatory in this workflow):**
  Python 3 executes ``scripts/ensure-perl.py``; a working Git seed
  reconciles ``toolchains/perl`` and supplies ``git archive``; an existing
  independent Perl seed is resolved by ``seeds/perl.sh``. The wrapper also
  needs a writable build directory and a native GNU Make selection. Its
  source staging uses Python's standard-library ``tarfile`` and ``fcntl``
  locking on supported Unix hosts, not an external tar executable.

* **Perl configure/build roots (mandatory):** a POSIX shell (QEMU invokes
  ``/bin/sh``), an appropriate native C compiler/linker, working C system
  headers and libraries, and Make. Perl's ``Configure`` performs Unix
  utility probes and shell commands, so basic tools such as ``sed``,
  ``grep``, ``awk`` and file utilities must be functional. QEMU already
  selects separate host seeds for those early tool families. The exact
  auxiliary command set should be verified from the pinned ``Configure``
  and its generated ``config.sh`` rather than guessed from modern
  Autoconf dependency lists. Perl's ``miniperl`` is built from source;
  neither managed Autoconf nor managed Automake is needed to create it.

* **Portable executable lookup:** ``seeds/which.sh`` provides an
  opt-in POSIX-shell ``which`` implementation for bootstrap diagnostics
  and seed-tool discovery. It needs no external ``which``, Python, or
  managed tool, and handles ordered ``PATH`` components, executable-only
  matching, ``-a``, ``-s``, and direct pathname checks. ``--print-seed``
  reports the physical seed script. It is not globally prepended to ``PATH``:
  existing POSIX seed selectors should retain the shell's faster ``command -v``
  for functions, builtins, and early executable resolution.

* **Optional installed GNU Binutils ar seed:** the case-sensitive
  ``seeds/GNUar.sh`` identifies the GNU implementation independently of
  generic ``seeds/ar.sh`` and LLVM's ``seeds/llvm-ar.sh``. It accepts
  only an installed archiver identifying itself as ``GNU ar (GNU Binutils...)``;
  a filename ``ar`` or ``gar`` alone does not prove its identity.
  ``WHP_GNU_AR_SEED`` explicitly selects a provider and fails closed if
  invalid; it does not inherit ``WHP_AR_SEED``, ``AR_FOR_BUILD``, target
  archivers, or the managed LLVM toolchain. On macOS the discovery checks
  native Homebrew Binutils ``gar`` and MacPorts locations before PATH,
  and cannot silently use Apple's or LLVM's incompatible provider.

  ``--print-seed`` and ``--check`` reuse the **existing native archive
  compatibility test** in ``seeds/ar.sh``: compile, archive, incremental
  replace, index, link, and run. ``--print-candidate`` is an inexpensive
  GNU-identity lookup, not an admission proof. Ordinary archive operations
  forward to the selected executable without compiling again. This optional
  seed never installs Binutils and never promotes itself to the generic
  ``AR_FOR_BUILD``. A caller can deliberately choose the result using
  ``WHP_AR_SEED=$(/bin/sh seeds/GNUar.sh --print-seed)``, but must still
  validate the chosen ``ranlib``, ``nm``, and (for LTO) GCC plugin family.
  Native-object admission alone does not prove GNU LTO plugin compatibility.
  ``sh scripts/tests/test-GNUar-seed.sh`` covers rejection, provenance,
  forwarding, symlinks and the native probe on Linux/macOS runners.

* **Native LLVM bootstrap archive provider policy:** the POSIX helper
  ``scripts/whp-build/native-archive-pair.sh`` is invoked **after** the
  installed-toolchain cache check, not for every QEMU configuration or guest.
  With ``WHP_NATIVE_LLVM_ARCHIVE_PROVIDER=auto``, Clang-preferring builds
  attempt a validated installed LLVM ``llvm-ar``/``llvm-ranlib`` pair,
  and GCC-preferring builds attempt GNU Binutils ``ar``/``ranlib`` from
  a coherent installation. If the complete preferred pair does not work,
  auto retains the existing native ``seeds/ar.sh`` and ``ranlib.sh``
  fallback. Compiler identity is only a preference; **both** tools must
  pass native object, archive indexing, link and execution checks.

  ``WHP_NATIVE_LLVM_ARCHIVE_PROVIDER=native|gnu|llvm`` forces the
  indicated provider; a forced unavailable or broken provider fails without
  switching. An explicit ``WHP_AR_SEED``, ``AR_FOR_BUILD``,
  ``WHP_RANLIB_SEED``, or ``RANLIB_FOR_BUILD`` retains the native
  validation path in auto mode. Explicit ``WHP_GNU_AR_SEED`` or
  ``WHP_LLVM_AR_SEED`` selects the specialized family in auto mode,
  and conflicts among explicit families fail rather than being silently
  overridden. No new managed source bootstrap or package installation is
  introduced, and QEMU artifact ``AR``, guest toolchains and Perl remain
  distinct. GNU/LLVM LTO plugin interoperability is not inferred from a
  passing native object probe.

* **Optional installed LLVM archive seed:** ``seeds/llvm-ar.sh`` discovers
  a working preinstalled native ``llvm-ar``, prioritizing the LLVM archiver
  adjacent to the selected host C compiler. It also supports an explicit
  ``WHP_LLVM_AR_SEED`` selection and typical version-suffixed binary names.
  Admission compiles two native objects through ``seeds/cc.sh``, checks
  member contents and incremental replacement, and links an executable
  from the indexed archive. If no installed LLVM archiver works, this
  optional seed reports unavailability; it does not trigger a managed
  LLVM build or replace ``seeds/ar.sh`` or ``seeds/ranlib.sh``.
  A caller may explicitly select the result, for example with
  ``WHP_AR_SEED=$(/bin/sh seeds/llvm-ar.sh --print-seed)``, but must retain a
  separately validated matching ranlib/NM family where its build requires
  those tools. The existing macOS coherent LLVM archive-trio selection
  remains authoritative.

* **Optional installed LLVM archive indexer seed:** ``seeds/llvm-ranlib.sh``
  is intentionally distinct from the general native ``seeds/ranlib.sh``
  (which also accepts Apple and GNU implementations). It requires an
  installed ``llvm-ar`` selected through ``seeds/llvm-ar.sh``, identifies
  an LLVM ``llvm-ranlib`` implementation by its real ``--version``,
  and requires the same LLVM **major** version for both tools. This is an
  explicit *installed-tool capability*, never a dependency on the unfinished
  managed LLVM build. An explicit ``WHP_LLVM_RANLIB_SEED`` is authoritative:
  an invalid, non-LLVM, wrong-version or non-indexing override fails rather
  than falling back to a different ranlib.

  Admission compiles a native object through ``seeds/cc.sh``, creates a
  deliberately *unindexed* LLVM archive with ``llvm-ar rcS``, requires
  ``llvm-ranlib`` to change its checksum, and links/runs the member using
  the same host compiler and selected SDK. The ``llvm-ar`` executable name
  cannot be used in place of the ``llvm-ranlib`` name: some LLVM tools are
  multicall binaries whose behavior depends on ``argv[0]``. GNU
  ``ranlib --plugin`` flags are rejected, not silently ignored.
  This verifies native objects and indexing, **not** LLVM bitcode,
  cross-target archives, or GNU LTO plugin interoperability.

  ``llvm-ar.sh --print-candidate`` exposes only a quick version-identified
  installed candidate for forwarded LLVM ranlib operations; it does *not*
  certify native archiving. ``--print-seed`` and ``--check`` still
  perform the full pair admission. Regular archive invocations forward
  without repeated compiler/link probes. Both optional LLVM seeds leave
  ``WHP_AR_SEED``, ``WHP_RANLIB_SEED``, the Perl bootstrap and generic
  ``AR_FOR_TARGET``/``RANLIB_FOR_BUILD`` assignments untouched.
  Diagnostics use the existing ``WHP_ARCHIVE_VERBOSE=1`` convention.
  The isolated regression is
  ``sh scripts/tests/test-llvm-ranlib-seed.sh``; the lightweight
  Linux/macOS workflow is ``.github/workflows/llvm-archive-seeds.yml``.
  This workflow does not rebuild managed Perl or LLVM.

  The two native archive seeds share an opt-in provenance/forwarding trace::

    WHP_ARCHIVE_VERBOSE=1 /bin/sh seeds/ar.sh --check
    WHP_ARCHIVE_VERBOSE=1 /bin/sh seeds/ranlib.sh --check
    WHP_ARCHIVE_VERBOSE=1 /bin/sh seeds/llvm-ar.sh --check

  When an installed LLVM tool is not available, the second command reports
  that optional seed as unavailable rather than bootstrapping LLVM. The
  diagnostics distinguish the **provider** (explicit override, compiler
  sibling, Apple xcrun, or host utility), the resolved **executable**, and
  whether the expensive native archive-and-execute probe ran. A successful
  verbose ``--check`` identifies the selected ``cc.sh`` compiler, host
  kernel/architecture, and the verified compile, archive, replace, index,
  link and execute sequence.

  For a forwarded archive command, ``WHP_ARCHIVE_VERBOSE=1`` adds the
  selected executable, operation, archive argument, and argument count to
  standard error while retaining exactly the normal command exit status
  and standard output. The message explicitly says ``native-probe=no``
  and ``admission=not-repeated``: forwarding deliberately does **not**
  recompile probe objects for every archive action. Run ``--check`` or
  ``--print-seed`` at the selection boundary to establish admissibility.
  ``--print-seed`` always emits only the selected executable on stdout
  so shell command substitutions remain usable. The switch accepts only
  ``0`` (default) or ``1``, and an invalid value fails closed.
  Failed native ``ar`` and ``ranlib`` probes always identify the failing
  step, executable and exit status even with verbosity disabled. Compiler,
  archiver and linker stderr is preserved as a bounded 20-line excerpt on
  failure instead of disappearing into ``/dev/null``. Successful probes
  remain quiet by default; verbose ranlib selection also identifies the
  provider and whether an admission check was performed.

  These checks prove the archive can hold objects produced by the selected
  **native host compiler** and successfully link/run a host executable;
  they are not a claim of target ELF/COFF portability, ARM64e-specific
  code generation, ThinLTO/plugin interoperability, or compatibility with
  an unrelated C compiler. The QEMU macOS wrapper can subsequently select a
  coherent ``AR/RANLIB/NM`` trio beside its compiler; report and validate
  that final trio separately rather than assuming the early ar seed dictates
  the later QEMU host archiver.

* **Native archiver and archive indexing:** ``seeds/ar.sh`` verifies a
  selected host ``ar`` by compiling a native object, creating an archive,
  listing its member, extracting it, and comparing the original bytes.
  ``seeds/ranlib.sh`` indexes an archive created with that same validated
  archiver and verifies it can link. On macOS both select tools through the
  existing Xcode/CLT resolver. Explicit invalid overrides fail closed.
  Managed Perl passes ``-Dar``, ``-Dfull_ar`` and ``-Dranlib`` to
  ``Configure``, verifies that the generated Makefile uses the selected
  native archiver, and records the tool paths in its incremental marker.
  No unbuilt LLVM, managed Autotools, or guest-target archive utility is
  needed for either seed.

  **Configuration ownership:** after Perl selects its admitted native ``ar``,
  ``ensure-perl.py`` passes that exact path as ``WHP_AR_SEED`` to the
  ``ranlib.sh`` pair probe. It does not ask the indexer to discover an
  unrelated archive tool. Perl ``Configure`` receives explicit ``-Dar``,
  ``-Dfull_ar`` and ``-Dranlib`` values; the generated ``config.sh``
  and Makefile remain validated against those paths. This preserves
  archive-index capability testing without a second provider decision.

  When rebuilding the optional PowerPC GNU Binutils/GCC source toolchain,
  ``TOOLCHAIN_HOST_AR`` and ``TOOLCHAIN_HOST_RANLIB`` take precedence;
  otherwise ``WHP_AR_SEED`` / ``WHP_RANLIB_SEED`` are reused, then
  ``AR_FOR_BUILD`` / ``RANLIB_FOR_BUILD``, then host discovery as a
  last resort. Archive and indexer paths are frozen before either source
  ``configure`` changes the working directory or PATH. The same choices
  are passed as ``AR``/``RANLIB`` and ``AR_FOR_BUILD``/
  ``RANLIB_FOR_BUILD`` to that *host* configure lane; target-specific
  ``AR_FOR_TARGET`` and ``RANLIB_FOR_TARGET`` remain explicitly isolated.
  A valid executable selection does not waive later archive/ABI checks.

  Set ``WHP_PERL_VERBOSE=1`` to print phase labels, working directories,
  exact subprocess argument vectors, log locations, and completion status
  to stderr without contaminating the printed interpreter path. Successful
  Configure, compilation and installation output is retained separately in
  ``$BUILD_DIR/bootstrap/perl/{configure,compile,install}.log``; failures
  include the exit status, log path and final 20 output lines in the error.
  These files remain available after a failed bootstrap and are replaced
  on the next actual rebuild. ``WHP_PERL_VERBOSE`` accepts only ``0``
  (default) and ``1``. Use it with ``WHP_ARCHIVE_VERBOSE=1`` to trace
  the full native archive-tool selection through Perl.

  The later QEMU ``whp_archive_toolchain_smoke`` verifies the *effective*
  host ``CC/AR/RANLIB/NM`` family, including the macOS wrapper's coherent
  LLVM trio or Apple fallback. It now links and **runs** a C program against
  the indexed archive in addition to inspecting native symbols. This catches
  a compiler capable of creating objects whose linker cannot consume the
  selected archive format. With ``WHP_ARCHIVE_VERBOSE=1``, successful
  validation prints the exact four executable selections to standard error;
  broken linking reports the specific ``link native host executable`` or
  ``run native host executable`` stage. The regression suite includes a
  compile-only compiler that must fail this probe.

* **macOS-only tool-dispatch seed:** ``seeds/xcrun.sh`` verifies that
  the selected Apple ``xcrun`` resolves both the macOS SDK and a native
  Clang executable within the selected developer root. Admission uses
  ``--no-cache``, validates SDK headers and explicit SDKROOT, and rejects
  compiler symlinks escaping Xcode/CLT. A broken system dispatcher does
  not fall back to PATH. Ordinary invocation preserves xcrun arguments,
  exit status and caching. See https://keith.github.io/xcode-man-pages/xcrun.1.html.
  ``build.sh`` selects it once before the Apple SDK
  and host compiler; the shared developer-tool resolver honors
  ``WHP_XCRUN_SEED`` instead of independently choosing a different
  dispatcher. On non-Darwin systems ``--check`` reports not applicable,
  and the normal build never requires ``xcrun``. An explicit unusable
  seed fails closed instead of switching to an unrelated tool on PATH.
  This seed depends on the Apple developer installation, not on QEMU's
  managed LLVM, Make, Perl, or Autotools.

* **macOS toolchain boundary:** selected Xcode/Command Line Tools,
  ``DEVELOPER_DIR``, ``SDKROOT``, the native compiler, architecture
  flags, and system headers must agree. Record the resolved SDK and compiler
  alongside ``cc``, ``ccflags`` and ``ldflags`` in the generated
  Perl configuration. An arbitrary ``CFLAGS`` or ``LDFLAGS`` inherited
  from QEMU's target compiler must not override Perl's native settings.
  Test on macOS arm64 separately from QEMU's arm64e target/compiler tuning:
  do not assume that a host-native Perl must be compiled with arm64e.

* **Optional libraries and extensions:** system and third-party choices
  (for example GDBM/DBM backends, dynamic loading, compression modules,
  locale facilities and thread support) depend on Perl's detection results
  and the requested modules. They must not be promoted to unconditional
  bootstrap dependencies without a failing required feature test. The
  Perl macOS documentation specifically warns that non-system library
  locations can cause incompatible linkage or ``dyld`` failures.
  A source build may use system-provided libraries instead of a Homebrew
  fork; any selected external library must match the native architecture.

* **Test-only or downstream tools:** ``make test`` exercises much more
  than the minimal ``make perl`` and ``make install`` path. QEMU's
  managed Automake, Autoconf, LLVM and other consumers follow Perl in the
  graph and should not be treated as its prerequisites. External ``[``
  and ``test`` are diagnostic alternatives to shell builtins; the closing
  ``]`` is an argument, not another executable or dependency.

For a failed macOS build, preserve the first failing ``Configure`` probe,
the staged ``config.sh`` and ``config.log`` if produced, the exact compiler,
SDK and resolved library locations, and the first ``make`` failure. The
incremental bootstrap marker alone records the *requested* inputs, not every
library or command Perl actually discovered. Verify reuse separately from
full native compilation; a successful no-op cache hit cannot establish
that a fresh build succeeds.

GNU Awk seed versus generic AWK seed
----------------------------------------

QEMU selects a **generic POSIX-compatible AWK** through
``seeds/awk.sh`` before source refresh, menuconfig and Python
bootstrap. Its auto-provider order prefers native ``/usr/bin/awk``
or ``/bin/awk`` before GNU ``gawk``; a working GNU Awk is still
a valid generic AWK provider when explicitly requested or as fallback.
The generic seed's field/array/regex tests do **not** establish GNU Awk
identity. Keeping ``gawk`` behind native AWK prevents accidental
provider promotion at the pre-Python boundary.

``seeds/gawk.sh`` separately selects a **GNU-only host tool** through
``WHP_GAWK_SEED`` or ``GAWK``, then discovers an installed ``gawk``
or a proven GNU ``awk``. It checks both the GNU Awk version identity
and working GNU-only ``asorti()`` and ``gensub()`` operations;
a banner-only shim, BSD AWK, mawk, nawk or the generic AWK bridge cannot
qualify. ``--print-seed`` and ``--check`` are independent of the
managed Gawk source build. ``WHP_GAWK_LOCKED=1`` forwards calls to
the previously admitted ``WHP_GAWK_SEED`` without repeated probes,
but rejects missing/recursive adapter paths. GNU Awk remains an
**optional capability** until an actual GNU-only caller requires it.

The post-Automake, pre-Autoconf ``BOOTSTRAP_GAWK`` source path now
builds the pinned ``toolchains/gawk`` revision using the preserved
``WHP_AWK_BOOTSTRAP_SEED``, avoiding an AWK self-bootstrap cycle.
On successful promotion, it continues the established ``AWK`` /
``WHP_AWK_SEED`` compatibility behavior while also publishing
``GAWK``, ``WHP_GAWK_SEED`` and ``WHP_GAWK_LOCKED`` for
GNU-only consumers. The generic early selection never requires
installed Gawk or a Gawk fork build, and no unrelated global
``PATH`` alias is created. Behavioral isolation is guarded by
``scripts/tests/test-gawk-seed-adapter.bash`` and the existing
``scripts/tests/test-gawk-bootstrap.py``.

Managed Gawk fork and AWK bootstrap boundary
-------------------------------------------

The pinned ``toolchains/gawk`` gitlink references
``https://github.com/retrochristian5000/gawk.git``. A functional host
``seeds/awk.sh`` selection is needed **before** Python, source menus,
Autotools, GNU Make and later toolchain builds can run. That seed must not
be removed or replaced with an unbuilt Gawk executable. QEMU retains its
identity in ``WHP_AWK_BOOTSTRAP_SEED`` and uses it when compiling Gawk.

After the initial Automake phase, but before managed Autoconf, ``scripts/ensure-gawk.py`` can
initialize the **pinned** fork, stage it into
``$BUILD_DIR/bootstrap/gawk/source``, configure a native-only host build,
compile ``support/libsupport.a`` and the ``gawk`` executable using the
selected native C compiler and GNU Make, and install only the validated
binary under ``$BUILD_DIR/deps/gawk/bin/gawk``. The fork contains generated
Autoconf/Automake inputs and Bison-generated C files; the helper preserves
these for tool-only builds rather than requiring documentation/extension
installation. Gawk therefore has no build-time edge to managed
Autoconf or Automake, and uses the preserved seed GNU Make and AWK. Keeping
its stage after Automake is a minimal reordering, not a new prerequisite
for Automake or Autoconf; automatic failure still retains the native seed. Its marker includes actual source revision, root seed,
compiler, GNU Make, macOS SDK and selected bootstrap flags. Cache reuse
requires both matching identity and a passing executable semantics probe.

``BOOTSTRAP_GAWK=auto`` tries the fork on macOS before managed Autoconf,
falling back to the unchanged host AWK seed if it cannot build.
``BOOTSTRAP_GAWK=1`` explicitly requires the pinned fork, and
``BOOTSTRAP_GAWK=0`` retains the system seed. On other hosts, automatic
mode retains the host seed unless explicitly forced. Successful promotion
sets ``AWK`` and ``WHP_AWK_SEED`` to the built executable; the existing
locked ``seed-bin/awk`` bridge provides the same implementation to
literal ``awk`` commands. The original seed is preserved separately
to prevent a circular Gawk build dependency. No guest-target compiler,
architecture, or Apple platform SDK is used to build native Gawk.

The pinned Gawk fork is a real dependency rather than a substitute for
the native seed. If its generated files become outdated or absent, an
explicit forced build fails visibly; it does not silently fetch external
dependencies or make a new upstream source pin. The policy regression is
``scripts/tests/test-gawk-bootstrap.py``, with a focused macOS/Linux
native-build job in ``.github/workflows/managed-gawk.yml``.

The host bootstrap is split into phases rather than one flat dependency list.

**Seed/tool phase:** ``seeds/cc.sh``, ``seeds/cpp.sh``, and ``seeds/cxx.sh``, seed GNU Make, seed AWK,
seed sed, seed Git, and Python form the bootstrap roots. Without native LLVM, the low-dependency order is
``seed Git -> Bash handoff -> bootstrap-zlib -> managed Perl -> Automake ->
managed Gawk -> Autoconf -> managed sed -> managed Make -> managed Git ->
Ninja``. The root Perl seed is selected before managed Perl and remains
available for rebuilding it. With ``BOOTSTRAP_GIT=0``, the Git-only zlib
stage is skipped. With native LLVM enabled, seed Git is used for all initial
source reconciliation and sccache, Ninja and Bash acquisition. Managed Git
and its private zlib are deferred until native LLVM and optional gettext
are ready. QEMU still resolves its separate artifact zlib after native LLVM. Independent small sources
are prepared before larger trees when their own prerequisites are satisfied;
size never overrides required dependency edges. These generators and host
tools are resolved before the optional native LLVM compiler build.

The seed GNU Make identity is established before the Python fallback and
exported through both ``MAKE_CMD`` and ``MAKE``. The build's visible seed
diagnostics use generic lowercase role names: ``QEMU seed awk:``,
``QEMU seed grep:``, ``QEMU seed sed:``, ``QEMU seed make:``,
``QEMU seed cc:``, ``QEMU seed cpp:``, ``QEMU seed ld:``, and ``QEMU seed git:``.
The Git seed is selected by ``seeds/git.sh --print-seed`` before the parent
source updater invokes any Git command. Both the pre/post-update HEAD checks
and the updater use that exact executable, and its selected path is logged as
``QEMU seed git:``. When source refresh is disabled or skipped, the same
selector runs once immediately before host-tool preparation instead; a
shell-only ``menuconfig`` invocation does not require Git. The downstream
managed Git promotion does not reselect the seed. A caller's GIT is
admitted as the root candidate when no explicit WHP_GIT_SEED is given;
the validated seed is then exported as active GIT before any source
consumer runs. Inherited GIT_EXEC_PATH does not redirect its helpers.
The native C++ root is resolved before any managed host dependency in both
LLVM and non-LLVM lanes, but only the non-LLVM lane publishes automatic
artifact compiler defaults. The independent CXX_FOR_BUILD remains
available after LLVM promotion.
These role labels do not assert the tool's brand. The current QEMU and
maintainer-tree Make consumers still validate GNU Make where their source
contracts require it; changing the label does not pretend an unverified
non-GNU implementation will build those trees. Validated AWK and sed seeds are
available before Python and Automake; AWK also precedes the shell menu and
parent source-refresh steps. The seed Git boundary materializes
the pinned zlib source and Git fork. In the non-LLVM lane bootstrap zlib
uses seed GNU Make and ``CC_FOR_BUILD``. In the native LLVM lane, the
same isolated zlib role uses the newly admitted compiler after LLVM. If host zlib is insufficient or the
WHP fork is forced, its isolated ``deps/git-zlib`` prefix is later used
by managed Git. Git's ``ZLIB_PATH`` thus remains independent of both
the managed Git being built and the subsequent QEMU artifact zlib.

Ninja command handoff validation: an explicitly supplied ``NINJA_CMD``
must identify an executable that responds to ``--version`` before it is
passed to CMake, Meson or the native LLVM bootstrap. Explicit
``NINJA_CMD`` conflicts with ``BOOTSTRAP_NINJA=1`` rather than silently
bypassing the forced pinned fork. In automatic mode, an unusable discovered
host Ninja is rejected before deciding whether to attempt the pinned
fallback. A valid older Ninja is retained as a last-resort automatic
fallback if the pinned build fails or returns an invalid executable;
force mode still fails closed. An invalid pinned result on macOS does
not skip host discovery. The selected absolute command survives changes
of working directory and is exported as both NINJA_CMD and NINJA.
``scripts/tests/test-ninja-bootstrap-call-contract.py`` exercises the
POSIX resolver independently of the expensive toolchain bootstrap.

Versioned Autotools handoffs distinguish two separate requirements:
``automake`` and ``aclocal`` must be from the same GNU Automake release,
and ``autoconf`` and ``autom4te`` must be from the same GNU Autoconf
release. GNU branding and successful ``--version`` calls alone do not
establish a coherent pair. The POSIX host-tool resolver now parses matching
numeric release strings and rejects a mixed pair before exporting tools to
downstream dependencies; explicit mismatches fail without fallback. A
**minimum** supported version is still determined by each downstream source
(e.g. the pinned GNU Make bootstrap requirements described below), rather
than guessed globally from the selected host tools. The focused
``scripts/tests/test-autotools-version-pairs.py`` fixture covers matching
and conflicting versions and malformed commands.

Managed Automake precedes Gawk and Autoconf. Managed sed follows Autoconf
and precedes managed Make. Bash hands off before those dependencies,
using the already selected C and Make seeds. Ninja is prepared after Git
selection; it needs native C++17 and Python rather than the Autotools
source-generation chain. The explicit optional
sccache bootstrap runs at the Git-ready boundary *within* host-tool
preparation: seed/managed Git, bootstrap zlib, Automake/Autoconf, Make and
sed are already selected, then initialized submodules are reconciled, and
sccache can be built before Ninja, after the Bash handoff. Cargo's native
C/C++ dependencies use the previously validated ``CC_FOR_BUILD`` and ``CXX_FOR_BUILD`` seeds,
while Rust/Cargo are required only when sccache is explicitly enabled.
The sccache executable is available before native LLVM. This order makes
caching Ninja compilation possible only if that independent source build
explicitly opts in to using the cache; it does not imply automatic wrapping.
Bash's own bootstrap does not depend on the managed compiler cache.

**Executable promotion:** validated managed tool directories are recorded in
the launcher's exported ``WHP_ACTIVE_TOOL_DIRS`` session list. Later host-tool
or Homebrew/MacPorts discovery inserts fallback directories after those
providers, deduplicates PATH, and clears the command lookup cache. The
bundled Python, Perl, Automake, Autoconf, Make, sed, HTTPS-capable Git,
bundled Ninja/Bash, LLVM and Libtool handoffs use the same mechanism.
Original bootstrap seeds remain available for rebuilding their own tools;
an optional local-only Git remains distinct from the network authority.
Explicit executable selectors and Darwin linker ABI policy are unchanged.

**Compiler promotion:** when ``BOOTSTRAP_NATIVE_LLVM=1``, the native LLVM
bootstrap publishes QEMU's artifact ``CC``/``CXX`` and coherent LLVM
archive/binutils replacements.

**Artifact-library phase:** zlib, SDL, and JACK are linked into QEMU, so in an
LLVM build their QEMU-facing preparation is deliberately deferred until after
compiler promotion and Libtool's archive-tool handoff/revalidation. Artifact
zlib uses ``deps/zlib``, separate from the
pre-Git ``deps/git-zlib`` fallback. Even without managed LLVM, the QEMU-facing
stage checks its own compiler: ``CC`` may differ from Git's ``CC_FOR_BUILD``.
Neither automatic system probe counts this build's private zlib directories
as a system provider. Libtool stays
after compiler promotion because its configure/cache records archive and
binary-tool identities, and libisofs remains downstream of that Libtool
selection.

Bootstrap compiler boundary
---------------------------

Native LLVM CMake configuration cache integrity
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The LLVM CMake/Ninja configuration marker now contains the pinned LLVM Git
revision and source checkout location, independently of the installed host
toolchain's cache identity. Changes to the gitlink reconfigure CMake in
place even if source timestamps do not trigger Ninja's regeneration rule.
The native bootstrap excludes inherited cross-target CMake toolchains,
alternate generators, project injection hooks and pkg-config cross sysroots.
CMake ``-U`` removes stale cross-target entries from an existing cache
without deleting the incremental Ninja build directory. The cache-reuse
guard also checks ``CMakeCache.txt`` for injected toolchains/sysroots
and the Ninja generator, so a matching text marker alone is insufficient.

The shared ``whp_native_sdkroot`` resolves the selected Apple SDK once
per native probe or actual compiler invocation, validates explicit SDKROOT
against the selected Xcode/CLT developer directory, and passes the same
``-isysroot`` to both real ``seeds/cc.sh`` and ``seeds/cxx.sh`` invocations.
This repairs the case where the probe succeeded with an SDK but a
subsequent absolute-path Clang invocation failed to locate libSystem.
Linux compiler arguments and execution paths are unchanged.

Native C compiler admission versus bootstrap cache reuse
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

``build.sh`` validates the native C seed once and exports the selected
absolute compiler as ``CC_FOR_BUILD``. Python bootstraps prefer that
resolved path over probing ``seeds/cc.sh`` again. Separate configure checks
remain necessary when an actual tool rebuild changes the flags/SDK used.
GNU Make already checks its installation marker before its configure-C
smoke; GNU sed now follows the same ordering. On a valid sed producer
marker and usable installed binary, the extra configure compile/link/run
probe is skipped. On a miss, it still runs *before* deleting installed or
staged files. No persistent cross-run compiler attestation or force-true
CMake compiler-workaround variable is introduced.

Native LLVM compiler-selection shortcut
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The native macOS C/C++ ABI probe now verifies each requested architecture's
actual arm64, arm64e or x86_64 predefines, macOS SDK platform and LP64 data
model. An ignored ``-arch arm64`` cannot pass simply because Rosetta runs
an x86_64 executable. Compile/link and execution failures retain their
individual diagnostics, selected compiler, SDK and deployment target. The
arm64e authenticated indirect-call checks remain mandatory.

``scripts/bootstrap-native-clang.bash`` reuses ``CC_FOR_BUILD`` and
``CXX_FOR_BUILD`` when they are available from the public build entry.
Explicit ``NATIVE_LLVM_BOOTSTRAP_CC`` and ``NATIVE_LLVM_BOOTSTRAP_CXX``
take precedence and are validated directly with their native seed adapters;
the unused default candidates are not probed first. A standalone LLVM build
without either seed still uses the adapters. Only the duplicate arm64e
C/C++ ABI compile/link/run is skipped after both languages have succeeded
earlier in that same shell invocation. Neither LP64 checks, target-triple
consistency, C++ standard selection, the CMake compiler tests, nor installed
LLVM runtime checks are bypassed. No persistent compiler-success token is
introduced.

The ``seeds/cc.sh`` and ``seeds/cxx.sh`` native admission probes now compile
against C/C++ standard and POSIX ``unistd.h`` headers, link a libc
``access()`` call, and execute it. An empty ``main()`` alone could
accept a compiler with a missing macOS SDK. Probe subprocesses isolate
target include/library variables and injected loader search paths;
normal compiler invocations still receive all caller arguments and flags.
Relative explicit compiler seed paths are made absolute before promotion.

``seeds/cc.sh`` and ``seeds/cxx.sh`` are separate C and C++17 seed entry points.
They share the native compile/link/run probe, but each selects only its own
language driver. C++ selection first tries the driver paired with the native
C seed. Both adapters reject self-references and cross-adapter recursion;
``seeds/cc.sh --print-cxx`` is retired in favor of ``seeds/cxx.sh --print-cxx``.

The build-machine roles are ``CC_FOR_BUILD`` and ``CXX_FOR_BUILD``.
Target ``CC``/``CXX`` are deliberately excluded from seed discovery so a
cross compiler cannot leak backward into Python, GNU sed, Git, Bash, SDL,
Ninja, JACK, or the native LLVM bootstrap. Explicit seed overrides use
``WHP_CC_SEED`` and ``WHP_CXX_SEED``. When a selected compiler fails
its version, compile/link, or native execution probe, the adapters now show
the actual stderr/stdout from that failed stage, its exit status, and the
driver name. Failed optional PATH candidates remain quiet, and successful
seed selection emits only the path on stdout. Each native probe uses a
private ``mktemp`` directory so interrupted/incremental builds do not
collide with an earlier probe process.

Explicit C cross-compiler seed
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

``seeds/cross-cc.sh`` is an optional *target* compiler entry point, not a
replacement for the native ``seeds/cc.sh``. A cross selection must explicitly
specify ``WHP_CROSS_CC_SEED`` (one compiler executable),
``WHP_CROSS_CC_KIND=clang|gcc``, and an exact ``WHP_CROSS_TARGET``
triple. It never reads ``CC_FOR_BUILD``, ``CC``, or ``WHP_CC_SEED`` to
choose a cross compiler. Inherited native SDK, compiler-path and target
injection variables are removed before driver checks and execution.

For Clang, the seed forwards ``--target=<triple>``; for a GCC-style cross
compiler, the driver must already report the requested triple through
``-dumpmachine``. A compiler reporting a different triple is rejected
without guessing a Darwin/macOS spelling or rewriting the requested ABI.
Optional ``WHP_CROSS_SYSROOT`` must be an existing absolute directory and
is forwarded as ``--sysroot=<path>``. Conflicting direct ``-target``,
``-arch``, sysroot, ``-m32`` and ``-m64`` overrides are rejected.

``--check`` performs a *compile-only* C-object smoke test. It never executes
the target object or requires a target linker or C runtime. The printed
``--print-seed`` result is the **target-aware adapter path**, not the raw
compiler driver. This is intentional: using ``--print-driver`` as ``CC``
would lose Clang's target argument. The native build path still uses
``CC_FOR_BUILD`` and never promotes this cross seed implicitly. Target
headers, linkers, libraries and final image ABI validation remain the
responsibility of the separately configured target build.

Example (given an installed Clang with that target backend)::

    export WHP_CROSS_CC_SEED=clang
    export WHP_CROSS_CC_KIND=clang
    export WHP_CROSS_TARGET=powerpc-unknown-unknown-elf
    ./seeds/cross-cc.sh --check
    ./seeds/cross-cc.sh -c guest.c -o guest.o

Component-owned C99/C11/C17/C23 language standards
----------------------------------------------------

QEMU's Meson C code defaults to ``c_std=gnu11``. The menu allows
``QEMU_C_STANDARD=gnu17`` or ``gnu23`` for QEMU only; a separate
dependency's C99 requirement does not change that baseline. The
private libisofs helper owns ``LIBISOFS_C_STANDARD = "gnu11"``,
while LLVM clears inherited ``CFLAGS`` and lets CMake control its
language dialect. Firmware and cross-tools retain their source-owned
compiler and feature requirements, not a universal C language mode.

The selected **QEMU artifact CC**, rather than ``CC_FOR_BUILD``,
is checked immediately before a configure-cache miss in the normal
Bash build. The portable Python runner uses the same
``scripts/check-c-standard.py`` capability test before configure.
The checker compiles a nonempty object in the selected
``-std=`` mode and checks ``__STDC_VERSION__``, C99 and C11
constructs and C23 ``typeof``/``nullptr`` features. Individual
``c99``/``gnu99``, ``c11``/``gnu11``, ``c17``/``gnu17``
and ``c23``/``gnu23`` checks are available for dependency audits,
but none of these modes becomes a universal root requirement.

GNU C23 remains version-dependent: GCC 14 may accept ``-std=gnu23``
but report draft ``__STDC_VERSION__=202000L``, while Clang 17
reports ``202311L``. The probe checks a real C23 feature subset
instead of insisting on the final macro; success is **not** a
certification of complete ISO C23 conformance or of native ABI.

Global ``-std`` and ``-ansi`` in ``CFLAGS``, ``CPPFLAGS``,
``OBJCFLAGS`` or ``CXXFLAGS`` are rejected during Bash preparation;
the portable runner rejects them via the Python checker. This
prevents contradictory QEMU/Meson and dependency-local standards.
Tests: ``scripts/tests/test-c-standard-probe.py``. SDK and linker
validation still belongs to the owning downstream build stage.
GNU C++ seed versus generic C++ bootstrap
-------------------------------------------

``seeds/g++.sh`` is an **optional GNU-specific native C++ compiler
selector**, distinct from the generic ``seeds/cxx.sh`` and the
independent Clang selector.  It does not change ``CXX_FOR_BUILD``,
``WHP_CXX_SEED``, ``CC_FOR_BUILD``, guest ``CXX`` or the compiler
selected for LLVM.  A consumer requiring GNU C++ must opt in explicitly.

The GNU-only selector accepts ``WHP_GXX_SEED`` then ``GXX``, or
discovers an installed ``g++`` / versioned GNU C++ driver.  It uses
the shared native C++17 compile/link/execute and SDK probe, then
requires ``__GNUC__`` and ``__GNUG__``, rejects
``__clang__`` and known other compatibility frontends, confirms
the driver's ``gcc version`` report, and links/runs a real C++17
``std::string`` / ``std::vector`` program.  A command named
``g++`` on macOS may actually be **Apple Clang**, and Clang defines
``__GNUC__``: neither is sufficient proof of GNU GCC. Explicit bad
selections fail closed rather than changing compiler families.

``--print-gxx``, ``--print-seed`` and ``--check`` report a
validated native GNU driver; successful stdout remains machine-readable.
For hot paths, ``WHP_GXX_LOCKED=1`` and the admitted absolute
``WHP_GXX_SEED`` forward arguments without repeated native builds,
while rejecting recursive seed adapters.  Darwin execution uses the
same selected macOS SDK as native compiler admission.  None of these
options builds a GCC fork or makes GNU G++ mandatory before LLVM.

If a particular build requires GCC C and GNU C++ to share an ABI,
the caller must also check its explicit ``CC_FOR_BUILD`` and
``CXX_FOR_BUILD`` selections: finding GNU G++ is not evidence of
a matching C compiler, libstdc++, LTO plugin or target-ABI pairing.
The optional GNU selector is covered by
``scripts/tests/test-gxx-seed.py`` and remains separate from the
generic ``cxx.sh`` selection and existing QEMU linker policy.

macOS developer selection
-------------------------

Full Xcode (usually ``Xcode.app/Contents/Developer``) and standalone Apple
Command Line Tools (``/Library/Developer/CommandLineTools``) have separate
compiler/SDK roots. An explicit ``DEVELOPER_DIR`` overrides ``xcode-select -p``.
The ``xcrun --sdk macosx`` tools and default SDK must belong to the selected
root. Explicit ``WHP_*_SEED`` and ``*_FOR_BUILD`` compiler overrides retain
precedence, but automatic Apple discovery does not silently fall through to
unrelated ``PATH`` compilers when a developer installation is broken.
An explicitly supplied ``SDKROOT`` may select an older MacOSX SDK inside
that same developer root, never a different Xcode/CLT installation. Both
standalone LLVM bootstrap and QEMU's macOS wrapper validate that boundary.
No global ``xcode-select --switch`` or developer installation is changed.

Bootstrap linker boundary
-------------------------

``seeds/ld.sh`` is a POSIX native-linker seed adapter paired with ``seeds/cc.sh``.
``./seeds/ld.sh --print-ld`` (alias ``--print-seed``) resolves a linker that
can consume the selected native compiler's relocatable object; ``--check``
runs the same capability probe. Normal invocations pass arguments unchanged to
the resolved executable. Explicit seed overrides are ``WHP_LD_SEED`` and
``LD_FOR_BUILD``; broken overrides fail rather than silently selecting a
different ABI. Selection rejects recursion into the adapter itself.

``build.sh`` exports ``LD_FOR_BUILD`` before bootstrapping Python and LLVM,
but never replaces QEMU artifact ``LD`` with this script. Darwin selects the
Apple developer linker through ``xcrun`` at the seed boundary, not automatic
``ld64.lld``. Broken Xcode/CLT linker discovery now fails closed instead of
falling back to ``/usr/bin/ld`` or an unrelated PATH linker. The default
native ``ar``, ``ranlib``, ``nm``, ``strip``, and ``lipo`` drivers
are also resolved with ``xcrun`` when not explicitly set, allowing exact
Apple-provided ``/usr/bin/<tool>`` shims for system utilities; final host links still use the Clang driver's selected linker,
and ASan, ARM64e, optional mold, and firmware cross-linker policies retain
their separate probes. The relocatable probe is not evidence that an executable
link, LTO, sanitizers, or a particular target ABI succeeds.

Git bootstrap boundary
----------------------

Git's native Make invocation now validates the same macOS SDK used
by the seed Clang. The selected Xcode/CLT SDK is checked before compiler
selection and exported as ``SDKROOT`` into the sanitized Git build,
which probes ``<unistd.h>`` compilation, linking, and execution.
The SDK and deployment target participate in the Git cache marker;
a changed SDK cannot silently reuse an incompatible Git executable.

The WHP owns the pinned ``toolchains/git`` fork, but Git cannot be the first
Git executable in the graph. An already usable seed Git is required to obtain
the QEMU checkout, refresh ``master``, read the QEMU gitlink, and materialize
``toolchains/git`` plus its pinned ``sha1collisiondetection`` gitlink.

The bundled Python fallback also reads its gitlink and reconciles its source
through this validated seed. When the public updater already selected
``WHP_GIT_SEED``, Python reuses it; standalone Python bootstraps discover
Git with ``seeds/git.sh``. Neither path assumes that bare ``git`` on
``PATH`` is the selected implementation. Git invocation failures are fatal
rather than being misreported as missing gitlinks.

After that seed boundary, the bootstrap-zlib phase materializes the pinned
``toolchains/zlib`` gitlink with the seed Git. When a managed fallback is
needed, it is built under ``deps/git-zlib`` with the chosen Git compiler and
published only as ``WHP_GIT_ZLIB_PREFIX``. Its configured static archive
uses the admitted native ar/ranlib pair; the Darwin source configure must
not overwrite that pair with libtool or its flags. GNU Libtool is an
Autotools driver and is not a zlib archive/cache input. Standalone Darwin
zlib can use an SDK-selected, probed Apple cctools archive tool when no
explicit archiver was supplied. ``scripts/ensure-git.py`` passes
that prefix through Git's supported ``ZLIB_PATH`` Make variable and records
the zlib bootstrap marker hash in Git's cache identity. This breaks the
apparent ``Git -> zlib -> Git`` cycle without leaking the build-machine zlib
into QEMU's later artifact-library phase.

After that seed boundary, ``scripts/ensure-git.py`` builds a private Git.
The preferred profile retains libcurl/HTTPS transport while disabling unrelated
bootstrap surfaces such as gettext, Perl, Python helpers, Tcl/Tk, gitweb,
Expat/WebDAV, and direct OpenSSL use. Iconv is intentionally retained because
Darwin enables ``PRECOMPOSE_UNICODE``; combining that path with
``NO_ICONV`` removes ``reencode_string_iconv`` while
``compat/precompose_utf8.c`` still calls it. The API is required on Darwin,
but a separately installed GNU libiconv is optional. With no explicit
provider or complete Homebrew keg, Git and gettext use the macOS SDK.
Set ``WHP_ICONV_PROVIDER=system`` to use the SDK even if Homebrew libiconv
is installed, or ``WHP_ICONV_PREFIX`` to select a specific GNU provider.
The legacy ``WHP_GIT_ICONVDIR`` alias is accepted but conflicting choices
are rejected. System mode retains Git's upstream ``ICONV_RESTART_RESET``
workaround, probes UTF-8-MAC filename conversion and ISO-2022-JP restart,
and checks the actual Mach-O load command. In ``auto`` mode a failed
full profile may fall back to a reduced ``NO_CURL`` local profile; that binary is
exposed for local use but is never promoted over the HTTPS-capable seed.

``BOOTSTRAP_GIT=1`` requires the fork and requires ``git-remote-https``
before the managed Git is placed on ``PATH``. This keeps the
``Git -> checkout Git`` edge visible as a seed boundary rather than a hidden
self-cycle.

QEMU's early parent source fast-forward runs before host-tool promotion, so it
uses a host Git seed. After host-tool selection, a full HTTPS-capable managed
Git sets ``GIT`` and prefixes its ``bin`` directory to ``PATH``. If no managed
Git is promoted and the caller has not supplied ``GIT``, the bootstrap exports
the verified ``WHP_GIT_SEED`` explicitly instead of relying on a possibly
different ``PATH`` lookup. A caller-supplied Git override remains intentional.
``scripts/ensure-dtc-subproject.py`` uses that selected ``GIT`` for its
pinned-commit reconciliation. Its read-only ``--diagnose`` output identifies
the selected executable, version and HTTPS helper; if the pinned object probe
fails, it independently checks the same local object with the seed Git when
available. A failed selected-Git probe alone must not be interpreted as proof
that the pinned commit is absent: the Git executable itself may have failed.
Neither diagnostic changes the checkout, wrap marker, or build directory.

Fortran compiler boundary
-------------------------

QEMU's native host-tool build does not compile Fortran sources.  Automake
and GNU Libtool support downstream Fortran projects, however, so their
configure scripts contain ``AC_PROG_FC``, ``AC_PROG_F77`` or
``LT_LANG(Fortran)`` language probes.  In Automake these select optional
test-suite compilers and must not be promoted into required seed packages.

Libtool's source ``configure.ac`` enables Fortran 77 and modern Fortran
language probes.  Before its native bootstrap, ``ensure-libtool.py``
drops inherited FC/F77/F90-style selectors and Fortran flags, including
GNU-specific variants.  This prevents a QEMU guest compiler from being
mistaken for the host compiler.  Host PATH discovery remains available:
do not install or force ``gfortran`` merely to build native Libtool.
The Libtool bootstrap regression checks both the removal of target
Fortran settings and preservation of unrelated native compiler tools.

The native LLVM bootstrap selects Clang and LLD (and optionally LLDB);
it does not enable Flang as a required LLVM project.  Meson implements
Fortran-language support, but a build that never requests that language
does not thereby require a Fortran compiler.

macOS Perl fork: Darwin-specific dependency boundary
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The pinned Perl fork's ``hints/darwin.sh`` now appends deployment-target
flags using explicit POSIX shell variable assignments rather than ``eval``
and rejects malformed or shell-metacharacter-filled
``MACOSX_DEPLOYMENT_TARGET`` values. This preserves selected native
``ccflags``/``ldflags``/``lddlflags`` (including an explicitly selected
Apple Silicon ``-arch``) without executing flag contents as shell code.
Existing minimum-version flags remain untouched. Perl's Darwin ``dup3``
and ``pipe2`` hints now keep both unavailable through Darwin 26, matching
the fork's documented Darwin 27 introduction boundary. These are Perl
Configure/runtime decisions, not GNU M4 or Autoconf version requirements.

The managed Perl CI runs ``test-perl-darwin-hints.py`` under a POSIX
shell with synthetic Darwin kernel versions and deployment targets
before the expensive build, and runs the nine upstream fork regression
checks against the newly installed native Perl afterward. The managed
interpreter must continue to pass the full Perl-module and CORE-header
checks before it can be promoted to Automake and Autoconf. macOS CI on
the ``macos-15`` runner establishes Darwin 24 behavior; the synthetic
tests cover later Darwin 25/26/27 boundaries without assuming a newer
runner is already available.

Perl-to-Autotools bootstrap boundary
------------------------------------

Managed Perl extension selection
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Perl's native Configure can warn about a missing ``Fcntl`` or ``IO``
extension without stopping. The managed build now selects
``-Duseposix=true`` and checks the effective ``config.sh`` extension
list before compiling. ``Cwd`` (the ``PathTools`` source alias),
``Errno``, ``Fcntl``, ``IO`` and ``POSIX`` must be selected.
When ``useithreads`` is enabled, the ``threads``,
``threads/shared`` and ``Thread/Queue`` extensions are also required.
A nonthreaded Perl remains valid; either static or dynamic XS loading
is permitted. ``DynaLoader`` is handled specially and must not be
erroneously required in the extension list. Do not restrict the build
with ``-Donlyextensions`` or force optional DBM and GDBM dependencies.
After installation, the existing module-load test and native CORE-header
compilation remain mandatory. This extension selection check uses the
existing safe ``config.sh`` parser and is covered by
``test-perl-configure-unattended.py`` and the Ubuntu/macOS
``managed-perl.yml`` workflow.


The managed Perl fork is built from an independent root Perl seed through
its native Configure/miniperl flow, before managed Automake and Autoconf.
A successful interpreter and Config.pm probe is not sufficient for
Autom4te: its Perl sources also use standard modules such as
``File::Temp``, ``File::Spec``, ``Getopt::Long``,
``Text::ParseWords``, ``IO::File`` and ``POSIX``. The managed Perl admission test now loads
those libraries before promotion and reports the missing module directly.
``Time::HiRes`` remains optional: Autoconf falls back to coarser file
modification timestamps when it is unavailable.

The shared native bootstrap environment and independent Perl seed exclude
inherited ``PERL5LIB``, ``PERLLIB``, ``PERL5OPT``, ``PERL5DB``,
``PERL_LOCAL_LIB_ROOT``, ``PERL_MM_OPT`` and ``PERL_MB_OPT``
from child processes. These variables can otherwise cause the managed
Perl to load modules from another interpreter, execute injected options,
or misreport its own Config. Explicit ``PERL``, ``WHP_PERL_SEED``
and independent ``WHP_PERL_BOOTSTRAP_SEED`` identities are retained.
This cleanup does not modify the user's calling environment. The
``test-perl-autotools-boundary.py`` regression checks module admission,
environment isolation, Autotools selection and prevention of Perl's
bootstrap self-cycle.

Autoconf shell-string portability
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The pinned Autoconf fork's ``bin/autom4te.in`` accepts an independently
selected M4 executable path. Its command builder previously treated a
literal path containing spaces or shell metacharacters as unquoted
shell tokens; selecting the right M4 was not sufficient to execute it.
When ``M4`` names an existing executable, the source now uses
``Autom4te::General::shell_quote`` before appending command flags.
A deliberate ``M4='m4 --flag'`` command remains supported. The
``lib/autoconf/status.m4`` config.status substitution-list generator
now uses ``printf '%s\\n'`` instead of ``echo``, avoiding
implementation-dependent backslash handling. Autoconf's intentional
``echo -n`` compatibility tests remain unchanged.

The fork regression ``tests/autom4te-shell-strings.sh`` invokes the
actual installed ``autom4te`` with an M4 path containing spaces and
an apostrophe, then generates and runs ``configure``/``config.status``
with a literal backslash substitution. The Ubuntu/macOS Autoconf
bootstrap workflow executes that regression on the exact pinned source
and installed tool pair. No additional dependency or Homebrew installation
is introduced.

Autoconf POSIX shell set compatibility
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The legacy ``AC_LINK_FILES`` autoupdate expansion previously issued
``set $ac_dests`` and ``set $ac_sources``. If a filename begins
with a hyphen (e.g. ``-dest``), the generated ``configure``
script can misinterpret it as a shell option or fail outright.
The fork now uses ``set x ...; shift`` for each list, retaining
Autoconf's established old-Bourne compatibility technique.

The regression ``tests/positional-set-guard.sh`` runs actual
``autoupdate``, ``autoconf``, and the generated
``configure --no-create``. It checks that ``config.status --help``
retains both leading-hyphen filenames. It does not instantiate links:
``ln`` and ``cp`` option parsing are separate boundaries.
The Ubuntu/macOS Autoconf bootstrap workflow now verifies the
installed managed toolchain. Existing valid ``set`` calls used
for shell-option probes or intentionally established positional
parameters are unchanged. DOS CMD ``SET`` syntax is unrelated.

Managed Autoconf stage output and diagnostic visibility
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The QEMU ``scripts/ensure-autoconf.py`` wrapper keeps complete
source-bootstrap, configure, build and install output in separate
``<build-dir>/bootstrap/autoconf/logs/<stage>.log`` files.
Ordinary terminal output reports each stage's result, warning/error
counts, and up to 20 original diagnostic lines with their log line
numbers. On failure it also reports the last 24 lines, including
Make and shell failures without an Autoconf-formatted diagnostic.
No warnings are disabled and the original child exit status is
retained. The complete logs remain available in the local build directory.
The Autoconf GitHub Actions job uploads full stage logs as a short-lived
diagnostics artifact **only on failure**, so ordinary CI runs avoid
additional artifact-storage and upload costs.

For full live diagnostics use
``python3 scripts/ensure-autoconf.py --build-dir DIR --verbose``
or set ``WHP_AUTOCONF_VERBOSE=1`` for the QEMU host-tools build.
The default is ``WHP_AUTOCONF_VERBOSE=0``; invalid values fail.
Changing verbosity does not invalidate a healthy Autoconf cache.
``scripts/tests/test-autoconf-output.py`` exercises both modes
and failure preservation in the Ubuntu/macOS bootstrap workflow.

Autoconf warning precedence and bootstrap diagnostics
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The Autoconf fork's ``Autom4te::ChannelDefs::merge_WARNINGS`` is
used by ``autoreconf`` to forward warning settings to subsidiary
Autotools programs. Its previous merge collapsed ``all`` and
``none`` into unconditional overrides, discarding *later* category
exceptions such as ``all,no-obsolete,error``. It also sorted
category settings despite the fact that ``portability`` and
``extra-portability`` toggle related warning channels. The
fixed merge respects order: a later ``all`` or ``none`` resets
earlier category switches, later category overrides remain effective,
and the last ``error`` or ``no-error`` is preserved.

The direct Autoconf ``bootstrap`` retains its strict
``-Wall -Werror`` policy. On failure it now identifies the
failing phase (``aclocal``, ``autoconf``, or ``automake``)
and its exit status without masking the underlying warnings or
changing that status. The existing source bootstrap fixture tests
this diagnostic with a simulated failure; the new source-level Perl
test ``tests/warnings-merge.pl`` verifies warning precedence on
the installed Autoconf modules, in the Ubuntu/macOS bootstrap CI.
These changes do not establish that every prior failure was warning
related; they make later failures more diagnosable.

Pre-Autoconf dependency closure
----------------------------------

The managed Autoconf section is **not** the first Autotools dependency gate.
Classify each edge by *when it is consumed*; phase order alone does not make
one tool a dependency of another. The current QEMU ``master`` build follows::

  seed Git + Python >= 3.9 + POSIX shell/host utilities
      + native C compiler / selected SDK + seed GNU Make
      + seed sed, AWK, grep and ln
      |
      +--> bootstrap zlib (early Git dependency, not an Autoconf input)
      +--> independent Perl seed
      |       +--> managed Perl [conditional; C, GNU Make, Git,
      |                              native ar + paired ranlib, SDK]
      |
      +--> independent GNU Autoconf/autom4te seed
      |       +--> managed Automake/aclocal [Perl, GNU M4, seed sed,
      |              seed GNU Make, C/SDK; makeinfo if docs enabled]
      |                 |
      |                 +--> optional managed Gawk (phase order only)
      |                 |
      |                 +--> managed Autoconf [selected Automake/aclocal,
      |                        GNU M4, Perl, seed GNU Make, seed sed,
      |                        AWK, grep, native ln, C/SDK, shell,
      |                        mktemp, chmod, sort, selected Git]
      |
      +--> managed GNU Make / GNU sed / later Autotools consumers

The prerequisite roles are:

* **Root seeds before managed Perl:** ``seeds/python.sh`` selects an
  independent Python; ``seeds/git.sh`` makes pinned sources accessible;
  ``seeds/cc.sh``, ``seeds/make.sh`` and macOS SDK admission prepare native
  code generation. Managed Perl also requires the native ``seeds/ar.sh`` /
  ``seeds/ranlib.sh`` pair and an independent ``seeds/perl.sh`` interpreter.
  Perl uses Metaconfig ``Configure``, **not** the managed Autoconf build.
  Bootstrap zlib precedes Perl in ``host-tools.sh`` but belongs to the
  managed Git lane; do not turn that ordering edge into an Autoconf requirement.
* **Perl module closure (consumer-conditioned):** The independent
  ``seeds/perl.sh --print-seed`` root admits a runnable interpreter with
  ``strict``/``warnings``, which is sufficient to *start Perl's own
  bootstrap*. It is not sufficient to run the pinned Automake and Autoconf
  source generators. Their ``select_seed_perl()`` calls now require
  ``seeds/perl.sh --print-autotools-seed``, which tests actual loading
  of their shared core modules before source reconciliation. In particular,
  Automake's ``aclocal.in`` imports ``File::Path`` and ``constant``
  appears in its definition modules; Autoconf's ``General.pm`` imports
  ``File::stat``; both forks' ``XFile.pm`` depend on ``Errno``.
  Those modules cannot be treated as dispensable by the Perl consumer
  profile merely because they are packaged as independently loadable modules.
  When Perl ``Config`` advertises ``useithreads``, the check additionally
  requires ``threads`` and ``Thread::Queue``; unthreaded Perl does **not**
  require those modules. ``Time::HiRes`` remains optional because the pinned
  ``FileUtils.pm`` wrappers guard that import. The managed Perl installation
  validator applies the same requirements before promotion to downstream
  Autotools. A missing module is reported with its name and selected
  interpreter path, not as an undifferentiated Autoconf build failure.
  Neither GNU Texinfo's external ``makeinfo`` program nor a full Perl test
  suite is implied by this module-only gate.

* **Transitive Automake gate:** ``seeds/autoconf.sh`` and
  ``seeds/autom4te.sh`` must resolve a coherent *external* GNU Autoconf
  pair. Automake self-hosts its own executables; it still invokes that
  independent pair, native Perl, GNU M4 (``seeds/gnum4.sh``), seed GNU Make,
  and seed sed. GNU Texinfo ``seeds/makeinfo.sh`` is required only when
  ``WHP_AUTOMAKE_DOCS=1`` selects the Automake documentation targets; it is
  not a root requirement of either tool-only managed Autotools installation.
* **Direct managed Autoconf gate:** ``scripts/ensure-autoconf.py`` resolves
  the selected ``automake``/``aclocal`` pair, GNU M4, Perl, seed GNU
  Make, sed, AWK, grep, a native C compiler and the selected SDK. Source
  preparation uses seed Git when checked out. Its pinned source ``bootstrap``
  also invokes ``mktemp``, ``ln -s``, and POSIX path/file utilities;
  selected build targets require ``chmod`` and ``sort``.
  ``seeds/ln.sh`` is validated *before* source reconciliation and bound
  to literal ``ln`` via an isolated PATH shim and ``LN_S="ln -s"``.
  The selected ln path participates in the managed Autoconf cache marker,
  along with AWK/grep, so changes cannot silently reuse old output.
* **Implementation and conditional boundaries:** The QEMU helper currently
  selects GNU M4 >= 1.4.16, including macro execution, even though the
  Autoconf source fork separately probes non-GNU implementations for its
  required features. The generic ``m4.sh`` is not interchangeable with
  ``gnum4.sh``. A pinned GNU M4 source submodule is not proof of a
  bootstrapped M4 executable. Optional Gawk promotion may precede Autoconf,
  but Gawk itself is **not** required; a validated seed AWK remains sufficient.
  Managed GNU Make, GNU sed and Libtool are downstream products, not
  prerequisites for building managed Autoconf. Fortran, flex/bison,
  gettext/autopoint, TeX, ``help2man``, and manual-page targets must
  not be made unconditional dependencies without an active consumer.

A missing required seed should fail before copying or reconciling Autoconf
sources. Do not "repair" the Automake/Autoconf cycle by selecting partially
installed managed Autoconf programs. The regression contracts are
``scripts/tests/test-autoconf-bootstrap.py``,
``scripts/tests/test-ensure-autoconf-validation.py``,
``scripts/tests/test-autoconf-rollback.py``, and
``scripts/tests/test-bootstrap-phase-order.py``.

Automake macro-directory portability before Autoconf
-------------------------------------------------

A matched ``automake --version`` and ``aclocal --version`` pair
is not evidence that its installation data is complete. In particular,
macOS native, Homebrew, and managed prefixes can retain executable
links after their ``share/aclocal-*`` macro directories have moved or
been removed. That breaks the ``aclocal -I m4`` step in the pinned
Autoconf source bootstrap, producing a failure that appears to belong
to Autoconf rather than its upstream Automake installation.

The existing ``seeds/automake.sh`` now owns a narrowly scoped
``--check-macros`` admission: it selects a same-version GNU pair,
asks *aclocal* for its unversioned system ``--print-ac-dir`` and
*automake* for its own ``--print-libdir``. The latter identifies the
required ``automake-$APIVERSION`` library directory, adjacent to
``aclocal-$APIVERSION`` with readable ``init.m4`` and
``amversion.m4``. It also verifies the installed
``Automake/Config.pm`` and ``am/header-vars.am`` library inputs.
``aclocal --print-ac-dir`` alone is **not** the versioned macro
directory and may report an optional unpopulated system-wide
``share/aclocal``: this must not be mistaken for missing
``AM_INIT_AUTOMAKE`` support. The check does not assume a Homebrew
prefix, demand GNU-only filesystem utilities, or require external
libtool macros. Perl module overrides, ``AUTOMAKE_LIBDIR``, and
unrelated ``ACLOCAL_PATH`` are suppressed only for the read-only
probe. Paths containing spaces remain valid.

The host Automake selection checks this capability in auto mode, so
a version-correct but data-incomplete host pair can trigger the existing
managed Automake fallback *before* managed Autoconf. Managed Automake
cache reuse and post-install promotion also require the macro test.
The Autoconf helper runs the same test after resolving its authoritative
Automake/aclocal pair and **before** reconciling Autoconf sources. An
explicit invalid pair fails with its missing macro diagnostic rather
than silently switching providers. Documentation and optional
``ACLOCAL_PATH`` macros remain separate and are not unconditional
bootstrap dependencies.

Regression tests: ``scripts/tests/test-automake-seed.py``,
``scripts/tests/test-automake-makeinfo-preflight.py``,
``scripts/tests/test-ensure-autoconf-validation.py``, and the
Ubuntu/macOS ``automake-bootstrap.yml`` matrix. The pinned Automake
source tree has no case-folded path collisions at the inspected gitlink;
that negative scan is not proof that every future checkout or external
macro prefix will work on case-insensitive APFS.

Autoconf bootstrap boundary
---------------------------

The pinned ``toolchains/autoconf`` fork is a maintainer-source checkout, but
its ``bootstrap`` self-hosts temporary ``autoconf`` and ``autom4te`` programs
from the source tree. It therefore does not need an installed Autoconf to
generate its own ``configure``.

Autoconf shell-trap audit: the maintained ``bootstrap`` script uses
two cleanup scopes: an M4 feature-probe scratch directory and the
temporary source-tree Autoconf installation. Both use EXIT traps,
with signal traps for SIGHUP, SIGINT, SIGQUIT and SIGTERM. The source
bootstrap now registers its temporary-directory cleanup immediately
after a successful ``mktemp -d``, before ``cd -P`` attempts path
canonicalization. The EXIT trap references the original, unmodified
temporary pathname, so an inaccessible or concurrently removed
directory cannot bypass cleanup. Signal exits use the conventional
128-plus-signal statuses (129, 130, 131 and 143); ordinary command
failures retain their original exit codes. ``tests/bootstrap-host-paths.sh``
exercises failure status propagation, SIGTERM cleanup and a deliberately
inaccessible temporary directory. Autoconf's generated ``configure``
``ac_exit_trap`` and ``AS_EXIT`` remain separately tested language
machinery and are not rewritten by the bootstrap cleanup change.

The Makefile scan distinguishes commands used by the selected native build
from tools needed only for other targets. ``Makefile.am`` includes
``bin/local.mk``, ``lib/local.mk``, ``lib/freeze.mk``,
``doc/local.mk``, ``man/local.mk``, and ``tests/local.mk``.
The explicitly selected QEMU build invokes ``chmod`` when generating
executables and ``sort`` when generating ``lib/autoscan/autoscan.list``;
``ensure-autoconf.py`` therefore checks both before reconciling source.
GNU M4, Perl, Automake/aclocal, GNU Make, sed, AWK, grep and mktemp retain
their existing validated selectors. The Makefile documentation targets
invoke ``makeinfo`` and ``help2man``, with ``cmp`` for unchanged
manual-page comparison; those targets are intentionally excluded from the
minimal managed installation. ``GNUmakefile`` includes ``maint.mk``
for maintainer/release targets, which must not make gzip, release tools or
Perl coverage modules mandatory host bootstrap dependencies.

When Git metadata is absent, the source fingerprint now tracks
``GNUmakefile`` and the ``doc``, ``man`` and ``tests``
Makefile fragments as well as ``bin`` and ``lib``; changes to included
rules invalidate stale generated output. The Autoconf fork's Makefile
smoke regression also verifies that a failed ``help2man`` or ``sed``
run cannot leave a manual page reported as successfully rebuilt or
overwrite the last good page.

The cycle boundary is Automake: the WHP Automake Git bootstrap still consumes
a seed Autoconf/autom4te pair, while the Autoconf Git bootstrap consumes
Automake/aclocal. The valid order is therefore::

  seed Autoconf/autom4te
          |
          +--> managed Automake/aclocal
                    |
                    +--> managed Autoconf suite
                              |
                              +--> managed GNU sed
                              +--> later Autotools consumers

The optional managed Gawk phase now runs between managed Automake and
managed Autoconf. It consumes packaged generated sources and the independent
AWK/GNU Make/C seeds, not either managed Autotools output. This is a phase
ordering choice, not a required dependency of Autoconf.

The Autoconf helper resolves the chosen AWK and grep seeds after optional
Gawk promotion. It sets AWK/GREP variables and literal-command PATH shims
to the same executables. Their selected paths enter the Autoconf cache
marker, so a provider change cannot silently reuse older generated output.
Neither managed Gawk nor GNU grep becomes a mandatory source prerequisite.

The pinned Automake fork checks whether its chosen test-suite shell
implements both POSIX ``test`` and ``[ ... ]`` predicates consistently.
Its ``configure.ac`` uses doubled M4 brackets so generated shell code
retains ordinary bracket expressions. The QEMU Automake CI lane executes
the fork's generated-configure regression before bootstrapping Automake,
including a deliberately broken bracket case that must fail. This is
test-runner shell admission, not a new Autoconf build dependency.

The QEMU ``seeds/automake.sh`` adapter resolves a validated native
GNU Automake/aclocal pair before downstream maintainer-source generation.
It prefers an ``aclocal`` beside the selected ``automake``, honors
explicit ``WHP_AUTOMAKE_SEED`` and ``WHP_ACLOCAL_SEED`` choices, and rejects
mixed or malformed version banners. ``--print-seed`` and
``--print-aclocal`` expose the two resolved executables; ordinary arguments
delegate to Automake and ``--aclocal`` delegates to aclocal. Host discovery
and the managed Autoconf bootstrap consume this bridge rather than selecting
two unrelated executables from PATH. No new source dependency is introduced:
a seed selects already installed tools and does not build Automake itself.
The paired seed is not a substitute for the separate **seed Autoconf**
needed to generate the managed Automake source. The offline
``scripts/tests/test-automake-seed.py`` checks release pairing, overrides,
recursion and argument forwarding.

The separate ``seeds/autom4te.sh`` adapter admits an existing GNU
Autoconf/``autom4te`` **pair** and supports direct consumers of the
``autom4te`` executable. ``--print-seed`` returns the selected
``autom4te``; ``--print-autoconf`` returns the paired ``autoconf``;
``--check`` reports both; ordinary arguments execute ``autom4te``,
while ``--autoconf`` delegates to ``autoconf``. Explicit
``WHP_AUTOM4TE_SEED`` and ``WHP_AUTOCONF_SEED`` take precedence,
and contradictory pair versions fail instead of falling back to PATH.
For an implicitly selected pair, the companion executable next to the
selected tool is preferred. The host bootstrap and managed Automake
source stage use the seed for a coherent versioned handoff, without
creating a new dependency or attempting to generate the missing tool.

The ``seeds/autoconf.sh`` entrypoint shares that existing pair policy
and exposes Autoconf as the primary executable; it never independently
discovers or builds a second provider. ``--print-seed`` and
``--print-autom4te`` expose the validated pair, ``--check`` diagnoses both,
and ordinary invocations execute Autoconf. The paired ``autom4te.sh`` resolver
rejects an explicit ``autoconf.sh`` adapter or symlink before version
probing so a tool override cannot recurse through its own adapter.
Both host-tool preparation and the initial managed Automake bootstrap use
the direct Autoconf seed while preserving the existing source-cycle guard.

The adapter does not break the Autotools source-level cycle by itself:
the initial ``autoconf`` and ``autom4te`` must be installed and
independent of the pending managed Autoconf output. The cycle guard
checks both selected paths. The offline
``scripts/tests/test-autom4te-seed.py`` and
``scripts/tests/test-automake-seed-cycle.py`` exercise this boundary.

Managed Autoconf must not be fed back into the same Automake bootstrap that
produces the Automake instance it consumes. The seed Autoconf dependency is
therefore narrowed to the first Automake stage. This is a genuine source-stage
cycle broken by an existing, independent Autoconf/autom4te installation, not
a recursive build in the correctly ordered QEMU host graph. The managed
Automake bootstrap now rejects a seed path inside the current build's
``deps/autoconf`` output and gives an explicit diagnostic when the seed is
missing. The ``test-automake-seed-cycle.py`` regression covers independent
seeds, missing seeds, and attempts to feed managed output back upstream.

The pinned Automake source ``bootstrap`` invokes ``$AUTOCONF -Wall -Werror``
after creating temporary Perl-based Automake and aclocal helpers, and its
``configure.ac`` also checks that Autoconf works. The pinned Autoconf source
``bootstrap`` invokes ``$ACLOCAL`` and ``$AUTOMAKE``. Merely moving the
bootstrap ordering or claiming self-hosting removes these commands would
reintroduce the cycle. A completely seedless host is therefore not supported
by these two Git maintainer-source bootstraps without a separately validated
source-generation strategy; the guard prevents a misleading fallback but
does not eliminate the minimum external seed.

``scripts/ensure-autoconf.py`` uses a tool-only install profile: executables,
Autom4te/Autoconf/M4sugar/Autotest data, autoscan data, and auxiliary config
scripts are installed without Info or manual generation. Help2man and Texinfo
remain upstream developer/release tools, not requirements of the QEMU profile.

The native ``seeds/perl.sh`` bridge selects an existing Perl before the
managed Automake and Autoconf source-generation stages. It accepts
``WHP_PERL_SEED`` or ``PERL`` as an authoritative one-executable override,
then discovers ``perl`` on PATH or the conventional ``/usr/bin/perl``.
Admission executes a small ``-e`` program with ``use 5.006``,
``strict``, and ``warnings`` rather than trusting a successful
``--version`` or an executable bit alone. This corresponds to the pinned
Automake source's Perl 5.6 minimum and requires no additional Perl package
or cross-target interpreter. ``--print-seed`` returns the actual selected
binary, ``--check`` reports it, and regular invocation delegates arguments
unchanged. ``scripts/tests/test-perl-seed.py`` covers missing, bad, recursive
and explicit seeds. Only consumers needing Perl request the seed; QEMU itself
does not impose Perl as a new global prerequisite.

The direct roots for this managed stage are Automake/aclocal, GNU M4, Perl,
seed GNU Make, a primitive shell, ``mktemp``, and the validated
sed seed. The pinned Autoconf source bootstrap invokes ``mktemp`` for a
temporary tool directory, but not a standalone ``realpath`` command.
The Python bootstrap already resolves its source/build paths with
``pathlib``, so requiring a separate ``realpath`` program would add an
unnecessary portability gate (particularly on older macOS hosts).
An explicit ``M4`` remains authoritative. On Darwin, otherwise,
the standard Homebrew M4 keg locations are checked before PATH so Apple's
compatibility M4 cannot silently outrank an installed GNU M4. Admission now
requires GNU M4 1.4.16 or newer with working ``--gnu`` support, matching the
maintainer bootstrap's exclusion of the historical strstr-bug releases.
Admission also executes GNU ``patsubst`` under ``--gnu --fatal-warnings`` and checks
its exact output. A plausible version banner alone cannot admit a broken or
non-expanding executable. This is a compatibility floor, not a pin to an older
M4 release; newer GNU M4 installations remain eligible.

The selected executable is mirrored as the bootstrap's literal ``m4``
command so Autotools subprocesses cannot rediscover a different
implementation. The completed Autoconf marker records ``M4_PATH`` and
``M4_VERSION`` separately. ``host-tools.sh`` validates that path again and
exports it as the canonical ``M4`` for later maintainer-source orchestration,
including sed, Libtool, and libisofs. The promotion path repeats the GNU macro
execution check so a binary replaced after initial bootstrap cannot silently
be used downstream. GNU Make receives the managed Autoconf
suite generated with that M4, but its helper deliberately strips inherited
``M4`` from Make's own artifact configure environment as part of its target
contamination guard. The installed-runtime smoke test removes caller ``M4``
first, so an ambient Homebrew tool cannot hide a broken M4 path embedded in
``autom4te``.

awk seed bridge
---------------

The first AWK is a validated host seed, not a recursively compiled managed
AWK. ``seeds/awk.sh`` accepts an explicit ``WHP_AWK_SEED`` or ``AWK`` and rejects
unusable overrides rather than silently falling back. It verifies the POSIX
subset used by QEMU's bootstrap: ``-F`` and ``-v``, field and record counters,
regular expressions, substitutions, and array splitting. Both the adapter and
the literal ``scripts/whp-build/seed-bin/awk`` launcher reject recursion.

``build.sh`` resolves AWK **before** the parent source refresh and portable
shell ``menuconfig`` entry. It exports the exact native executable through
``AWK`` and ``WHP_AWK_SEED``, prepends the canonical literal launcher to
``PATH``, and locks the selection via ``WHP_AWK_LOCKED=1``. Later CMake,
OpenBIOS, LLVM, and post-build scripts using a literal ``awk`` therefore
consume the same seed without repeated capability probes. No host AWK binary
is overwritten, and no new AWK source pin or compiler dependency is created.

grep seed bridge
----------------

The first grep used by QEMU is a host-side root capability rather than a
self-built GNU grep fork. ``seeds/grep.sh`` probes literal, extended and fixed-string
matching, quiet and inverted matching, and patterns beginning with a hyphen.
It rejects an unusable explicit ``GREP`` or ``WHP_GREP_SEED`` and rejects
selection of its own bridge as the seed.

``build.sh`` resolves ``WHP_GREP_SEED`` before the sed/Python/Autotools
bootstrap stages, publishes ``GREP`` as the exact selected executable, and
prepends the single-purpose ``scripts/whp-build/seed-bin`` directory to
``PATH``. Its ``grep`` launcher forwards every argument and exit code to
that same validated executable. The locked fast path avoids re-probing every
literal grep invocation. The wrapper is in the tracked source tree, so no
temporary PATH shim, new grep submodule or recursive grep bootstrap is needed.

Native bootstrap variable and cache integrity
---------------------------------------------

The early Automake, Autoconf and Git builders sanitize their child native
tool environments through ``scripts/bootstrap_env.py``. Poisoned target
``CC``, flags, Make overrides, Autoconf cache answers, pkg-config sysroots,
macro search paths and injected runtime-library variables cannot silently
reach their source configure or Make invocations. Selected tools are restored
explicitly, including the compiler verified by ``seeds/cc.sh``, the GNU Make
seed, configuration shell, GNU M4, Perl and Autotools.

Automake and Autoconf cache markers now include native CC/version,
configuration shell, selected SDK and deployment target. Both early
generators now validate the selected Xcode/CLT SDK before resolving the
native compiler and export the same ``SDKROOT`` to configure. This avoids
the split between a successful seed CC probe and a native configure that
cannot find ``unistd.h`` or other SDK headers. Git's cache
schema changes with its corrected environment contract. GNU Make rejects
malformed or nonexistent inherited ``ACLOCAL_PATH`` entries before using
them in generation and cache markers; valid absolute macro paths survive.
Only affected producer caches become stale. No global cache purge is needed.

Optional toolchain bootstrap requirements
-----------------------------------------

Libtool, sccache, Automake and mold are not common build-machine roots:

* **Automake/aclocal:** In ``BOOTSTRAP_AUTOMAKE=auto``, use a working host
  pair even on macOS. Only an absent/unusable pair, or explicit
  ``BOOTSTRAP_AUTOMAKE=1``, activates the pinned source bootstrap. Its Perl,
  Autoconf/autom4te, GNU Make and sed inputs are requirements of that
  *generation* lane, not of a usable host Automake installation.
* **Libtool/libtoolize:** A working system pair avoids the managed fallback.
  Building the maintainer-source fork requires GNU Make, the Autotools suite,
  GNU M4, Help2man, Texinfo, xz and the pinned nested source graph. Current
  ``ensure-libtool.py`` resolves source and tool identities before evaluating
  its marker; those identities are inputs to cache correctness, not evidence
  that every QEMU build requires the Libtool maintainer tools.
* **sccache/sccacher:** Placed after verified Git selection (the seed when LLVM is requested)
  and initialized submodule reconciliation, but before native
  Ninja source builds and native LLVM, after the Bash handoff. QEMU artifact
  zlib, SDL, and JACK remain compiler-selected, later libraries, not inputs to the sccache seed.
  Opt-in compiler caching is separate from C/C++,
  Meson and Ninja correctness. The pinned local-only build needs the selected
  Git, Cargo and Rust >= 1.91 when requested. Its cache marker includes the
  Rust/Cargo identities, source revision, and the selected native C/C++
  compiler versions and macOS SDK/deployment identity; removing these checks
  without an equivalent identity would risk reusing a mismatched binary.
  Cargo work directories are partitioned by the native producer and Rust
  toolchain, not by source revision, so an ABI change cannot reuse stale C
  archives while unchanged compilers retain incremental builds. A disabled
  sccache lane must not force Cargo or Rust into the core build.
* **mold:** Automatic selection does not build mold just because the source
  submodule exists. An already installed, marker-matching mold linker can be
  reused without CMake; CMake is checked after the cache miss. Compiler/link
  validation still runs before the linker is adopted. Explicit mold requests
  fail on incompatible ABI/linker flags rather than silently substituting it,
  especially for Darwin ARM64e authenticated fixups.

``BOOTSTRAP_AUTOMAKE=1`` and ``BOOTSTRAP_AUTOCONF=1`` remain forced modes;
``auto`` is a capability-first selection, not a request to rebuild solely
because the host is macOS. Retain real source/ABI and cache identity guards.

Bootstrap force-mode failure contract
-------------------------------------

Automake and Autoconf are promoted in dependency order. In ordinary
``BOOTSTRAP_AUTOMAKE=1`` or ``BOOTSTRAP_AUTOCONF=1`` mode, failure to
produce the pinned tool is fatal even if a usable system version exists.
Only ``auto`` can fall back to the host toolchain. Shell-only and portable
probe modes intentionally skip expensive bootstraps; they retain host
discovery without claiming a pinned tool was built.

Bootstrap memory-corruption validation
--------------------------------------

The normal bootstrap compilers and their cache markers remain free of
experimental sanitizer flags. The GNU sed Linux bootstrap CI instead
reconfigures the exact pinned/generated sed source in a distinct
``whp-sed-sanitized`` object directory using a native C compiler with
AddressSanitizer and UndefinedBehaviorSanitizer. It executes deterministic
basic, capture/backreference, binary-NUL and large-record cases, failing
on sanitizer diagnostics or abnormal exit. Leak detection is enabled for
the runtime smoke, but disabled only during Autoconf feature probes.
The macOS ARM64e sanitizer runtime has its own explicit
``asan-arm64e-runtime.yml`` validation; CI does not silently impose
Linux sanitizer flags on Apple bootstrap executables. A clean smoke
does not prove the absence of all memory-safety defects.

sed/Automake bootstrap boundary
-------------------------------

GNU sed has two different roles in the WHP bootstrap and they must not be
flattened into one executable slot.

**Seed sed** is a root capability. ``seeds/sed.sh`` validates the small semantic
subset needed by the bootstrap and rejects recursion back into itself. The
generic selector prefers the native host sed; it does not require GNU sed or
automatically promote a Homebrew GNU sed over a working system implementation.
The optional ``seeds/GNUsed.sh`` instead selects GNU sed explicitly through
``WHP_GNU_SED_SEED`` (or ``GNUSED``/``GSED``), checking GNU identity and
the actual ``--null-data`` behavior. On macOS it uses the selected installed
Homebrew ``gnu-sed`` formula's ``gsed`` or a separate selected provider.
Both adapters reject each other to prevent recursive host-tool selection.
The GNU-only selector never overrides ``WHP_SED_SEED`` or the public
downstream ``SED`` variable; selection is read-only and does not alter PATH.
The public ``build.sh`` resolves the native seed once as ``WHP_SED_SEED``
before the Python fallback or Automake bootstrap. Python, Automake, and GNU sed's own
self-bootstrap therefore consume one provenance identity rather than
independently rediscovering host sed implementations. The promoted
``SED`` is a distinct downstream tool; host-tools must not unset
``WHP_SED_SEED`` after the managed sed builder runs.

**Managed GNU sed** remains downstream of Automake and managed Autoconf. The pinned sed fork is a
maintainer-source checkout whose bootstrap explicitly requires Automake and
Autoconf; its gnulib path also requires M4. The sed fork's ``bootstrap.conf``
declares gettext, makeinfo, and Perl as build prerequisites. In the current
WHP invocation, ``--skip-po`` avoids PO refresh/download work but does not
remove those prerequisite checks, and the gettext path can still run
``autopoint`` because ``configure.ac`` uses GNU gettext macros.
The independent ``seeds/maintainer-tool.py`` selects GNU autopoint and
gettext >= 0.19.2 and gperf >= 3.1 before sed source generation. It
checks macro staging, gettext output, and actual gperf generation rather
than accepting the first executable on PATH. Explicit ``WHP_AUTOPOINT_SEED``,
``WHP_GETTEXT_SEED`` and ``WHP_GPERF_SEED`` overrides fail closed; automatic
selection searches later PATH entries and installed Homebrew formulae.
The selected tools are recorded in the sed bootstrap marker. Isolated
literal-name launchers preserve their selected identities without exposing
whole directories ahead of other managed tools. GNU Make shares the
autopoint selector, requiring its own 0.19.4 macro archive; full managed
Gettext stays downstream.
GNU sed consumes the exact admitted host ar/ranlib pair (managed Binutils
when requested, independent root otherwise), not a later PATH match.
The selected native linker is passed through the C compiler driver
using the same mechanism admitted by the linker seed. The cache includes
tool contents and archive flags. On a miss, a real indexed archive
and executable must link and run before replacing the existing sed.
GNU Mach-O ld is not substituted for Apple ld or a valid Mach-O LLD.
On Homebrew, its executable need not share a prefix with an installed
``share/aclocal/gettext.m4``; that external file is optional.
The real invariant is that autopoint stages ``m4/gettext.m4`` into
the isolated sed source, verified immediately after bootstrap and before
configure. The system macro search path is included only when it exists,
so a relocated gettext installation cannot cause a false prerequisite
failure or an empty ``ACLOCAL_PATH`` element.

The resulting order is therefore::

  seed Git + host compiler + seed GNU Make + seed sed
      |
      +--> Python fallback
      +--> managed Bash / Perl
      +--> Automake/aclocal -> Gawk -> Autoconf/autom4te
                              |
                              +--> managed GNU sed (using seed GNU Make)
                                      |
                                      +--> managed GNU Make
                                              |
                                              +--> managed Git
                                              +--> later Autotools consumers

Managed Autoconf/autom4te, M4, Perl, gettext/autopoint, makeinfo, and the pinned
gnulib checkout are prerequisites of the current maintainer-source sed path.
They are not later QEMU artifacts that should be moved ahead of sed; today
they remain root/tool prerequisites. A future release-style sed source profile
could retire some of these maintainer-only edges, but moving managed sed ahead
of Automake would instead create a bootstrap cycle.

Managed sed precedes managed GNU Make and Git. Its own configure/build uses
the independent Make seed, not the Make that it helps build. The admitted
Bash, Perl and Autotools producers remain before sed, and the independent
root sed stays available for their initial stages.

Bash bootstrap profile
----------------------

The managed Bash fork is used as a non-interactive implementation shell for
WHP build modules. It is always invoked with ``--noprofile --norc`` at the
orchestration boundary, so the bootstrap does not need to reproduce a full
interactive login shell.

The QEMU profile explicitly requests indexed arrays, conditional commands,
regular expressions, arithmetic commands and loops, and process substitution.
Seed selection, managed builds and cache reuse test these features at runtime.
Native Binutils and LLVM use ``BASH_REMATCH`` captures to read Git revisions
and compiler versions. OpenBIOS and macOS compiler checks use arithmetic loops.

The following subsystems are deliberately disabled in the managed profile:

* Readline, history, and bang-history. They are interactive facilities. This
  also removes Bash's normal build dependency on its bundled Readline/history
  archives; the pinned Bash Makefile lists 31 Readline objects and five
  history-library objects behind those dependency variables.
* Programmable completion, aliases, and the pushd/popd directory stack.
  The GNU firmware builder clears inherited Libtool settings by expanding
  variable names by prefix, so it works without ``compgen`` or Readline.
* Coprocesses and ``/dev/tcp``/``/dev/udp`` network redirections. Build
  orchestration uses explicit subprocesses and tools instead of Bash network or
  coprocess primitives.
* Restricted-shell mode and Bash debugger support. Neither is part of the WHP
  build-shell contract.
* Imported environment functions. WHP scripts do not export functions with
  ``export -f``, and disabling implicit function import reduces caller
  environment influence on the managed build shell.

This is intentionally a selective profile, not Bash's
``--enable-minimal-config``. The latter disables arrays, process
substitution, conditional commands, arithmetic commands, and other syntax that
the WHP already uses, so adopting it would create a fragile re-enable list.

GNU Make bootstrap boundary
---------------------------

The WHP owns the pinned ``toolchains/make`` fork and downstream bootstrap
consumers should honor one selected GNU Make through ``MAKE_CMD`` or
``MAKE``.  Bash, libisofs, OpenBIOS, SeaBIOS, the POSIX Python fallback,
and the i386 EFI GRUB bootstrap therefore converge on the same executable
selection instead of rediscovering ``make`` independently.

The pinned GNU Make ``master`` is currently a maintainer-source tree.  It
contains GNU Make's ``build.sh``, which can compile Make without an existing
Make program, but ``build.sh`` consumes ``build.cfg`` and other outputs
created by ``configure``.  The Git tree does not carry the release-style
generated ``configure``/``Makefile.in``/gnulib build inputs.

Those stages have different dependency boundaries. Make's
``bootstrap --gen`` path consumes gnulib, Autoconf/Automake, autopoint, and
the validated sed/configuration-shell environment, but its bootstrap scripts
do not execute GNU Make. The generated ``configure``, however, contains
Automake checks which execute ``${MAKE-make}``: for example
``AM_MAKE_INCLUDE`` probes include behavior and Automake's sanity machinery
can probe Make timestamp behavior. The seed Make is therefore a real
**configure-time** input even though ``build.sh`` itself is the no-Make
compile/link path.

The first GNU Make consequently remains an explicit seed rather than being
silently replaced. Python's POSIX fallback and the managed Automake stage also
consume that seed upstream. Managed Autoconf is produced after Automake,
then GNU sed may be built using the same independent Make seed. GNU Make
consumes the admitted active sed and GNU M4, with isolated literal-name
shims and matching environment variables. The seed sed is retained solely
for rebuilding sed. The selected pkg-config/pkgconf provider supplies host
macro discovery even with Guile disabled. The Gettext runtime remains a
later consumer of native LLVM and Make; its independent autopoint tool and
macro data are required before Make's source generation, avoiding a cycle.

After those prerequisites are available, ``BOOTSTRAP_MAKE=auto`` prefers the
pinned fork on macOS, ``BOOTSTRAP_MAKE=1`` forces it, and
``BOOTSTRAP_MAKE=0`` retains the seed. ``scripts/ensure-make.py`` stages the
exact QEMU gitlink and verifies that GNU Make's standalone bootstrap
declares the same audited Gnulib commit as QEMU:
``88b0d9a521afa02caf9bcd04a7b8e64a644179c2``. The Make fork retains
lightweight import overlays for the new Gnulib string comparisons, avoiding
a generated string header dependency in its independent shell build.

WHP gnulib source provider
~~~~~~~~~~~~~~~~~~~~~~~~~

GNU Make's immutable cache and the sed and Libtool forks' nested
gnulib gitlinks now obtain their respective pinned revisions from
https://github.com/retrochristian5000/gnulib. Each consumer retains its own module selection and audited gnulib revision:
Make uses the revision above, sed uses
``eb72eb6f75f5621c5d648acd11467fd124584617``, and Libtool uses
``491f1bb7d3049f3ab7825f3ee665c209658e9965``.
All three revisions were verified to exist in the WHP repository.
Do not replace these with its moving master HEAD without testing each
consumer's generated Autotools inputs and module licenses. Gnulib is a
source-level portability library, not a universal installed shared library;
each consumer imports the modules it needs. See
https://www.gnu.org/software/gnulib/manual/html_node/index.html.
Gettext's maintainer bootstrap remains a separate future integration;
it can mutate its staged gnulib checkout and must not share a writable
consumer cache. No standalone gnulib build or menu switch is required.

GNU Make CI restores only its pinned gnulib source and generated source
caches. Exact keys distinguish the gnulib provider/revision, host OS and
architecture; generated inputs additionally include runner image, source
gitlinks, bootstrap scripts, generation tools and path environment. The
existing helper validates both cache contents and generation markers before
reuse. No compiled Make, object tree or configure results are cached, so the
target-poison configure test and compiler-change rebuild still run. Only
successful master push runs save caches; there are no broad fallback keys.
See https://docs.github.com/en/actions/reference/workflows-and-actions/dependency-caching.

The final Make output marker intentionally includes configure/build inputs
such as the seed Make, compiler, configuration shell, pkg-config identity,
Autotools identities, and the fixed configure profile. A change in those
inputs can legitimately require ``configure`` and ``build.sh`` to run again
even when the Make gitlink did not change. That rebuild must not imply another
gnulib download or another Autoconf regeneration. Because the Make
source uses ``AM_GNU_GETTEXT``, its generated-source cache must also
contain ``m4/gettext.m4`` staged by autopoint. A cache missing that
macro is rejected and regenerated; merely having ``configure`` or a
matching marker is insufficient.

The helper therefore separates two reusable producer layers. Gnulib is stored
under ``BUILD_DIR/cache/gnulib/<commit>``, with its exact Git HEAD and clean
tracked state verified. Autoconf/Automake-generated Make source is stored
separately under ``BUILD_DIR/cache/make-generated`` and is keyed by the Make
revision, pinned gnulib commit, declared Autotools floors, actual generator
tool identities, autopoint, active sed and GNU M4, ``ACLOCAL_PATH``, host system, and
configuration shell. Its generation runs with ``--gen --no-git`` and with
the seed Make, compiler, and pkg-config removed from the generation
environment. Consequently a compiler or seed-Make change can rerun
``configure + build.sh`` while reusing both gnulib and the already-generated
Autoconf source. Network access is needed only when the immutable gnulib cache
is absent or invalid.

When the generated-source cache itself is stale, the maintainer generation
stage regenerates the Autoconf inputs from the pinned source. The required
Automake and Autoconf versions are read from that Make revision's own
``bootstrap.conf``; the helper does not maintain a second hard-coded version
floor. Automake/aclocal must identify as one GNU Automake version at or above
that floor. Likewise, ``autoconf``, ``autom4te``, ``autoheader``, and
``autoreconf`` must agree on one GNU Autoconf version at or above Make's
declared requirement.

The selected configuration shell is exported through both ``CONFIG_SHELL``
and ``SHELL`` and participates in the Make bootstrap marker. Make's bootstrap
library also contains literal ``sed`` and ``m4`` calls, so the validated active
providers are mirrored as ``bootstrap/make/seed-bin/sed`` and
``bootstrap/make/seed-bin/m4``; that private directory leads ``PATH``. The
``SED`` and ``M4`` variables and literal calls resolve to the same producers.

GNU Make's Git documentation warns that ordinary Git-tree VPATH builds are not
supported. That warning does not mean this WHP path should ignore the
build-directory interface intentionally provided for the no-Make bootstrap:
``configure.ac`` uses ``AC_CONFIG_LINKS([build.sh:build.sh])`` specifically to
place ``build.sh`` in the configured build directory. WHP therefore runs
``configure`` out-of-tree, verifies ``build.cfg``, ``config.status``,
``Makefile``, ``lib/Makefile``, ``src/config.h``, and the configured
``build.sh``, then executes that configured ``build.sh``. It does not bypass
``config.status`` by reaching back to the source copy.

Because this is a build-host tool, inherited target compiler/linker flags,
archive tools, pkg-config search roots, ``CONFIG_SITE``, and
Autoconf cache variables are removed before configure runs. The validated GNU
M4 selection is explicitly restored and its executable content, like sed's,
is included in the generated-source and install cache identities. The fixed WHP
configure profile disables dependency tracking, NLS, and Guile. The resulting
binary is promoted through ``MAKE_CMD``, ``MAKE``, and ``PATH`` for
Git, Libtool, libisofs, firmware, and the later QEMU build graph. This
keeps the ``Make -> Make`` edge visible as a seed boundary instead of
pretending it does not exist.

GNU Libtool bootstrap boundary
------------------------------

The pinned ``toolchains/libtool`` fork is a maintainer-source checkout, so
QEMU must generate its release-style Autotools files before configuration.
The managed bootstrap uses the fork's exact gitlink plus its nested
``gnulib`` and ``gl-mod/bootstrap`` gitlinks, stages them in an isolated
build workspace, suppresses translation downloads, and records the generating
Autotools identities in the cache marker.

This does not create a Libtool-to-Libtool cycle.  GNU Libtool's own
``bootstrap.conf`` deliberately sets ``LIBTOOLIZE=true`` because
``libtoolize`` is an output of the package being bootstrapped.  The WHP
helper also removes inherited ``LIBTOOL`` and ``LIBTOOLIZE`` variables
before running the maintainer bootstrap.  The real seed edge is therefore
GNU Make + Autoconf/Automake + Help2man/Texinfo/xz -> Libtool.

``BOOTSTRAP_LIBTOOL=auto`` keeps a complete existing GNU Libtool pair when
one is already available and otherwise attempts the pinned fork.
``BOOTSTRAP_LIBTOOL=1`` forces the fork.  A successful private bootstrap
exports ``LIBTOOL``, ``LIBTOOLIZE``, and its aclocal macro directory so
libisofs and future Autotools consumers see one coherent Libtool revision.
Apple's unrelated ``/usr/bin/libtool`` is never accepted as GNU Libtool.

Libtool consumer call sites
~~~~~~~~~~~~~~~~~~~~~~~~~~

* ``scripts/whp-build/python-libffi.sh`` and
  ``scripts/whp-build/gcc-host-math.bash`` use the independent
  ``seeds/libtoolize.sh`` before regenerating libffi, MPFR and MPC.
  Their pinned ``configure.ac`` files declare ``LT_INIT``.
* ``scripts/ensure-libisofs.py`` passes a selected GNU ``LIBTOOLIZE``
  to libisofs' ``bootstrap``. The child checks the generator's identity
  and exit status before copying macros and running aclocal. Its
  configure generates the library-specific ``libtool``.
* The pinned GNU M4 source declares ``LT_INIT`` and ``LT_LIB_DLLOAD``;
  gettext-runtime and gettext-tools also declare ``LT_INIT``. These
  are future maintainer-source generator edges, not requirements for
  the currently installed M4/gettext seeds. Do not move the managed
  Libtool bootstrap ahead of its own M4 and Autotools prerequisites.

Keep native Darwin archive tools separate from GNU Libtool and avoid
adding Libtool to Meson/CMake consumers solely because they build libraries.

libisofs bootstrap boundary
----------------------------

The Darwin libisofs bootstrap is an artifact-library edge, not a Meson-owned
subproject.  QEMU currently uses the pinned fork only for the metadata-assisted
ISO path.  Its QEMU profile is shared-only, library-only, and documentation-free:
``--enable-shared --disable-static --disable-demo --disable-docs``, with libacl
and libjte disabled.  The standalone libisofs fork keeps both demo and Doxygen
documentation enabled by default.

The prerequisites which must exist *before* libisofs are:

.. list-table::
   :header-rows: 1
   :widths: 22 18 60

   * - Dependency
     - WHP state
     - libisofs edge
   * - Python >= 3.9
     - managed/root
     - Runs ``scripts/ensure-libisofs.py``; therefore it is earlier than the
       libisofs source/configure/build steps.
   * - Git
     - managed after seed
     - Reads the QEMU gitlink and materializes the pinned
       ``toolchains/libisofs`` checkout.
   * - GNU Make
     - managed after seed
     - The seed GNU Make bootstraps the early Python/Autotools boundary. Once
       Automake and Autoconf exist, the pinned WHP Make is promoted through
       ``MAKE_CMD`` and ``MAKE``; libisofs therefore consumes the managed
       executable when that promotion succeeds.
   * - Autoconf + GNU M4
     - managed/root
     - Managed WHP Autoconf regenerates ``configure`` from the fork's
       maintainer source; GNU M4 remains a root capability checked by the
       libisofs helper.
   * - Automake/aclocal
     - managed/root
     - Generates the Makefile inputs.  The WHP Automake fallback is prepared in
       the seed/tool phase before libisofs.
   * - GNU sed
     - managed/root
     - Used by Autoconf/configure and selected before the libisofs bootstrap.
   * - GNU Libtool/libtoolize
     - managed/root
     - Must precede libisofs.  The managed Libtool path is deliberately after
       native LLVM promotion so its cached archive/binutils identities match the
       compiler family that will build libisofs.
   * - configuration shell
     - managed/root
     - Bash is preferred through ``WHP_BUILD_BASH``/``CONFIG_SHELL``; the
       generated project-local Libtool is tied to this configure environment.
   * - C compiler + archive/binutils tools
     - root/promoted
     - Seed compiler when native LLVM is disabled; promoted WHP LLVM tools when
       ``BOOTSTRAP_NATIVE_LLVM=1``.
   * - Darwin SDK/libSystem
     - root
     - Supplies the platform headers/runtime and the pthread/iconv facilities
       used by the current Darwin profile.
   * - zlib
     - managed/root library
     - libisofs links the artifact zlib selected before this stage and exports
       ``-lz`` to static consumers. When WHP stages a private zlib,
       ``WHP_ZLIB_PREFIX`` supplies its exact headers/archive; otherwise the
       usable host zlib remains authoritative. This edge exists before QEMU's
       later Meson dependency resolution.
   * - pkg-config/pkgconf
     - root probe tool
     - Detects a usable host libisofs and validates the private shared install.
       QEMU's later Homebrew path-normalizing wrapper is configure-state policy,
       not a library which must be built before libisofs.

The current audit found no WHP library or firmware component built *after*
libisofs which libisofs actually consumes.  SDL/JACK are independent QEMU host
libraries; the PowerPC/OpenBIOS, SeaBIOS/GRUB, and mold lanes are also
independent.  The ordering defect was tool selection rather than a missing
library build: canonical GNU Make selection previously happened in the later
QEMU preparation stage even though Automake, Libtool, and libisofs had already
needed Make.  The public build boundary now establishes the seed GNU Make
identity first, while the later stage only re-validates the same selection.

ACL and libjte are disabled in the QEMU libisofs profile and therefore are not
active edges.  The demo and documentation are both disabled at configure time.
The fork wraps its Doxygen target plus documentation install/uninstall hooks in
``BUILD_DOCS``, so QEMU cannot accidentally install stale ``doc/html`` output and
Doxygen is not part of the QEMU libisofs prerequisite graph.  This does not
affect QEMU's own documentation targets.
On macOS, the QEMU profile treats libisofs as an ABI-sensitive dependency
rather than merely checking that it compiled. The fork validates the 64-bit
Darwin widths exposed through its public API: data pointers, ``size_t``,
``ssize_t``, ``off_t``, ``time_t``, ``ino_t``, and typed xinfo function
pointers. The existing arm64e configure gate separately requires Clang
pointer-authenticated calls.

QEMU repeats that contract in its consumer link probe, rejects Apple-silicon
deployment targets below macOS 11, and queries the installed dylib
with ``lipo -archs``. The private dylib must report exactly one architecture
and it must exactly equal the requested Mach-O architecture. This is
significant for ``arm64e`` because it is a distinct Mach-O CPU subtype, not
merely an ``arm64`` spelling alias.

Bootstrap command failures are stage-labelled and retain the exact command,
working directory, exit status, and the final bounded output tail while still
streaming build output live. Post-install consumer validation keeps
pkg-config-version, compile/link, and executable-runtime failures distinct
instead of collapsing them into one boolean message. The consumer probe source
is written to its temporary ``probe.c`` before Clang is invoked; this is part
of the tested bootstrap contract so a missing probe input cannot be hidden by a
generic validation failure.

The dylib's Mach-O install name must resolve to the installed versioned
library under the selected prefix. The consumer is linked and executed
without relying on an ambient DYLD library search path.

The xinfo implementation was audited for pointer-authentication hazards. Its
function-pointer keys remain stored, compared, and invoked as the declared
``iso_node_xinfo_func`` type rather than being flattened through integer or
data-pointer storage.
The private QEMU install no longer invokes blanket ``make install``. It calls
Automake's generated ``install-libLTLIBRARIES`` for the dylib and the stable
``install-data`` aggregate for the public header plus generated pkg-config
metadata. The fork's macOS CI uses the same contract; the old
``install-pkgconfigDATA`` leaf was invalid because
``nodist_pkgconfig_DATA`` generates a differently named leaf target.

Caller overrides of ``INSTALL``, ``INSTALL_DATA``, ``INSTALL_PROGRAM``,
``INSTALL_SCRIPT``, ``INSTALL_STRIP_PROGRAM``, ``MKDIR_P``, ``mkdir_p``, and
``LN_S`` are removed before configure, so an ambient build environment cannot
replace the locally detected install utilities. The targeted install bypasses
libisofs' ``install-exec-hook`` (including ldconfig), documentation hooks, and
any future package install class not explicitly admitted to QEMU.

Libtool may still create ``libisofs.la`` while installing the shared library;
QEMU removes that metadata because consumers use the dylib and pkg-config.
The post-install check requires ``libisofs.dylib``, ``libisofs.h`` and
``libisofs-1.pc`` and rejects a stale libisofs static archive. An archive
from a previous managed install is removed on migration; unrelated shared
prefix files remain untouched.
The QEMU configure profile also disables local-filesystem metadata features
that the Darwin call site does not request: xattr import/export, Linux
``chattr`` flags, XFS-style project IDs, and the directory-record prediction
debug check. Zlib stays enabled because QEMU imports existing ISO images and
compressed-image content remains a valid read-path capability.

After ``bootstrap`` has generated ``configure`` and ``Makefile.in``, the QEMU
workspace prunes maintainer-only material that cannot participate in the
private build: ``demo/``, ``doc/``, the obsolete ``test/`` tree, GitHub/IDE
metadata, and release-planning text such as ``TODO``/``ChangeLog``/``Roadmap``.
Core source, ``configure.ac``, ``Makefile.am``, ``acinclude.m4``, generated
Autotools helpers, and dependency tracking remain intact. The fork also avoids
generating ``doc/doxygen.conf`` at configure time when ``--disable-docs`` is
active, so pruning ``doc/`` cannot create a configure-time dependency hole.
The private libisofs build owns its compiler/linker flag boundary. QEMU global
``CFLAGS``, ``CPPFLAGS``, ``CXXFLAGS``, Objective-C flags, ``LDFLAGS``,
``LIBS``, ``CPP``, and ``LD`` are removed before configure. Ambient search
roots such as ``CPATH``, ``LIBRARY_PATH``, Darwin ``DYLD_*`` paths, and
pkg-config search/sysroot variables are isolated as well. This prevents a
Homebrew or caller dependency from re-entering the build after the explicit
flags were cleared, and prevents QEMU-only linker policy such as
``-fuse-ld=lld`` or ``--read-workers`` from being appended to libisofs.

The helper reconstructs only its GNU C11/strict-prototype policy and the
resolved Darwin ABI triplet in ``CFLAGS``. Caller ``CPPFLAGS`` are still erased,
but macOS receives one dependency-owned input define,
``-D_DARWIN_C_SOURCE=1``, so Darwin system extensions are explicit on every
libisofs compile path. Autoconf probe results such as
``LIBISOFS_DARWIN_ABI64``, ``LIBISOFS_ARM64E_ABI``, large-file defines, and
``HAVE_*`` remain configure-owned and are not predeclared by the wrapper.
``LDFLAGS`` remains empty unless a managed dependency such as
``WHP_ZLIB_PREFIX`` contributes only its private library search path; compiler-driver
links consume the Darwin ABI triplet once through ``CFLAGS``. LLVM
``AR``/``RANLIB``/``NM``/``STRIP`` and ``LIPO``
remain intentional tool selections, but QEMU's exported ``LD=ld64.lld`` does
not: Clang chooses the platform linker for libisofs Darwin/arm64e configure
and link probes.

When the managed zlib bootstrap publishes ``WHP_ZLIB_PREFIX``, the private
libisofs configure receives that exact prefix through dependency-owned
``CPPFLAGS``/``LDFLAGS`` search paths. The post-install smoke test then
replaces inherited pkg-config search state with the private libisofs directory
and uses the explicit zlib library path. This keeps validation on the exact
artifact pair rather than rediscovering a Homebrew/SDK copy.

The fork's iconv probe is also kept out of global link state after configure
validates it. On Darwin the required ``-liconv`` remains represented once by
``ICONV_LIBS``/the static pkg-config metadata instead of appearing both in
global ``LIBS`` and the library's explicit dependency list.

The private install step deliberately avoids Automake's generated leaf target
names. In particular, ``nodist_pkgconfig_DATA`` generates
``install-nodist_pkgconfigDATA``, not ``install-pkgconfigDATA``. QEMU therefore
installs the static library with ``install-libLTLIBRARIES`` and delegates headers
and generated pkg-config metadata to Automake's stable ``install-data``
aggregate. The exact install target set is part of the workspace identity so
incremental reuse cannot hide a future install-contract change.

QEMU configures the fork with ``--disable-debug``. The fork now respects an
explicit caller ``CFLAGS`` and no longer prepends its historical debug/warning
or optimization bundle on top of orchestrator-owned flags; only the
``DEBUG``/``NDEBUG`` semantic define follows the selected debug mode.
This empty-``LDFLAGS`` policy is tied to the pinned Automake C link template,
which expands ``$(CCLD) $(AM_CFLAGS) $(CFLAGS) $(AM_LDFLAGS) $(LDFLAGS)``.
Thus the Darwin ABI triplet in ``CFLAGS`` reaches Libtool's compiler-driver
link exactly once. If that Automake template changes, the libisofs shared-library test
must fail before the policy is reconsidered.

The global ``-Werror=strict-prototypes`` check remains intentional. The pinned
WHP Autoconf emits ``char func(void)`` declarations for both ``AC_CHECK_LIB``
and ``AC_CHECK_FUNC`` probe paths, so strict-prototype warnings do not turn
valid zlib/iconv/function checks into false negatives.





Darwin still falls through libisofs' generic local-filesystem feature branch,
so native macOS xattr import/export remains a feature gap. Do not map Darwin
onto the Linux or FreeBSD AAIP adapter as an ABI shortcut: the underlying
xattr interfaces have different platform signatures and semantics. A future
Darwin adapter should be implemented and probed explicitly.


Wine and Windows ABI validation
-------------------------------

The WHP Wine fork is pinned at ``toolchains/wine`` from the
``retrochristian5000/water`` repository.  The source identifies itself as
Wine 11.16 and already carries a generated ``configure`` script, so an
ordinary build does not need to regenerate Autoconf inputs first.

Wine has four distinct WHP roles and they must remain distinguishable:

#. **Windows API implementation evidence.** Wine's ``include/*.h``,
   ``include/*.idl``, and ``dlls/*`` trees expose API names, structures,
   interfaces, DLL organization, and implementation behavior. They are useful
   comparative evidence for Windows API studies, but they are not automatically
   the normative definition of Microsoft's ABI or API.
#. **Windows cross-development tools.** Wine supplies tools including
   ``winegcc``, ``winebuild``, ``widl``, ``wrc``, and
   ``winedump``. These provide an independent lane for producing and
   inspecting PE/COFF-facing artifacts.
#. **LLVM Windows validation.** WHP LLVM may produce Windows-targeted PE/COFF
   binaries first; Wine can then execute or inspect compatible outputs. This
   direction is ``LLVM -> Windows artifact -> Wine validation``, not a
   Wine dependency inside LLVM's bootstrap.
#. **Wine cross-build research.** Wine's configure logic supports PE
   architecture selections including ``aarch64`` and ``arm64ec``, and
   cross-compiling Wine requires an already-built Wine tools directory through
   ``--with-wine-tools=DIR``. Native Wine tools and target Wine artifacts
   therefore form separate build roles.

The native LLVM distribution includes ``llvm-rc`` and ``llvm-windres``
for Windows resource scripts such as QEMU's ``version.rc``.  It does not
require ``llvm-mt`` to build those resources.  ``llvm-mt`` merges Windows
application XML manifests; it does not manage WHP build manifests or Mach-O
metadata. A downstream PE/COFF CMake consumer may opt in with
``NATIVE_LLVM_WINDOWS_MANIFEST=1`` when a compatible native libxml2 is
available. That flag selects ``LLVM_ENABLE_LIBXML2=FORCE_ON`` and installs
``llvm-mt`` only after checking an actual XML merge. Missing libxml2 is an
explicit configure failure rather than an unusable manifest-tool executable.
The default is off, preserving lean ARM64/ARM64e/macOS and other host builds.
A consumer must select its manifest tool explicitly when necessary; simply
installing ``llvm-mt`` does not add a QEMU manifest link step.

Do not merge Windows ``arm64ec`` with Apple ``arm64e``. ``arm64ec``
belongs to the Windows PE/ABI lane; ``arm64e`` belongs to Apple's
pointer-authenticated Mach-O ABI lane. A spelling resemblance is not an ABI
edge.

The first Wine integration is intentionally ``planned``, not
``managed``. The full Wine feature surface has many optional dependencies,
and a WHP bootstrap should select an explicit profile rather than silently
turn every available host library into a required build root. Wine's basic
documented source-build requirements include GNU Make, flex, bison, a host
compiler, and the platform's development headers/tooling; graphics, audio,
security, multimedia, USB, printing, and similar libraries remain conditional.

Darwin user-mode recovery
-------------------------

Darwin/macOS user-mode is a ``planned`` QEMU execution target rather than
a third-party dependency. The recovery contract and ABI boundaries are
tracked in :ref:`whp-darwin-user`. LLVM may generate Mach-O test fixtures
for this lane, but Darwin-user must not become a prerequisite for the LLVM
bootstrap that generates those fixtures.

Meson-owned subprojects and wraps
---------------------------------

Meson wraps such as dtc, slirp, Berkeley SoftFloat/TestFloat, libblkio,
libvfio-user, keycodemapdb, and Rust crates are not top-level git submodules.
They remain inside QEMU's Meson dependency graph.  Do not pre-build them from
the WHP launcher merely to make them look like the top-level
``toolchains/*`` sources.

Berkeley SoftFloat/TestFloat use ``patch_directory`` to supply their
``meson.build`` and ``meson_options.txt`` from the tracked QEMU
``subprojects/packagefiles/`` trees. The upstream Git checkouts do not
necessarily contain these Meson files. An older interrupted fetch or an
external checkout can leave the source directory present but unpatched.
The pinned WHP Meson wrap resolver now restores *only absent* package files
when the existing checkout lacks its build file, including in offline
``wrap_mode=nodownload`` builds. It preflights all existing patch-file
collisions, refuses conflicting files and unsafe patch paths, and does not
reset, fetch, change branches, or recreate the source directory.
An existing ``meson.build`` continues to use Meson's original validation
path; files already present are never silently replaced by this recovery.
The fork's ``unittests.wraptests`` guard successful restoration, conflict
preservation, and subsequent no-op resolution.

The DTC wrap in ``subprojects/dtc.wrap`` resolves the internal libfdt
fallback from the WHP-owned ``retrochristian5000/dtc`` fork at an immutable
commit.  This is a Meson-owned subproject, not a second vendored copy or a
new top-level git submodule.  The top-level gitlink updater rejects
``subprojects/*`` paths before updating any gitlink, while DTC's own
reconciliation helper honors the selected ``GIT`` command from the WHP
host-tool bootstrap.  Git implementation changes therefore must not silently
split the DTC fetch path from the other pinned dependency fetches.
On a clean, detached, stale DTC checkout the helper fetches the exact wrap
revision directly from the wrap URL without relying on or changing the
checkout's ``origin`` remote.  A custom remote or a missing ``origin``
therefore cannot block a verified pinned Git fetch.  Local source edits and
attached stale branches are still protected.  The helper's ``--diagnose``
mode reports the Git boundary without fetching or modifying sources.

In ``menuconfig``, ``QEMU libfdt provider`` maps to Meson's existing
``fdt`` option (``auto``, ``system``, ``internal``, ``enabled``,
or ``disabled``).  The default is ``auto``, preserving native QEMU
dependency selection.  The separate ``Prefetch missing pinned DTC checkout``
choice maps ``y`` to ``WHP_DTC_FETCH_MISSING=1`` and opts into the existing
pre-Meson ``--fetch-missing`` helper; by default (``n``) DTC remains
Meson-lazy. ``auto`` resolves to prefetch only with an explicit internal
libfdt provider and downloads enabled. The warning-as-error menu also
accepts ``auto`` to defer to QEMU configure instead of forcing either
``--enable-werror`` or ``--disable-werror``; its default remains ``y``.
With downloads disabled, prefetch cannot obtain an absent pinned commit.
Neither choice rewrites ``dtc.wrap``, switches a development branch, or
cleans the incremental build directory.

DTC wrap upgrade protocol
~~~~~~~~~~~~~~~~~~~~~~~~~

Meson first resolves an existing DTC directory containing ``meson.build``
without re-fetching the Git revision.  Its
``.meson-subproject-wrap-hash.txt`` stores a checksum of the UTF-8 wrap
text; a mismatch warns of changed metadata, but does not verify DTC HEAD.
The expected SHA-256 is derived from the live ``dtc.wrap`` text, not
an embedded digest or the DTC source files.
The DTC fork now ignores its generated ``.meson-subproject-wrap-hash.txt``
so Meson's metadata does not falsely mark DTC's own Git source as dirty
or alter Git-based ``vcs_tag`` results.  That change is pinned through
QEMU's immutable DTC wrap revision rather than by following a branch.  Reconciliation parses the
pinned Git revision and computes this digest from one UTF-8 snapshot,
rechecks the wrap before writing the marker, and refreshes a missing
marker.  A changed revision, URL, or fetch depth changes the computed
wrap checksum; a DTC source modification without a wrap change does not.
A concurrent wrap edit prevents a stale marker from being installed.
The digest is independent of ``CI``, ``PYTHONHASHSEED``,
``WHP_SOURCE_UPDATE``, ``WHP_MESON_PROVIDER`` and
``MESON_PACKAGE_CACHE_DIR``; these affect workflow execution or
source resolution, not the SHA-256 input. ``CI`` and
``WHP_SOURCE_UPDATE_DONE`` affect the parent QEMU source updater, not
the independent post-host DTC step. ``QEMU_FDT_MODE=system/disabled``
skips internal DTC; ``WHP_SOURCE_UPDATE=0`` also skips it unless
``WHP_DTC_FETCH_MISSING=1`` requests a prefetch. A missing DTC
checkout normally remains Meson-lazy. Read-only diagnosis now prints
the expected text checksum even before DTC has been fetched, and
reports DTC eligibility separately from the parent source updater.

The tracked QEMU ``configure`` must be executable (``100755``).
Without that Git file mode, direct ``../configure`` invocations
fail with permission denied *before* Meson can verify a DTC wrap.
Do not attribute that failure to SHA-256.  The early parent source updater
treats ``CI=0`` and ``CI=false`` as disabled CI flags rather than silently
skipping the parent refresh.  The read-only DTC diagnostics expose both
the hash input and relevant environment controls without rewriting the
stored marker.
The pinned WHP Meson fork also parses and SHA-256 hashes a single UTF-8
wrap snapshot, instead of reading the changing wrap file twice.  Its wrap
unit tests are invoked during QEMU's internal-DTC macOS workflow.  This
complements QEMU's pre-Meson reconciliation; Meson's generic existing-source
wrap validator does not replace the exact DTC Git-revision check.
The WHP reconciliation step must therefore check the pinned Git revision,
validate DTC's Meson interface and declared version, and only then refresh
that marker.  The present fork pin is DTC 1.8.1, whose Meson project reads
``VERSION.txt``; original DTC 1.6.0 is not compatible with QEMU's
``dtc:tests`` option.  A minimum DTC version of 1.8.1 is enforced in
the helper for both existing and proposed revisions.  Future versions
such as 1.9.0 may still pass when their Meson interface is compatible.
The DTC version is independent of the version of the Meson executable.
A post-Meson read-only verification of explicit ``-Dfdt=internal``
builds now confirms that the resolved DTC checkout's Git HEAD matches the
immutable wrap revision, DTC's Meson libfdt interface remains compatible,
the checkout has no nonignored source changes, the generated marker is
Git-ignored, and its SHA-256 equals the current UTF-8 wrap text digest.
``--verify`` returns a failure on a missing/stale marker, an unexpected
checkout, or source drift without refreshing the marker or moving HEAD.
The existing pre-Meson reconciliation remains responsible for any safe
repair; the post-Meson verification does not turn a diagnostic into a
source update. Parent Git release archives keep their vendored-source
configuration path, and system/disabled libfdt providers bypass this check.
The macOS workflow verifies both the default venv Meson and pinned WHP
Meson fork after configuration and again following incremental reconfigure.
The early QEMU source fast-forward updater handles only the parent Git
revision and submodule URL metadata. It must fail the launcher when
``WHP_SOURCE_UPDATE=1`` fails, rather than silently continuing with stale
QEMU source. After ``host-tools.sh`` selects WHP-managed or verified seed
Git, ``scripts/whp-build/update-submodules.py`` compares the pinned gitlinks
from QEMU's current ``HEAD`` with **already initialized** submodule working
trees and updates clean, detached, stale checkouts to the exact gitlink.
Locally available pinned commits require no fetch; missing pinned commits
may be fetched only for their initialized submodule. Every differing
checkout is preflighted for local modifications and attached branches
before any checkout is moved; failures stop the build instead of hiding
source drift. Never use ``git submodule update --remote`` or a hard reset
here. Uninitialized firmware/toolchains stay lazy, and Meson-owned wraps
remain outside the Git submodule updater. ``WHP_SOURCE_UPDATE=0`` skips
both automatic Git phases; automatic mode skips network refresh in CI.
The launcher reconciles an existing DTC
checkout **after** loading saved menuconfig settings and selecting the
requested Python and Git in ``host-tools.sh``, even when the incremental
QEMU build would otherwise skip ``configure``. This avoids invoking a seed
Git or incidental system Python before the requested host tools exist.
A parent Git refresh alone cannot change the Meson-owned DTC source or its
stored hash. The post-host-tools repair preserves local changes, attached
development branches, and build outputs. It leaves missing DTC checkouts lazy
unless ``WHP_DTC_FETCH_MISSING=1`` explicitly requests prefetch. When
``QEMU_FDT_MODE=system`` or ``disabled``, neither the launcher nor
``configure`` reconciles DTC, because those libfdt modes never enter
Meson's internal DTC subproject. The actual system library is still checked
by Meson; an absent or incompatible system libfdt remains a proper configure
error. For ``auto`` and ``enabled``, the internal fallback remains possible
and reconciliation is retained. Disabling source updates with
``WHP_SOURCE_UPDATE=0`` skips automatic post-host-tools repair, although
QEMU ``configure`` retains its required pre-Meson check when the libfdt
provider might be internal.
Use the mutating helper without ``--diagnose`` to perform an explicit
repair; ``--diagnose`` reports state only.

A further independent identity is the DTC commit tree, visible through
``git -C subprojects/dtc rev-parse HEAD^{tree}``.  Its hash identifies the
committed DTC source, unlike the SHA-256 wrap marker.  Even matching Git
HEAD and wrap marker cannot prove an unchanged local working tree: the
reconciliation helper now checks nonignored Git source changes on its
matching-pin fast path.  Ignored generated build files remain untouched.
The read-only ``--diagnose`` output shows HEAD, pinned revision,
their tree hashes (when available), local changes, DTC version and
Meson interface status, so source changes cannot hide behind metadata.

For a future fork revision, update only the immutable ``revision`` in
``subprojects/dtc.wrap`` after reviewing the new DTC source.  QEMU
currently passes DTC options ``tools``, ``yaml``, ``python``,
and ``tests``, and consumes ``libfdt_dep``.  The helper validates these
before checking out a *new* revision using read-only Git object access.
It understands both ``meson_options.txt`` and newer ``meson.options``.
Incompatible upgrades are rejected while preserving the old HEAD, marker,
and Meson build graph; they require an explicit coordinated QEMU change,
not a forced marker update.  New revisions can reuse already-fetched commits
offline and are not taken from a floating branch.

After reviewing a candidate, run the DTC reconciliation tests and both the
venv and pinned-fork Meson internal-DTC configure checks.  Retain the
incremental-reconfigure check and the libfdt Ninja/link validation.  An
upgrade is not complete merely because its wrap hash changed.  Never
``git stash``, reset DTC sources, or wipe an existing QEMU build just
to make a marker match.

QEMU continues to prefer usable system libfdt
when selected; the internal fallback builds only libfdt (without DTC tools,
Python bindings, or DTC's standalone tests).  Keep the wrap revision pinned;
do not replace it with a floating branch or rebuild DTC separately in the
WHP launcher.  The October 2026 fork update modernizes macOS native
shared-library test linking and Flex/Bison CI coverage.  It also fixes
``dtc -O asm`` on Mach-O: the generated DTB header uses C-computed
big-endian offsets instead of assembler shifts of forward label
differences (which Apple Clang rejects as non-relocatable).  Existing
assembly labels remain exported.  These are host toolchain portability
changes, not new Apple API dependencies in the portable libfdt ABI.

FDT symbol-link verification
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

``system/device_tree.c`` calls the libfdt function ``fdt_nop_node``.
Our pinned DTC fork defines it in ``libfdt/fdt_wip.c``; the DTC Meson
``libfdt`` target includes that source.  QEMU's ``system/meson.build``
attaches the ``fdt`` dependency to the conditional device-tree source,
and the top-level ``meson.build`` explicitly keeps ``fdt`` on the
system-emulator executable's link dependencies after extracting system
objects.  Do not replace this with a copied libfdt implementation or
hard-coded linker flags in the WHP Ninja launcher.

For a persistent Meson build configured with the internal DTC provider,
audit the generated graph without rebuilding or resetting it::

    python3 scripts/tests/test-fdt-ninja-link.py build --internal

The audit checks ``build.ninja`` through Ninja's query and expanded
compilation database (including response files), verifies that the DTC
checkout matches the pinned wrap commit, and checks that
the link includes the internal ``libfdt.a`` and builds ``fdt_wip.c``.
After successful compilation, append ``--built`` to inspect the
archive's exported ``fdt_nop_node`` symbol with ``nm``.

If an existing build still selects an unsuitable system libfdt,
reconfigure that *same* build directory with ``-Dfdt=internal`` through
Meson and allow Ninja to regenerate its dependency graph.  Never delete
the whole build tree merely to change the libfdt provider.  If a source
checkout is stale relative to the DTC wrap pin, repair only that
Meson-owned subproject, respecting local modifications and the recorded
revision.  The PPC CI lane explicitly selects ``-Dfdt=internal`` and
uses the resulting archive for the FDT node-removal runtime test;
a host ``-lfdt`` runtime test alone does not validate the WHP fork.

Aften and JACK
--------------

Aften and JACK have two distinct possible edges and they must not be merged.

The WHP JACK fork uses Aften for the macOS CoreAudio server driver's AC-3
encoder.  Its ``--client-only`` profile deliberately skips Aften because that
server driver is not compiled.  QEMU's current ``scripts/ensure-jack.py``
uses ``--client-only``, so the present QEMU JACK bootstrap does not need to
build Aften first.

Aften nevertheless remains a first-class editable submodule.  It may be used
directly by a future QEMU A/52/AC-3 audio sink or another QEMU feature without
being routed through JACK.  That direct QEMU edge is currently ``planned``:
the QEMU Meson/audio tree does not yet link libaften.

The Aften fork recognizes ``aarch64``, ``arm64``, and ``arm64e``.
AArch64 currently uses the portable scalar C implementation; x86 and
PowerPC/AltiVec have the existing architecture-specific SIMD code.  NEON is
therefore an optimization opportunity, not a dependency that should be
claimed as already implemented.

ThreadSanitizer optional capability providers
---------------------------------------------

Audit provenance: LLVM gitlink 24bc7b7733d297531ca04fb557cd233d99cc9b61, QEMU wrapper
at 9d622b1291540832771d0929dd973e9edc974695. These are prospective
diagnostic and runtime improvements, not required dependencies.
Keep race detection, stack capture/unwinding and symbolization
separate: decoding a PC cannot recover a frame that was never
captured, and a more complete report does not repair a race or an
incorrect happens-before model.

Matched external symbolizer and debug artifacts
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The QEMU native LLVM distribution component list in
``scripts/bootstrap-native-clang.bash`` does not explicitly include
llvm-symbolizer or dsymutil. It includes LLDB/liblldb on the
selected macOS LLDB lane. This is an installation-inventory gap,
not proof that the tools are absent from the build tree or host.
First investigate opt-in installation of matched-revision
llvm-symbolizer and dsymutil, or admission of existing native
tools. No new LLVM source gitlink is necessary.

The pinned `compiler-rt/lib/sanitizer_common/sanitizer_symbolizer_posix_libcdep.cpp <https://github.com/retrochristian5000/LLVM/blob/24bc7b7733d297531ca04fb557cd233d99cc9b61/compiler-rt/lib/sanitizer_common/sanitizer_symbolizer_posix_libcdep.cpp>`__
accepts an explicit external_symbolizer_path; on Apple, automatic
external discovery prefers atos, then llvm-symbolizer, then
addr2line if allowed. dladdr is an additional Apple fallback.
Use the selected runtime's actual flags and executable protocol;
a shell adapter named llvm-symbolizer.sh is not automatically
equivalent to the provider. Candidate seeds may resolve an
absolute executable path, not intercept every symbolization
request. Use dsymutil to generate matched Mach-O debug bundles
where required; verify UUIDs, architecture slices, module offsets,
inline frames and source lines. Preserve raw PC evidence when
symbolization fails. No PATH or loader override is required.

Unwinder and instrumented C++ runtime
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The pinned `compiler-rt/CMakeLists.txt <https://github.com/retrochristian5000/LLVM/blob/24bc7b7733d297531ca04fb557cd233d99cc9b61/compiler-rt/CMakeLists.txt>`__ declares
COMPILER_RT_USE_LLVM_UNWINDER (default OFF),
COMPILER_RT_ENABLE_STATIC_UNWINDER and
SANITIZER_USE_STATIC_LLVM_UNWINDER. LLVM libunwind is already
in-tree. However, `compiler-rt/lib/tsan/rtl/CMakeLists.txt <https://github.com/retrochristian5000/LLVM/blob/24bc7b7733d297531ca04fb557cd233d99cc9b61/compiler-rt/lib/tsan/rtl/CMakeLists.txt>`__
uses COMPILER_RT_UNWINDER_LINK_LIBS in its non-Apple dynamic
link list, whereas the Apple shared runtime uses
SANITIZER_COMMON_LINK_LIBS and objc. The generic unwind switch
alone therefore does not establish Darwin TSan unwinder linkage.
The Linux slow unwinder source has a non-Apple platform guard.
Trace the actual Darwin stack capture and report paths before
wiring an alternate library. TSan's shadow-stack capture is not
automatically replaced by an exception unwinder.

The pinned `compiler-rt/lib/tsan/CMakeLists.txt <https://github.com/retrochristian5000/LLVM/blob/24bc7b7733d297531ca04fb557cd233d99cc9b61/compiler-rt/lib/tsan/CMakeLists.txt>`__
also exposes libcxx_tsan, a custom TSan-instrumented libc++ build
requiring COMPILER_RT_LIBCXX_PATH, COMPILER_RT_LIBCXXABI_PATH,
Clang as the test compiler, and a non-Android target. QEMU's
macOS LLVM runtime selection presently lists compiler-rt, not a
custom instrumented libc++/libc++abi pair. Investigate as an
isolated test profile; do not replace system libc++ globally.
Instrumented C++ library code may expose accesses missed in
uninstrumented libraries; runtime recursion, initialization,
ABI compatibility and allocator ownership still require testing.

Additional symbolization providers
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The pinned `compiler-rt/lib/sanitizer_common/sanitizer_symbolizer_libbacktrace.cpp <https://github.com/retrochristian5000/LLVM/blob/24bc7b7733d297531ca04fb557cd233d99cc9b61/compiler-rt/lib/sanitizer_common/sanitizer_symbolizer_libbacktrace.cpp>`__
contains a conditional libbacktrace implementation. It requires
SANITIZER_LIBBACKTRACE, POSIX, BACKTRACE_SUPPORTED, and
!BACKTRACE_USES_MALLOC. Optional C++ demangling has an additional
SANITIZER_CP_DEMANGLE gate. It is a candidate external source
provider only after a native Mach-O/arm64e and allocation-safety
audit. Do not treat a generic libbacktrace installation as
admitted or add it as a required dependency.

COMPILER_RT_ENABLE_INTERNAL_SYMBOLIZER activates the optional
in-process symbolizer build. The pinned
`compiler-rt/lib/sanitizer_common/symbolizer/scripts/build_symbolizer.sh <https://github.com/retrochristian5000/LLVM/blob/24bc7b7733d297531ca04fb557cd233d99cc9b61/compiler-rt/lib/sanitizer_common/symbolizer/scripts/build_symbolizer.sh>`__
requires Clang/Clang++, llvm-tblgen, llvm-link, opt, llvm-ar,
CMake, Ninja, Make, zlib and private static libc++/libc++abi
plus LLVM debug/object libraries. Its fallback clones zlib
without a fixed revision and uses unbounded make -j, platform
path assumptions and LLD/LTO flags. Use QEMU's existing pinned
zlib only after validating the correct ABI; repair source
acquisition, job limits, quoting, incremental build and symbol
visibility before adopting the script. The Apple TSan shared
target does not list RTSanitizerCommonSymbolizerInternal in its
OBJECT_LIBS, unlike the non-Apple TSan runtime path. This is
an experimental port, not an enable-only Darwin feature.
Keep the external symbolizer baseline.

Synchronization and validation boundaries
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Compiler-rt always enables libdispatch interception on Apple.
The optional non-Apple COMPILER_RT_INTERCEPT_LIBDISPATCH path
uses -fblocks and test linkage with BlocksRuntime and dispatch;
a custom install path is supported. Existing Darwin interceptors
use system dispatch queue offsets and synchronization semantics.
Do not introduce a second libdispatch provider on macOS.
Potential Swift libdispatch and BlocksRuntime source work belongs
to a specifically selected non-Apple lane.

For Darwin/arm64e acceptance, first compare known-race and
race-free pthread and dispatch fixtures, then C++ synchronization,
exception/unwind and stack-lifetime fixtures. Check correct
source locations, complete captured stacks where expected,
authenticated return address handling, dylib linkage and
absence of new false reports or runtime crashes. Measure
diagnostic overhead and memory footprint separately from
correctness. Do not increase shadow/history buffers or
weaken interceptors merely to suppress reports. Record an
explicit optional profile and source/SDK/ABI identity before
changing defaults or promoting any external provider.

libffi as an optional TSan ABI test provider
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

libffi is a prospective shared dependency for testing foreign calls
and callbacks, not a replacement for TSan shadow memory, stack capture,
synchronization, or architecture-specific interceptors. The current
LLVM gitlink 24bc7b7733d297531ca04fb557cd233d99cc9b61 has no explicit
libffi dependency in the inspected TSan runtime CMake file, POSIX
interceptors, common interceptor declarations or TSan test configuration.
LLVM_ENABLE_FFI controls the LLVM interpreter's FFI::ffi linkage; it
does not enable TSan integration.

Existing consumers can inform provider admission:

* GLib at b7be6b4756240b522516951ca25f9e2c28d06e04 requires libffi
  >= 3.4.8 and has its existing Meson provider path.
* Python at e74ab1108e60ee3b63918ccd14695bcea866d7d0 probes libffi
  including an Apple SDK path. Modules/_ctypes/callbacks.c prepares
  closures and checks ffi_prep_closure_loc availability on Apple;
  its Apple arm64 path rejects the obsolete closure fallback.
* LLVM's llvm/cmake/config-ix.cmake conditionally finds FFI and
  llvm/lib/ExecutionEngine/Interpreter/CMakeLists.txt links FFI::ffi
  when selected. That interpreter option remains independent of TSan.

Upstream source and release evidence:

* `libffi configure.ac <https://github.com/libffi/libffi/blob/master/configure.ac>`__
  probes compiler pointer-authentication support and selects an
  executable trampoline table for Apple ARM targets. Neither is
  proof of a working native macOS arm64e binary.
* `libffi release history <https://github.com/libffi/libffi/releases>`__
  documents pointer-authentication work in 3.4.7/3.4.8, a TSan-reported
  dlmalloc initialization race fixed in 3.6.0, and AArch64 by-value
  aggregate and Darwin int128 argument fixes in 3.7.1. Version 3.8.0
  adds vector-type support on AArch64 and x86-64. A 3.8.0 source
  evaluation is reasonable, not a pinned or admitted provider.
* `Apple's libffi source <https://github.com/apple-oss-distributions/libffi>`__
  is a separate Darwin reference. Compare its ABI/trampoline path
  with upstream and the actual SDK; do not substitute an arbitrary
  Apple source snapshot for the installed OS library.
* Upstream Git-source bootstrap requires a C99 compiler, Autoconf,
  Automake, Libtool and Texinfo; release archives carry configure.
  Reuse admitted tools and avoid adding a new bootstrap cycle.

First integration should be an opt-in test profile using the actual
libffi headers and matching library, not a hard dependency of
clang_rt.tsan. Validate compile, link and execution for the exact
SDK, deployment target and host ABI. Probe ffi_prep_cif, ffi_call,
ffi_prep_cif_var and, when supported, ffi_closure_alloc,
ffi_prep_closure_loc and ffi_closure_free. Keep writable closure
storage and callable code addresses distinct. Do not strip pointer
authentication or relax W^X; release closure memory only after all
callers have finished. Preserve ABI-specific return storage size,
alignment, lifetime and argument promotion rules.

Use direct-call controls and FFI-mediated equivalents: integer,
floating-point and aggregate arguments/returns, promoted variadics,
register-to-stack boundary cases and callback lifetime. Include
pthread-synchronized race-free callbacks and deliberately racing
instrumented callbacks, and compare actual TSan reports against
the controls. Test an ordinary provider separately from an
instrumented libffi build; uninstrumented C/assembly accesses may
remain invisible to TSan. Never model ffi_call as a synchronization
operation merely because it crosses a language boundary. A future
interceptor must model only verified accesses or synchronization,
with runtime recursion and initialization checked explicitly.

If an admitted SDK or installed provider suffices, avoid a new
gitlink. If a reproducible upstream defect or shared ABI requirement
justifies a fork, consider toolchains/libffi as one optional source
owner, with distinct build/host ABI and sanitized test artifacts.
Do not globally replace system libffi, change GLib's wrap, or link
libffi into every sanitizer. The local audit environment is Linux
x86-64 and lacked a pkg-config libffi development provider; no
execution or Darwin arm64e verification was completed.

Optional libffi test integration
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The LLVM test fixture at 2bd442996b6b5aae915a4a874a03ff803edbaf19 adds
``compiler-rt/test/tsan/libffi_callbacks.c`` and the opt-in
lit parameter tsan_libffi=1 (Linux and native macOS test suites).
The cflags and ldflags parameters select the real library provider.
Default lit runs do not require libffi. QEMU pins that revision and
provides ``scripts/tests/test-tsan-libffi.py`` for testing with an
already installed native compiler, without rebuilding the LLVM
test suite. For example::

  python3 scripts/tests/test-tsan-libffi.py --compiler /path/to/clang \
    --pkg-config /path/to/pkg-config

For an SDK provider, omit pkg-config and pass the exact target
architecture, SDK, deployment and include flags as repeated
--cflag=VALUE arguments, and any required link flags as
--ldflag=VALUE. The default link option is -lffi.
Use --abi-only to test native calls and synchronized controls
without claiming TSan validation. Explicit missing providers fail
rather than silently switching to another ABI.

The fixture compares direct and FFI-mediated calls with mixed
integer/floating-point arguments, promoted variadics and aggregate
returns. Direct and libffi closure callbacks have synchronized and
deliberately racing controls. The runner requires clean controls
and a real data-race report with the expected exit status for
both positive cases. Closures are released only after joining the
callers. No production TSan link interface, interceptor, allocator
or source-provider selection is changed. The test harness is
opt-in; no package installation or source fork is implied.
Native Darwin arm64e execution is still required before promoting
libffi from candidate to admitted dependency.

Optional native macOS libffi runtime interception
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The next LLVM pin 3f9d1dfa43f7d81673895a8a7f3e3e9e3bc72695 adds
``compiler-rt/lib/tsan/ffi/tsan_ffi_darwin.cpp``, a native macOS
ffi_call interceptor enabled by COMPILER_RT_TSAN_LIBFFI=ON.
QEMU passes NATIVE_LLVM_TSAN_LIBFFI=1 through the nested runtime
CMake arguments (not builtins), records the resolved setting in
the toolchain marker, and rejects it on non-macOS hosts.
The default remains OFF. LLVM checks native macOS-only runtime
selection and a C++ header/link probe against -lffi. The Apple
TSan dylib and its unit-test link receive the selected library.

The interceptor records logical argument reads for 64-bit signed
and unsigned integers, doubles and pointers using the real ffi_cif
and ffi_type definitions. It checks payload sizes and application
address ranges, passes every call to the original provider with
unchanged arguments, and exits its scoped interceptor before
executing foreign code. No fake happens-before edge, pointer
authentication conversion, closure ownership change, or return
buffer instrumentation is introduced. It does not model all
libffi assembly memory accesses, metadata races, pointees, narrow
or aggregate arguments, or closure internals.

To build an experimental runtime, set NATIVE_LLVM_TSAN_LIBFFI=1
when invoking the existing native LLVM source bootstrap on macOS.
Use the installed compiler and actual SDK flags with
scripts/tests/test-tsan-libffi.py --runtime-ffi to run the new
argument-buffer race and synchronized control in addition to the
existing ABI/callback tests. The LLVM lit alternative requires
tsan_libffi=1 and tsan_libffi_runtime=1. A known uninstrumented SDK
provider is the intended comparison baseline. No native macOS
compile or execution has yet been verified; keep this opt-in
until ABI and report tests succeed. No separate libffi fork
or global library replacement is required for this first phase.

Expanded scalar FFI memory accounting
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

LLVM revision 5679e8a58ceddf15d3b881f71fd565a2e938c3b5 extends the optional
native macOS ffi_call interceptor with a separate tsan_ffi.h
type-sizing helper. The previous initial-phase restriction to
64-bit scalar argument reads is superseded by signed and unsigned
8/16/32/64-bit integer, float, double and pointer-value reads
and pointer-slot reads in the argument array. Type sizes must
match the public libffi descriptors. No pointed-to object
accesses are inferred.

For the native default ABI, scalar result writes are recorded
only after the real ffi_call returns normally. Narrow integral
results occupy sizeof(ffi_arg), unlike their input widths;
float results retain their four-byte width. Null, void and
unrecognized result types are not modeled. The scope is closed
before invoking arbitrary foreign code, and result type size is
captured beforehand rather than rereading the CIF after the call.
No synchronization, PAC manipulation, or executable-memory
permission change is added.

Source reference: Apple's libffi at
72e95a49029b75b2a0de094477f8410a32013c87,
src/aarch64/ffi.c, src/aarch64/sysv.S, src/x86/ffi64.c and
src/x86/unix64.S. These show the narrow argument reads and
word-sized integer return stores. The installed SDK/runtime
still requires native verification; this snapshot is a reference,
not an admitted replacement provider.

The new libffi_scalar_race.c fixture exercises narrow and float
arguments, argument pointer slots, 64-bit integer results,
word-sized narrow integer results and float results, each with
a mutex-protected negative control and a deliberately racing
positive case. The existing --runtime-ffi runner invokes these
in addition to the earlier tests. The exact helper blob was
compiled and its size matrix, mismatched descriptors and null/
aggregate exclusions tested using mock headers on Linux x86-64.
That is not a real libffi or macOS runtime build. Aggregates,
vectors, extended precision, non-default return ABIs, and closure
lifetime interception remain separate work. Keep the option off
by default until native ARM64e verification.

FFI memory-range precision and metadata validation
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

LLVM revision a5fd34af0e2443a439370dc0a65652bb9d3851c1 reuses the existing
TSan IsValidAppMemoryRange and GetShadowCellRange helpers in
tsan_ffi_darwin.cpp instead of accepting only the two endpoints
of an argument or result range. Reject unrepresentable raw
addresses, empty/overflowing ranges and shadow gaps. Split
accounting into exact byte spans within each shadow cell, rather
than treating rounded cells as application reads or writes.
This also avoids relying on contiguous shadow addresses across
application mapping boundaries or on the first cell's read-only
classification for the entire range.

Check the CIF, argument-table extent and type-descriptor range
before inspecting their contents. Snapshot the argument count
and type-table pointer; check multiplication before calculating
table sizes. These are TSan address-layout checks, not proof of
mapped, readable or live memory. The caller must still provide
valid, stable libffi metadata. The original provider receives
unchanged arguments even if optional accounting is skipped.
Do not introduce pointer stripping, arbitrary argument limits,
pointee reads, result writes for void calls, or fake synchronization.

The new libffi_memory_precision.c fixture exercises distinct
neighboring bytes, a non-dereferenced pointer argument, a float
result beside another float, and an ignored void return buffer.
These are negative controls for false reports; the previous
scalar and callback positive race controls remain in the suite.
The QEMU --runtime-ffi runner includes the new fixture.
Source and pin synchronization verified; real macOS compilation
and arm64e runtime validation are still outstanding. Keep the
existing optional feature gate and the provider's ownership of
the ABI, executable memory and closure lifetime.

AArch64 libffi homogeneous aggregate memory accounting
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

LLVM revision 13079ee1b42ad1fe947f2832df9770767ced9eb4 adds
``compiler-rt/lib/tsan/ffi/tsan_ffi_aarch64.cpp`` to the existing
optional native macOS FFI runtime. It recognizes prepared flat,
padding-free homogeneous floating-point aggregates (HFAs) of one
to four identical float or double members, with exact size and
alignment checks and bounded descriptor-slot validation. It
does not recurse through nested types or accept mixed members,
vectors, extended precision or arbitrary structures. Both argument
reads and normally completed return writes use the existing
validated byte-range accounting for FFI_DEFAULT_ABI only.
Non-AArch64 hosts retain scalar behavior.

Apple libffi reference revision
72e95a49029b75b2a0de094477f8410a32013c87
(src/aarch64/ffi.c and src/aarch64/sysv.S) shows HFA loads
using LDR/LDP and return stores using STR/STP/ST3/ST4,
as well as the stack-copy fallback when FP/SIMD registers
are exhausted. Keep payload memory distinct from SIMD register
slot width. Do not decode private CIF flags, implement an
instruction decoder, emulate register transfers or manipulate PAC.
Libffi remains responsible for all ABI placement and copying.

The new libffi_aarch64_hfa.c regression fixture covers
three-float register and stack arguments (eight preceding
double arguments exhaust the FP registers), three-float and
three-double returns, synchronized controls, deliberately racing
accesses and adjacent-field negative controls. The QEMU runner
uses the selected compiler's predefined ISA macro instead of
the Python process architecture. The exact new helper blob was
compiled with warnings as errors against mock descriptors and a
mock range predicate on Linux x86-64; the one-to-four-member size
matrix and rejection of mixed, padded, nested, excessive and
invalid descriptors passed. This is not a native ABI execution
test. The Darwin/arm64e runtime and regression fixture still
require real SDK/provider compilation and execution. Keep the
existing opt-in feature gate. No new source provider is needed.

libc++ synchronization visibility in native TSan
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The pinned LLVM monorepo includes libcxx and libcxxabi. They are
existing source providers, not missing QEMU submodules. The
libcxx thread support uses pthread synchronization; shared
reference counts use relaxed increments and acquire-release
decrements. libcxxabi's cxa_guard_impl.h also contains TSan
annotations conditional on thread-sanitizer instrumentation.

LLVM revision e363b8f05e944e5c84bda352c72cc86318136362 extends
compiler-rt/lib/tsan/cxx/tsan_cxx_darwin.cpp with an explicit
per-flag acquire after the real out-of-line libc++ __call_once
returns normally. The existing callback wrapper releases the
flag after successful user initialization. An exceptional return
unwinds without the new acquire or the successful callback
release; the real libc++ owns retry and waiting semantics.
This models the successful call_once publication contract,
without inventing a lock or a new runtime ABI. The inline
libc++ fast path already performs an acquire load. Existing
pthread mutex synchronization may already cover slow-path
waiters; no previously observed false report is claimed fixed.

The new Darwin/libcxx-call-once-retry.cpp test exercises exception
retry, publication to a subsequent caller, and a deliberate
unrelated race after initialization. The exact test blob compiled
as C++11 with -Wall -Wextra -Werror and ran its safe case 20 times
on Linux with the host C++ library, without sanitizer instrumentation.
The actual Darwin TSan positive and negative tests remain pending.

Remaining source-based opportunities include the out-of-line
weak_ptr lock and release_weak reference-count operations,
atomic wait/notify, futures, and libcxxabi guard and exception
paths. Inspect actual ownership and atomic ordering before
adding any interceptor; never replace a private vtable layout
or infer pointee synchronization from reference counts alone.

libcxx/CMakeLists.txt already recognizes LLVM_USE_SANITIZER=Thread.
compiler-rt/lib/tsan/CMakeLists.txt also defines per-architecture
libcxx_tsan builds through add_custom_libcxx when source paths
and the test compiler qualify. The helper constructs static
hermetic libcxx/libcxxabi artifacts; the TSan lit configuration
explicitly excludes the instrumented libc++ path on Apple.
A future private Darwin instrumented-library profile must resolve
SDK, deployment target, install names, ABI, matching TSan runtime,
and potential duplicate interception before using it with
applications. Do not merely remove the Apple exclusion, replace
the system libc++, or instrument TSan's own implementation with
itself. The existing QEMU host bootstrap and libffi opt-in remain
unchanged.

Private instrumented libc++ memory-access profile
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The existing LLVM pin e363b8f05e944e5c84bda352c72cc86318136362
provides libcxx and libcxxabi source instrumentation through
LLVM_USE_SANITIZER=Thread. libcxx/src/memory.cpp implements
weak_ptr promotion as an atomic load and compare-and-exchange
loop; weak release has an acquire-load fast path. The source
atomic helpers in libcxx/src/include/atomic_support.h preserve
the actual requested order. Instrument these operations at
source rather than adding another private control-block layout
or treating ownership as synchronization of the pointee.

The optional scripts/build-tsan-libcxx.py builds native macOS
static, hermetic libc++ and libc++abi into a private work
directory using the installed compiler and selected SDK,
architecture and deployment target. It follows the existing
custom libcxx static ABI-library recipe and uses the system
unwinder. It does not rebuild compiler-rt, modify the ordinary
QEMU bootstrap, replace system libraries, or change libffi.
The caller supplies absolute clang, clang++, CMake and Ninja
paths. Jobs default to two and are explicitly adjustable.
The LLVM checkout must match QEMU's gitlink, and the profile
identity records compiler versions, SDK and ABI selection.
A changed identity must not silently reuse the build cache.

Before the library build the script compiles and runs a TSan
probe and checks its architecture. After installation it checks
the archive's architecture and undefined TSan read and atomic
symbols, then links and runs a private application using weak_ptr,
string and thread. The app uses the matching headers with
-nostdinc++ and -nostdlib++ and explicitly names the private
libc++.a. Direct dependencies are inspected for a second dynamic
C++ library. This is an application-library profile, not a new
TSan runtime dependency. Direct dependency checks do not prove
absence of every transitive system C++ provider. Keep C++ objects
and exceptions inside the private provider boundary; no mixed
C++ plugin or system-framework ABI admission is implied.

Python syntax and CLI help were checked locally, and a non-macOS
invocation rejected the profile. Native configuration, archive
creation, application linkage, and ARM64e execution are still
unverified. Do not enable this profile in default builds until
those checks and paired genuine-race/clean controls pass. No
general atomic compare-exchange tracking changes were made.

Native Objective-C++ TSan memory interception
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

LLVM revision ba41b295dbc28b18e71bca05f5ec5e6507284f9b adds the opt-in
COMPILER_RT_TSAN_OBJCXX native macOS-only feature. CMake enables
OBJCXX within the TSan directory, defaults the Objective-C++
compiler to the selected C++ compiler, retains the selected
compiler target when provided, requires Clang or AppleClang,
and checks native @encode(BOOL), SDK headers and the
objc_copyStruct interface with libobjc. The source is compiled
as Objective-C++17 without ARC or sanitizer self-instrumentation.
A separate compiler package is not required; Clang's Objective-C++
frontend is a distinct language capability. Pure Objective-C
(.m) is not separately enabled by this feature.

The new objc/tsan_objc_darwin.mm accounts for non-atomic
objc_copyStruct source reads and destination writes before
forwarding the original call. Apple's objc4 reference
fb265098298302243cd7eeaa1f63f0ba7786dd9a,
runtime/objc-accessors.mm, confirms the memmove operation and
the separate source and destination locks used by atomic copies.
Atomic copies bypass the new accounting rather than model
accesses outside those locks. Null, nonpositive and unsupported
ranges do not enter shadow translation; the provider still
receives the original arguments. No Foundation framework,
message-send ABI, object ownership change, or synthetic
happens-before edge is introduced. Existing Objective-C
synchronization interceptors remain unchanged.

The native macOS bootstrap passes NATIVE_LLVM_TSAN_OBJCXX=1
only to the nested runtime project, not to builtins, and records
the resolved option in its toolchain marker. The default is OFF,
and non-macOS hosts reject an enabled request. Unit-test linkage
includes libobjc when the option is selected. The actual build
option selects the lit feature tsan-objcxx-runtime; the new
Darwin/objc-copy-struct.mm fixture covers synchronized copying,
adjacent bytes, source races and destination races. Small
Objective-C++ syntax probes with a mock BOOL header passed
Clang 17 on Linux, not a real macOS SDK build. Native runtime
compilation, linkage and ARM64e race-control execution remain
unverified. No new submodule or package installation is needed.

Objective-C image placement under Darwin ASLR
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

LLVM revision f53b841558ebc967fc73d691e18de899517f413c extends the existing optional
native macOS Objective-C++ TSan profile with
objc/tsan_objc_aslr.mm and its private header. At verbosity 2,
before CheckAndProtect, TSan resolves the loaded image containing
the non-intercepted class_getImageName symbol using dladdr.
The lookup uses the existing code-PC normalization helper on
a diagnostic copy only. The reported loaded base and PC are
checked against the supported application address layout.
The checked PC-minus-base value is an image-relative offset,
not the Mach-O ASLR slide. Failed lookup is reported as
unavailable rather than interpreted as an ASLR failure.

No Objective-C messages, class initialization, object dereference,
dyld image enumeration, or additional runtime dependency is
introduced at startup. The kernel and dyld retain ownership of
ASLR and relocations. Neither tagged object pointers nor signed
function pointers are rewritten. CheckAndProtect and fixed Mach
VM reservation guards remain authoritative; the diagnostic
cannot admit an incompatible mapping. No ASLR disabling or
shadow-layout relocation is attempted.

The new Darwin/objc-aslr-ivar.mm fixture uses a real Objective-C
root class, class_getImageName, class_createInstance,
class_getInstanceVariable and ivar_getOffset to verify that the
runtime-resolved instance field address matches compiler-generated
ivar access. The existing objc_copyStruct interceptor then
exercises an adjacent-byte negative control and a conflicting
ivar access. The test also expects a supported image-placement
diagnostic at verbosity 2. It does not assert that two process
launches must have distinct slides. Native SDK compilation,
startup behavior and race/clean execution remain unverified.
The existing NATIVE_LLVM_TSAN_OBJCXX=1 gate is unchanged.

Separate native Objective-C and Objective-C++ language profiles
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

LLVM revision 74c7e73055895fe34c96fb45a6faf16122a72908 adds
COMPILER_RT_TSAN_OBJC independently of COMPILER_RT_TSAN_OBJCXX.
The Objective-C frontend defaults to CMAKE_C_COMPILER, retains
the selected C compiler target if provided, and checks the
Objective-C language, SDK runtime headers and loader interface.
Its Objective-C11 source is a separate RTTsanObjC object target
with native SDK and architecture flags but without the shared
Darwin -stdlib=libc++ flag or TSan C++-specific flags. ARC and
sanitizer self-instrumentation are disabled. The object is linked
into the macOS runtime and its unit-test archive. This does not
remove the C++ dependency from the overall TSan runtime.

The new objc/tsan_objc_runtime.m returns a private C ABI record
with the loaded runtime image base, diagnostic code PC, borrowed
image name, @encode(BOOL) and sizeof(BOOL). No object messages
or class initialization occur during startup. Only a diagnostic
copy of the code pointer is normalized on arm64e. The prior
tsan_objc_aslr.mm is now tsan_objc_aslr.cpp because its remaining
role is C++ shadow-layout diagnostics, not Objective-C++
language work. With only OBJCXX enabled it retains the prior
loader lookup fallback. With OBJC enabled it consumes the
pure Objective-C query; with both enabled it reports once.
The objc_copyStruct interceptor remains in tsan_objc_darwin.mm,
where the TSan C++ runtime types and the Objective-C SDK ABI
are both needed. No change to ASLR policy or ownership semantics.

The QEMU bootstrap accepts NATIVE_LLVM_TSAN_OBJC=1 as a separate
native macOS runtime-only option and includes it in the cache
marker. Both language profiles remain OFF by default. The
new objc-native-abi.m lit test is selected by the actual OBJC
build option and compares the runtime and application BOOL
encoding and size under normal ASLR. Existing Objective-C++
race controls remain selected independently.

The exact new Objective-C source and C ABI header blobs were
compiled with Clang 17 on Linux using mock runtime declarations
for signed-char and bool BOOL, linked to a C++17 caller with
warnings treated as errors, and tested with real Linux dladdr.
Both type-encoding cases and null-output rejection passed.
These mock checks are not a macOS SDK or ARM64e runtime test.
Native configuration, full linkage and execution of each
language-option combination remain unverified.

C and C++ byte-level memory interface parity
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

LLVM revision 7e7c3589c7559bd74a3f50d047dee060685030f9 corrects the explicit-PC
__tsan_read16_pc and __tsan_write16_pc callbacks. The former
implementation recorded two eight-byte accesses using a
single-cell shadow mask for each even when the supplied
address was not cell-aligned. The mask truncates at the
cell boundary, omitting bytes of the actual access. At offset
one the two masks cover only 14 of 16 bytes; at offset seven
they cover only two. This is an alignment assumption in the
runtime implementation, not a general accuracy difference
between C and C++.

The revised shared Access16WithPC helper retains the aligned
path and uses UnalignedMemoryAccess for both eight-byte parts
when necessary. It preserves the exported C ABI, caller-PC
normalization, access direction, and the existing shadow
format. No raw application reads, synchronization edges,
additional compiler dependencies or address normalization are
introduced. Other explicit-PC widths and general range
instrumentation remain separate audit targets.

The new memory_pc_width.c lit fixture is compiled as both C11
and C++11 against the same TSan runtime. It models bytes [1,17)
and tests a competing access to byte 16 versus adjacent bytes
0 and 17, for both access directions. All eight combinations
are required to produce the appropriate clean or race outcome.
The exact fixture blob compiled to instrumented LLVM IR with
Clang 17 on Linux in both language modes using -Wall -Wextra
-Werror. An independent byte-mask calculation confirmed all
eight possible starting offsets cover exactly 16 bytes with
the corrected split. These are compiler and arithmetic checks,
not execution of the patched TSan runtime. Native Darwin and
ARM64e regression runs remain outstanding. Preserve existing
language and optional provider profiles.

Native C POSIX page-range accounting
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

LLVM revision f9c536cf18fc392e15453f9c030c8bc57296d2ec adds
mman/tsan_mman_range_posix.c and its private C-compatible
header. Native macOS-only compiler-rt builds compile the
helper with C11 as RTTsanPosixC, with the selected architecture,
SDK and deployment flags but no C++ standard-library flags.
The object is included in both the runtime and the Darwin
unit-test archive. No Objective-C option, new compiler package,
submodule or Go runtime dependency is required.

The helper takes uintptr_t addresses, size_t lengths and the
existing cached native page size. It computes the whole-page
interval covering the supplied nonempty byte range, checking
power-of-two page size, integer overflow and null output
arguments before writing either result. No raw user memory is
read, mapped or modified. No pointer authentication or tag
normalization occurs. The C++ interface still validates the
computed interval against the supported application windows.
Native fixed mmap requests must have a page-aligned start and
a supported full page extent; unsupported requests fail with
EINVAL before the real call. Successful mmap results are checked
over the complete page extent, not merely the requested length.
Non-fixed hint policy and the existing requested-byte
shadow/FD accounting remain unchanged. Native munmap shadow
preparation uses the same page computation and requires a
page-aligned start. Real libc calls and pre-unmap ordering
remain in the existing interceptors. Non-native Darwin and
other POSIX build paths retain the existing implementation.
The helper does not model large-page provider-specific lengths
or resolve the existing limitations of pre-unmap bookkeeping.

Apple's mmap(2) and munmap(2) documentation distinguishes
requested byte lengths from mapped pages and describes the
alignment requirements. References:
https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man2/mmap.2.html
and
https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man2/munmap.2.html
The discrepancy was a range-accounting choice, not evidence
that C++ inherently returns incorrect POSIX values.

The exact new C source, header and Darwin/posix-page-extent.c
fixture blobs were checked by Git hash and compiled with
Clang on Linux using -Wall -Wextra -Werror. The fixture passed
as C11 and as a C++17 caller linked to the C11 object, including
synthetic 4 KiB and 16 KiB page geometry, addresses above 32 bits,
addition/rounding overflow, invalid page sizes, unchanged
outputs on rejection and real native Linux mmap/munmap with
one requested byte. UBSan and unsigned-integer-overflow
instrumented execution passed. These checks do not establish
a full native macOS TSan build or ARM64e execution; both remain
outstanding.

Native C Darwin Mach VM region sampling
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

LLVM revision 1313b9bea8dd7e189457692aac548a108632ba9e adds
mman/tsan_mman_vm_darwin.c and its private C-compatible header.
The existing native macOS-only C object target RTTsanPosixC
also compiles this component with the selected SDK and
architecture. RegionMemUsage in tsan_platform_darwin.cpp
calls the C helper in that configuration; the existing
implementation remains the fallback for other Darwin builds
and Go. No Objective-C frontend, new package, or additional
submodule is required.

The C helper uses the SDK mach_vm_address_t, mach_vm_size_t,
vm_region_extended_info_data_t and mach_msg_type_number_t.
It requests VM_REGION_EXTENDED_INFO through mach_vm_region,
rather than the legacy vm_region_64 wrapper, with compile-time
64-bit address and size checks. Apple's XNU source at
f6217f891ac0bb64f3d375211650a4c1ff8ca1ea,
osfmk/mach/mach_vm.defs, osfmk/mach/vm_region.h and
osfmk/vm/vm_user.c, shows the native interface and the legacy
wrapper's additional VM_MAX_ADDRESS restriction.

The helper samples only the current task and counts complete
entries. It validates returned information count, nonzero size,
exclusive-end arithmetic, forward progress and page-to-byte
conversion. It releases returned Mach object-name rights and
marks overlapping or partially covered entries as unattributed
rather than counting them twice. Invalid arguments yield zeroed
totals; partial walks preserve already sampled totals. Native
page size is supplied by the existing cached page-size provider.
A successful walk is not an atomic snapshot, a physical RAM
footprint, or a proof that an arbitrary address is readable.
No VM allocations, shadow protection, ASLR policy or pointer
authentication semantics are changed by this diagnostic helper.

The exact C source and header blobs were verified with Git
hashes, compiled as C11 with warnings treated as errors and
linked to a C++17 mock caller on Linux. Thirteen mock scenarios
passed with UBSan and unsigned integer overflow checks, covering
complete and partial regions, gaps, repeated overlaps, short
information counts, stalled walks, address and count overflow,
invalid arguments and port cleanup. These are mocked Mach
interfaces, not native Darwin kernel results. A new
Darwin/vm-usage-c.c lit test exercises real Mach allocation,
guard pages, and partial-region sampling; it has not been
executed here. Native macOS build and ARM64e validation remain
outstanding.

Native C Darwin task VM information
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

LLVM revision 95f7a7b3f5303aea4f3744d1ee662bec5da64b71 extends the existing
native C Darwin VM component with __tsan_darwin_task_vm_info.
It obtains virtual and resident bytes, page size, region count
and, when available, task address bounds using the native SDK
task_vm_info_data_t declaration. The requested reply is revision
2 when supported by the SDK. The count is in natural_t units,
not bytes. Returned counts, field extents, signed page size,
region count and ordered bounds are checked before use.
Unavailable results are zeroed; basic-only results explicitly
exclude address bounds. No guessed SDK structure offsets are
used in the C helper.

Native macOS TSan early layout validation now uses these
bounds, capped by SANITIZER_MMAP_RANGE_SIZE, and retains the
desktop table ceiling fallback when bounds cannot be obtained.
The shared sanitizer_common legacy query remains unchanged for
its other callers, including older SDK and non-native profiles.
The C helper accepts basic-only replies from SDKs without
TASK_VM_INFO_REV2_COUNT; those builds cannot obtain native bounds
through this helper. At verbosity 2 TSan reports native task
virtual/resident bytes, region count and page size, with an
explicit indication of bounds availability. Page-size mismatch
is diagnostic only; the cached native page-size provider remains
authoritative. No change to fixed shadow mappings, allocation,
ASLR, pointer authentication or synchronization is made.

Reference: Apple XNU f6217f891ac0bb64f3d375211650a4c1ff8ca1ea,
osfmk/mach/task_info.h and osfmk/kern/task.c. XNU explicitly
documents compatibility issues when callers confuse byte size
with natural_t element counts.

The exact new C source and header blobs were verified using
Git hashes and compiled with Clang C11, -Wall -Wextra -Werror,
and undefined-behavior and unsigned-integer-overflow sanitizers.
A C++17 mock caller passed 11 checks per simulated modern and
older SDK layout, 22 checks total, covering full-width fields,
short and excessive counts, query failure, invalid page sizes,
negative region count, missing or reversed bounds, and null
output. These are mock checks, not native Mach kernel execution.
Darwin/task-vm-info-c.c adds a native regression comparing
stable address bounds and page size with direct SDK queries.
Native macOS compilation and arm64e execution remain pending.
No new source provider or build option was introduced.

FreeBSD and Darwin VM policy separation
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

LLVM revision 7fab704a57a2da4ab02852796a9a5e00ba34e820 audits the shared POSIX
mapping validation against FreeBSD and Darwin's different VM
providers. The FreeBSD KERN_PROC_VMMAP / kinfo_vmentry reader
in sanitizer_procmaps_bsd.cpp is already excluded from Apple
builds, as are the FreeBSD-specific paths in tsan_platform_linux.cpp.
No direct FreeBSD ABI leak was found in these inspected paths.
Darwin's MemoryMappingLayout enumerates Mach-O image segments
in image/load-command order, not ascending VM address order;
it is not a complete kernel map of anonymous VM allocations.

The shared CheckAndProtect loop now uses ClassifyPosixMapping.
The non-Apple vDSO early-stop policy is not applied to Darwin.
An accessible unexpected Darwin mapping is rejected, including
one above the vDSO sentinel. The redundant start-only heap-guard
exception is removed: a mapping must satisfy the complete heap
or application interval tests or be inaccessible. This prevents
an accessible mapping starting in the allocator's extra range
from concealing an unsupported tail. Existing non-Apple vDSO
behavior and full-range heap-ignore policy remain intact.
Darwin's non-overwriting Mach reservations, ASLR and PAC are
unchanged. This does not replace the image iterator with a
complete Mach region walk.

Native macOS DiagnoseDarwinArrayRange reuses the existing
C11 __tsan_posix_page_extent helper. Only arithmetic is shared;
Mach deallocation still accepts an unaligned start, unlike POSIX
munmap. No FreeBSD structures or VM flags enter the Darwin path.
The other Darwin SDK profiles retain their C++ rounding fallback.
The DarwinMappingScanPolicy unit test covers full heap containment,
a crossing guard range, high sentinel handling and valid
application memory. Existing Mach rounding tests remain intact.
A standalone copy of the classifier compiled with Clang C++17,
warnings as errors and UBSan, with mocked mapping windows; all
12 assertions passed across Apple and non-Apple settings. This
is a policy check, not an actual runtime or SDK build. Native
macOS, ARM64e and FreeBSD runtime tests remain outstanding.

References: FreeBSD libutil/kinfo_getvmmap.c and sys/sys/user.h;
LLVM sanitizer_procmaps_mac.cpp, which explicitly documents
unsorted segment addresses. Preserve provider-specific VM
semantics while sharing checked integer arithmetic.

XNU Mach allocation and deallocation geometry
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

LLVM revision 4eae421c2d7a232c743b282fdcfa2084f35dc53a distinguishes ordinary
Mach VM allocation from deallocation. Apple XNU revision
f6217f891ac0bb64f3d375211650a4c1ff8ca1ea,
osfmk/vm/vm_kern.c, mach_vm_allocate_kernel_sanitize,
uses VM_SANITIZE_FLAGS_REALIGN_START for fixed allocations;
osfmk/vm/vm_sanitize.c computes the end after aligning the
start in that case. Deallocation in osfmk/vm/vm_user.c
does not request this realignment before adding the size.
Anywhere allocations round the size and return an aligned
address. The two intervals can therefore cover different
numbers of pages for an identical unaligned address and size.

DiagnoseDarwinAllocationRange rounds the start down before
passing it to the existing checked range helper (native C11
arithmetic on the native macOS profile). The fixed allocation
preflight and successful ordinary allocation bookkeeping now
use that interval. Shadow initialization covers the entire
ordinary allocated page extent rather than only the requested
byte count, including the tail of a fixed replacement.
Zero-size behavior, foreign-task passthrough, full application
range validation and pre-deallocation shadow cleanup ordering
are retained. Explicit superpage requests keep their prior
behavior pending a separate geometry audit. No kernel code,
ASLR changes or new VM permissions are introduced. This
does not address every metadata lifetime issue of replacement
mappings or the physical cost of large imitated writes.

The DarwinMachVmAllocationRounding unit test distinguishes
allocation and deallocation at the heap boundary, tests
overflow and empty requests. Darwin/mach-vm-allocation-geometry.c
tests an unaligned fixed overwrite of one page, neighboring
page preservation, zero fill and unaligned deallocation.
A local C11 object compiled from the existing page extent
source (verified Git blob 692a71ca83f0894840f9372957ce7962c7825ed8)
was linked to a C++17 mock range caller containing the new
allocation helper. All 102400 geometry pairs passed across
every byte offset of 4 KiB and 16 KiB pages, with five sizes
per offset, plus zero and overflow cases, under UBSan and
unsigned integer overflow checks with warnings as errors.
This is arithmetic validation with mocked TSan mapping policy,
not native Mach execution. Full macOS/ARM64e runtime and lit
execution remain outstanding.

NeXTSTEP Mach VM copy interface continuity
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

NeXTSTEP 3.3's UNIX Programmer's Manual lists vm_copy,
vm_allocate, vm_deallocate, vm_read, vm_write, vm_protect,
vm_region and vm_statistics among the Mach functions:
https://www.typewritten.org/Manual/NeXT/NEXTSTEP/3.3/
Apple XNU f6217f891ac0bb64f3d375211650a4c1ff8ca1ea
osfmk/vm/vm_user.c shows that vm_copy delegates to mach_vm_copy,
which obtains a VM copy object and overwrites the destination
range. This is a logical transfer within the specified task,
not necessarily a CPU memcpy. Historical interface continuity
does not imply identical structure widths or kernel internals.

LLVM revision d8bdd0182dddd3c9636a1fbd9f85818babd14dbf adds macOS-only
interceptors for vm_copy and mach_vm_copy in the existing
tsan_interceptors_mach_vm.cpp. The SDK's respective vm_address_t,
vm_size_t, mach_vm_address_t and mach_vm_size_t signatures
remain distinct. After a successful nonempty current-task
copy the shared helper accounts for logical source reads and
destination writes, validates the raw and shadow-cell ranges,
and splits exact byte lengths at shadow-cell boundaries.
This avoids extrapolating page-rounded accesses or assuming
contiguous shadow across adjacent application windows.
Foreign task addresses, failed calls and empty copies do not
enter the local accounting. No application bytes are read by
the helper, and no artificial synchronization edge or VM
permission change is introduced. This models successful logical
transfers, not partial writes on failure, concurrent remapping,
or aliases through shared memory objects. The per-cell calls
may add overhead for large copies; benchmark before optimizing.
The original Mach allocation/deallocation logic is unchanged.

Darwin/mach-vm-copy-race.c adds legacy and modern source-race,
destination-race, adjacent-page and failure controls (eight
runs). A standalone C++17 mock of the new range helper and
result gate compiled with Clang, -Wall -Wextra -Werror,
UBSan and unsigned integer overflow checks passed 512 range
pairs (all eight start offsets and lengths 1 through 64) and
four guard scenarios. The repository blobs were read back and
verified; the mocked test does not establish native macOS
interposition or ARM64e execution. Native SDK compilation and
all eight lit runs remain outstanding. No historical source
code or new build dependency is imported.

Future optional capability providers
------------------------------------

Keep a prospective capability inventory distinct from required seed
admission. An existing configure option plus a source consumer makes
a candidate worth investigating; neither proves an installed library,
a supported host ABI or a performance improvement. The following
audit is against the QEMU source at 0fdc1fdc085e9bffec9a4f76ff515621907f700d.
Use the existing auto/enabled/disabled contract, not unconditional
dependency installation or changes to the default guest device set.

.. list-table::
   :header-rows: 1
   :widths: 22 40 38

   * - Candidate
     - Existing consumer or activation gate
     - Future use and constraints
   * - Capstone >= 3.0.5
     - capstone option, disas/meson.build, disas/capstone.c
     - Instruction diagnostics; check ISA coverage and API version.
       It is not an execution engine or a replacement for TCG.
   * - elfutils (libdw)
     - libdw option, meson.build; automatic discovery excludes
       preferred-static builds and requires system or user emulation
     - DWARF debugging; verify object format and host compatibility.
       Do not assume ELF debug support replaces Mach-O tooling.
   * - libblkio
     - blkio option, block/meson.build, block/blkio.c
     - Additional block I/O drivers. Existing libblkio.wrap owns
       fallback source revision f84cc963a444e4cb34813b2dcfc5bf8526947dc0.
       Audit its Rust/C/OS closure before proposing another source.
   * - LZFSE and bzip2
     - lzfse/bzip2 options, block/dmg-lzfse.c, block/dmg-bz2.c
     - DMG decompression, conditional on the DMG format and provider.
       Verify known images; do not assume all DMG encodings work.
   * - libnfs >= 1.9.3, libiscsi >= 1.9.0, libssh >= 0.8.7
     - libnfs/libiscsi/libssh options, block/meson.build
     - Network-backed virtual disks; separate authentication, transport
       and data-integrity tests. Modules are possible when enabled.
   * - Ceph librbd/librados
     - rbd option, block/rbd.c
     - Distributed block storage; substantial dependency closure,
       worthwhile only for a selected storage profile.
   * - libfuse >= 3.1
     - fuse option, block/export/fuse.c; fuse_lseek requires >= 3.8
     - Block exports; platform and mount permissions must be verified.
       Do not assume macFUSE is a compatible fuse3 provider.
   * - Rutabaga GFX FFI and VirGL
     - rutabaga_gfx/virglrenderer options, hw/display/meson.build;
       VirtIO GPU, VirGL also needs OpenGL
     - Alternative GPU backends; verify guest/host API and actual
       platform support. Do not replace native Cocoa/Metal by default.
   * - PipeWire >= 0.3.60
     - pipewire option, audio/meson.build, audio/pwaudio.c
     - Optional host audio backend; requires compatible service/runtime.
       Keep existing SDL, JACK and CoreAudio provider decisions.
   * - libslirp and passt
     - net/meson.build, net/slirp.c, net/passt.c
     - User-mode networking; passt requires Linux and GIO.
       CFI requires libslirp >= 4.7. Existing slirp.wrap pins
       dd76415fce457e319d665eb8210d05c5731360ba and applies two
       local proxy patches; do not create a parallel provider.
       The first patch adds a required libcurl >= 7.45.0 edge to the
       wrapped libslirp build and propagates its link dependencies.
       This is separate from QEMU's optional curl block backend
       (libcurl >= 7.29.0); disabling that backend does not remove
       the wrapped libslirp requirement. A system libslirp provider
       is governed by its own metadata and capabilities.
   * - libbpf >= 1.1.0 and libxdp >= 1.4.0
     - bpf/af_xdp options; net/af-xdp.c requires both dependencies
     - Linux AF_XDP networking; Meson checks BPF_F_MMAPABLE and
       skeleton API. Kernel, driver and privilege checks remain runtime.
   * - LTTng-UST >= 2.1
     - trace_backends includes ust, trace/meson.build
     - Optional tracing library and generated trace headers.
       Do not replace the default log backend for all builds.
   * - DTrace
     - trace_backends includes dtrace, trace/meson.build
     - Host trace generator; candidate dtrace.sh seed only after
       validating the actual selected platform's -h/-s/-o and, where
       required, -G contract. Not a mandatory dependency.

Hardware-assisted migration compression
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The QEMU ``migration/meson.build`` conditionally compiles
multifd-zstd.c, multifd-qpl.c, multifd-uadk.c and multifd-qatzip.c.
Meson requires libzstd >= 1.4.0 for the selected zstd provider,
QPL >= 1.5.0, UADK libwd and libwd_comp both >= 2.6, and
QATzip >= 1.1.2 when their respective optional profiles are enabled.
These are independent migration compression choices, not replacements
for guest RAM allocation or universal compression dependencies.
Check supported architectures, operating systems, accelerator devices,
driver interfaces, software fallback behavior and migration wire
compatibility before recommending any provider. Hardware acceleration
is not demonstrated by a successful library link.

Future profiles and admission
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

* Diagnostics: Capstone, libdw and platform-appropriate tracing;
  validate representative instruction and debug fixtures.
* Storage: LZFSE/bzip2, libblkio, optional network protocols and
  FUSE; validate read/write integrity and error handling.
* Graphics and audio: Rutabaga, VirGL, PipeWire; preserve host
  native backends and test real guest/device behavior.
* Networking: existing slirp wrap, optional Linux passt and AF_XDP;
  retain CFI, privileges, transport and security boundaries.
* Migration acceleration: independent hardware/driver-qualified
  QPL, UADK or QATzip experiment; compare against software baseline.
* Allocator experiments remain in the memory-conditioned section;
  mimalloc requires new QEMU integration and must not silently
  override the system allocator or sanitizer interception.

Record prospective, source-supported, provider-admitted and
runtime-validated as separate evidence stages. They are not new
mandatory dependency states. Source providers already owned by
Meson wraps, bundled code, an existing fork or an OS SDK must not
be duplicated merely to populate a future inventory. Investigate
nested library requirements, licensing, stable ABI and measured
benefit before adding new gitlinks or adapters. Preserve explicitly
disabled features and the existing Darwin TCG-only launcher policy.

Memory-conditioned dependency closure
-------------------------------------

Memory dependencies span host heap allocation, guest RAM mappings,
host memory topology, atomics, diagnostic runtimes and the memory
cost of building tools. The memory capacity of the physical build
machine is a scheduling input, not a reason to change the guest
RAM ABI or force an allocator library into the build.

Heap allocator providers
~~~~~~~~~~~~~~~~~~~~~~~~

The current ``meson_options.txt`` malloc option accepts system,
tcmalloc and jemalloc. System is the default. ``meson.build``
requires the selected non-system library via cc.find_library and
includes that dependency in qemuutil. The malloc_trim option is
available only with the system allocator and a successful function
probe; an explicit trim request must fail if unavailable.

* jemalloc and Google gperftools (the tcmalloc library provider)
  are existing optional QEMU consumers, not mandatory roots.
  Do not assume the separate Google TCMalloc project exports an
  interchangeable library contract.
* mimalloc is not a supported QEMU malloc option at this revision.
  The fast-linker pin has its own bundled mimalloc provider; the
  default is off on Apple, Android, OpenBSD, 32-bit targets and
  ASan/TSan builds. Its system provider requires mimalloc >= 3.
* LLVM's pinned
  `llvm/lib/Support/CMakeLists.txt <https://github.com/retrochristian5000/LLVM/blob/24bc7b7733d297531ca04fb557cd233d99cc9b61/llvm/lib/Support/CMakeLists.txt>`__
  has an opt-in LLVM_INTEGRATED_CRT_ALLOC path for Windows static
  MSVC CRT builds, covering rpmalloc, snmalloc and mimalloc.
  This is not an existing Darwin allocator integration or a
  prerequisite for QEMU's native LLVM.

Treat allocator ownership as a process-wide ABI contract.
Before adopting another provider, verify compile/link, alignment,
allocation/reallocation/free across library and module boundaries,
multithreaded behavior, and sanitizer interception. Do not mix
incompatible heaps or assume a malloc override can replace guest
RAM mapping. Keep the system allocator as the comparison baseline.

Guest RAM backing and host virtual memory
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

``backends/meson.build`` selects RAM on system builds, file and
POSIX shared-memory backends on supported non-Windows/non-Emscripten
hosts, and the memfd backend on Linux. Shared memory uses the
platform rt dependency where needed. ``util/mmap-alloc.c``
reserves and activates mappings, maintains guard pages and queries
host/backing-file page sizes; ``util/memalign.c`` is the aligned
allocation implementation. ``util/memfd.c`` has capability checks
and a fallback allocation path, not a promise that all hosts
support memfd sealing or huge pages.

Meson probes madvise, posix_madvise where applicable, memfd_create,
mlockall and MCL_ONFAULT. These are OS/SDK/kernel capabilities,
not separate mandatory library forks. Preserve runtime validation
for unsupported flags, permissions, huge-page pool availability
and file-backed mapping constraints. Darwin page size, Mach VM
and JIT protection contracts must remain distinct from Linux
hugetlb, memfd and guest page geometry. TCG code-buffer mappings
and split W^X are separate from ordinary heap allocation.
Do not shrink buffers, remove guards or weaken protection to
claim an improvement in memory use.

NUMA and persistent memory providers
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The active consumers are ``meson.build``, ``backends/hostmem.c``,
``backends/hostmem-file.c`` and ``system/physmem.c``.

* libnuma (numactl source) is optional. Meson checks numa.h and
  links numa_available; host memory node binding and policies
  are guarded by CONFIG_NUMA.
* libpmem (PMDK source) is optional and found through pkg-config.
  CONFIG_LIBPMEM enables the pmem_persist consumer in physmem.c.
* libdaxctl >= 57 (ndctl source) is optional and found through
  pkg-config. The Linux CONFIG_LIBDAXCTL path queries DAX region
  alignment; this is not interchangeable with ordinary mmap
  alignment or a generic allocator.
* Linux huge-page backing, memory locking, and NUMA policies
  also require actual kernel/hardware capabilities at execution.
  A successful development-library check is not proof of those
  capabilities. Do not force Linux-specific providers onto macOS.

These source projects are candidate future forks only for an
identified active profile with an unmet provider or portability
defect. Follow each pinned project's own dependencies before
adding it. An absent optional package is not a confirmed defect.

Atomics and memory diagnostic runtimes
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

QEMU's ``include/qemu/atomic128.h`` explicitly rejects libatomic
as a general implementation of guest 128-bit atomic operations:
mixed-size guest accesses do not all go through libatomic's
object-level synchronization contract. Meson disables GCC's
automatic libatomic link when supported for emulator builds;
tool-only builds can use a supported -latomic link option.
Do not add a universal libatomic provider as a shortcut.
Keep architecture-specific atomic operations, alignment, memory
ordering and runtime CPU feature tests intact.

The pinned LLVM
`compiler-rt/lib/CMakeLists.txt <https://github.com/retrochristian5000/LLVM/blob/24bc7b7733d297531ca04fb557cd233d99cc9b61/compiler-rt/lib/CMakeLists.txt>`__
conditionally builds sanitizer_common for supported sanitizer
and profiling lanes. MemProf and Scudo are internal runtime
components, not independent required QEMU gitlinks. The existing
native LLVM wrapper selects sanitizers and profile support, but
explicitly disables MemProf and GWP-ASan. A future profiling
profile must verify runtime architecture, SDK, linker and allocator
compatibility before enabling extra runtimes. ASan and TSan
admission remains independent of the proposed allocator choice;
availability of a sanitizer source directory does not establish
that its runtime works on Darwin arm64e.

Build-memory budgeting and next audit
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

``scripts/whp-build/prepare-build.bash`` derives its default JOBS
from nproc, sysctl hw.ncpu or getconf _NPROCESSORS_ONLN, with
validation and fallback. This default counts CPUs, not usable RAM.
The existing native LLVM bootstrap already has independent
parallel compile/link/TableGen pools, with macOS defaults 2/2/1.
Retain them until measured peak memory supports a change.
``util/oslib-posix.c`` already provides qemu_get_host_physmem
using Darwin hw.memsize or sysconf(_SC_PHYS_PAGES) with overflow
protection. This is runtime code, not a build-machine scheduling
probe.

A future shared build resource policy should distinguish physical
RAM from available memory/pressure and applicable process or
container limits. Candidate native diagnostics are sysctl, getconf
and, on Linux, procfs/cgroup information; a missing optional
diagnostic must not require installing a hardware inventory package.
Keep explicit job overrides, bound parallel work by measured
compile/link/generator peaks, and avoid changing ABI/cache keys
merely because available memory fluctuates. Do not adopt unmeasured
RAM-per-job constants or claim a speedup without comparison.

Measure elapsed time, peak RSS, aggregate concurrent memory,
paging/swap or pressure, allocation latency, and representative
guest workloads. Keep allocator A/B comparisons separate from
sanitizer and memory-backend tests. The audit establishes declared
and conditional consumers, not installed-library availability,
memory savings or a completed native ARM64e build.

Recursive toolchain dependency closure
--------------------------------------

The top-level registry is only the first layer. Recursively follow
the active consumer's selected profile through installed tools,
nested gitlinks, bundled libraries, package-manager artifacts and
generated build products. Stage ordering is not proof of a dependency.
The following source evidence is at the QEMU-pinned revisions;
the links are audit provenance, not new pin gates.

CMake beneath LLVM
~~~~~~~~~~~~~~~~~~

The native LLVM bootstrap requires CMake >= 3.20 and C++17 at
the audited LLVM pin. The CMake fallback in
``scripts/ensure-cmake.py`` runs its own bootstrap using native
C/C++, GNU Make and the SDK, with Qt GUI/debugger disabled,
CMAKE_USE_OPENSSL=OFF and BUILD_TESTING=OFF. It does not require
an unfinished LLVM or an existing CMake executable. Fortran remains an
optional downstream language, not a dependency of CMake's own bootstrap.
The managed CMake fork preserves quoted FC wrapper arguments during
Fortran compiler identification and GNU fallback/LLVMFlang driver probes,
and recognizes numeric suffixes on prefixed GNU Fortran compiler names
(e.g. x86_64-linux-gnu-gfortran-14). The bootstrap-order CI fetches only
the two pinned modules to test these policies without rebuilding CMake.
See https://cmake.org/cmake/help/latest/envvar/FC.html and
https://cmake.org/cmake/help/latest/command/separate_arguments.html.

The pinned CMake `CMakeLists.txt <https://github.com/retrochristian5000/CMake/blob/299ef8d788df47698c9445fd32b6a3ae0ae8fa4e/CMakeLists.txt>`__
exposes libarchive, libuv, Expat, JsonCpp, librhash, KWIML, curl,
bzip2, zlib, zstd, liblzma, nghttp2 and form provider options.
cppdap is gated by the debugger feature. Most utility providers
default to bundled source; Apple platforms default to system curl.
System curl or libarchive also changes dependent compression-library
provider options; system cppdap affects JsonCpp selection.
OpenSSL-off does not prove an external curl has no TLS dependencies.
Inspect the effective system/bundled summary and CMake cache.
An admitted installed CMake avoids this source-build branch.

LLVM project and runtime edges
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The pinned LLVM `llvm/CMakeLists.txt <https://github.com/retrochristian5000/LLVM/blob/24bc7b7733d297531ca04fb557cd233d99cc9b61/llvm/CMakeLists.txt>`__
adds Clang when LLDB is selected; Flang selects MLIR, Clang and
normally flang-rt. Flang is not a current QEMU build requirement.
Its `compiler-rt/CMakeLists.txt <https://github.com/retrochristian5000/LLVM/blob/24bc7b7733d297531ca04fb557cd233d99cc9b61/compiler-rt/CMakeLists.txt>`__
defines separate builtins, sanitizer, profiling and other runtime
options. The present CMake floor is 3.20, with a warning that LLVM 24
will require 3.31. Do not raise the seed minimum solely on that warning.
The QEMU native LLVM wrapper disables libpfm, bindings, zlib and zstd;
libxml2 is forced on only for the Windows manifest-tool profile.
The pinned `llvm/cmake/config-ix.cmake <https://github.com/retrochristian5000/LLVM/blob/24bc7b7733d297531ca04fb557cd233d99cc9b61/llvm/cmake/config-ix.cmake>`__
also exposes optional curl, cpp-httplib, ICU/iconv and libffi checks.
The effective CMake cache and projects/runtimes determine activation.
Keep architecture-specific compiler-rt artifacts separate from host
generators and guest firmware tools.

Python extension providers
~~~~~~~~~~~~~~~~~~~~~~~~~~

The pinned Python `configure.ac <https://github.com/retrochristian5000/Python/blob/e74ab1108e60ee3b63918ccd14695bcea866d7d0/configure.ac>`__
probes libffi (including an Apple SDK path), libmpdec, SQLite,
Tcl/Tk, GDBM, zlib and bzip2, among other libraries. Map these to
ctypes, decimal, sqlite3, tkinter, dbm.gnu and compressed-data
modules instead of making every extension a QEMU requirement.
QEMU's ``scripts/bootstrap-python.sh`` uses --with-ensurepip=no
for staging and validates the installed interpreter and pip.
Its core probe imports ensurepip, tomllib and venv. Audit ZIP/zlib
and TLS requirements for package installation independently of
offline use of existing wheels. Windows PCbuild has a separate
dependency acquisition path. An admitted Python avoids the fallback.

Git transport providers
~~~~~~~~~~~~~~~~~~~~~~~

The pinned Git `Makefile <https://github.com/retrochristian5000/git-tools/blob/5f2abd67002d5fc09b93a30d7aa5d0e7d939347f/Makefile>`__ has independent
curl, Expat, OpenSSL, gettext, iconv and PCRE2 switches.
``scripts/ensure-git.py`` disables gettext, Perl, Python, Tcl/Tk,
gitweb, Expat and direct OpenSSL; curl is disabled only in the core
profile. The full transport profile supplies CURL_CONFIG and
conditionally CURLDIR. Curl's TLS/HTTP and compression dependencies
are distinct from Git's direct crypto options. A core-only Git cannot
take over HTTPS source acquisition. Bootstrap zlib remains distinct
from QEMU artifact zlib.

Cargo and native library closure
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The pinned sccacher `Cargo.toml <https://github.com/retrochristian5000/sccacher/blob/4dbb579ed12dcb932a119c2e83213f1d27316680/Cargo.toml>`__ and
`Cargo.lock <https://github.com/retrochristian5000/sccacher/blob/4dbb579ed12dcb932a119c2e83213f1d27316680/Cargo.lock>`__ expose a registry graph with two explicitly pinned Git crates (tar and libc).
``tar`` 0.4.46 comes from the WHP
`Rust-TAR fork <https://github.com/retrochristian5000/Rust-TAR/tree/e0127f17781a00f460330373a79196e3b5e30d56>`__
at revision ``e0127f17781a00f460330373a79196e3b5e30d56``. It replaces registry tar 0.4.45 and
retains the resolved filetime, libc and xattr versions. Cargo owns this
source edge; do not add another QEMU gitlink for the same crate.
The sccacher local-cache CI verifies a unique, direct tar provider at
the locked fork revision. Initial online Cargo acquisition may now need
both Git crates as well as registry sources; offline Cargo requires those
exact sources to already be cached.
QEMU's ``scripts/ensure-sccache.py`` invokes Cargo with --locked,
--release and --no-default-features for the local binary. The native
compilation edges remain:

* zstd 0.13.3 -> zstd-safe 7.2.4 -> zstd-sys
  2.0.16+zstd.1.5.7 -> cc and pkg-config crates.
* BLAKE3 1.8.2 -> cc 1.4.1 -> native compiler discovery,
  jobserver, libc and shlex.

SmallVec 1.15.1 is now an explicit sccacher dependency, reusing the
existing locked package without adding another resolved package. Compiler
pathname-position normalization keeps up to eight candidate offsets inline
and spills to the heap when necessary; ordering, deduplication and
cache-key semantics are unchanged. The local-cache CI exercises short and
long options. No throughput improvement is claimed without measurements.

Rustix 1.1.5 is now an explicit Unix-only sccacher dependency with the
process feature, reusing its existing locked package. Opt-in core-dump
configuration uses typed resource-limit APIs, raises only the soft limit
to the existing hard limit, and reports failures or a zero limit.
Fatal-signal diagnostics write static messages without Rust formatting.
The shared stable libc Darwin sigaction declaration agrees with the
public XNU header's handler union, mask and flags. Preserve existing
non-default dispositions (including Rust's alternate-stack handlers)
instead of replacing and restoring them. Default-only diagnostics use
an explicitly initialized mask and SA_ONSTACK; registration failures are
reported. On macOS the diagnostic uses the three-argument SA_SIGINFO
callback, checks the pointer and signal number, and writes the original
si_code using bounded stack storage before redelivery. Other Unix targets
retain the one-argument callback. The SDK siginfo regression checks
size, alignment, public field offsets and a C-initialized sample,
including libc's opaque-tail si_value accessor. It does not assume
sender or fault-address fields are valid for every signal.
Darwin machine-context diagnostics inspect only the callback's ucontext
metadata (uc_mcsize and uc_mcontext), classifying missing, misaligned,
undersized, base-sized and extended contexts. No saved machine-register
values are read, changed or retained; a base-sized label is not a proof
of pointer validity. The SDK regression compares ucontext and mcontext
size, alignment and offsets, including ARM thread, exception and NEON
state and Intel thread, exception and floating-point state. On ARM64 it
also compares the SDK's opaque pointer-field mode; this is a layout
check, not an ARM64e pointer-authentication execution test. Extended
Intel context variants are not treated as base register layouts.
Existing runtime handlers remain preserved; the stable libc source
revision and Cargo lockfile are unchanged. The diagnostic explicitly
restores SIG_DFL and re-delivers the signal, so an externally raised signal
is not swallowed. Re-delivery can lose original siginfo. No mutable global
handler records are needed. Startup is the sole registration boundary.
CI compares libc size, alignment, offsets and flags against the installed
macOS SDK and verifies delivery and custom-handler preservation in isolated
subprocesses. No change to libc's stable ABI or its pin is required.
Windows behavior is unchanged. This improves diagnosis rather
than establishing the cause of any GLib SIGSEGV.

Rustix 1.1.5 also enables its mm feature. Unix archive hashing uses an
owned anonymous, non-executable mapping, reads the exact source length
and changes the mapping to read-only before parsing. Length and observed
timestamp changes cause a hashing error; this is not an atomic filesystem
snapshot. RAII releases the allocation even on errors. The existing
regular and Mach-O fat archive digest algorithms and non-Unix memmap2
backend are preserved. Archive hashing runs in batches of two per call
to limit simultaneous full-file snapshots; this is not a global memory
limit. Tests cover source truncation after loading, invalid lengths,
short/long reads and regular archive digest compatibility.

Rustix also enables its event feature for the Unix daemon startup handshake.
A synchronous poll-based notification reader shares one monotonic timeout
budget across socket accept, header and payload reads. Interrupted calls
are retried without resetting the budget; buffered data is drained on
hangup, premature EOF is an error, and the startup frame is capped at 1 MiB
before allocation. The wire format, default startup timeout, Windows
notification path and Tokio runtime for asynchronous server/compiler I/O
remain unchanged. Local-cache CI covers socket readiness, timeout, EOF,
length validation and the listener handshake.

The workspace now patches crates.io libc to the WHP libc-RUST fork at
stable release 0.2.189 (ef0906e20828777175f65caa7e681a0ce33c559a).
The fork's main branch declares 1.0.0-alpha.5 and is intentionally not
selected. A workspace-wide patch keeps direct and transitive 0.2
consumers on a single resolved package, rather than adding an independent
Git-only direct libc dependency. The lockfile retains its 538 entries;
the libc source changes, not its version. Local-cache CI checks the
resolved fork provider and sccache/TAR dependency edges. Rustix may use
its raw Linux backend instead of libc. This is a Rust FFI binding
provider, not a replacement for the host's native C runtime. Initial
Cargo acquisition also requires the pinned libc Git source.

Native compiler identification preserves a true signal-terminated wait
status as ProcessError, rejects partial compiler-identification output
after a signal, and does not retry Rust-to-C detection or insert an
unsupported-compiler entry for a signaled probe. The existing compile
response transports the signal and both output streams. Client diagnostics
name SIGSEGV, SIGBUS, SIGILL and SIGABRT using native libc constants
rather than Linux-specific signal numbers. A genuine normal exit 139
remains a normal exit; actual SIGSEGV maps to shell status 139. Darwin
SIGBUS is 10 while Linux ARM64/x86-64 SIGBUS is 7. The wire format and
existing distributed execution behavior are unchanged. The local-cache
CI checks both detection and response propagation, plus direct linker
signal termination. These changes do not infer a child signal from a
daemon IPC disconnect, or identify the original GLib crash site.

A lockfile entry alone does not prove feature or target activation.
Verify the selected graph with cargo tree --locked --no-default-features.
The helper keys native Cargo work by compiler and SDK identity. Its
local-only profile excludes OpenDAL remote backends and distributed support,
while zstd, BLAKE3, gzp/flate2 and Tokio remain production dependencies.
The 0.18.0 lockfile contains 538 package entries (491 distinct names),
including optional, development and other-platform dependencies; this is
not a count of packages compiled on the native local-only path.

Both Cargo and rustc must meet the managed minimum of 1.91.0. The
bootstrap clears inherited ZSTD_SYS_USE_PKG_CONFIG and target-specific
archiver/pkg-config overrides so the bundled compression provider cannot
silently become a QEMU guest/system library. The cache schema changes to
reject earlier native producer artifacts, without deleting old work trees.
The managed Cargo invocation explicitly selects the host target reported
by the admitted rustc, overriding inherited Cargo build.target defaults.
The host tuple participates in the work-cache identity, and the executable
is read from the corresponding target-specific release directory. The fork's
extra-test feature matrix uses POSIX shell, explicit targets and locked
workspace dependencies; its command-routing regression needs no Rust build.

Cargo --locked is not offline mode; missing crate sources may require
acquisition. The helper's optional --cargo-offline passes --offline to
Cargo; ordinary runs retain Cargo's own CARGO_NET_OFFLINE and registry
configuration. This governs Cargo only, not Git source reconciliation.
The pkg-config crate is not the executable seed. Do not duplicate bundled
native library sources as QEMU gitlinks.

Fast-linker source providers
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The pinned mold-derived `CMakeLists.txt <https://github.com/retrochristian5000/fast-linker/blob/922eb94f8824c1bf7f715fabe69728def3f70cba/CMakeLists.txt>`__
exposes system or bundled zlib, BLAKE3, zstd, oneTBB and mimalloc.
The mimalloc default depends on 64-bit pointer size, platform and
sanitizer options; the external provider requires mimalloc >= 3.
QEMU's mold bootstrap sets compiler, build type and install prefix,
but does not explicitly fix these library-provider choices. Inspect
the effective cache before asserting linkage or source acquisition.
The existing WHP Darwin policy excludes mold.

Recursive inventory rules
~~~~~~~~~~~~~~~~~~~~~~~~~

* Track consumer, source revision, first active phase, feature
  predicate, provider, ABI role and evidence path. Distinguish
  source declarations, selected configuration and verified build.
* Follow nested Git sources, CMake utilities, Meson wraps, Cargo
  lockfiles, Python extensions and generated tools. Reuse a provider
  only when the capability and ABI agree.
* Unchecked edges remain unknown, not absent. This is an initial
  recursive source audit, not complete closure of every submodule
  or hardware profile.
* Future fork candidates include libuv, libarchive, Expat, curl,
  libffi, zstd, BLAKE3, oneTBB and mimalloc. Add only when a real
  active consumer has an unmet capability or maintainable defect;
  bundled sources and package providers retain their owners.
* Detect cycles by capability and phase. CMake's first stage must
  not require the LLVM that consumes it. Independent compiler,
  Make and source acquisition tools terminate this path.

Hardware-conditioned dependency graph
-------------------------------------

Hardware and ABI choices can change the build graph without changing
the source revision. Keep four identities separate:

* Physical build machine: CPU architecture, reported capabilities,
  memory/CPU scheduling resources and translation state.
* Build-machine process and native tool ABI: the executables that run
  during configuration, generation and bootstrap.
* QEMU artifact host ABI: the operating system, architecture, compiler,
  SDK/sysroot and instruction baseline of the resulting emulator.
* Guest target and machine: the emulated CPU, devices, firmware and
  guest object format. These are selected by the build profile, not
  inferred from the physical build machine's peripherals.

Evidence: ``scripts/whp-build/prepare-build.bash`` records process,
physical and host architectures and checks Rosetta translation;
``scripts/whp-build/macos-target-abi.bash`` distinguishes arm64e
from the generic AArch64 family. Meson's ``build_machine`` and
``host_machine`` must retain their distinct cross-build meanings.
A physical Apple Silicon machine does not itself select arm64e for
every executable, firmware, or host library.

Build-time branches and runtime capabilities
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. list-table::
   :header-rows: 1
   :widths: 25 38 37

   * - Hardware-related edge
     - Build-time owner and dependency
     - Runtime boundary
   * - CPU architecture
     - ``meson.build`` selects host-specific TCG, headers and
       accelerator target sets. The emulator requires a 64-bit host
       pointer size; tools may support 32-bit hosts.
     - Guest ISA is independent of the native TCG backend.
       A different host CPU family changes generated host objects.
   * - x86 CPU features
     - ``host-cpu-tuning.py`` may select -march=native and
       -mtune=native for x86-64; compiler acceptance is checked.
     - ``util/cpuinfo-i386.c`` checks CPUID and OS-enabled XCR0
       state for AVX-family features. Keep runtime dispatch for
       capabilities not guaranteed by the artifact baseline.
   * - AArch64 CPU features
     - Native tuning prefers a concrete -mtune CPU or
       -mtune=native for arm64/aarch64, preserving the default
       ISA baseline. Explicit ABI and compiler flags remain separate.
     - ``util/cpuinfo-aarch64.c`` queries HWCAP/HWCAP2 or Darwin
       sysctl for LSE, LSE2, AES, PMULL, BTI and CSSC.
       Unknown or restricted Darwin feature keys are not fatal.
   * - Virtualization
     - Meson gates KVM on Linux and matching target sets; HVF on
       Hypervisor.framework; WHPX on Windows and winhvplatform.h;
       NVMM on NetBSD and its library. Other accelerator options
       have their own platform and target guards.
     - KVM opens /dev/kvm and checks the API and extensions in
       ``accel/kvm/kvm-all.c``. HVF creates vCPUs at runtime.
       Compiled support does not prove hardware, kernel permissions
       or hypervisor availability on the execution machine.
   * - Display and graphics
     - Darwin Cocoa uses Cocoa/CoreVideo/QuartzCore; PVG uses
       ParavirtualizedGraphics/Metal. Optional VirGL/OpenGL/GBM
       edges are discovered by Meson; vhost-user GPU needs
       the relevant combined dependencies.
     - Physical GPU support and driver/runtime capabilities must
       be validated by the selected backend. A GPU model alone
       does not prove framework or library usability.
   * - USB and audio
     - Meson optionally discovers libusb-1.0 >= 1.0.13,
       usbredir and host audio providers such as CoreAudio,
       SDL, PulseAudio and JACK.
     - ``hw/usb/host-libusb.c`` enumerates and opens devices at
       runtime. A disconnected printer, sound device or USB device
       must not force a source rebuild or remove compiled support.
   * - Memory, I/O and networking
     - Optional libnuma, liburing, libpmem/libdaxctl and
       RDMA (rdmacm/ibverbs) are feature-gated Meson checks.
       Native job limits and ThinLTO concurrency are resource policy.
     - Kernel support, actual NUMA topology, available memory,
       storage and network hardware are execution constraints.
       Do not require these libraries simply because a device exists.

The WHP Darwin launcher currently explicitly disables KVM and HVF
in ``whp_prepare_configure_args``. The current macOS lane is
TCG-only even when the physical CPU and SDK could support HVF.
Do not silently reverse that policy or add signing/entitlements
during a hardware inventory. A direct QEMU configure can have
different feature choices from the WHP launcher.

Hardware-aware cache identity
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The existing configure candidate in
``scripts/whp-build/configure.bash`` records HOST_OS, PROCESS_ARCH,
PHYSICAL_ARCH, HOST_ARCH, Rosetta state, compiler selections and
flags, SDK/deployment settings, library-provider paths, target
list and configure arguments. A changed candidate triggers
configuration of the existing build directory.

An audit gap remains for native code generation: an x86
-march=native or -mtune=native string can remain unchanged when
moving a build between different CPUs of the same architecture.
A CPU name or effective compiler target-feature signature should
be investigated for native-tuned artifact cache identity, including
any downstream compiler cache that cannot already establish it.
This is a candidate improvement, not evidence of a reproduced
stale-object failure. Do not use a serial number, MAC address,
GPU serial or broad machine identifier as an invalidation key.

Keep separate invalidation boundaries:

* Architecture, ABI, SDK, effective ISA baseline and toolchain
  changes may invalidate affected compiled artifacts.
* Optional library/header/feature changes may require Meson
  reconfiguration and dependent targets to rebuild.
* CPU count, available memory, battery state and thermal constraints
  normally affect scheduling, not the artifact ABI or source pins.
* Peripheral attachment, device permissions and runtime feature
  availability normally require only runtime rediscovery.

Future dependency and seed candidates
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Potential editable source providers include libusb for USB host
passthrough, usbredir for USB redirection, virglrenderer for the
VirGL backend, and Linux-scoped liburing, numactl or rdma-core.
First establish an active QEMU consumer and a real portability,
capability or ABI defect before adding any fork or gitlink.
Existing SDL, JACK, GLib and LLVM sources should be reused where
applicable. Apple SDK frameworks and operating-system kernel
interfaces are not interchangeable with standalone source forks.

Potential diagnostic seed candidates are sysctl (Darwin/BSD),
lscpu (Linux util-linux), and getconf (native resource/ABI query).
These are host-specific capabilities, not mandatory external
programs on all platforms. Reuse existing uname and platform
helpers; add a seed only if a consumer needs stable executable
selection or a specific behavioral contract. Prefer compiler and
OS-provided capability probes over mandatory hardware inventory
packages. A diagnostic scan must not install packages, change
source pins, rewrite guest defaults or force a clean build.

Firmware source-build dependency expansion
------------------------------------------

Evidence: QEMU's ``roms/Makefile``, ``roms/edk2-build.py``,
``roms/edk2-build.config`` and upstream source files at these QEMU
gitlinks (audit snapshot, not additional immutable gates):

* EDK2 ``a9a0a7dee0cf1552ae79a59d8c83a1dfd8d416f0``:
  `nested submodules <https://github.com/tianocore/edk2/blob/a9a0a7dee0cf1552ae79a59d8c83a1dfd8d416f0/.gitmodules>`__
  and `tool definitions <https://github.com/tianocore/edk2/blob/a9a0a7dee0cf1552ae79a59d8c83a1dfd8d416f0/BaseTools/Conf/tools_def.template>`__.
* iPXE ``b87b90415f45b9e98a9c9db088d827c442ed6ddb``:
  `src/Makefile <https://github.com/ipxe/ipxe/blob/b87b90415f45b9e98a9c9db088d827c442ed6ddb/src/Makefile>`__.
* U-Boot ``5b93c3ec7f9d66dc40d062a47a4a880f7d346b7a``:
  `build documentation <https://github.com/u-boot/u-boot/blob/5b93c3ec7f9d66dc40d062a47a4a880f7d346b7a/doc/build/gcc.rst>`__.

Conditional tool and artifact edges
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

* EDK2 x86 assembly: the pinned tool definitions specify NASM >= 2.15.05
  for applicable NASM sources. Candidate ``nasm.sh``; validate native
  execution and the required guest object format. NASM is a potential
  maintained source fork.
* EDK2 ACPI compilation resolves iasl through IASL_PREFIX; QEMU Meson
  also discovers iasl separately. ``seeds/iasl.sh`` selects an installed
  ACPICA executable via WHP_IASL_SEED, IASL, the eligible Homebrew acpica
  formula or PATH. It checks the native version banner, rejects recursive
  adapters and forwards arguments unchanged. Use --print-iasl to obtain the
  executable for QEMU's --iasl option. EDK2 IASL_PREFIX and automatic Meson
  discovery are unchanged. No source build or installation is introduced.
  See https://open-acpica.github.io/acpica_download.html and
  https://formulae.brew.sh/formula/acpica. Keep the requirement conditional.
* QEMU's ``efi-rom-%`` recipe needs both iPXE ROM variants and EDK2's
  generated native BaseTools EfiRom. Legacy-only PXE does not require
  EfiRom. EfiRom is a generated host tool, not an independent seed.
  The EDK2 Python helper calls make and Bash, hard-codes
  ``PYTHON_COMMAND=/usr/bin/python3``, and probes GNU/Linux cross-GCC
  names. Audit these selection paths for Darwin before changing them.
* QEMU's ``efi`` recipe compresses generated firmware with bzip2.
  Candidate ``bzip2.sh`` for active compression/extraction consumers;
  libbz2 remains a separate library dependency.
* iPXE's Makefile declares Perl, Python, OpenSSL and prefixed
  objcopy/objdump. Declarations alone do not prove every ROM recipe
  invokes these programs. Reuse existing Perl/Python seeds; investigate
  ``openssl.sh`` and ``objdump.sh`` at actual consumers. The installed
  ``seeds/objcopy.sh`` provides native or fixture-based admission;
  firmware wiring remains consumer-specific. Preserve target ELF/PE/ROM
  formats.
* U-Boot's pinned build documentation lists bc, Flex, Bison, DTC,
  OpenSSL development files, SWIG and Python packages among its
  profile-dependent requirements. Candidates: ``bc.sh``,
  ``swig.sh``. The existing ``seeds/flex.sh`` admits Flex 2.x;
  reuse it where its capability matches the consumer. Reuse the existing
  ``yacc.sh`` where its Bison capability matches the consumer. Hexagon's
  Meson parser still discovers Flex and Bison >= 3.0 directly; an adapter
  existing on disk does not establish that the parser consumes it.
  U-Boot supports bundled or system DTC and requires pylibfdt
  when CONFIG_PYLIBFDT is selected; this is independent of QEMU's
  Meson-owned libfdt wrap. The broad package list is not proof of
  activation in the e500 configuration.
* SeaBIOS configuration/cache recipes call ``cmp -s``.
  Candidate ``cmp.sh``; Diffutils is a possible provider, not
  Coreutils. Audit equal (0), different (1) and error status handling
  separately before changing the existing recipes.
* The qboot ROM recipe invokes Meson and Ninja. Reuse their existing
  selection authority rather than adding a parallel Ninja selector.
  The recipe currently requests Meson --wipe for an existing
  configuration; review its incremental-build behavior separately.

EDK2 nested sources
~~~~~~~~~~~~~~~~~~~

The pinned EDK2 registry declares 13 paths covering 12 upstream
projects. These are existing nested source edges, not missing
top-level QEMU submodules. Activation depends on the platform
DSC/FDF configuration or BaseTools consumer.

.. list-table::
   :header-rows: 1
   :widths: 65 35

   * - EDK2-relative path
     - Project / role
   * - ``CryptoPkg/Library/OpensslLib/openssl``
     - OpenSSL; firmware cryptography
   * - ``CryptoPkg/Library/MbedTlsLib/mbedtls``
     - Mbed TLS; firmware cryptography
   * - ``SecurityPkg/DeviceSecurity/SpdmLib/libspdm``
     - libspdm; device security
   * - ``TcgTpmPkg/Library/TpmLib/TPM``
     - TPM reference implementation
   * - ``MdeModulePkg/Library/BrotliCustomDecompressLib/brotli``
     - Brotli; firmware decompression
   * - ``BaseTools/Source/C/BrotliCompress/brotli``
     - Brotli; native build-tool compression
   * - ``MdeModulePkg/Universal/RegularExpressionDxe/oniguruma``
     - Oniguruma; regular expressions
   * - ``RedfishPkg/Library/JsonLib/jansson``
     - Jansson; JSON
   * - ``MdePkg/Library/BaseFdtLib/libfdt``
     - pylibfdt source; firmware device trees
   * - ``MdePkg/Library/MipiSysTLib/mipisyst``
     - MIPI Sys-T; diagnostics
   * - ``UnitTestFrameworkPkg/Library/CmockaLib/cmocka``
     - Cmocka; tests
   * - ``UnitTestFrameworkPkg/Library/GoogleTestLib/googletest``
     - GoogleTest; tests
   * - ``UnitTestFrameworkPkg/Library/SubhookLib/subhook``
     - Subhook; tests

Retain the separate Brotli gitlinks and native versus firmware artifact
identities. Firmware OpenSSL and the iPXE OpenSSL executable are
independent of QEMU's host crypto provider. EDK2's libfdt does not
replace QEMU's host libfdt. EDK2 tests are not core build roots.

NASM merits the first remaining seed investigation; ACPICA iASL and Flex
have seed adapters and require consumer-wiring review rather than duplication. Admit a
managed source fork only after a demonstrated consumer capability or
portability problem; OpenSSL, Brotli and pylibfdt require an ownership
and ABI review before redirecting existing nested sources. No
remaining candidate here is a newly required package.
Do not alter build order, source pins or default feature selection
on the strength of this inventory alone.

Circularity guards
------------------

#. The native compiler selected by ``seeds/cc.sh`` is a seed dependency. The WHP
   LLVM fork may replace compilers only after LLVM has been built; LLVM must
   never be selected as the compiler required to bootstrap its own first stage.
#. Seed Git remains mandatory for the initial QEMU checkout/source refresh and
   for materializing the pinned Git fork. Managed Git may take over only after
   it has been built; a local-only build must not replace HTTPS-capable seed Git.
#. A toolchain may not require the QEMU binary it is being built to produce.
#. Native LLVM must bootstrap from an existing host compiler; it must not make
   itself its own root dependency.
#. Wine may validate Windows artifacts produced by LLVM, but Wine must not
   become a prerequisite for bootstrapping the LLVM compiler that produces
   those artifacts.
#. A Wine cross-build that uses ``--with-wine-tools=DIR`` must consume an
   already-built compatible native Wine tools tree; the target build must not
   recursively depend on itself to create those tools.
#. The pinned GNU Make fork must not be promoted to the first Make executable
   before its configure-time Make probes have run. The seed remains explicit
   through Python and the managed Automake bootstrap, and GNU Make's generated
   ``configure`` receives that same seed through ``MAKE``. The
   ``bootstrap --gen`` stage and the compile/link ``build.sh`` stage do not
   execute Make themselves, so seed-Make or compiler changes must not
   invalidate the cached Autoconf-generated source unnecessarily. Only after
   configure plus the no-Make ``build.sh`` succeed may the managed Make be
   promoted for downstream work.
#. Managed Autoconf must not bootstrap the Automake instance that it itself
   consumes. Seed Autoconf/autom4te feeds the first Automake stage; that
   Automake stage then builds the pinned Autoconf for later consumers.
#. Managed GNU sed must not replace the seed sed before Automake exists.
   Python and Automake consume the validated seed; the sed maintainer bootstrap
   then consumes Automake and promotes the pinned GNU sed for later consumers.
#. The pinned GNU Libtool fork must not consume an installed Libtool to
   bootstrap itself. Its maintainer bootstrap uses ``LIBTOOLIZE=true``, and
   the WHP wrapper clears inherited ``LIBTOOL``/``LIBTOOLIZE`` before
   generating and installing the private toolset.
#. Aften may feed a full JACK macOS server build and may later feed QEMU
   directly.  JACK must not become the only route through which QEMU can reach
   Aften.
#. QEMU's JACK ``--client-only`` bootstrap must not grow a false Aften
   dependency merely because the full JACK server has one.
#. Host tools such as Python, Ninja, Bash, CMake-built dependencies, and LLVM
   bootstrap stages must not inherit guest/cross-target flags accidentally.
#. Firmware sources are reached through the QEMU graph when they produce QEMU
   artifacts.  Preparation may establish exact source/tool identities but must
   not compile the final firmware artifact early.
#. Recursive submodules are synchronized to exact gitlinks.  Following nested
   branch tips would create an untracked dependency edge and is forbidden.

Audit rule
----------

Every top-level path in ``.gitmodules`` must appear in this ledger.  The
static ``scripts/tests/test-whp-dependency-ledger.py`` check enforces that
coverage.  Finding the path in the ledger does not mean every transitive
upstream prerequisite has been audited; unknown or newly discovered
requirements are added here as evidence is found rather than guessed.

Managed GTK3 source lane (experimental)
---------------------------------------

QEMU uses GTK3 (gtk+-3.0), not GTK4. The ``toolchains/gtk`` gitlink selects
GTK-port gtk-3-24; main remains independent. Native macOS opt-in::

  BOOTSTRAP_GLIB=1 BOOTSTRAP_GTK=1 MACOS_ENABLE_GTK=1 ./build.sh

Both managed consumer options accept ``auto`` (default remains ``n``).
On macOS, auto builds the consumer only when its QEMU feature is explicitly
enabled and GLib resolved to the private provider, including GLib's auto
fallback. Otherwise normal Meson discovery applies. Auto does not force
an optional QEMU feature or silently ignore a failed managed build.

GTK Quartz is built after private GLib validation. Installed Cairo, Pango,
GdkPixbuf, ATK, libepoxy and other prerequisites must be compatible; this
lane does not fetch fallback libraries. The runtime probe rejects foreign
GLib family dylibs and QEMU Meson verifies GTK package origin. Installed
X11 GTK and VTE are excluded from this lane. The Bash frontend re-enters
configure to validate the private GTK on each invocation; matching library
artifacts are reused. Normal installed GTK remains optional and unchanged.

Managed PulseAudio client lane (experimental)
--------------------------------------------

The separate ``toolchains/pulseaudio`` gitlink selects the PulseAudio fork.
Native macOS opt-in::

  BOOTSTRAP_GLIB=1 BOOTSTRAP_PULSEAUDIO=1 MACOS_ENABLE_PA=1 ./build.sh

The validated private GLib is required before the client build, which
includes libpulse, libpulse-simple and libpulse-mainloop-glib. The daemon,
GTK/X11 integration and automatic optional features are disabled. No server
is started and no system installation occurs. libsndfile, gettext/intl,
threads, SDK headers, m4 and the normal version-generation tools must be
available. The source requires Git tag history for version generation;
use a full checkout and do not invent a version for shallow clones.
The runtime probe constructs a GLib main loop and PulseAudio context without
connecting to a server, then checks the loaded library origins. QEMU selects
only the validated libpulse prefix. CoreAudio remains independently selectable.
The explicit lane re-enters configure to validate its cached provider;
matching artifacts may be reused. The audio backend still needs a reachable
PulseAudio server when actually selected at runtime.

Ninja browse generator alternatives
----------------------------------

The Ninja fork generates its optional browse header using Python's standard
library in the Python bootstrap, or CMake's native file and string operations
in the CMake build. Neither generator requires the external od or sed tools,
and header generation no longer invokes inline.sh. CMake probes fork and pipe
with the already-selected C++ compiler rather than a separate C compiler.
The browse tool itself still requires Python at runtime and supported process
APIs; core Ninja execution does not. Retain the checked-in lexer and depfile
parser fallback when re2c is unavailable. GoogleTest and the test-specific
thread dependency remain separate from the normal binary bootstrap.
Ninja's optional RPM packaging script still uses sed for spec substitutions
and changelog formatting. It honors the selected ``SED`` executable, falling
back to system sed on PATH, and uses portable extended regular expressions
(``-E``). This is a packaging dependency, not a Ninja runtime or bootstrap edge.
The Ninja README also documents optional read-only ``od`` inspection of
binary ``.ninja_deps`` headers and initial records before Ninja's recovery
can remove or truncate malformed logs. This uses an available host utility
and introduces no automatic bootstrap or runtime dependency.
The Python Ninja generator uses ``CPPFLAGS`` for compilation only and
``CXXFLAGS`` for compilation and C++ driver linking; ``CFLAGS`` is a legacy
fallback only when ``CXXFLAGS`` is unset. The managed macOS bootstrap supplies
SDK and architecture in ``CXXFLAGS`` once and keeps only extra linker options
in ``LDFLAGS``. Explicit repeated flags retain their ordering; there is no
blanket token deduplication. The Ninja cache schema is advanced for this change.

Optional media provider acquisition
-----------------------------------

Explicit native macOS Cocoa and CoreAudio selections suppress automatic
SDL3 source acquisition unless SDL display or SDL audio is explicitly
requested. Explicit CoreAudio likewise suppresses automatic JACK source
acquisition unless JACK is explicitly requested. If both SDL features
are disabled, or JACK is disabled, the corresponding automatic bootstrap
is skipped on any host. A forced bootstrap remains authoritative.
Installed libraries remain discoverable by Meson; this policy changes
acquisition, not feature selection, backend priority or runtime fallback.
Native framework availability is still validated by Meson. When native
features are only auto-selected, retain the existing acquisition fallback
rather than assume that the frameworks work. Cocoa's internal surface
operations can use the minimal Pixman API in ``include/ui/pixman-minimal.h``;
this does not replace full Pixman for devices and features that need it.

GLib consumer prerequisite barrier
----------------------------------

For explicit managed GTK or PulseAudio, require BOOTSTRAP_GLIB=1 before
starting GLib compilation. After GLib validation and before either consumer
compiles, check all requested consumer inputs. GTK verifies versioned Cairo,
Pango, ATK, GdkPixbuf, epoxy and FriBidi packages, managed GLib generators,
and native loaded GLib origins of its supporting libraries. PulseAudio
validates the selected GNU M4 seed and links/runs a libsndfile probe.
Meson receives the selected M4 as a native-file binary; gettext tools from
the selected gettext prefix are made visible to consumer builds. Neither
consumer requires the other. On Darwin SDL3 does not execute the non-Apple
Unix PulseAudio probe, so its earlier independent bootstrap remains in place.
Missing or incompatible supporting libraries are reported, not silently
installed; they need compatible providers before the consumer stage.

Direct source coverage still differs from provider availability: PCRE2 is
resolved by GLib through pkg-config or its pinned wrap, while the managed
GTK input list in ``scripts/ensure-gtk.py`` requires external Cairo
(including Quartz and GObject modules), Pango, GdkPixbuf, ATK, epoxy and
FriBidi. The managed PulseAudio lane requires sndfile, now registered as
an optional source reference at ``toolchains/libsndfile``. The remaining
projects in this list lack top-level QEMU gitlinks. Preserve the existing
GLib wrap and installed-library alternatives. If source management is
needed, follow each supporting library's own dependency declarations and
ensure GLib-dependent libraries resolve the selected managed GLib; do not
bootstrap optional GTK or PulseAudio prerequisites for unrelated profiles.

Optional libsndfile source reference
------------------------------------

The independent libsndfile fork at ``toolchains/libsndfile`` is initially
pinned to ``fafb5d7771924366789dc7c8bed4d47150b7732b`` (source version 1.2.2).
The library carries the LGPL 2.1 license text; retain its notices and
review actual linked and distributed artifacts under the dependency
license policy. The gitlink is a source acquisition reference, not a
mandatory provider or permission to redistribute a combined artifact.

The managed PulseAudio bootstrap already checks ``sndfile >= 1.0.20`` and
compiles, links and runs a native version query. Keep that installed
provider path unchanged until a managed source stage is separately
validated. The libsndfile library has no GLib or PulseAudio prerequisite.
A future native shared build belongs after compiler, CMake, Ninja and
Python selection and before PulseAudio's input barrier. Use the selected
SDK/ABI, shared library profile and private prefix with sndfile.pc in
lib/pkgconfig. Do not replace system libraries.

The CMake source defaults to static libraries and enables external codec
groups. The pinned fork corrects partial Xiph discovery: the Ogg, Vorbis
encoder, FLAC and Opus imported targets must all exist for that group to
remain enabled. The same group controls link dependencies and pkg-config
metadata. MPEG (mp3lame/mpg123), experimental Speex and program/example
builds remain separate choices. An isolated CMake 3.31.6 fixture passed
all 32 combinations of the four targets and requested feature state.
Full libsndfile builds, shared ABI probes and native macOS/PulseAudio
integration are not yet verified.

Evidence: the pinned fork's CMakeLists.txt, cmake/SndFileChecks.cmake,
cmake/SelectExternalCodecs.cmake, sndfile.pc.in, COPYING, and
tests/cmake-codec-profile/CMakeLists.txt; QEMU's scripts/ensure-pulseaudio.py.

To fetch only the recorded source when needed::

  git submodule update --init --checkout -- toolchains/libsndfile

The existing ``toolchains/gcc`` and ``toolchains/binutils-gdb`` source
references are also retained in the top-level submodule registry.

Dynamic library preference and graph regeneration
------------------------------------------------

Native QEMU defaults to ``prefer_static=false`` and ``default_library=shared``;
explicit ``--static`` selects the static profile. Internal archives and
freestanding firmware retain their own target-specific linkage. Meson receives
the selected managed libisofs prefix as an option, validates pkg-config's
provider, and links the exact ``libisofs.dylib`` rather than retaining an
obsolete static dependency. The launcher includes the bootstrap marker checksum
in its configure identity, and configure clears Meson's dependency cache when
a managed libisofs provider is present or removed. This regenerates Ninja's
link graph without deleting the build tree. See
https://mesonbuild.com/Commands.html and
https://mesonbuild.com/Reference-manual_functions_dependency.html.

Darwin SDK identity across native bootstrap stages
-------------------------------------------------

The public build launcher captures the physical developer directory, physical
SDK directory and SDK version before native compiler or Python bootstrap.
The macOS wrapper and bundled Python verify this same identity rather than
silently selecting a newer SDK partway through a build. The Libtool, libisofs,
zlib and SDL3 native SDK lookups use the shared selector; their cache keys,
and those of managed GLib, GTK and PulseAudio, include the SDK version.
The SDK version is not a deployment target or an architecture selector.
Explicit older-SDK compatibility policy remains independent. See
https://cmake.org/cmake/help/latest/variable/CMAKE_OSX_SYSROOT.html and
https://cmake.org/cmake/help/latest/variable/CMAKE_OSX_DEPLOYMENT_TARGET.html.

Prerelease macOS SDKs
---------------------

Native macOS SDK discovery accepts prerelease qualifiers (alpha, beta, seed,
developer preview, release candidate and other well-formed release labels).
``MACOS_SDK_VERSION`` remains numeric for compiler/deployment arithmetic;
``MACOS_SDK_VERSION_RAW`` preserves xcrun's complete version label and
``MACOS_SDK_BUILD_VERSION`` records its SDK build identifier when available.
The pinned identity and dependency/configuration caches distinguish these
values even when successive seeds share the same SDK path and numeric version.
SDK precedence compares numeric releases only: a prerelease is not rejected
merely because of its label. The existing explicit older-SDK policy applies
when the selected numeric release is older than the active SDK. Actual compiler,
SDK header, library and ABI probes remain required. See
https://manp.gs/mac/1/xcrun and
https://developer.apple.com/documentation/xcode/testing-a-beta-os.

Native macOS product-version seed
---------------------------------

``seeds/sw_vers.sh`` admits the installed OS's ``/usr/bin/sw_vers``, or an
explicit ``WHP_SW_VERS_SEED`` that agrees with it on product name, version
and OS build identifier. It disables compatibility version reporting and
rejects recursive adapters, stale overrides and malformed identities.
The public launcher records the product/build pair before SDK discovery;
native LLVM, the macOS wrapper and PowerPC host bootstraps consume the same
validated source. Non-macOS hosts need no Apple utility. The Darwin kernel
release still comes from uname; SDK version/build still comes from xcrun.
An SDK prerelease never changes the running OS product version.

Seed admission and incremental reliability
-------------------------------------------

Native C admission reuse now includes the numeric, raw and build SDK versions,
the pinned SDK/developer identity, the host OS product/build identity, and
compiler configuration directory overrides. The session context is length
framed to avoid aliasing values containing newlines. The common native
compiler SDK selector also verifies an inherited SDK pin. Unchanged sessions
retain their admission fast path; changed inputs require fresh admission.
These checks supplement, not replace, native compile/link/run probes.

Research informing the checks:

* Mokhov, Mitchell and Peyton Jones (2020), *Build systems à la carte: Theory
  and practice*, https://doi.org/10.1017/S0956796820000088.
* Bezemer et al. (2017), *An empirical study of unspecified dependencies in
  make-based build systems*, https://doi.org/10.1007/s10664-017-9510-8.
* Zheng, Adams and Hassan (2024), *On Build Hermeticity in Bazel-based Build
  Systems*, https://mcis.cs.queensu.ca/publications/2024/ieeesw-shenyu.pdf.

Source-root seed paths
---------------------

The public launcher uses the physical checkout containing ``build.sh`` and
reports its ``SEEDS_DIR`` (the checkout's ``seeds/`` directory). A launch
from the source root therefore uses ``./seeds``, represented internally by
its absolute path so changing into a build directory does not change lookup.
The literal-command bridges resolve their own symlink targets before
locating that same checkout's seed adapters. The build directory, install
prefix, caller's working directory and inherited seed-directory hint do not
select the repository's seed scripts. Existing explicit host executable
selections and POSIX interpreter boundaries are unchanged.

``SEEDS_DIR`` is the canonical shell variable for the repository's seed
adapters. It is derived from the resolved ``SOURCE_DIR`` at build and
standalone bootstrap entry points, never from the caller's working directory.
``WHP_SEED_DIR`` always identifies the built-in repository seed directory.
``BUILD_SEEDS_DIR`` is the optional user-selected replacement directory;
``SEEDS_DIR`` is the effective directory used by the build. Relative user
paths are normalized to physical absolute paths before bootstrapping.
An invalid override fails rather than falling back to the built-in seeds.
Override directories must supply compatible adapters for the requested build;
internal adapter dependencies may still refer to their own source checkout.
Neither ``SEEDS_DIR`` nor ``WHP_SEED_DIR`` is an independent user override.

Autom4te M4 execution-context cache
-----------------------------------

The pinned Autoconf fork now qualifies the autom4te request index with
its effective M4 command, M4 version output, working directory, PATH and
M4PATH. The old index is cleared under the existing index lock before
reusing cache file IDs on a context mismatch. Old headers are invalidated
once; unchanged contexts retain normal dependency and timestamp checks.
This does not change the generated configure interface or GCC's exact
Autoconf 2.69 maintainer requirement. A local copy of installed Autoconf
2.72 with the same patch passed a real GNU M4 1.4.19 wrapper regression
for stable reuse and three context changes. The fork adds the fixture to
its Ubuntu/macOS installed-suite workflow; full fork builds remain to be
verified. In-place M4 replacements reporting identical versions, changed
include file contents with preserved timestamps, and configure-level
``config.cache`` are outside this change.

Automake forced macro discovery
------------------------------

The Automake fork now propagates ``aclocal --force`` into its Autom4te
trace command. Previously the option forced the aclocal output rewrite
but left Autom4te free to reuse its trace cache. Ordinary aclocal runs
retain the existing trace-cache and content-comparison behavior. The
regression wraps a real autom4te invocation, checks the force option on
all trace passes and confirms that the local macro is present in the
result. Stock installed Automake 1.17 failed the fixture; a locally
patched copy passed using Autoconf 2.72. The macOS source bootstrap smoke
now runs the same fixture against the installed fork. Full fork build
and macOS execution are not yet verified. Other timestamp-only cache
checks and concurrent generated-output writes remain separate work.

Homebrew package metadata search identity
----------------------------------------

The pkg-config wrapper rewrites a Cellar path to an opt path only when
both name the same existing directory. Inactive or unlinked kegs, foreign
prefixes and explicit sysroot output remain untouched. Literal Homebrew
prefix matching avoids interpreting prefix metacharacters as a regular
expression. The configure identity records the new wrapper policy, so
existing wrapped builds reconfigure once without deleting artifacts.
Nine isolated local shell fixture cases passed, covering active, inactive,
mixed, unlinked, foreign prefix, explicit sysroot, ordinary paths, empty
output and command failure. The full Homebrew/MacPorts refresh regression
and native macOS build still require validation. Switching the active opt
link without changing the installed-version inventory is a separate
cache identity issue; escaped whitespace paths are not newly supported.

Executable search path stability
--------------------------------

The POSIX launcher normalizes executable PATH before seed selection. Empty
components are removed, explicit relative directories are anchored to the
caller's physical working directory, and exact duplicates are removed in
first-occurrence order. Explicit dot is anchored rather than treated as a
moving current directory. Absolute entries retain their spelling, including
Homebrew opt symlinks. An empty-only PATH fails with a diagnostic; an unset
PATH uses /usr/bin:/bin. Tool publication applies the same normalization
while preserving the managed-tool registry's priority. QEMU's configure
identity now records the effective PATH. This does not change the meaning
of PKG_CONFIG_PATH or other dependency metadata lists. Local isolated shell
fixtures passed 11 cases each under /bin/sh and /bin/bash, including a
nested directory change and managed-tool precedence. Full CI and native
macOS compilation remain outstanding. Standalone bootstraps not reached
through this launcher may require separate PATH admission.

Automake Libtool macro pathname discovery
----------------------------------------

The pinned Automake fork now quotes candidate M4 filenames, its internal
macro-directory compatibility input and the configure input as individual
shell arguments to Autom4te. An existing executable selected by AUTOM4TE
is likewise quoted; historical command strings containing options retain
their existing interpretation. Search precedence is unchanged: local macro
directories, Automake macros, then ACLOCAL_PATH and system macro directories.
An isolated local regression with GNU Automake 1.17, Autoconf 2.72 and GNU
Libtool 2.5.4 generated the five Libtool macros using libtoolize and selected
them through ACLOCAL_PATH with the system macro directory empty. Stock
aclocal passed the spaces-only case but failed on an apostrophe in the
macro directory. A patched installed aclocal passed ordinary, quoted macro
and quoted Autom4te path cases, with LT_INIT present and configure passing
shell syntax validation. The fork's macOS smoke workflow now exercises the
same fixture using explicitly selected GNU glibtoolize. Full fork builds
and native library linking are not yet verified. This is not a change to
Libtool bundle version arbitration, dirlist globbing, or other Automake
shell command paths.

Automake variable-definition value transfer
------------------------------------------

The Automake fork now tests string length rather than Perl truthiness when
inserting a separator in ``Automake::VarDef::append``. A literal zero is a
nonempty Makefile variable value: ``0`` followed by ``+= 1`` must produce
``0 1``, not ``01``. The same method serves ordinary and conditional
appends in ``Automake::Variable``. Per-Makefile variable/rule resets and
repopulation of configure substitutions remain unchanged. A local fixture
using installed Automake 1.17, Autoconf 2.72 and GNU Make reproduced
concatenated zero-prefixed values in top-level and subdirectory Makefiles,
including both direct and conditional appends. The same patch on a local
copy passed Perl syntax checking and all 16 value comparisons across two
out-of-tree configure runs (conditional enabled and disabled). The test
normalizes trailing horizontal whitespace for value comparisons. It also
checks that an AC_SUBST value is preserved in each Makefile and that a
local append does not leak into a different Makefile. The new installed
suite fixture is wired into the macOS smoke workflow. The actual fork
build and macOS runs are pending; other variable hooks, condition handling
and output writing have not been exhaustively validated.

GNU M4 decimal argument parsing
-------------------------------

The GNU M4 fork now reads decimal argument references within the macro
text length and bounds the integer conversion before multiplication or
addition. References outside the available argument range expand to empty
text. GNU multi-digit references and traditional single-digit semantics
remain distinct; no new argument-reference grammar is introduced. The
fork's manual and existing Autotest macro suite cover the intended
behavior. An isolated C99 fixture of the replacement numeric branch
passed 12 checks with address and undefined-behavior sanitizers, including
ordinary and missing arguments, leading zeros, integer bounds, trailing
text, traditional mode and a non-NUL-terminated final digit. This is not
a complete M4 build or an execution of the fork's Autotest suite. Native
macOS and downstream Autoconf/Automake integration remain unverified.
Other syntax-table, delimiter and custom argument-signature handling
remain separate audit targets.

Native Python bootstrap Autotools data isolation
-----------------------------------------------

The shared Python child-environment filter now removes M4PATH,
AC_MACRODIR, autom4te_perllibdir, trailer_m4, AUTOM4TE_NO_FATAL,
AUTOMAKE_UNINSTALLED, AUTOMAKE_LIBDIR and ACLOCAL_AUTOMAKE_DIR. These
settings can redirect macro inputs or tool data independently of the
selected executable. Presence-sensitive overrides are removed even if
empty. Explicit seed identities, PATH, SDK settings and the caller's
original environment remain intact. Individual build stages still set
their selected tools and in-tree settings after sanitization. Managed
Autoconf, Automake and Libtool marker schemas advance once to invalidate
artifacts produced before the policy change. The existing environment
regression covers the new keys and preservation of explicit inputs.
Local isolated tests of the filter policy excerpt with installed GNU M4,
Autoconf 2.72 and Automake 1.17 passed six real-tool checks and one mapping
check. Full repository tests and native macOS builds remain unverified.
This does not isolate per-user .autom4te.cfg files, change shell-only
bootstrap consumers or force every other dependency cache to rebuild.

GCC build-machine generator size accounting
-------------------------------------------

The ``toolchains/gcc`` pin now includes the gengtype build generator's
native size-type cleanup. Filename lengths retain size_t, allocation
sizes are checked before use, and formatted output preserves the
signed vasprintf result until it is validated. Output buffer growth
is bounded by the native size range. These changes affect build-machine
metadata generation, not the target machine's pointer width or ABI.

Evidence: gcc/gengtype.cc and gcc/gengtype.h at the pinned GCC revision.
An isolated C++11 fixture of the changed operations passed with GCC
and Clang using conversion warnings as errors and address/undefined
behavior sanitizers, including ordinary filenames, generated header
classification and output buffer growth. Full GCC bootstrap and native
macOS execution remain unverified.

GCC wide integer warning cleanup
--------------------------------

The ``toolchains/gcc`` pin includes a focused wide-int.h warning cleanup.
Sign-mask and equality paths compare unsigned precision bounds before
subtracting excess bits. The sign mask tests the unsigned host word's
top bit directly. Shift counts are explicitly converted only after the
existing unsigned precision comparisons establish their representability.
Debug output matches the unsigned precision and hexadecimal argument
types. No wide-integer storage layout or supported precision is changed.

Evidence: gcc/wide-int.h, gcc/hwint.h and the added raw-precision selftest
in gcc/wide-int.cc at the pinned GCC revision. An isolated C++11 arithmetic
fixture passed 145856 assertions each with local GCC and Clang, conversion
warnings as errors and the undefined-behavior sanitizer. It checks
partial/full/implicit high words, equality masks and bounded shift counts.
The complete GCC selftest, full build, and native macOS execution have not
been run.

Bounded GNU firmware fork work directories
------------------------------------------

The GCC and Binutils fork bootstrap previously used revision-qualified
source and object directories, and the MPFR/MPC generator used one
source directory per revision. New fork rebuilds use six stable private
slots under the existing per-target work root's fork-current directory.
The original per-target bootstrap lock protects all six slots. The full
Git revisions remain in the installed toolchain and configuration
identities; GCC and Binutils export markers now record the exact commit.
MPFR/MPC retain their revision-qualified generation identities, not
revision-qualified directory names. The installed toolchain fast path
and release-mode paths remain unchanged.

The fork work root requires an ownership marker and rejects symlink
slots. GCC and Binutils exports stage the exact committed source in a
temporary sibling before replacing the previous disposable export.
A failed export or generation hook retains that previous export.
Existing hash-named trees and download caches are not migrated or
deleted. Old object files in the new private slots are discarded by
the existing configure/rebuild rules when needed. No developer checkout,
installed prefix, guest image or unrelated build cache is pruned.

The isolated scripts/tests/test-gnu-fork-work.bash regression passed
using a real temporary Git repository: same-revision reuse, revision
change and rollback, failed generation hook, legacy directory retention,
and rejection of unowned roots and symlink slots. This tests the new
slot/export helper, not the complete GCC/Binutils/MPFR/MPC bootstrap.
Native macOS and full toolchain compilation remain unverified.

GCC machine mode generator ordering
-----------------------------------

The ``toolchains/gcc`` pin includes a correction to cmp_modes in
gcc/genmodes.cc. Equal ordering keys now compare equal; the ordering of
distinct valid modes retains the existing order, size, precision,
component size/precision and declaration-rank priorities. Component
presence is compared explicitly before accessing component fields.
Checking builds verify self-comparison and adjacent sorted order.
The change is local to the build-time generator; target precision
definitions are unchanged.

A local isolated C++11 fixture of the comparator passed 1907 checks
each with GCC and Clang, including self-comparison, antisymmetry,
transitivity and sorted order, with conversion warnings as errors and
undefined-behavior sanitization. The full generator, GCC bootstrap and
native macOS build have not been run.

Default host/component build directory policy
---------------------------------------------

The runner-neutral default QEMU build root is now
``build/<host-abi>/qemu``. The same resolver places native LLVM profiles
under ``build/<host-abi>/llvm``, with separate install and work directories.
The existing architecture and OS normalization, including Windows runtime
environment distinctions, stays authoritative. Source-unwritable fallback
uses the same layout within the checkout-specific cache namespace.
Direct shell fallbacks use the shared resolver rather than a PowerPC
default. Explicit QEMU and LLVM path overrides, installation PREFIX,
ownership checks and legacy bootstrap-only recovery remain supported.
No old trees are relocated or removed. Runtime and firmware sub-layouts
remain unchanged pending individual consumer audits.

An isolated Python path-policy fixture passed seven tests for host tags,
Windows environment distinction, cache fallback, explicit overrides,
component validation, legacy retention and bootstrap-only recovery.
The full repository test suite and native builds have not been run.


Host seed adapter contract
==========================

Use ``scripts/templates/seed-adapter.sh.in`` for ordinary new POSIX host
tool adapters. Replace its role, environment names, installed formula and
capability probe before placing it under ``seeds/``. The shared selector
in ``scripts/whp-build/seed-selection.sh`` centralizes path discovery,
recursion detection, explicit overrides, interruption propagation, and
argument-safe dispatch. The migrated ``seeds/re2c.sh`` is a working
reference; it validates actual lexer generation with Ninja's CLI flags.

* A required seed prints one absolute executable path on stdout or fails.
  An optional empty selection is allowed only for a genuinely optional
  role (for example, Ninja can use checked-in lexer sources).
* An explicit override is an executable path or a bare name, not a shell
  command. An invalid override fails rather than silently switching
  providers. Automatic searches examine later PATH entries and, when
  allowed, the selected installed Homebrew formula. No install or
  upgrade is implicit.
* Tool identity includes its role, supported version/dialect and actual
  operation; preserve the invocation basename for multicall tools and
  spaces in directories. Temporary capability outputs must stay isolated.
* An interrupt is not an ordinary failed capability: propagate wrapped
  signal exit status instead of trying a different implementation.
* Respect the existing execution mode and interpreter. Keep pre-Python
  seeds POSIX; a Python template is not a replacement for early shell
  roots. Specialized compiler, archive-pair, linker and package-manager
  selectors keep their own real ABI and provider-specific checks.
* Promote a built tool only after validation; use its exact recorded
  identity for consumers and cache invalidation. Do not replace it with
  a rediscovered seed.

The template regression renders a required adapter and verifies actual
dispatch, paths with spaces, relative PATH, false matches, cancellation,
and recursion. The re2c regression additionally rejects no-op lexer
generators and preserves explicit optional disablement. Linux and macOS
CI exercise a real installed re2c, not merely fixture output.
