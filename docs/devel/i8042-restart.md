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
