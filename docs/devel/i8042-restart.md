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
