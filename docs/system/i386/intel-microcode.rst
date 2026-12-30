Intel microcode revision emulation
=================================

The experimental TCG CPU property x-intel-ucode-signature=on
models the documented clear, CPUID.01H, and read sequence for
IA32_BIOS_SIGN_ID (MSR 8Bh). It requires a P6 or later Intel
CPU model with MSR support. For example::

    -accel tcg -cpu pentium3,x-intel-ucode-signature=on,ucode-rev=0x123400000000

The existing ucode-rev property is a raw 64-bit MSR value,
not an authenticated Intel update. The example uses a synthetic
revision. In the new mode only bits 63:32 are returned; writing
zero clears the per-vCPU signature latch until guest CPUID.01H.
Other CPUID leaves are not used for this modeled verification
sequence. CPU reset restores the configured revision view.
The cleared latch is included in an optional migration subsection;
use matching CPU properties on both ends. Older/default CPU
profiles and AMD revision formatting are unchanged.

The update trigger at MSR 79h remains a no-op. TCG does not
read, authenticate, load or execute proprietary update payloads,
and does not implement processor errata or mitigations based on
the reported revision. Do not use this setting as evidence of
a security update. The historical INT 15h/D042h interface is
not advertised by this change: it requires real update storage
and verification semantics. No host CPU microcode is touched.

References:
Intel Pentium Pro Processor BIOS Writer's Guide, section 8.3.1:
https://datasheets.chipdb.org/Intel/x86/Pentium%20Pro/PPPBIOS.PDF
Intel Microcode Update Guidance:
https://www.intel.com/content/www/us/en/developer/articles/technical/software-security-guidance/best-practices/microcode-update-guidance.html
