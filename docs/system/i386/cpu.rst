.. include:: ../cpu-models-x86.rst.inc

CPU model revisions
-------------------

The fork lists CPU models without explicit revision tables once in
``-cpu help``, with the pinned ``-v1`` name on the same line. The pinned
name remains accepted by the command line and reported by
``query-cpu-definitions``. Unversioned names retain their existing machine
compatibility policy.

A CPU model revision is a compatibility snapshot, not a new physical
processor. Do not introduce a new revision for implementation fixes that
leave the guest-visible CPU contract unchanged. Keep genuine hardware
variants distinct. Preserve compatibility snapshots unless a deliberate
fork-specific consolidation is documented.

SierraForest is the first explicit consolidation: only ``SierraForest``
is registered, pinned internally to the former version 6 definition,
with family 6, model 175, stepping 3. The former versions 1 through 6
are not separate QOM CPU types and are no longer accepted as CPU names.
The unversioned name no longer follows the machine's version policy.
Existing configurations must be reviewed before switching to the
canonical name: older CPUID, topology and feature settings are not
guaranteed equivalent, and saved-state or cross-version migration
compatibility with former SierraForest names is not provided. Other
families retain their current compatibility snapshots. See the upstream
migration compatibility documentation at
https://www.qemu.org/docs/master/devel/migration/compatibility.html .


Legacy Pentium profiles
-----------------------

The fork distinguishes the non-MMX Pentium (P54C) from Pentium with MMX
Technology (P55C). Both include an integrated x87 FPU.

* ``-cpu pentium`` or ``-cpu pentium-v2``: family 5, model 2, stepping 5,
  with MMX disabled.
* ``-cpu pentium_mmx`` or ``-cpu pentium_mmx-v2``: independent P55C
  definition, family 5, model 4, stepping 3, with MMX enabled. Reserved
  CPUID leaf 1 EBX defaults to zero unless later CLFLUSH or HTT features
  are enabled explicitly.
* ``-cpu pentium_mmx-v1``: retains the previous independent P55C
  definition, including its historical CPUID leaf 1 EBX behavior.
* ``-cpu pentium-v1``: historical QEMU P55C compatibility definition,
  retained with the same signature and feature defaults.

The unversioned Pentium alias has intentionally changed. Use the original
versioned definition for existing saved-state or migration configurations
that previously used the MMX-capable Pentium. The independent
``pentium_mmx`` name now resolves to ``pentium_mmx-v2`` in CPU model
discovery. Use ``pentium_mmx-v1`` for configurations saved with the
previous independent profile. Management tools should preserve the
requested versioned name for existing migration configurations.
The CPU profile does not select a chipset or change the machine's RAM,
PCI, ISA or firmware topology.

The original P54C has separate 8 KiB L1 instruction and data caches;
P55C has separate 16 KiB L1 instruction and data caches. These models
still share QEMU's legacy cache metadata and expose CPUID level 1 by
default. The separation does not claim accurate cache timing or
cache geometry reporting. CPU identification is not cycle-accurate
emulation of a particular silicon stepping. Change CPU
profiles only on a powered-off guest, not during saved-state restoration.


The corrected reserved register behavior follows a physical P55C capture
(signature 00000543h, CPUID.1 EBX=0) archived at
https://instlatx64.github.io/InstLatx64/GenuineIntel/GenuineIntel0000543_P55C_CPUID.txt .
The hypervisor feature remains available, and the TSC rate is not changed
by this revision. These changes do not implement a physical cache or
cycle-accurate processor timing.

Enhanced AMD Am486DX4 profiles
------------------------------

The original Am486 without CPUID is not the same as the Enhanced
Am486. Two independent family-4 profiles describe the Enhanced
Am486DX4-100 in its documented reset-strapped cache configurations:

* ``-cpu am486dx4``: write-through identity, signature 00000484h.
* ``-cpu am486dx4-wb``: write-back identity, signature 00000494h.

Both return AuthenticAMD and maximum standard leaf 1. Leaf 1 reports
EBX and ECX as zero and EDX as 00000001h (x87 FPU). The model-local
CPUID policy returns four zero registers for EAX greater than 1,
rather than using the generic unsupported-leaf fallback. The default
hypervisor and TCG identification leaves are disabled. CPU reset
uses the existing signature-to-EDX path. Neither model changes the
legacy Intel ``486`` definition.

The cache names identify the reported configuration, not a simulated
physical write-through or write-back cache. Clock multipliers, actual
cache size and test registers, SMM details, and pre-CPUID Am486
processors require separate validation. These are not cycle-accurate
100 MHz CPU models. The general isapc CPU allowlist recognizes both,
but the separate OPTi and Weitek configurations retain their existing
restrictions. Use TCG with one vCPU; do not switch CPU models when
restoring saved states.

Reference: AMD publication 20736B/0, March 1997, section 9, tables 21
and 22, page 55:
https://www.amd.com/content/dam/amd/en/documents/archived-tech-docs/datasheets/20736.pdf .
Table 21 and the earlier AMD BIOS Development Guide (19720, section 4)
establish the DX4 model values, rather than the adjacent DX5-oriented
model description. Tests check identity, unsupported leaves, EFLAGS.ID,
and basic x87 arithmetic, not physical cache or clock timing.

AMD K6 profiles
---------------

The fork provides two independent family-5 AMD CPU identification
profiles for TCG, pinned internally to their initial definitions:

* ``-cpu k6-2``: model 8, stepping 0; CPUID signature 00000580h.
* ``-cpu k6-iii``: model 9, stepping 1; CPUID signature 00000591h.

Both request MMX and original 3DNow!, not enhanced 3DNow!, SSE, PAE
or long mode. Standard leaf 1 has reserved EBX and ECX by default.
The extended signature uses family 6; extended leaf 0 has reserved
vendor registers. Leaf 80000005h reports the 32 KiB instruction and
data caches and the historical 4 KiB TLB fields. The K6-III additionally
reports 256 KiB of on-chip L2 in leaf 80000006h; the K6-2 does not
advertise that leaf.

The reference is AMD publication 23913A/0 (November 2000), appendix B,
table 39:
https://www.amd.com/content/dam/amd/en/documents/archived-tech-docs/application-notes/23913a.pdf .

These are CPUID profiles, not full Socket 7 platform or silicon models.
The shared TCG implementation supplies available instructions; K6-specific
MSRs, memory typing, internal cache topology and timing, unsupported-leaf
behavior and firmware compatibility still require separate validation.
Accelerators may filter requested features. Use a single vCPU and TCG
for the initial compatibility tests, and do not switch CPU profiles
while restoring a saved state.

AMD K6 x87 arithmetic and environment
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

AMD publication 22529B/0, figures 13-16, specifies three supported
significand precisions (24, 53 and 64 bits) and four rounding modes.
The precision-control encoding 01b is reserved, and the infinity bit
is retained for 80287 compatibility. The K6 profiles continue to use
the shared TCG/SoftFloat x87 implementation, not a separate numerical
format.

FNSTENV saves the original control and status words before masking
all six x87 exceptions in the live control word. The shared TCG
helper now masks them and clears the live exception summary and busy
bits while preserving the individual exception flags and stack top.
FNSAVE remains a separate instruction that saves and reinitializes
the x87 state. The two K6 system test targets exercise all rounding
modes, precision boundaries and 14-byte/28-byte environment saves.
They do not establish cycle accuracy or AMD-specific transcendental
results. No CPU feature bits or migration fields are changed.

The Am9511 and Am9512 arithmetic processors are not x87 instruction
implementations and need independent device models.

References:

* `AMD-K6-2E Processor Data Sheet, 22529B/0, January 2000
  <https://www.amd.com/content/dam/amd/en/documents/archived-tech-docs/datasheets/22529.pdf>`_
* `AMD64 Architecture Programmer's Manual, Volume 5, 26569,
  FSTENV/FNSTENV
  <https://www.amd.com/content/dam/amd/en/documents/processor-tech-docs/programmer-references/26569.pdf>`_

Virtual interrupt flags under TCG
---------------------------------

The Pentium MMX model requests the VME feature (CPUID.1:EDX bit 1),
but TCG continues to filter it out. The shared TCG flag paths now handle
restricted CPL 3 CLI/STI using CR4.VME or CR4.PVI, and 16-bit virtual-8086
PUSHF/POPF using CR4.VME. Physical IF and IOPL remain unchanged on these
virtual paths. Pending virtual interrupts and disallowed operand sizes
retain their architectural faults. A restricted 16-bit virtual-8086
IRET path is present, but still needs guest-level validation.
The generic system translator now routes INT imm8 through the current
32-bit TSS interrupt redirection bitmap when CR4.VME is set. A clear bit
selects the VM86 interrupt vector table at linear zero; a set bit selects
the normal protected-mode handler at IOPL 3, or #GP(0) below IOPL 3.
The redirected word frame copies VIF into the saved IF at restricted
IOPL and clears VIF instead of physical IF. INT3, INTO, hardware
interrupts and user-mode emulation retain their separate paths.
The original 16-bit x86 translator is not a VME target. CPUID.VME
remains filtered pending system guest tests of redirection, page/stack
faults, task switching and IRET.

Reference: Intel IA-32 Architecture Software Developer's Manual,
Volume 3, section 16.3.3 and table 16-2 (2005 edition):
https://www.scs.stanford.edu/05au-cs240c/lab/ia32/IA32-3.pdf

The CPU feature tests distinguish requested VME in filtered-features
from available VME in feature-words. A reserved-bit MOV to CR4 now
raises #GP(0) rather than initiating an SVM exit directly. Invalid
VMRUN state remains a separate SVM validation path.

No CPU model version or migration field is changed. The warning is
intentional until the full extension is implemented and tested.

Reference: Intel 64 and IA-32 Architectures Software Developer's Manual,
Volume 3B, section 23.3.3 (revision 090), Software Interrupt Handling
in Virtual-8086 Mode; Volume 2, MOV (control registers), CLI, STI,
PUSHF, POPF and IRET.
https://cdrdv2-public.intel.com/874250/253669-090-sdm-vol-3b.pdf

NEC V20/V30 emulation mode (not implemented)
--------------------------------------------

The NEC V20 (uPD70108) and V30 (uPD70116) are distinct x86-compatible
processors with 8-bit and 16-bit external data buses, respectively.
They also support an Intel 8080-compatible execution mode selected by
the MD bit (bit 15 of the NEC processor status word).

BRKEM enters the alternate instruction set. RETEM returns from the
emulation invocation, while CALLN invokes a native routine. Interrupt
entry and return also participate in mode switching. The 8080 stack
uses BP rather than the native SP, and the register and flag mappings
must follow NEC's specification.

This mode is not Intel virtual-8086 mode. Do not enable it in the
Intel 8086/8088 models or the generic max CPU profile. A future NEC
model requires separate native instruction semantics, an 8080 decoder,
mode-aware translation blocks, register and flag mapping, interrupt
and stack semantics, reset behavior and migration handling. Model
registration must not imply support before these paths are implemented
and tested.

Reference: NEC V20/V30 User's Manual, October 1986, section 8,
Native and uPD8080AF Emulation Modes:
https://www.dosdays.co.uk/media/nec/NEC-V20-V30-Users-Manual.pdf#page=32
