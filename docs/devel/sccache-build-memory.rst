Sccache memory and cache policy
===============================

QEMU, the shared native LLVM bootstrap and the bundled Ninja bootstrap can
use ``COMPILER_CACHE=sccache`` without installing cache data in the target
toolchain. The defaults are intentionally conservative: sccache cannot limit
the memory consumed by an arbitrary compiler or linker process.

Managed WHP sccacher fork
-------------------------

The old ``BOOTSTRAP_SCCACHE`` menu checkbox is retired. Its behavior now
belongs to the ``COMPILER_CACHE`` provider choice, so selecting
``sccache`` means *use an installed system cache* while selecting
``managed-sccache`` means *bootstrap the pinned WHP fork*. Old saved
``BOOTSTRAP_SCCACHE=y`` profiles are migrated on load (including the
no-Python menu fallback); ``BOOTSTRAP_SCCACHE=1`` remains a supported
environment override for existing scripts. An explicit contradictory cache
selection fails instead of being silently replaced.

Select ``COMPILER_CACHE=managed-sccache`` in ``menuconfig`` (or use the
same environment setting) to build the pinned
``retrochristian5000/sccacher`` source under ``toolchains/sccacher``.
This is explicitly opt-in: ordinary builds retain existing system
ccache/sccache discovery and do not require Rust. The fork must be pinned by
the QEMU gitlink; the bootstrap refuses a dirty or mismatched checkout.
The output is installed under the build directory, not QEMU's install prefix.

The fork needs Rust 1.91 or newer and Cargo. The managed build uses
``cargo build --locked --release --no-default-features --bin sccache``,
keeping local compilation caching without building the optional distributed
and cloud backends. Its Cargo release profile overrides full LTO
(``false``), uses 8 codegen units, and disables debug info, avoiding
single-codegen-unit LTO memory pressure. The installed-binary marker uses
schema 6 and includes the pinned source, Rust/Cargo identity, validated native
C/C++ compiler paths and versions, and selected SDK/deployment/developer tools.
A changed native producer cannot silently reuse an installed sccache binary.
The persistent Cargo work tree is additionally partitioned by the native
C/C++ and Rust producer identities: a changed compiler/SDK does not inherit
stale compiled C archives, while an unchanged producer keeps incremental work
across source revisions. Old cache directories are preserved rather than
deleted automatically.

``WHP_SCCACHE_BUILD_JOBS`` defaults to 2 and independently limits Cargo
concurrency. The Rust bootstrap clears inherited compiler wrappers to avoid
building sccache recursively through sccache. It also clears QEMU's
``CPPFLAGS``, ``CFLAGS``, and other target compiler settings from Cargo's
environment. The same isolation applies to inherited Cargo cross-target
variables (for example ``CARGO_BUILD_TARGET`` and
``CARGO_TARGET_<TRIPLE>_LINKER`` or ``_RUSTFLAGS``) and alternate Cargo
Rust compiler selections. The native ``CARGO_TARGET_DIR`` is set explicitly
to the producer-specific private sccacher work tree; the selected Rust compiler
and host C/C++ drivers remain authoritative. Inherited ``CARGO_PROFILE_*``
and ``RUSTC_BOOTSTRAP`` overrides are removed before the documented release
profile settings are applied. This prevents target-qualified Cargo
configuration passed through the QEMU build environment from redirecting
sccacher's own native ``cargo build``. The same environment isolation
drops iPhoneOS, simulator, tvOS, watchOS, visionOS and DriverKit deployment
variables and inherited ``PLATFORM_NAME``/``SDK_NAME``; the validated
``SDKROOT`` and ``MACOSX_DEPLOYMENT_TARGET`` stay native macOS inputs.
The QEMU launcher also admits a native ar/ranlib pair before Cargo starts,
using the existing seed archive-and-link probes. Both are passed to Cargo
and cc-rs as AR/HOST_AR and RANLIB/HOST_RANLIB; target overrides are removed.
Their file identities participate in the installed marker and Cargo work
key, so switching archive producers cannot reuse stale native archives.
The pair is scoped to sccacher, not QEMU's final artifact archiver or LLVM's
separate archive-provider policy. Standalone bootstrap CLI invocations select
the same seed pair when one is not supplied.
Cargo configuration files outside
the environment are a separate input and are not covered by this filter.
When ``CC_FOR_BUILD`` is set, Cargo gets it as both ``CC`` and
``HOST_CC`` along with the selected SDK. For native builds, ``cc-rs`` checks
``HOST_CC`` ahead of ``CC`` and gives target-qualified compiler settings
the highest priority. A versioned Cargo target directory keeps C objects
built under different bootstrap environment policies separate.
On success, the bootstrap exports
``WHP_COMPILER_CACHE_CMD`` and ``COMPILER_CACHE=sccache`` before bundled Ninja, LLVM, and QEMU builds. Explicit conflicting cache settings are rejected. Cargo
dependencies may require an initial network fetch unless already cached.

A new executable does not automatically stop an old running sccache server:
restart only when other builds have finished. Check hit rates and measure
actual compiler/linker peak memory; the fork does not itself cap Clang RSS.

Native LLVM cache integrity
---------------------------

Native LLVM keeps three separate cache contracts: compiler-object caching
through ccache/sccache, an incremental CMake/Ninja graph, and a staged
installed toolchain. The CMake graph reuse marker alone is not sufficient:
before reusing its ``CMakeCache.txt``, the bootstrap now compares effective
cached ABI, macOS SDK/deployment, C and C++ compiler/launcher, archive-tool,
LLVM target/LTO, and nested runtime-project values with the selected CMake
arguments. Missing, duplicate, or changed protected entries cause an
in-place CMake reconfiguration; the Ninja object tree is not discarded.
The freshly generated CMake cache is checked again before saving the
reusable marker or executing Ninja, so an ignored or retained conflicting
ABI setting fails immediately instead of being built once.
The existing cross-target and linker-flag blacklist remains independently
enforced.

The installed-toolchain marker still requires executable, headers, runtime,
architecture and C/C++ ABI validation; a successful cache lookup alone cannot
prove that arbitrary cached object files or third-party compiler caches are
free from tampering. This check prevents a **known configuration-drift path**,
not every malicious build-system or filesystem modification.

Bundled Ninja producer freshness
--------------------------------

The installed Ninja marker uses schema 6. Every reuse check now includes
a producer identity derived from resolved compiler and archiver file
metadata, Python version, and, on macOS, the selected developer directory,
deployment target and SDK settings file contents. Recognized compiler
cache launchers also identify their underlying compiler. Replacing a
compiler in place with the same version banner can therefore invalidate
the old helper. The ARM64e fast path still checks the executable slice
and runtime viability before reuse.

The schema change causes one managed Ninja refresh. Later unchanged
builds reuse the validated helper; changing the job budget does not
invalidate it. This is not a full SDK or compiler content integrity
check, and it does not purge compiler object caches, stop cache servers,
or change guest disk buffers.

Regression coverage: ``python3 scripts/tests/test-ninja-macos-host-compiler.py``.

Ninja dependency-log integrity
------------------------------

The pinned Ninja fork checks nonempty GCC-style depfile output names against
all outputs declared by the edge, after canonicalizing the paths. A foreign
output rejects the command result before recording its dependencies or
releasing downstream work. Multi-output edges may still name only one of
their declared outputs, and GCC -MP phony header rules remain supported.
This check does not infer missing first-build generator edges or invalidate
previously recorded dependency logs automatically. Use Ninja's missingdeps
tool to audit generated-file ordering after a successful build.

LLVM precompiled headers with sccache
-------------------------------------

With ``NATIVE_LLVM_PCH=auto``, native macOS builds using Apple Clang or LLVM
Clang 18+ enable LLVM's LLVMSupport PCH. ``NATIVE_LLVM_PCH=1`` explicitly
requests PCH, and ``0`` retains the opt-out. The **managed WHP sccacher**
fork now allows C++ object compilation through sccache when PCH is enabled.
For PCH-consuming objects it hashes the actual ``.pch`` bytes in addition to
the source, macros, compiler, and arguments. PCH **production** remains
uncacheable and is forwarded to Clang; it must rebuild when its header or
compiler inputs change. This is not producer-side PCH artifact caching.

Only a successful managed sccacher setup in ``build.sh`` exports the
``WHP_MANAGED_SCCACHE=1`` capability marker. Native LLVM now independently
checks that the selected executable is under the current managed build prefix
and that its local-only marker matches the QEMU gitlink, bootstrap schema
and current native C/C++ compiler/SDK producer identity before trusting that
flag. Direct bootstraps inheriting a stale flag fall back
to bypassing sccache for C++ PCH consumers. This is provenance validation,
not a signature or guarantee against malicious changes to installed bytes. An ordinary system sccache,
including ``COMPILER_CACHE=sccache`` without the managed bootstrap, still
uses the conservative split: LLVM C++ bypasses sccache with PCH enabled.
Ordinary ``ccache`` also bypasses LLVM C++ PCH consumers: its optional
``sloppiness`` values can disregard PCH macro or time-dependent inputs.
LLVM C and later QEMU compilation retain normal cache policies; the managed
sccacher remains the only validated PCH-consumer cache path.
The native LLVM CMake cache identity includes both launcher options; changing
from system to managed sccache reconfigures the existing build tree.

The fork's ``tests/integration/scripts/test-clang.sh`` now requires
**real PCH consumer cache hits** and verifies invalidation when the PCH bytes,
header macro values, or consumer-side ``-D`` macros change, including
CMake's ``-Xclang -emit-pch`` and ``-Xclang -include-pch`` forms.
This behavior still needs validation in a full native LLVM/LLDB build on the
target host. Do not assume reduced memory or faster clean builds.

For example::

    BOOTSTRAP_NATIVE_LLVM=1 COMPILER_CACHE=managed-sccache NATIVE_LLVM_PCH=1 ./build.sh

PCH creation can increase peak memory, so compare native LLVM clean and
incremental builds before claiming a speedup or RSS reduction. The LLVM
CMake config identity includes both launcher options and the PCH setting:
changing modes reconfigures the existing Ninja tree without requiring a
fresh checkout or re-bootstrap of sccacher.

Build-time settings
-------------------

Host-tool discovery does not implicitly wrap CC/CXX with ccache, even when
ccache is installed. QEMU host cache wrapping belongs to the later policy-aware
``builder.sh`` handoff; build-machine tool identity remains separate.

The requested ``COMPILER_CACHE`` value is authoritative across Ninja, native
LLVM and the final QEMU runner. An inherited ``WHP_COMPILER_CACHE_CMD``
must match an explicitly selected ``ccache`` or ``sccache``; combining it
with ``COMPILER_CACHE=none`` is an error, not permission to re-enable
caching. Explicit cache commands must be executable files.

The final QEMU runner rejects a prewrapped ``CC`` or ``CXX`` whose
leading cache launcher conflicts with the selected cache; a compiler flag
merely mentioning ``sccache`` is not a launcher. For the managed WHP
sccacher path, inherited cache-prefixed compiler commands are rejected
altogether: accepting a separate ``sccache`` executable would incorrectly
claim the managed fork's PCH behavior. An unwrapped C/C++ compiler is wrapped
with the validated selected cache at the QEMU build handoff. The dedicated
``test-sccache-bootstrap.py`` and ``test-compiler-cache-policy.py`` suites
check environment and wrapper conflicts without a full LLVM rebuild.

* ``WHP_SCCACHE_PROFILE=performance`` is an opt-in build-speed experiment
  for both installed and managed sccache. It defaults the idle timeout to
  600 seconds and sets ``SCCACHE_CACHE_ZSTD_LEVEL=1`` rather than sccache's
  default 3, reducing compression work on new cache writes at the potential
  cost of larger entries and more evictions. The default profile remains
  ``conservative``. An explicit ``SCCACHE_CONF`` suppresses both profile
  defaults; individually set environment options always win. The performance
  profile intentionally supplies environment overrides to implicit default
  configuration files. Use a release supporting the compression setting.
  No existing cache entries are recompressed or deleted. For example::

      COMPILER_CACHE=managed-sccache WHP_SCCACHE_PROFILE=performance ./build.sh

  Compare the same target and job budget with the conservative profile,
  recording wall time, hit/miss counts and cache read/write durations.
  Allow the old daemon to exit or restart it manually only after all clients
  finish if a setting requires server startup. Do not assume any speedup
  without measurements.

* ``SCCACHE_IDLE_TIMEOUT=180`` (seconds) is the conservative WHP default whenever the
  sccache launcher is selected and no explicit ``SCCACHE_CONF`` is set.
  This makes the local server exit sooner after builds become idle. Explicit
  ``SCCACHE_IDLE_TIMEOUT=0`` disables idle shutdown. User values take
  precedence. This option does **not** cap peak server or compiler RSS.

* ``SCCACHE_DIR`` stores disk artifacts. Ninja now honors the user-provided
  directory and otherwise uses the same ``sccache-<OS>-<arch>`` path as
  the QEMU and native LLVM wrappers. This avoids accidental cache-path
  differences due only to capitalization of the host OS tag.

* Ninja, native LLVM and QEMU share a stable per-user machine cache root
  independent of checkout or build directory. The default is
  ``$HOME/Library/Caches/whp-qemu`` on macOS and
  ``$HOME/.cache/whp-qemu`` elsewhere; an absolute ``XDG_CACHE_HOME``
  or ``WHP_CACHE_ROOT`` overrides this. Compiler caches live in its
  ``compiler`` subdirectory with separate provider and raw host
  OS/architecture tags. The Python bootstrap and portable read-only-source
  build fallback share the top-level root but retain their own identities.
  Explicit absolute ``WHP_COMPILER_CACHE_ROOT``, ``CCACHE_DIR`` or
  ``SCCACHE_DIR`` remain authoritative. Relative overrides are rejected
  because their meaning changes with the working directory.
  Old build-local cache directories are not moved or deleted, and an
  already-running sccache server is not restarted while it may be busy.

* ``WHP_COMPILER_CACHE_SIZE=4G`` is an optional common disk budget for
  the selected cache provider. Use a positive integer followed by M or G.
  Explicit ``CCACHE_MAXSIZE``, ``SCCACHE_CACHE_SIZE``,
  ``CCACHE_CONFIGPATH`` or ``SCCACHE_CONF`` take precedence.
  The budget applies to a provider's local cache, not the combined build
  tree, and does not limit RAM or remote storage. The cache provider handles
  eviction. No shared daemon is restarted and no existing directory is
  removed. Unset the option to retain provider defaults.

* ``SCCACHE_CACHE_SIZE=4G`` is an **optional example** disk limit. sccache
  itself defaults to 10G when not configured. Smaller sizes save storage but
  may evict expensive LLVM objects and increase rebuild time. They do not
  limit resident memory.

* ``SCCACHE_DIRECT`` controls preprocessor caching, normally already on
  for eligible local C/C++ compilation. Compare with ``SCCACHE_DIRECT=0``
  when diagnosing generated-header changes; do not force direct mode or
  ignore system headers, time macros or working-directory identity to
  manufacture cache hits. In the managed fork PCH consumers hash the
  actual PCH bytes, even on a direct-mode lookup.

* ``SCCACHE_CLIENT_SIDE=1`` is optional and requires a compatible sccache
  release (introduced in 0.17.0). It moves preprocessing and compilation
  into the client process rather than the server. This may reduce server
  residency, but concurrent client processes still consume RAM, and this
  mode does not cap total system RSS. Confirm cache hits before enabling.
  It may be ignored when distributed compilation or an error log is active.

* Existing ``SCCACHE_CONF``, ``SCCACHE_CACHE_SIZE``,
  ``SCCACHE_CLIENT_SIDE``, and remote-cache settings remain authoritative.
  No shared sccache server is automatically stopped or restarted, because
  other processes may be using it. Some server settings take effect only
  when the server next starts.

CSV performance snapshots
-------------------------

The pinned sccacher fork provides an aggregate, deterministic CSV report::

    sccache --show-stats --stats-format csv > before.csv
    # Run the build using the same server.
    sccache --show-stats --stats-format csv > after.csv

Use the managed sccacher executable and its actual server environment.
The rows contain cumulative counters and elapsed nanosecond totals. Compare
deltas only within one server lifetime without resetting statistics. Divide
the cache-write duration delta by the cache-writes delta for an interval
average when the denominator is nonzero. Parallel durations can overlap;
these are not CPU usage measurements. Exporting CSV adds no compile-path
logging, changes no cache keys and needs no additional Cargo dependency.

Server CPU scheduling
---------------------

The pinned WHP sccacher fork now defaults on macOS to half the reported
logical CPU availability, rounded down and clamped to 1 through 8 async
workers. Other platforms retain their existing default. Override the count
with ``SCCACHE_SERVER_WORKER_THREADS`` (1 through 256) in the environment
before the managed server starts. This does not constrain the separate
blocking pool or compiler subprocesses and is not an OS CPU quota.
An already running server retains its previous worker count; do not restart
it until all active build clients have finished. No cache reset is required.

Compiler and linker memory
--------------------------

Parallel processes typically dominate peak memory during LLVM builds, not
the on-disk cache. The QEMU build accepts ``JOBS``; native LLVM additionally
limits simultaneous links with ``NATIVE_LLVM_LINK_JOBS`` (default 2). On macOS
the default instead uses the RAM the compile pool leaves within half the
usable RAM, at 4 GiB per link, capped by the ``MACOS_BUILD_POWER`` CPU budget
and never below 2.
On macOS the native LLVM bootstrap also caps concurrent compile jobs
(``NATIVE_LLVM_COMPILE_JOBS``) and TableGen jobs at 1
(``NATIVE_LLVM_TABLEGEN_JOBS``), using separate Ninja pools. The compile cap
follows ``MACOS_BUILD_POWER`` and RAM like the automatic job budget below, but
at an estimate of 3 GiB per LLVM compile, and never drops below 2 unless the
power profile allows fewer jobs: Macs with 16 GiB or less keep 2, larger ones
scale up. Explicit ``JOBS`` sets the overall limit, not this pool. Explicit positive
integers override each limit; setting either pool variable to ``0`` disables
its limit. Other hosts keep uncapped compile and TableGen pools by default.
These scheduling controls do not change the compiler ABI or invalidate the
installed toolchain. ``MACOS_BUILD_POWER=eco|balanced|performance`` selects
the outer macOS job budget unless ``JOBS`` is explicit. Automatic job
counts are also capped using half of kernel-reported usable physical RAM
(or installed RAM when the usable-memory query is unavailable), with a
scheduling estimate of 1.5 GiB per job. At least one job is permitted;
if neither memory query succeeds, at most two automatic jobs are used.
Explicit ``JOBS`` overrides both automatic limits. This leaves headroom for
macOS, GPU resources, and other applications without changing guest RAM
or disk buffers. The estimate is not a whole-build RSS cap: compile,
link, and TableGen jobs may run concurrently.

``SCCACHE_CACHE_SIZE`` limits disk cache space, not resident memory.

For a more memory-conservative build, for example::

    COMPILER_CACHE=sccache JOBS=2 NATIVE_LLVM_COMPILE_JOBS=1 \
      NATIVE_LLVM_LINK_JOBS=1 NATIVE_LLVM_TABLEGEN_JOBS=1 \
      SCCACHE_IDLE_TIMEOUT=120 SCCACHE_CACHE_SIZE=4G ./build.sh

These settings affect the build machine, not the guest CPU ABI or installed
QEMU artifacts. For a diagnostic baseline, compare builds with
``COMPILER_CACHE=none`` and record peak resident memory as well as wall time.

Module compilation metadata
---------------------------

On Ninja versions supporting ``compdb-targets``, the modinfo collector
queries only the requested object targets from the current build graph.
It streams the resulting compilation database and retains only matching
objects, avoiding repeated scans of the potentially much larger
``compile_commands.json``. Older Ninja versions and non-Ninja builds
retain the bounded-memory streaming fallback. Generated header entries
must not displace the C source entry for the same object. The full
compilation database remains available for external development tools.

Diagnostics and cleanup
-----------------------

Inspect cache behavior with ``sccache --show-stats``; check cache hits
and misses before assuming a tuning improves performance. Inspect the
build processes with the host's process monitor (Activity Monitor on macOS,
or ``ps``/``top`` on Linux). Use ``sccache --stop-server`` **only after**
all build clients are finished; it is a manual administrative action,
not part of the QEMU build.

Sccache references:

* https://github.com/mozilla/sccache/blob/main/docs/Configuration.md
* https://github.com/mozilla/sccache/blob/main/docs/Local.md
* https://github.com/mozilla/sccache/blob/main/docs/Architecture.md

WHP test coverage: ``python3 scripts/tests/test-compiler-cache-policy.py``.
