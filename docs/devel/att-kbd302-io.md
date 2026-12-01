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
An empty, missing or incorrectly sized image is an error, not a silent
fallback. This option does not implement serial timing or bundle a ROM.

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
clock, timer, interrupt or full instruction set is implemented. The
firmware warning remains appropriate. Both keyboard models expose a
read-only `host-input-enabled` property, true only when the host input
handler is registered. The synthetic ROM test checks this is false;
its successful DBB exchange does not establish keyboard input support.
The interpreter supports RL, RLC, RR and RRC, including carry handling,
as prerequisites for assembling serial bytes. The 8041 generates the
keyboard clock; the keyboard changes transmitted data on falling edges
and the 8041 samples it on rising edges (Olivetti manual, pp. 2-54–55).
The pin connection and clock scheduling remain to be implemented. Full board resources and Windows
9x compatibility are unverified. Migration is blocked while experimental
I/O is enabled because its state is not serialized.

Instruction reference: Intel MCS-48 and UPI-41 Assembly Language Manual,
9800255D, December 1978, chapters 3 and 4 (as cited by the existing
instruction interpreter).

Reference: Olivetti M24/M21 Theory of Operation, November 1984,
pp. 2-44, 2-53 to 2-55.
https://bitsavers.org/pdf/olivetti/m21_m24/Olivetti_M21_M24_Theory_of_Operation_Nov84.pdf
