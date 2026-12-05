# i8042 real-mode restart

A machine reset discards unfinished controller commands, pending data and
the previous keyboard translation prefix. Keyboard defaults and LEDs are
restored by the PS/2 device reset. The controller reset does not change
migration format or its established command-byte defaults.

SeaBIOS inhibits both interfaces before draining stale data during POST;
the drain allows for delayed output and has a bounded timeout. CMOS
shutdown 05h drains already available keyboard bytes before the legacy
EOI and far jump, without reinitializing devices or consuming mouse data.
Other shutdown/resume codes and S3 resume are unchanged.

Run the controller regression with a configured x86 build:
`meson test -C BUILD_DIR --print-errorlogs qtest-i386/i8042-reset-test`.
The test exercises QMP reset, i8042 reset pulse, incomplete command
parameters, stale output and keyboard ACK/BAT after restart.

## EMM386 ALTBOOT compatibility

Microsoft KB Q93366 describes the alternate Ctrl+Alt+Del handler:
EMM386 leaves VM86 before forwarding the INT 15h/AH=4Fh keyboard
interception call rather than after the interrupt chain returns.
It is a guest software policy, not a new QEMU reset mechanism.
SeaBIOS invokes the hook before interpreting each scan code, honors
carry clear (discard), and uses the returned scan code. Its normal
reboot chord is recognized in the keyboard path, not the default
INT 15h handler. The firmware fix preserves aggregate Ctrl/Alt
state when either physical modifier is released while its counterpart
is still held.

Host-side firmware regression:
    python3 roms/seabios/scripts/test-altboot-keyboard.py

The additional i8042 qtest covers all 16 F0h-FFh pulse encodings,
the D1h output-port reset, and the rising-edge port 92h reset.
Non-reset pulses retain existing no-op behavior; these tests do not
claim electrical pulse timing or actual EMM386/VM86 execution.

References:
https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/93366
https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/191473

No changes to guest CONFIG.SYS or VM images. Full firmware and qtest
execution remain outstanding.

## PS/2 device reset recovery

A keyboard can be left waiting for a scan-set (F0), LED (ED),
typematic (F3), or make/break (FC) parameter; a mouse can be left
waiting for a resolution (E8) or sample rate (F3) parameter.
A host-side restart need not have completed the old device command.
The FF reset byte is not a valid parameter in these transactions.
Handle it as reset before the parameter dispatch, rather than
swallowing it as data or returning a parameter error. The normal
keyboard FA AA and mouse FA AA 00 replies use the existing reset
handlers, queue clearing and default restoration. Controller
translation is not reset by a keyboard device command.

The new i8042 qtests exercise the four pending keyboard commands,
both pending mouse commands on default and IntelliMouse profiles,
mouse wrap mode reset, and post-reset parameter transactions.
They verify scan set 2, device ID, mouse defaults, ACK/BAT order
and an empty response queue. No migration fields or device timing
are changed. The recovery rule does not implement arbitrary command
preemption or resend history. The default and named mouse profiles
retain their existing behavior for non-reset parameter bytes.

Reference: IBM PS/2 Hardware Interface Technical Reference,
Common Interfaces (84F9735), Keyboards pp. 13-17; PS/2 mouse
command reference at
https://www.scs.stanford.edu/23wi-cs212/pintos/specs/kbd/scancodes-12.html

The firmware already checks keyboard BAT and expects mouse BAT/ID;
no firmware change is required for this controller-side correction.
Full qtest and Windows 98 warm reboot execution remain outstanding.

## Keyboard FEh retransmission

IBM defines FEh as retransmission of the previous output byte, skipping
an intervening FEh error response. The keyboard now records delivered
non-FEh output at dequeue time, not when it is queued; empty reads
do not update history. The retransmission is prepended within existing
command-reply headroom without dropping unread identification or BAT
bytes. FEh overrides an incomplete parameter command. With no valid
history the previous FEh response is retained. Reset clears history;
subsequent ACK/BAT output becomes new history.

The optional ps2kbd/resend migration subsection carries the byte plus
one (zero means unavailable). Older incoming streams without the
subsection have no resend history on a freshly initialized destination.
Migration to an older receiver that does not recognize the subsection
is not guaranteed. The legacy non-extended i8042 controller queues
injected bytes through the PS/2 device queue, so those bytes cannot
be distinguished from genuine device data on that older path.
The extended controller separates injected and device output.

The new /i8042/keyboard-resend qtest covers no-history fallback,
repeated resend, preceding NAK, injected controller data, partly read
ID replies, interrupted scan-set commands, BAT and system reset.
Mouse FEh is deliberately unchanged: its protocol requires replay
of complete packets (including multi-byte status or movement data),
not simply one byte. Electrical parity and wire timing are not modeled.

References:
- IBM PS/2 Hardware Interface Technical Reference, Keyboard,
  https://www.ardent-tool.com/docs/pdf/ps2_50-60_techref_ch6_keyboard.pdf
- https://www.sra.uni-hannover.de/Lehre/WS25/L_BST/doc/ps2mouse.html

Full qtest, migration and Windows 98 execution remain outstanding.

## SeaBIOS PS/2 command and mouse recovery

The firmware now rejects parity/timeout-marked controller replies and
device replies rather than interpreting corrupt bytes as ACK or BAT.
INT 15h/C207h callback removal returns an error if mouse disable fails,
leaving the installed callback and EBDA state intact. At a known
three-byte packet boundary the BIOS discards bytes lacking the standard
bit-3 header marker. This is partial framing recovery, not detection of
every dropped byte. USB legacy mouse emulation also sets that marker.

Run the new mocked source-level regression:
    python3 roms/seabios/scripts/test-ps2-recovery.py

The existing synthetic boot-sector test (test-ps2-mouse.py) remains
available for the complete INT 15h/C2 path. No installed guest image
was modified. Full firmware build, host regression execution and
DOS/Windows warm reboot verification remain outstanding. Mouse FEh
packet retransmission and automatic wire-error retry remain separate work.

## IRQ12 / INT 74h recovery

The firmware INT 74h handler now rejects absent-controller status
(FFh), never consumes keyboard output in an auxiliary interrupt,
and drains parity/timeout-marked auxiliary bytes before EOI without
passing them to the packet decoder. Corrupt or deliberately discarded
auxiliary bytes invalidate any partial three-byte report. The polled
firmware path uses the same packet reset and stops on absent-controller
status. The callback address and packet size are preserved. Existing
slave-then-master PIC EOI order and IRQ2 cascade setup are unchanged.

The expanded firmware scripts/test-ps2-recovery.py exercises actual
INT 74h and polling functions with mocked status, bytes and EOI.
The QEMU /i8042/irq12 qtest checks device-reply IRQ masking/unmasking,
keyboard/AUX arbitration, deassertion on consumption and reset with
pending AUX output. It observes controller interrupt lines at IOAPIC
inputs, not CPU/PIC interrupt delivery. The firmware test observes the
EOI call, not the electrical PIC cascade. Neither test constitutes
DOS driver or Windows 98 warm-reboot validation. No production QEMU
controller or PIC logic is changed by this pin update.
