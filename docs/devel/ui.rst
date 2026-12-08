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
