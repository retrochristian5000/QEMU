===========
QEMU README
===========

QEMU is a generic and open source machine & userspace emulator and
virtualizer.

QEMU is capable of emulating a complete machine in software without any
need for hardware virtualization support. By using dynamic translation,
it achieves very good performance. QEMU can also integrate with the Xen
and KVM hypervisors to provide emulated hardware while allowing the
hypervisor to manage the CPU. With hypervisor support, QEMU can achieve
near native performance for CPUs. When QEMU emulates CPUs directly it is
capable of running operating systems made for one machine (e.g. an ARMv7
board) on a different machine (e.g. an x86_64 PC board).

QEMU is also capable of providing userspace API virtualization for Linux
and BSD kernel interfaces. This allows binaries compiled against one
architecture ABI (e.g. the Linux PPC64 ABI) to be run on a host using a
different architecture ABI (e.g. the Linux x86_64 ABI). This does not
involve any hardware emulation, simply CPU and syscall emulation.

QEMU aims to fit into a variety of use cases. It can be invoked directly
by users wishing to have full control over its behaviour and settings.
It also aims to facilitate integration into higher level management
layers, by providing a stable command line interface and monitor API.
It is commonly invoked indirectly via the libvirt library when using
open source applications such as oVirt, OpenStack and virt-manager.

The QEMU emulator as a whole is released under the GNU General Public
License, version 2. For full licensing details, including separately
licensed firmware, consult the LICENSE file.


Documentation
=============

Documentation can be found hosted online at
`<https://www.qemu.org/documentation/>`_. The documentation for the
current development version that is available at
`<https://www.qemu.org/docs/master/>`_ is generated from the ``docs/``
folder in the source tree, and is built by `Sphinx
<https://www.sphinx-doc.org/en/master/>`_.


WHP i386 CI download
====================

Successful i386 jobs in the `WHP QEMU fast CI workflow
<https://github.com/retrochristian5000/QEMU/actions/workflows/ci.yml>`_
publish the ``qemu-system-i386-linux-x86_64`` artifact. It contains
a boot-tested Linux x86-64 emulator, SeaBIOS and VGA ROMs, a checksum,
and launch instructions. It is not a macOS or Windows binary, and is
separate from the SeaBIOS-only releases.

Building
========

QEMU is multi-platform software intended to be buildable on all modern
Linux platforms, OS-X, Win32 (via the Mingw64 toolchain) and a variety
of other UNIX targets. The simple steps to build QEMU are:


.. code-block:: shell

  mkdir build
  cd build
  ../configure
  make

Additional information can also be found online via the QEMU website:

* `<https://wiki.qemu.org/Hosts/Linux>`_
* `<https://wiki.qemu.org/Hosts/Mac>`_
* `<https://wiki.qemu.org/Hosts/W32>`_


WHP build launchers
-------------------

Use the portable Unix entry point ``./build.sh``, or on a host with
native Zsh use ``./build.zsh``. Both accept the same menuconfig command,
environment settings and build targets. Zsh interprets the shared first-stage
policy in sh emulation; it does not change system shell symlinks or replace
the separately selected POSIX and Bash child interpreters. For example::

  ./build.zsh menuconfig
  ./build.zsh qemu-system-ppc

WHP build dependencies
----------------------

The WHP fork uses Git submodules as a dependency download mechanism.
A submodule records a separate project's repository and exact source
revision. Projects may use different licenses; the presence of their
download references does not relicense their source or establish that
they form one combined program.

When downloads are permitted, the supported build workflow may
automatically fetch missing, approved dependencies needed by the
selected build configuration. Users need not manually clone each
project just because its license differs from QEMU's. Existing
download restrictions and dependency-specific options still apply.

Each dependency retains its own license, notices and applicable
conditions. Fetching and building a separate tool are distinct from
incorporating its code into QEMU, linking a library, or distributing
firmware or other artifacts. Those uses must satisfy the applicable
licenses. The build does not grant additional license rights or accept
special terms on a user's behalf.

See `the WHP dependency ledger <docs/devel/whp-dependency-ledger.rst>`_
for dependency roles, automatic source acquisition and release checks.

WHP Python allocator profile
----------------------------

The bundled CPython already contains mimalloc. To opt into its allocator
as the default for a POSIX host-tool runtime, run::

  BOOTSTRAP_PYTHON=1 WHP_PYTHON_ALLOCATOR=mimalloc ./build.sh

The Python bootstrap group in menuconfig exposes the allocator, macOS
executable ABI, test-module inclusion and two independent worker counts.
``WHP_PYTHON_JOBS=auto`` uses one native compilation worker when JOBS is
unset or one, otherwise at most two. ``WHP_PYTHON_COMPILEALL_JOBS=auto``
follows the selected Python job count. Explicit positive integers override
these defaults; zero (unlimited workers) is not accepted. The POSIX install
stage is serial except for the explicitly bounded bytecode workers. For a
low-resource bootstrap, for example::

  BOOTSTRAP_PYTHON=1 WHP_PYTHON_JOBS=1 WHP_PYTHON_COMPILEALL_JOBS=1 ./build.sh

The early launcher reads these menu values before selecting managed Python;
explicit environment settings take precedence. Changing worker counts alone
does not invalidate a usable interpreter. ``WHP_PYTHON_TEST_MODULES=auto``
keeps the existing Darwin/other-host policy. These controls affect the
managed bootstrap, not arbitrary Python programs or QEMU's test workers.
Explicit job limits are currently supported only by the POSIX bootstrap;
Windows PCbuild retains its own policy.

The profile is part of the Python bootstrap cache identity and does not
change the system Python, the guest ABI, or QEMU's own allocator. Set
``WHP_PYTHON_ALLOCATOR=default`` to restore CPython's ordinary build
policy. The mimalloc profile requires C11 atomics and is not enabled for
PCbuild. Explicit ``PYTHONMALLOC`` overrides remain available outside
isolated mode. Measure memory and elapsed time before adopting this
profile as a general default.

See the `CPython allocator documentation
<https://docs.python.org/3/c-api/memory.html>`_ and `Mimalloc: Free List
Sharding in Action <https://www.microsoft.com/en-us/research/publication/mimalloc-free-list-sharding-in-action/>`_.

WHP Python Darwin ABI profile
-----------------------------

On Apple Silicon, the bundled interpreter can be built explicitly for
one Darwin ABI::

  BOOTSTRAP_PYTHON=1 WHP_PYTHON_DARWIN_ARCH=arm64e ./build.sh

Use ``arm64`` for the ordinary AArch64 macOS ABI or ``native`` (the
default) for the host compiler's ordinary policy. Explicit profiles use
separate default cache directories and verify the installed Mach-O
architecture and a ctypes/libffi callback before reuse. The arm64e
profile is experimental: it requires a compatible macOS, compiler,
SDK and extension libraries, and must not be treated as an arm64 wheel
compatibility guarantee. No pointer authentication settings are weakened.

See the `Clang pointer authentication ABI reference
<https://clang.llvm.org/docs/PointerAuthentication.html>`_.

Submitting patches
==================

The QEMU source code is maintained under the GIT version control system.

.. code-block:: shell

   git clone https://gitlab.com/qemu-project/qemu.git

When submitting patches, one common approach is to use 'git
format-patch' and/or 'git send-email' to format & send the mail to the
qemu-devel@nongnu.org mailing list. All patches submitted must contain
a 'Signed-off-by' line from the author. Patches should follow the
guidelines set out in the `style section
<https://www.qemu.org/docs/master/devel/style.html>`_ of
the Developers Guide.

Additional information on submitting patches can be found online via
the QEMU website:

* `<https://wiki.qemu.org/Contribute/SubmitAPatch>`_
* `<https://wiki.qemu.org/Contribute/TrivialPatches>`_

The QEMU website is also maintained under source control.

.. code-block:: shell

  git clone https://gitlab.com/qemu-project/qemu-web.git

* `<https://www.qemu.org/2017/02/04/the-new-qemu-website-is-up/>`_

A 'git-publish' utility was created to make above process less
cumbersome, and is highly recommended for making regular contributions,
or even just for sending consecutive patch series revisions. It also
requires a working 'git send-email' setup, and by default doesn't
automate everything, so you may want to go through the above steps
manually for once.

For installation instructions, please go to:

*  `<https://github.com/stefanha/git-publish>`_

The workflow with 'git-publish' is:

.. code-block:: shell

  $ git checkout master -b my-feature
  $ # work on new commits, add your 'Signed-off-by' lines to each
  $ git publish

Your patch series will be sent and tagged as my-feature-v1 if you need to refer
back to it in the future.

Sending v2:

.. code-block:: shell

  $ git checkout my-feature # same topic branch
  $ # making changes to the commits (using 'git rebase', for example)
  $ git publish

Your patch series will be sent with 'v2' tag in the subject and the git tip
will be tagged as my-feature-v2.

Bug reporting
=============

The QEMU project uses GitLab issues to track bugs. Bugs
found when running code built from QEMU git or upstream released sources
should be reported via:

* `<https://gitlab.com/qemu-project/qemu/-/issues>`_

If using QEMU via an operating system vendor pre-built binary package, it
is preferable to report bugs to the vendor's own bug tracker first. If
the bug is also known to affect latest upstream code, it can also be
reported via GitLab.

For additional information on bug reporting consult:

* `<https://wiki.qemu.org/Contribute/ReportABug>`_


ChangeLog
=========

For version history and release notes, please visit
`<https://wiki.qemu.org/ChangeLog/>`_ or look at the git history for
more detailed information.


Contact
=======

The QEMU community can be contacted in a number of ways, with the two
main methods being email and IRC:

* `<mailto:qemu-devel@nongnu.org>`_
* `<https://lists.nongnu.org/mailman/listinfo/qemu-devel>`_
* #qemu on irc.oftc.net

Information on additional methods of contacting the community can be
found online via the QEMU website:

* `<https://wiki.qemu.org/Contribute/StartHere>`_

Optional GCC toolchain
----------------------

LLVM/Clang remains the default WHP compiler policy. The separate
``toolchains/gcc`` gitlink pins the GCC fork for explicit GNU compiler
work. It does not replace LLVM, enable automatic GCC builds or add GCC
as a requirement for ordinary QEMU builds.

Initialize the source when needed::

  git submodule update --init -- toolchains/gcc

GCC must be built out of tree, with its own installation prefix and a
working native C/C++ seed, GMP, MPFR and MPC. Use a modest explicit job
limit; GCC's full multistage bootstrap is not required for an initial
compiler comparison. Do not mix target firmware objects with native
host tools. Darwin SDK, linker and executable ABI compatibility must
be tested before selecting a GCC build as a host provider.

An already installed, validated native GCC/G++ pair can be selected
for host tools without changing the default guest toolchains::

  WHP_CC_SEED=/path/to/gcc WHP_CXX_SEED=/path/to/g++ ./build.sh

For a narrower CPython bootstrap experiment, leave the other compiler
choices unchanged::

  BOOTSTRAP_PYTHON=1 WHP_PYTHON_BOOTSTRAP_CC=/path/to/gcc ./build.sh

The existing seed probes must accept the chosen native compilers.
An explicit GCC failure is a build error, not authorization to retry
a failed compilation silently with Clang. The GCC source pin is not
itself a built or validated compiler.

