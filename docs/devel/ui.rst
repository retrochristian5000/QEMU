=================
QEMU UI subsystem
=================

QEMU Clipboard
--------------

.. kernel-doc:: include/ui/clipboard.h

Cocoa menu input regression checks
----------------------------------

On a macOS host, launch a disposable guest with ``-display cocoa``.
Use a guest that accepts keyboard and mouse input; repeat with
``-display cocoa,full-grab=on`` if event-tap permission is available.

* Open and dismiss the View, Machine and Speed menus repeatedly. Use
  Escape, mouse selection and keyboard navigation. The next menu must
  open and respond without restarting the process.
* Select Zoom Interpolation and a Speed setting, then reopen each menu
  and check that its selected state is retained.
* Release the guest mouse grab with Control-Option-G and exercise the
  menus again. Reenter the guest and verify normal keyboard and mouse
  input still works.
* Open and cancel a removable-media file panel, then reopen the Machine
  menu. Do not change or eject any media needed by a running guest.
* If multiple display heads are available, switch focus and use the
  Window and View menus from each head. Repeat after closing a secondary
  display window and reopening it from the Window menu.
* Verify that host commands such as Minimize and Hide still resolve
  through AppKit, and that menu navigation does not type into the guest.

These checks require AppKit and a graphical macOS session; building the
Cocoa source alone does not validate event tracking.

Cocoa POSTcard
--------------

On a PC machine, the Cocoa display automatically opens a small native
POSTcard panel. The panel displays the latest byte written to I/O port
0x80 and the previous byte, even if the guest framebuffer is blank.
It does not require an explicit ``-device isa-postcard``. That device
remains available for trace events, QOM properties and migration state.

Cocoa requests WHP SeaBIOS checkpoints before guest autostart unless
the user explicitly supplies the firmware option. To disable the
firmware-generated checkpoints, use
``-fw_cfg name=opt/org.seabios/whp-postcard,string=0``.
Other firmware and guest software may still write to port 0x80.
The host panel shows raw bytes, not AwardBIOS-specific interpretations.
It can be closed and reopened from View > POSTcard.

The panel refreshes at 10 Hz using an atomic host-only snapshot, not
the guest display listener or BQL. A system reset clears the snapshot.
Fast intermediate writes may not be visible in the panel; use the
optional ISA device and its trace event for the complete sequence.
The host-only snapshot itself is not migrated.

For regression testing on macOS, boot a disposable PC guest and verify
that the panel opens without guest graphics, records firmware codes,
clears on reset, and can be closed and reopened while menus remain
responsive. Repeat with an explicit ISA POSTcard and with firmware
checkpoints disabled. No guest disk writes are required.
