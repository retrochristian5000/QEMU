# AT&T 302 keyboard I/O development

The PC 6300/M24 motherboard decodes 0x60 as keyboard data and 0x64
as command/status. Other ports in 0x60–0x67 are board-specific;
do not claim them in the keyboard profile. The keyboard controller
has an IRQ1 connection.

Use `-machine none -nodefaults -device att-kbd302,io=on` for
isolated register tests. The optional interface refuses occupied ports.
The default profile connects a controller without mapping ports or
registering host input. Selecting `controller-id` does not enable I/O.
Attachment-only mode (`io=off`) is normal and does not emit a warning.
The PC machine's i8042 is independent of -nodefaults.

The existing original UPI-41 shared-buffer handshake is retained.
The host input path uses the provisional Model 302 scan table and
passes queued bytes to the empty controller buffer without loss of
pending bytes. Reads of status do not consume data. The named irq1
GPIO indicates available output and is connected to ISA IRQ1 when a
matching initialized ISA bus is present. Both the 301 and 302 expose a
read-only `irq1-connected` QOM property for the current output connection.
An unwired IRQ1 is expected on `-machine none`; other machines report
an unwired output separately from the firmware execution warning.
System reset clears the keyboard queue and controller execution state.
Without a ROM, commands are latched, not executed.

## Optional controller ROM (301 and 302)

An explicitly declared Intel 8041 or 8741 accepts an exact 1024-byte
program image, either a local filename or a name in QEMU's firmware
search path (including `-L`). For example:

```sh
-device intel-8041,id=upi,firmware=/path/to/controller.bin \\
-device att-kbd301,id=kbd,controller-id=upi,io=on
```

Alternatively, specify the ROM on either keyboard directly:

```sh
-device att-kbd302,id=kbd,io=on,controller-firmware=/path/to/controller.bin
```

This explicitly creates a private Intel 8741 controller, preserving the
existing implicit controller type. It accepts a local path or firmware
search name. It cannot be combined with `controller-id`; set
`firmware=` on an explicit controller to select the Intel 8041 variant.
An explicitly supplied empty, missing or incorrectly sized image is an
error, not a silent fallback. Both keyboard profiles also accept
`require-controller-firmware=on`. This rejects realization when the
selected controller has no loaded ROM, including an explicitly attached
controller. Use it for guest runs that require command execution rather
than the default provisional byte-level tests. The default remains off.
The check only establishes ROM presence, not hardware compatibility or
serial timing support. No ROM is bundled.

For a locally obtained controller dump that the user may use, the
SeaBIOS provider's QEMU-side ROM staging targets are available:

```sh
make -C roms seabios-upi41-8041 UPI41_ROM=/path/to/controller.bin
```

Use `seabios-upi41-8741` for the corresponding EPROM variant. The
output directory defaults to `SEABIOS_BUILD_ROOT/upi41`; the filename
is `seabios-upi41-8041.bin` or `seabios-upi41-8741.bin`. Pass that
directory with `-L` and explicitly select the filename with `firmware=`.
The staging targets validate the exact size and preserve unchanged
output timestamps. They do not run during normal BIOS builds, download
firmware, or install a proprietary image automatically.

OpenBIOS has independent staging targets for the same controller ROM:
```sh
make -C roms openbios-upi41-8041 UPI41_ROM=/path/to/controller.bin
```
Use `openbios-upi41-8741` for the EPROM variant. These stage files in
`build/firmware/openbios/upi41` (override `OPENBIOS_UPI41_OUTPUT_DIR`),
without modifying the motherboard firmware binary. Supply the staged
ROM to QEMU with `-L` and the controller's firmware property.

The OpenBIOS fork also offers an experimental, build-wide
`CONFIG_DRIVER_ATT_KBD` option, disabled by default. It avoids i8042
initialization and LED commands, and polls the data/status registers.
It uses the provisional PC scan-byte translation, not the full AT&T
protocol. It requires a board that exposes the UPI-41 at those ports;
the current keyboard devices map global system I/O, so a PowerPC
board's specific PCI/ISA aperture wiring still needs verification.
This host-side driver cannot enable missing serial input in ROM mode.

The Olivetti M24/M21 Theory of Operation, November 1984, pp. 2-54–55,
distinguishes the 8041's internal 1 KiB ROM from the main x86 BIOS.
The controller program also needs clock/data pin and timer execution.
SeaBIOS's host-side i8042 driver and the CT1741's MCS-51 ROM are not
UPI-41 firmware. A local ROM's size alone does not establish board or
controller-revision compatibility.

Guest I/O advances the original UPI-41 instruction subset, at most 256
instructions per execution slice. A blocked DBB transfer preserves PC;
unsupported instructions halt execution until reset and report a warning.
The controller exposes read-only `firmware-loaded` and `firmware-fault`
properties. No firmware image is bundled. The regression ROM is synthetic
and does not implement the AT&T command protocol.

ROM mode owns DBB transfers exclusively: the provisional host scan-code
injection is disabled because serial pins and keyboard timing are not
implemented. This is not cycle-accurate execution; no independent MCU
clock or full instruction set is implemented. The
firmware warning remains appropriate. Both keyboard models expose a
read-only `host-input-enabled` property, true only when the host input
handler is registered. The synthetic ROM test checks this is false;
its successful DBB exchange does not establish keyboard input support.
The interpreter supports RL, RLC, RR and RRC, including carry handling,
as prerequisites for assembling serial bytes. The 8041 generates the
keyboard clock; the keyboard changes transmitted data on falling edges
and the 8041 samples it on rising edges (Olivetti manual, pp. 2-54–55).
The pin connection and clock scheduling remain to be implemented.
Full board resources and Windows 9x compatibility are unverified.
Migration is blocked while experimental I/O is enabled because its
state is not serialized.

## Serial receive implementation order

The shared interpreter now also supports JB, DJNZ, JZ/JNZ, JC/JNC and
JF0/JF1 (Intel manual, Appendix A, pp. A-6–A-7 and opcode table).
These allow firmware to test individual bits and execute counted loops.
Tests cover both register banks, counter wraparound and branch decisions.
The interpreter also supports CLR A, CPL A, SWAP A and ordinary CALL/RET
using the eight RAM-backed stack slots (Intel manual, Appendix A).
RET preserves the current upper PSW bits; RETR restores the saved
upper PSW bits and exits interrupt service. Unsupported instructions report the controller type,
program counter and opcode byte. The negative firmware test intentionally
executes unsupported opcode 0x01 at reset, so a fault warning from that
case is expected; it is not evidence of a physical ROM failure.

The Olivetti manual, pp. 2-54–55, specifies a 2 ms polling interval,
a direction handshake followed by eight data clocks, and a keyboard
reset when KBCLOCK is held low for at least 50 ms. The controller
generates KBCLOCK in both directions; KBDATA is bidirectional.
Controller-to-keyboard transfers change data on rising edges and
sample it on falling edges. Keyboard-to-controller transfers use
the opposite edge convention. Do not substitute PS/2 framing.

The original UPI-41 interpreter also executes ORL, ANL and XRL with
register, indirect RAM and immediate operands, XCHD nibble exchange,
MOVP/MOVP3 table reads and JMPP indirect dispatch. These instructions
support serial-byte masking and ROM command-table decoding. MOVP and
JMPP use the page of the incremented PC, including wrap at 1 KiB;
table operations and immediate logical operands consume two machine
cycles. Tests cover both register banks, page boundaries and carry/PSW
preservation. No 8041A-only instructions were enabled.

Reference: Intel MCS-48 and UPI-41 Assembly Language Manual (1978),
pp. 3-8, 3-10, 3-14–18, 3-40 and Appendix A.
https://mark-ogden.uk/files/intel/publications/9800255C%20MCS-48%20and%20UPI-41%20Assembly%20Language%20Manual-1978.pdf

The polling interpreter now counts completed machine cycles and implements
MOV A,T, MOV T,A, STRT T, STRT CNT, STOP TCNT and JTF. The internal
8-bit timer advances every 32 completed cycles; the event counter samples
T1 falling transitions at instruction boundaries. Overflow latches the
pollable timer flag. EN I/DIS I control host-write interrupts at vector
3; EN TCNTI/DIS TCNTI control overflow interrupts at vector 7. Entry
saves PC and the upper PSW bits, consumes two machine cycles, and
blocks nesting until RETR. Host-write requests take priority; the
pollable timer flag and pending timer interrupt are separate. Host-write
recognition currently uses the shared IBF level at instruction boundaries;
precise request-latch timing on the original silicon remains unverified.
Virtual-time scheduling and serial input remain unimplemented.

Reference: Intel 9800255D (December 1978), pp. 1-9, 3-31–32,
3-41 (RETR), and 4-2 (UPI-41 write interrupts).
https://bitsavers.org/components/intel/8048/9800255D_MCS-48_and_UPI-41_Assembly_Language_Manual_Dec1978.pdf

Remaining implementation dependencies, in order:

1. Verify the exact controller variant, ROM identity and schematic
   pin assignments before wiring P1/P2 or T0/T1.
2. Schedule bounded execution on virtual time, independently of host
   register polling. Refine timer and counter sampling and interrupt
   recognition with that clock.
3. Implement keyboard-side serial direction arbitration, bit order,
   clock edges and reset. Keep the 301 and 302 scan maps distinct.
4. Test an isolated synthetic firmware transaction with virtual clock
   advancement, no guest I/O during reception, and IRQ1 assertion only
   when the ROM produces output. Test reset, consecutive keys and both
   transfer directions before testing a matching physical ROM.

The current interpreter stops on empty IN DBB or full OUT DBB and the
board pump stops while OBF is set. These are polling-subset shortcuts,
not evidence of hardware stalls. Review them against the Intel manual
before enabling independently scheduled execution. Retain the warning
and migration blocker until the corresponding gaps are resolved.

Instruction reference: Intel MCS-48 and UPI-41 Assembly Language Manual,
9800255D, December 1978, chapters 3 and 4 (as cited by the existing
instruction interpreter).

Reference: Olivetti M24/M21 Theory of Operation, November 1984,
pp. 2-44, 2-53 to 2-55.
https://bitsavers.org/pdf/olivetti/m21_m24/Olivetti_M21_M24_Theory_of_Operation_Nov84.pdf
