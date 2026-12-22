i440FX PC (``pc``, ``generic-pc``)
=================================

PC machine profiles
~~~~~~~~~~~~~~~~~~~

The fork provides three primary unversioned i440FX/PIIX machine profiles
and a deprecated compatibility name:

* ``pc-i440fx`` (alias ``pc``): the Intel 440FX desktop profile, preferring the
  named motherboard controller implementations where userspace emulation
  is available. Automatic COM ports use the NS16550A profile, and the
  PS/2 mouse uses the IntelliMouse wheel protocol profile. The synthetic
  VMware backdoor and absolute mouse are disabled by default. The
  default PCI video card is ``gd5446-pci`` when Cirrus support is built.
* ``laptop-pc``: portable PC profile sharing the named desktop hardware
  selection, with a two-socket Intel 82092AA PCMCIA bridge when available,
  laptop SMBIOS enclosure identity and optional floppy/HPET defaults.
* ``generic-pc`` (canonical type ``pc-generic``): the compatible controller
  configuration, using the previous default device selections.
* ``pc-hardware``: deprecated name for the same Intel 440FX desktop
  configuration, retained as a non-default machine type for existing launches.

The three primary profiles share the same motherboard initialization, PCI and ISA
topology, firmware defaults, and configurable CPU, memory and expansion
devices. None represents a specific retail motherboard. The generic machine
still requires the i440FX/PIIX host and southbridge topology. The named
UART, mouse and VGA card are representative choices, not components
claimed to be integrated into every PIIX board. The default NIC on
``pc`` is AMD Am79C970A PCnet-PCI II (``am79c970a-pci``) when built,
otherwise the existing E1000 default is retained. The automatic floppy
controller is ``i82078``, using the existing Intel 82078 command engine,
when ISA FDC support is available. The named userspace I/O APIC is
``i82093aa`` (version 11h, 24 inputs), selected by
``chipset-controllers=on``. Kernel I/O APIC acceleration retains its
existing implementation. Generic and versioned machines retain their
previous defaults unless explicitly overridden.

Chipset versus retail board policy
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

The canonical ``pc-i440fx`` profile is a configurable 440FX-family
desktop platform, not a reproduction of Intel's Venus (VS440FX).
Retail board specifications are evidence for component behavior and
possible configurations; they do not establish mandatory population,
wiring or resource assignments for every 440FX motherboard.

Keep chipset register semantics in shared chipset models, and keep
codec, mixer, speaker and amplifier behavior in reusable device
models. The desktop machine may select representative default
peripherals and expose optional audio wiring without requiring
the exact Venus audio subsystem, front-panel jumpers, slot topology
or board-specific ACPI restrictions. Do not assign an amplifier's
power or load ratings to the chipset or another audio device without
evidence. A line-level output and a speaker-power output are distinct.

Use ``pc-vs440fx`` for the experimental retail-board reconstruction.
Its physical connector choices and firmware restrictions remain
board-local. The ``pc-generic`` compatibility profile is also distinct:
it preserves older virtual controller choices rather than defining
the full set of possible 440FX-family hardware.

AMI BIOS fan and thermal interfaces
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

The 1999 AMIBIOS user's guide, section 3.8, describes hardware
monitoring for processor and system temperatures and three separate
fan speed readings (CPU, power supply and system). This establishes
a period-appropriate firmware interface, not a universal register
map or proof of programmable speed on all three headers.

The July 1999 Winbond W83627HF data sheet, section 11, describes
three tachometer inputs, two PWM outputs and LPC and I2C access.
It is a candidate for a separately selectable legacy hardware monitor.
Controller identity, index/data port decoding, register banks,
tachometer divisors, PWM encoding and board wiring must be established
before adding a device. Do not assume the W83627HF is fitted to
every 440FX board or to the VS440FX.

The 2019 DFI CH960 Aptio setup documentation describes independent
CPU and system fan policies. Its automatic mode uses four temperature
thresholds with corresponding speed percentages; its manual mode
uses a fixed percentage. These are board-specific firmware settings,
not an AMI-wide hardware ABI or evidence of 1990s functionality.

Implementation boundaries:

* The hardware monitor owns virtual sensor values, tachometer counts,
  PWM state and documented reset behavior. A firmware setup page
  configures the same device registers a supported guest driver reads.
* Keep board-specific I/O decoding and fan population out of the
  generic i440FX/PIIX chipset. Do not claim that a monitored fan has
  a writable speed control unless the controller and wiring support it.
* Legacy DOS and Windows 9x utilities may use controller-specific
  port I/O or SMBus drivers. ACPI 1.0 fan devices use D0/D3 power
  states; later ACPI fan interfaces can expose ``_FIF``, ``_FPS``,
  ``_FSL`` and ``_FST``. Only advertise methods backed by an actual
  virtual controller and appropriate firmware tables. The fan device
  identifier is ``PNP0C0B``.
* Use virtual time or explicit sensor updates for cooling policy.
  Keep duty, RPM and raw tachometer counts distinct. A stopped or
  absent fan must use the chip's documented reading, not a fabricated
  universal value. Never use guest writes to operate physical host fans.
* Preserve legacy machine defaults and migration compatibility.
  Test register access, independent channels, stopped and absent fans,
  divisor boundaries, reset, save/restore and unsupported accesses.
  Check firmware and guest-driver access against the same device model.

The shared AML builder ``aml_fan_status()`` now generates a serialized,
zero-argument ``_FST`` method. It returns revision zero, the current
control level and RPM as a three-integer package. Each evaluation
constructs a fresh package and evaluates the supplied live operands.
Pass NULL for unsupported RPM reporting; this yields ``0xFFFFFFFF``,
not zero RPM. The caller supplies the current control level (zero
when not operating) and ensures coherent controller readings.

ACPI 6.6 section 11.3.1.4 defines this contract. Section 11.3
requires all four fan objects for advanced OS-directed control;
a status method alone does not establish that capability. No fan
namespace object is added by the builder itself. Attach it only
when the controller, its ACPI access and the associated fan
interfaces are implemented and tested.

This section does not add a fan controller, BIOS menu, ACPI device
or proprietary AMI firmware.

References:

* AMIBIOS user's guide, section 3.8, 1999 setup screen:
  https://manualzz.com/doc/1652197/ami-bios-user%E2%80%99s-guide
* Winbond W83627HF, July 1999, section 11:
  https://dtsheet.com/doc/85990/winbond-w83627hf-aw
* DFI CH960 user's manual, chapter 4, 2019 Aptio setup:
  https://manualzz.com/doc/o/140ejn/dfi-ch960-cm246-qm370-ch960-hm370-manual-ami-bios-setup-utility
* ACPI 6.4, section 11.3, including the legacy fan device:
  https://uefi.org/htmlspecs/ACPI_Spec_6_4_html/11_Thermal_Management/fan-device.html
* ACPI 6.6, sections 11.3 and 11.3.1.4:
  https://uefi.org/specs/ACPI/6.6/11_Thermal_Management.html

Award BIOS fan detection
^^^^^^^^^^^^^^^^^^^^^^^^

Award BIOS setup documentation for the 2A69HM4C BIOS, section 3.10,
distinguishes three fan readings and per-channel POST display
selection. The latter controls reporting, not the physical fan
output. Later Gigabyte Award BIOS boards document fan-failure
warnings and selection of voltage control or PWM according to the
fan wiring. Do not backport those later controls to all legacy boards.

The W83627HF/F preliminary data sheet (July 1999, rev. 0.53),
sections 11.4 and 11.7, supplies the chip-specific arithmetic:
tachometer counts at bank 0 indices 28h through 2Ah represent
1350000 divided by RPM and the programmed divisor (1 through 128).
The separate fan-count limits at indices 3Bh through 3Dh are inverse
speed limits: a count above the limit indicates a low-speed condition.
An all-ones limit disables the comparison. Two PWM registers
(5Ah and 5Bh) reset to FFh (full duty).

The new ``include/hw/sensor/w83627hf-fan.h`` helper implements bounded,
rounded tachometer conversion and count-limit comparison. Following
the Linux driver interpretation, FFh reports zero measurable RPM,
whereas a zero counter is invalid. Slow speeds outside the selected
divisor's range also produce FFh; this is not proof of a physical
stall. The helper does not generate an interrupt, implement PWM,
map I/O registers or change a machine's defaults. A future controller
must handle masks, latches, reset, channel wiring and migration
separately.

References:

* Award setup manual, section 3.10:
  https://www.manualzz.com/doc/48814456/award-motherboard-user-manual
* Gigabyte GA-X58A-OC specifications:
  https://www.gigabyte.com/ca/Motherboard/GA-X58A-OC-rev-10/sp
* Gigabyte GA-A75-D3H user's manual, p. 50:
  https://www.manualowl.com/m/Gigabyte/GA-A75-D3H/Manual/239699?page=50
* Winbond W83627HF/F, rev. 0.53, sections 11.4 and 11.7:
  https://dtsheet.com/doc/85990/winbond-w83627hf-aw
* Linux W83627HF driver, fan count decoding:
  https://code.googlesource.com/linux/torvalds/linux/+/de03b17ec046d81c4713bc54306579b9024fc513/drivers/hwmon/w83627hf.c

PIC electrical boundary
^^^^^^^^^^^^^^^^^^^^^^^

The discrete Intel 8259A data sheet (p. 20) specifies 5 V +/-10%,
VIL <= 0.8 V, VIH >= 2.0 V for commercial temperature, IR input
load current of -300 microamps at 0 V and 10 microamps at VCC,
and input capacitance up to 10 pF. These are electrical limits, not
a constant resistance, and do not establish the input characteristics
of the PIIX3's integrated interrupt controller.

PC/104 v2.5 appendix C cites a conventional ISA IRQ pull-up of 2.2
kilohms. Its optional interrupt-sharing circuit instead requires at
least 15 kilohms of pull-up resistance and one 1 kilohm pull-down.
That option is not standard ISA wiring. Neither value establishes
the actual resistor network of a particular 440FX motherboard.

Intel 82371FB/82371SB section 1.7 requires external pull-ups on
PIRQ[A:D]# and specifies IRQ8# as active-low and edge-sensitive.
The QEMU PIC consumes resolved logical assertions: 1 means asserted,
0 means released, regardless of the external signal's polarity.
It models neither voltage nor RC timing. Board-specific pull-ups,
driver strength, capacitance and line polarity belong at the
interconnect boundary, not in the PIC's interrupt mask or edge latch.
No resistor change or analog delay is implied by the named PIC profile.

For DOS/APM wakeup, a released level-triggered IRQ must not become
pending on unmask, whereas an edge latched while masked remains
pending. The named PIIX3 QTests cover both PIC banks without ACPI.

References:

* Intel 8259A, pp. 2, 20:
  https://www.pcjs.org/documents/datasheets/intel/INTEL_8259A_PIC.pdf
* Intel 82371FB/82371SB, 290550-002, section 1.7:
  https://www.cpu-galaxy.at/CPU/Ram%20Rom%20Eprom/Other_Intel_chips/other_intel-Dateien/SB82371_Datasheet.pdf
* PC/104 Specification v2.5, appendix C:
  https://infosys.beckhoff.com/content/1033/cx1020_cx1030_hw/Resources/pdf/1489551243__en-US.pdf

Legacy printer capture and host printing
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

The opt-in ``isa-printer`` profile uses the existing ISA standard
parallel port (SPP), not the USB identity of a physical printer.
It requires a byte-stream chardev and rejects hardware parallel-port
backends. It does not interpret page description languages, implement
IEEE 1284 device identification or provide a bidirectional scanner.

For a Windows 9x or DOS application with a PostScript printer driver,
select LPT1 and capture a complete job to a new host file::

    -parallel none -chardev file,id=print0,path=job.ps \
    -device isa-printer,index=0,chardev=print0

The default is port 378h, IRQ7. Close the guest job and stop QEMU
before processing the capture; the byte stream does not delimit jobs.
Use a unique capture file for each session. For a host printer
configured on macOS (or another CUPS host), convert the completed
PostScript file to PDF using an up-to-date Ghostscript installation::

    gs -dSAFER -dBATCH -dNOPAUSE -sDEVICE=pdfwrite \
       -sOutputFile=job.pdf -f job.ps

Preview the PDF before explicitly submitting it to the selected
host print queue::

    lpstat -p
    lp -d QUEUE_NAME job.pdf

The HP OfficeJet Pro 8120 series advertises HP PCL3 GUI, USB 2.0,
Ethernet, Wi-Fi and AirPrint. Configure its host queue using the
supported host driver or AirPrint; do not assume native PCL5 or
PostScript support. A PCL5/PCL XL guest driver requires a separate
compatible interpreter such as GhostPCL, not the PostScript command
above. Do not send unconverted legacy printer bytes to the HP.

This is a capture-first bridge, not physical USB passthrough or an
exact HP firmware emulation. No printing is automatically performed,
and guest status does not report actual ink, paper or host spooler
state. Existing SPP handshake and chardev limitations remain,
including synchronous writes. A file backend avoids waiting on a
network printer in the guest's I/O path. Do not migrate a live
capture without separately coordinating the host output file.

References:

* HP OfficeJet Pro 8120 series specifications:
  https://support.hp.com/us-en/product/product-specs/hp-officejet-pro-8120-all-in-one-printer-series/2101387997
* Ghostscript usage:
  https://ghostscript.readthedocs.io/en/latest/Use.html
* CUPS printing:
  https://www.cups.org/doc/options.html

LPT to a host USB printer
^^^^^^^^^^^^^^^^^^^^^^^^^

Use the same ``isa-printer`` capture device for a physical USB
printer such as the Brother MFC-290C. The guest sees LPT1; the
host owns the USB device and its supported print driver. Do not
attach that same USB device to the guest using ``usb-host``.

After stopping QEMU and closing the capture, inspect the queue::

    lpstat -v
    python3 scripts/lpt-usb.py job.ps --queue QUEUE_NAME --language postscript

The helper requires an explicitly selected local CUPS queue whose
device URI begins with ``usb://``. This is intentionally conservative:
other USB-related backend schemes and remote queues are not accepted.
It checks the capture header, but does not validate the whole job
during inspection. To convert and submit a physical print job::

    python3 scripts/lpt-usb.py job.ps --queue QUEUE_NAME \
        --language postscript --submit

Use a trusted completed capture, an up-to-date Ghostscript and a
working host queue that accepts PDF. Alternatively, preview a PDF
converted separately and use ``--language pdf``. The helper does not
use raw printing, autodetect printer languages, automatically retry,
or transmit fax commands. A successful submission means CUPS accepted
the job, not that the printer finished printing. The MFC-290C's
current macOS driver availability must be verified independently.
No guest USB driver is required for this LPT bridge.

Run the mocked host helper tests without physical printing::

    python3 scripts/test-lpt-usb.py

References: https://www.cups.org/doc/man-lpstat.html and
https://www.cups.org/doc/admin.html .

Machine alias policy
^^^^^^^^^^^^^^^^^^^^

Like the ``sb16`` device alias, ``pc`` is a short name for one
canonical hardware profile, not a separately instantiated generic
machine. QMP ``query-machines`` reports its alias and default status.
Currently ``-M pc`` and ``-M pc-i440fx`` select the same machine class.
The previous ``-M pc-hardware`` spelling remains accepted by a deprecated
compatibility class sharing the same initialization and defaults. It is
not a second alias. Migration and saved-state interchange between
machine type names have not been validated.
Use the canonical name in persistent VM configurations and chipset-
specific tests so they do not follow future alias changes.

The intended next default is a validated Intel 440BX/PIIX4E profile.
Do not redirect the alias until its firmware, chipset identity and
boot/reset paths are validated. The existing experimental
``pc-i440bx`` remains opt-in, and ``pc-i440fx`` remains available.
When moving the alias, move the default-machine flag together with
it and update the alias regression. Keep user device overrides
independent of this selection.

Optional devices can be configured independently. Use
``-machine pc,help`` (or ``-M pc,help``) to list supported properties.

The existing boolean properties retain their QOM/QMP types and accept
``on`` or ``off`` as before. The corresponding policy properties add
``auto`` without breaking callers that read boolean values:

* ``chipset-controllers-mode=on|off|auto``: select named controllers,
  generic controllers, or the profile preference with accelerator fallback.
* ``fdc-mode=on|off|auto``: permit automatic floppy controller creation,
  disable it, or follow the profile and explicitly supplied legacy drives.
* ``pcmcia-mode=on|off|auto``: require the bridge, omit it, or follow the
  profile, build support and ``-nodefaults``.
* ``hpet-mode=on|off|auto``: enable, disable, or follow the profile and
  build support.
* ``pit-strict-programming=on|off|auto``: override the userspace PIT
  programming behavior, or leave its device properties unchanged.
  Explicit on/off overrides the corresponding ``-global`` device setting;
  on requires an enabled userspace PIT.

Do not specify both the legacy boolean and its policy property in the
same machine configuration; use one spelling per feature. Auto does
not mean every feature is enabled. Host battery telemetry stays
explicitly opt-in and is not controlled by an automatic policy.

For example::

    -machine pc,chipset-controllers-mode=auto,hpet-mode=off,pit-strict-programming=on
    -machine pc,fdc-mode=off,pcmcia-mode=on

The legacy spellings remain valid::

    -machine pc,fdc=off -nic none
    -machine pc,fdc=on -nic user,model=am79c970a-pci
    -machine pc,fdc=off -device isa-fdc

The ``fdc`` switch controls automatic controller creation, not explicit
``-device`` selection. Legacy ``-fda`` or ``-drive if=floppy`` requires
the automatic controller; use ``if=none`` with an explicitly attached
floppy device otherwise. ``-nic none`` suppresses default networking.
Other existing machine options (such as ``usb=off``, ``i8042=off``,
``hpet=off``) remain available. I/O APIC removal is not supported:
firmware interrupt tables and routing require separate validation.

The 82078 profile does not implement all electrical or tape-drive
features of Intel's January 1994 82078 data sheet. The 82093AA profile
uses the shared I/O APIC engine and selects the register version from
Intel's May 1996 data sheet (290566-001, section 3.2.2); it does not
claim full X-bus electrical emulation.

The CL-GD5446 uses the historical chipset compatibility implementation,
with the bundled Cirrus VGA BIOS and 4 MiB default VRAM. Neither revision
A nor revision B is implied. If the target build omits Cirrus support,
``pc`` retains its standard VGA default when available. The generic and
versioned machines retain standard VGA. Explicit display choices override
the automatic card::

    -machine pc -vga std
    -machine pc -vga cirrus
    -machine generic-pc -vga gd5446-pci
    -machine pc -vga none -device gd5446b-pci

Use a cold boot and allow the guest to redetect its graphics adapter
when changing the primary VGA device. Existing snapshots require their
original machine and graphics configuration.

The IntelliMouse profile preserves standard PS/2 operation and wheel
negotiation, but does not negotiate the five-button Explorer protocol.
To override the mouse or re-enable VMware integration, use e.g.::

    -machine pc -global i8042.mouse-model=generic
    -machine pc -global i8042.mouse-model=microsoft-ps2
    -machine pc,vmport=on

Use ``vmport=on`` only when the configured build supports VMware integration.

The numbered ``pc-i440fx-*`` machine types (4.1 through 11.1) are
no longer registered in this fork. They were QEMU compatibility snapshots,
not separate physical chipset models. For new guests use ``pc`` or
``generic-pc`` (canonical type ``pc-generic``), depending on the hardware
defaults required. ``pc-generic`` retains the former 11.1 generic defaults;
this does not guarantee saved-state or migration compatibility.
Existing saved states and migration configurations using a removed name
require a QEMU build that still provides that exact machine type. Do not
silently substitute a different machine during restoration. Treat the three
unversioned profiles as evolving configurations, not cross-version migration
ABIs. The distinct 440BX and Xen profiles are unchanged.

Q35 PC profile (``pc-q35``, ``q35``)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The numbered ``pc-q35-*`` machine types (4.1 through 11.1) are no longer
registered in this fork. Use ``pc-q35`` (alias ``q35``) for new Q35/ICH9
systems. It retains the former 11.1 defaults, including the PCI Express
root bus, ICH9 SATA, standard VGA and e1000e NIC. This is an evolving
machine profile, not a cross-version migration ABI. Saved states and
migration configurations that name a removed type require a build that
still registers that exact type; do not silently substitute ``q35``.
The i440FX, 440BX and Xen profiles remain distinct.

Laptop PC profile (``laptop-pc``)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The portable profile reports SMBIOS Type 3 chassis type 09h (Laptop,
DSP0134 section 7.4.1). The existing desktop and compatibility SMBIOS
defaults are unchanged. It uses the same named PC chipset, COM, VGA and
NIC choices as ``pc``; the CL-GD5446 is a display substitute, not an
LCD panel or a mobile graphics chipset.

With default devices enabled and the Intel 82092AA built, the machine
creates its two empty 16-bit PC Card sockets. It does not automatically
insert a modem or network card. Use ``pcmcia=off`` to suppress the bridge,
or ``pcmcia=on`` to require it, including with ``-nodefaults``. A build
without the bridge omits it by default and rejects explicit activation.
The desktop profile also accepts explicit ``pcmcia=on``. To install a
different socket configuration, disable automatic creation first::

    -machine laptop-pc,pcmcia=off -device i82092aa,id=pcic,sockets=1

The floppy controller and HPET are off by default on the laptop.
Explicit ``fdc=on`` restores the Intel 82078 controller; automatic
mode also enables it when a legacy floppy drive is explicitly supplied.
``hpet=on`` restores the timer if built. The host battery remains opt-in and is never a prerequisite for running the
laptop profile on a desktop host::

    -machine laptop-pc,fdc=on -fda disk.img
    -machine laptop-pc,host-battery=on

There is no emulated embedded controller, LCD panel, lid switch, charging
hardware or ACPI control-method battery added by this profile. The host
battery bridge is still a static APM POST snapshot, not live passthrough.

Peripherals
~~~~~~~~~~~

.. include:: ../target-i386-desc.rst.inc

Monorail PC 133 compatibility profile (``monorail-pc133``)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

WHP includes a **distinct, non-default** Monorail PC 133 machine type
as an initial late-1990s hardware reference. The contemporary
`June 1997 Windows Magazine review
<https://www.kaisernet.org/library/1997/0601/winla133.htm>`_
describes the integrated Monorail PC 133 with a MiTAC-designed board,
AMD processor, 16 MiB EDO RAM (expandable to 80 MiB), a 10.4-inch
640x480 LCD, Chips & Technologies 65548 video, Crystal 16-bit/FM audio,
a Rockwell modem and a half-length ISA slot.

The profile is an **approximation**, not yet a component-accurate
reconstruction. It uses QEMU's i440FX/PIIX PC device model and a
Pentium-class emulated CPU, defaults to one CPU and 16 MiB RAM, and
accepts 16--80 MiB. Standard VGA is a temporary video substitute.
The legacy NE2000 ISA model is available as an optional expansion NIC,
**not** a claim that Monorail installed one by default. Crystal audio,
the C&T 65548 LCD controller, Rockwell modem, exact MiTAC chipset and
the original BIOS ROM are **not** emulated by this machine. Firmware
comes from QEMU's normal SeaBIOS path; optional WHP extended POST tests
can be requested separately.

To list the machine and start it with no additional NIC::

    qemu-system-i386 -machine help
    qemu-system-i386 -machine monorail-pc133 -m 16M -cpu pentium \
      -nic none

The **Monorail Series 8005** mini-tower recalled from our earlier
hardware research is a *separate 1998 target*. Its precise motherboard,
BIOS, CPU and onboard hardware configuration still require verification;
do not silently reuse the PC 133's MiTAC board or integrated LCD for it.


Host laptop battery snapshot for legacy SeaBIOS APM
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

On supported laptop hosts, the WHP QEMU fork can opt in to reading the
**host's internal battery** at VM startup and forward an eight-byte APM 1.2
snapshot to the matching WHP SeaBIOS firmware::

    qemu-system-i386 -machine pc,host-battery=on

This option is disabled by default. On macOS, QEMU uses IOKit's power-source
API and ignores external UPSs. On Linux, it reads the host's
``/sys/class/power_supply`` interface. It reports the observed AC line,
charge percentage, charging status, and remaining discharge time (when
available), without giving the guest access to host battery control.

The interface requires exactly one readable internal host battery. If none
is found, multiple internal batteries are present, or the host platform does
not support the reader, ``host-battery=on`` fails explicitly instead of
fabricating an emulated battery. Without the option, no host power source
is exported. This is intentionally independent of the Dell-style POST UI
and works with the existing SeaBIOS APM 1.2 overlay protocol.

**Runtime limitation:** the current SeaBIOS firmware caches this record
once during POST. The guest does not receive ongoing updates, lid events,
hot-swap notifications, or charge changes after boot. Host state is sampled
when QEMU creates the firmware configuration, not continuously. The
``opt/org.seabios/whp-laptop-apm`` fw_cfg entry holds the protocol version
and battery fields documented in ``roms/seabios/docs/Runtime_config.md``.
Use a separate future runtime/ACPI device protocol for live monitoring;
do not confuse this static bridge with battery hardware passthrough or
host sleep/suspend passthrough.

For deterministic test scenarios, leave ``host-battery`` off and provide
a deliberately constructed firmware record using ``-fw_cfg``. Do not specify
the record manually at the same time as ``host-battery=on`` because both
paths would attempt to publish the same fw_cfg filename.


ISA COM port UART profiles
~~~~~~~~~~~~~~~~~~~~~~~~~~

The ``isa-serial`` device remains a generic 16550A-compatible UART.
Automatic COM ports on ``pc`` use ``ns16550a``; ``generic-pc`` and the
versioned machines keep ``isa-serial``. Serial backends, COM indexing,
IRQ defaults and explicit device selection remain unchanged. An ISA UART
with neither an explicit index nor I/O address selects the first unused
conventional COM index whose eight-port range is free and whose default
IRQ is connected (unless an IRQ is explicitly specified). Explicit
indices retain their conventional address unless overridden; an explicit
address that overlaps another device remains an error. Allocation checks
current decoding, not future device reservations; use explicit resources
for reproducible guest configurations.
The explicit ``ins8250a``, ``ns16450`` and ``ns16550a`` ISA devices
select National Semiconductor-compatible register interfaces. The
INS8250A and NS16450 have a scratch register but do not implement
FIFO control; writes to offset 2 are ignored and IIR bits 6-7 remain
clear. Their ACPI hardware ID is PNP0500 (standard COM port).
The NS16550A and generic device retain 16-byte FIFOs and PNP0501.
Reset returns the common UART engine to character mode.

National Semiconductor application note AN-493, April 1989, sections
1, 3 and 5 describes the differences. The INS8250A and NS16450
currently share register behavior; their electrical bus timing
differences are not emulated. The original INS8250 without a scratch
register, defective NS16550 FIFO behavior, and 64-byte FIFO variants
are not modeled by these profiles.

Each device accepts the existing ``index``, ``iobase``, ``irq``,
``chardev`` and ``baudbase`` properties. Index 0 through 3 selects
COM1 through COM4, respectively. The default bases are 0x3f8, 0x2f8,
0x3e8 and 0x2e8 with IRQs 4, 3, 4 and 3. The existing resource
validation applies to the derived types.

For example, replace automatic serial port creation with::

    -serial none -chardev msmouse,id=mouse0 -device ns16550a,index=0,chardev=mouse0

The serial mouse is a character backend, not a second UART.
Use a separate backend for each port and avoid conflicting IRQ
assignments. The optional ``acpi-legacy-irq=on`` property advertises an
edge-triggered, active-high, exclusive IRQ in ACPI (IRQNoFlags), matching
traditional PC PIC routing. The default retains the existing shared,
level-triggered, active-low descriptor for newer Windows guests. Use a
unique IRQ for each legacy-mode UART; this property only changes ACPI
reporting, not interrupt wiring or PIC programming. Use matching UART
profiles and resource properties for migration;
do not switch profiles when restoring saved state.

ISA modem compatibility profiles
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The existing Hayes-compatible modem engine also supports integrated
ISA device profiles with an owned 16550A-compatible UART:

* ``hayes-accura-2400``
* ``rockwell-voice-14400``
* ``att-paradyne-dataport-3711``
* ``att-paradyne-3740`` (external modem with an owned ISA UART;
  the previous device spelling ``att-paradyne-dataport-3740`` is a compatibility alias)

For example, to install a modem on COM2 and leave COM1 available::

    -serial none -device hayes-accura-2400,index=1

The device owns its character backend; do not provide a separate
``chardev`` or a second UART at the same I/O range. The normal COM
index, base and IRQ validation applies. The guest sees a serial
controller (PNP0501), and modem identification is provided by the
existing AT-command engine. No original modem ROM, exact internal
card design, ISA PnP identifier, analog telephone DSP, fax signal
processing or real telephone connection is claimed.

The historical external 3740 connects to the computer's UART through
CN3 (RS-232/422); it does not decode ISA I/O addresses itself.
CN2 is the telephone line input and CN1 is the telephone line output.
See the archived hardware reference:
https://arvutimuuseum.ee/th99/t/A-B/51464.htm

Prefer an explicitly attached modem for a Windows 9x COM2 detection
test with the external DataPort Express 3740::

    -serial none \
    -chardev modem,id=dp,model=att-paradyne-3740 \
    -device ns16550a,index=1,chardev=dp,acpi-legacy-irq=on

The integrated convenience form remains available::

    -serial none -device att-paradyne-3740,index=1,acpi-legacy-irq=on

To move the external modem to another COM port, change the UART's
``index`` (and any explicit I/O base or IRQ overrides), not the modem
model. The optional modem chardev ``host`` and ``port`` identify a remote
TCP byte-stream endpoint for outgoing dialing, not a COM address or
telephone number. They do not implement an electrical telephone jack.
The port regression tests use the same configured endpoint across
COM1 through COM4 without dialing.

Do not assign another device to IRQ 3 for this test. The legacy IRQ
option does not supply a modem serial Plug and Play identification packet.
The AT identification remains synthetic; an authentic modem INF match
requires separate verification. The UART reset drops DTR and RTS on
both the owned and externally attached modem paths.

These device profiles represent an unplugged telephone line: dialing
normally returns NO DIALTONE and answering returns NO CARRIER. The
3740 distinguishes blind dialing (X0, X1, X3), which returns
NO CARRIER instead. These are immediate simulated results, not
measurements of physical dial tones. Other models retain the existing
``-chardev modem`` simulated connection behavior; the 3740 requires
an explicit TCP endpoint for that byte-stream substitute. Hardware reset clears
pending modem bytes and resets the AT settings. Live migration,
saved-state loading and hotplug are not supported for the new device
profiles because modem state is not serialized.

DataPort Express 3740 line behavior
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The 3740 compatibility profile supports the documented CTS selection:
``AT\\D0`` forces CTS high; ``AT\\D1`` (default) follows DTR.
DCD is independent of CTS and follows connection state with ``AT&C1``.
An explicit ``AT&C0`` can force DCD high without establishing a
connection. DTR drop with &D2 also cancels pending outgoing TCP
connections. The integrated UART reset drops DTR and RTS and clears
the previous AT command. Without a configured remote transport, the
3740 never synthesizes a successful dial or answer. TCP transport
remains a byte-stream substitute; TCP connection is not V.34 training.
Incoming calls, physical dial tone/busy detection, S6/S7 timing,
ring cadence, V.34 modulation, error correction and fax DSP remain
unimplemented. The model uses the conventional Hayes X0-X4 subset,
as described in the related AT&T DataPort PCX manual (October 1995).
The 3740 CTS settings are documented in the archived DataPort Express
3740 configuration reference.

Future telephone media integration should separate call control,
PCM media and modulation. A SIP/RTP service (for example a separate
process using liblinphone) can handle signaling and G.711 audio, but
does not supply the modem DSP. A separately verified modem engine
must generate and detect waveform and training signals before
asserting carrier. A local-only virtual telephone exchange should be
tested first. Any real network or PSTN route must be explicitly
configured by the host operator, with destination restrictions;
guest dial strings must not create arbitrary host connections.
The optional standalone Liblinphone SDK helper is described in
``tools/sip/README.rst``. It does not yet implement a telephone service
or connect to the modem. No SIP registration, audio transport or
telephone calls are enabled by the modem implementation.

Experimental Intel 440BX PC
~~~~~~~~~~~~~~~~~~~~~~~~~~~

PCI and AGP are distinct physical interfaces. The common PCI bus layer
provides a read-only QOM property ``agp-port`` for host-selected AGP-facing
segments. This preserves existing PCI configuration-space access, bus
names and device attachment behavior; it does not advertise AGP
capabilities or implement graphics address remapping. The 440FX and
current AGP-disabled 440BX root buses report false.

A future AGP-enabled 440BX must expose the 8086:7190 host function and
the 8086:7191 bridge at PCI bus 0 device 1, with a separate graphics
segment, aperture and GART. The existing PIIX placement and associated
interrupt/firmware tables must be considered before adding that bridge.
Do not advertise an AGP device merely by attaching it to the conventional
PCI root. See Intel 82443BX datasheet, sections 3.2, 3.4 and 4.1.

The fork includes an opt-in ``pc-i440bx`` machine with the 82443BX
host bridge in its AGP-disabled strap configuration (8086:7192) and
the existing PIIX4 southbridge. The legacy PC configuration mechanism
and PAM/compatible SMRAM memory mappings are shared with i440FX.
The host-facing QOM type is ``i440BX-pcihost`` and its PCI-facing
function is ``i440BX``. The existing ``i440FX-pcihost`` remains the
440FX machine's controller. The legacy QOM path ``/machine/i440fx``
and root bus ``pci.0`` are intentionally retained on both machines;
ACPI discovers the shared host base type. Neither host is a standalone
expansion card: select the appropriate machine rather than adding a
second host via ``-device``.

This is an initial functional subset, not an electrically complete
440BX motherboard. RAM is fixed at machine creation (8 MiB through
1 GiB in 8 MiB increments); the DRB registers report synthetic
configured row boundaries and do not change physical RAM decoding.
DRAM timing, extended SMRAM, AGP/GART, chipset error signaling,
power management straps beyond AGP disable, and physical SPD topology
are not implemented. The existing PAM helper also has limitations
for write-only shadow RAM. Do not use this experimental machine
for production migration or assume compatibility with physical BIOS ROMs.

Build the matching X86-Firmware/SeaBIOS source with the 440BX host
ID support (commit 5379a7d5f98524104e35216e84c1d57619f88c43)
and specify that BIOS explicitly, for example::

    qemu-system-i386 -machine pc-i440bx -m 128M \
        -bios /path/to/seabios/out/bios.bin

The default firmware name is ``bios-440bx.bin``. The managed SeaBIOS
build (BUILD_SEABIOS=1) publishes this name from the same generated
256 KiB ROM as ``bios-256k.bin``, without a second firmware compilation.
The pinned source supports the BX host ID. In prebuilt-only builds,
no BX-compatible ROM is supplied; specify a compatible image explicitly
with ``-bios``. Existing PC machine defaults remain unchanged.

Hardware reference: Intel 82443BX Host Bridge/Controller datasheet,
order 290633-001, April 1998, chapter 3.

SeaBIOS assembly and linking
----------------------------

The WHP menuconfig Firmware menu exposes ``BIOS_IRQ_ASM`` (``gas`` or
``nasm``) and ``SEABIOS_LINKER`` (``toolchain``, ``lld`` or ``gnu``).
The defaults preserve existing builds. NASM selects the migrated
handwritten BIOS routines; other assembly and C compilation retain
their existing toolchain. GNU ld and LLD must support ELF i386, not
the native host object format. Explicit choices fail if unavailable.
An external linker executable may be specified with
``SEABIOS_LINKER_PATH`` and NASM with ``NASM``. For example::

    make -C roms bios BIOS_IRQ_ASM=nasm SEABIOS_LINKER=lld

Legacy Windows timing diagnostics
---------------------------------

Windows 95 and Windows 98 can report a protection error while initializing
NDIS when their timing calibration encounters an effective CPU speed above
its supported range (Microsoft Knowledge Base Q312108). This is not by
itself evidence of a defective emulated network adapter.

Windows 95 and Windows 98 use one processor even when additional processors
are installed (Microsoft Knowledge Base Q193645). Start by replacing the
existing SMP option with a single CPU, without changing the accelerator,
CPU model, or clock options::

    -smp cpus=1,sockets=1,cores=1,threads=1,maxcpus=1

Compare repeated cold boots with the original SMP configuration. This avoids
confounding CPU topology with virtual timing changes. More vCPUs do not
increase the speed of the single-processor Windows 9x kernel.

If the error persists, compare the same guest and device configuration
using a single vCPU and fixed instruction-count virtual time::

    -accel tcg,thread=single -smp 1 -icount shift=3,align=off,sleep=on

Replace existing accelerator, SMP and icount options rather than appending
conflicting values. This diagnostic advances virtual time by eight nanoseconds
per guest instruction; it does not model a physical CPU's clock frequency or
instruction latencies. Keep the NIC, IRQ, firmware, and disk configuration
unchanged between runs. Do not use a network adapter change as a substitute
for verifying guest timer and interrupt behavior.

Compare repeated cold boots, virtual PIT progress and the first x86 divide
exception during startup if the error persists. Fixed icount is a diagnostic
and optional compatibility configuration, not a change to TCG defaults or a
verified fix for every NDIS initialization failure.

Pentium MMX topology and TSC
~~~~~~~~~~~~~~~~~~~~~~~~~~~

The ``pentium_mmx`` CPU model identifies family 5, model 4
(Pentium with MMX technology). The unversioned ``pentium`` instead
selects the non-MMX P54C (family 5, model 2). Use one core and one thread per socket
to avoid synthesizing a multicore or SMT Pentium package. For a Windows
9x cold-boot timing comparison, replace the CPU and SMP options with::

    -cpu pentium_mmx,tsc-frequency=200000000
    -smp cpus=1,sockets=1,cores=1,threads=1,maxcpus=1

With system TCG, a positive configured TSC frequency now scales the VM's
virtual nanosecond clock. This changes the counter rate, not the number
of executed instructions per second, and does not guarantee that a
guest busy-loop calibration will succeed. Without an explicit frequency
the historical TCG tick source is unchanged. Do not mix saved states from
before and after this change when a nonzero frequency was configured;
use a cold boot. Hardware accelerator behavior is unchanged.

For a topology-only four-vCPU comparison, use four sockets with one core
and thread each. This is a synthetic SMP diagnostic, not a claim that
a particular Pentium MMX motherboard supported four sockets::

    -smp cpus=4,sockets=4,cores=1,threads=1,maxcpus=4

Cirrus Logic chipset profiles
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The ``cirrus-vga-generic`` device keeps the default PCI implementation
for existing command lines. The explicit ``cirrus-vga-generic-pci`` type
shares that implementation, and ``cirrus-vga-generic-isa`` selects ISA.
Their guest-visible identities remain CL-GD5446 and CL-GD5428,
respectively. The ``-device help`` descriptions identify the manufacturer,
chipset and bus. Adjustable properties and implementation limitations
are documented separately rather than encoded in device labels.
The ``-vga cirrus`` selector remains generic; ``-vga gd5446-pci``
selects the named PCI compatibility profile and is the default on
``pc`` when available. The chipset-specific device names are:

* ``gd5422``: CL-GD5422 ISA.
* ``gd5426``: CL-GD5426 ISA.
* ``gd5428``: CL-GD5428 ISA, sharing the generic ISA implementation.
* ``gd5430-pci`` and ``gd5430-vlb``: explicit bus variants.
* ``gd5446-pci``: historical CL-GD5446 PCI compatibility profile.
* ``gd5446a-pci``: CL-GD5446 Revision A, 16 MiB PCI aperture,
  with optional VGA relocation and GPIO disabled (CF3=1).
* ``gd5446b-pci``: CL-GD5446 Revision B, 32 MiB PCI aperture and
  4 KiB VGA/BitBLT register BAR, with optional GPIO disabled.

Both revisions share the DAC, display core and SeaVGABIOS. Their alternate
host BitBLT source paths differ: Revision A uses BC000h-BFFFFh for color
expansion; Revision B uses the second 16 MiB PCI aperture. The aperture
sizes describe PCI address space, not installed VRAM. See the November
1996 CL-GD5446 Technical Reference Manual, sections 5.10, 7.4-7.8
and Appendix A2. Revision B maps three 4 MiB framebuffer views
at BAR0 offsets 0, 4 and 8 MiB (native, word-swapped and DWORD-swapped)
and three corresponding host BitBLT source views at 16, 20 and 24 MiB.
All framebuffer views refer to the same 4 MiB physical memory; they do
not increase installed VRAM. The swapped host-source views accept aligned
DWORD writes and honor the source-select and pause controls. The 12 MiB
YUV planar-assist view remains unimplemented; 28-32 MiB is unused.
Revision A and the historical compatibility profile retain their previous
aperture behavior. Other strap configurations and silicon-specific PCI
revision ID values are not yet modeled. Revision B defaults to QEMU's
virtual subsystem ID with the high byte zero for disabled GPIO. This can
produce Windows 98's SUBSYS_00001AF4; it is not a physical Cirrus board ID.
TRM 7.8 specifies ROM offsets 7FFCh, 7FFDh and 7FFEh as the low vendor,
high vendor and low subsystem bytes, respectively. The revision ID at
PCI08 is assigned by Cirrus; TRM 7.3 does not establish a numeric value
for Revision B.

An optional ``gd5446b-pci,board-subsystem-id=VALUE`` supplies the three
verified ROM bytes as a 24-bit integer (vendor in bits 15:0, subsystem
low byte in bits 23:16). The high subsystem byte remains zero at reset;
values above 00FFFFFFh are rejected except FFFFFFFFh, which selects the
legacy default. For a verified raw 32 KiB board ROM, inspect the bytes
with ``od -An -tx1 -j 32764 -N 3 board.rom`` and assemble the value in
little-endian order. This property does not change or automatically
read the ROM file. Do not infer an OEM subsystem ID from PCI vendor/device
alone. SR17[3] enables PCI2C subsystem ID writes for motherboard firmware;
clearing it locks the register again. Reset restores the configured
board ID. Use the same property on migration source and destination.
Changing the ID on an installed Windows guest can trigger redetection;
test using an authorized disposable guest copy.

The PC97 regression exercises both the default and an explicit test-only
board ID, including protected writes, unlocked writes and reset.
A changed subsystem ID may influence INF matching, but is not an
established cause of AOL's color corruption.

 BAR0 is non-prefetchable as specified
in TRM 7.4, BAR1 provides relocated VGA and BitBLT registers, and the
interrupt pin is zero because no interrupt is implemented.

Revision B BAR1 decoding follows TRM sections 7.6, 9.2.1.3 and
9.2.3 (Table 9-3). The VGA register block occupies offsets 00h-1Fh,
with DAC at 06h-09h. The BitBLT block occupies 100h-1FFh.
The other bytes of the 4 KiB BAR return FFh and ignore writes
as a deterministic reserved-space policy, not a measured hardware
value. VGA accepts byte/word transactions; BitBLT accepts byte,
word and dword transactions. Index/data words are dispatched
low byte first. Both legacy and relocated DAC ports use the same
palette index, RGB component phase and HDR unlock state; the
attribute controller shares its index/data toggle as well.
Invalid-width or cross-block transactions presented to the BAR
are rejected through MemoryRegionOps validation. The compatibility
profile retains its previous MMIO policy. The new port-wiring
QTest exercises mixed legacy/MMIO palette access, FFh index wrap,
attribute status reset, reserved space, BitBLT dword writes and
MMIO with PCI I/O decode disabled. It does not establish the
cause of the AOL corruption.

Reference: https://vgamuseum.info/images/doc/cirrus/cl-gd5446technical.pdf
(printed pp. 9-4--9-7).

For PCI-controlled legacy VGA resource decoding, select
``gd5446b-pci,pci-legacy-decode=on``. The historical decode default is
unchanged pending firmware boot validation. These changes address parts
of PC 97 Hardware Design Guide chapter 15 (requirements 43-46); they do
not constitute PC97 certification. Automatic loading of subsystem IDs
from a physical board ROM, DAC shadowing and display power management
are not implemented by this profile.

Revision B provides a DDC2B monitor through SR8[6,1:0], with pin
readback on SR8[7,2] as described in TRM section 8.3 and Appendix B8.
The virtual analog VGA monitor at I2C address 0x50 uses the shared
QEMU EDID generator (800x600 preferred at 60 Hz, maximum advertised
resolution 1280x1024). Its single 128-byte EDID block is read by the
Cirrus SeaVGABIOS at initialization; VBE 4F15h reports DDC2B and
returns that validated block. EEPROM mode remains disconnected.
No host monitor data is read. DDC1, E-DDC extension blocks, physical
bus timing and hotplug refresh of the firmware's cached EDID are
not implemented. Earlier Cirrus profiles keep their prior SR8
behavior. The new monitor and bitbang migration state require
cross-version migration testing before compatibility can be claimed.

Revision B honors GR31[5] to suspend an in-progress system-to-screen
BitBLT. While suspended, primary framebuffer writes bypass the host
source FIFO and the status register reports the operation as suspended
rather than busy. Clearing the pause bit resumes the existing transfer
without discarding buffered source bytes. The alternate PCI source
aperture does not consume source data while suspended. Revision B keeps
host source writes together through each DWORD bus transaction: byte-packed
color expansion carries remaining bytes into subsequent rows, but discards
unused bytes after the last row rather than writing them to the framebuffer.
Native, banked and swapped source paths use the same bounded byte feeder.
Incomplete destination pixels in host color expansion are rejected until
partial-pixel rendering is supported. The 8 KiB source line buffer is
unchanged. See TRM 5.10, 9.4.5 and
9.4.4.3. This supports concurrent framebuffer and accelerator access
used by Windows display drivers. Buffered BitBLT commands, the GR2F
source DWORD offset and hardware page-switch synchronization remain
incomplete; DirectDraw support depends on the guest driver and is not
implied by the device name.

The Revision B video window accepts CR31-CR3F, CR58-CR5A and CR5D-CR5E
with documented register masks. Rectangular playback supports RGB555,
RGB565, packed UYVY (including the alternate planar-assist byte
layout), and AccuPak YUV 4:1:1, with 8- or 15/16-bpp primary graphics. Window positions and
widths use the primary graphics pixel size; source addresses and pitch
are independent. Manual buffer selection uses CR5E[5:4]. Unscaled
horizontal playback and vertical line replication are implemented.
The host compositor clips the window to the display and checks each
source row against physical VRAM before reading it.

AccuPak playback is selected by CR3E[3:1] = 1. Each little-endian
32-bit packet represents four pixels (four five-bit Y samples and
shared six-bit U and V samples). The decoder zero-extends sample
precision by left shifting, reconstructs chroma with linear quarter
steps, and uses the existing limited-range YUV-to-RGB conversion.
The final partial packet requires a complete DWORD fetch. Chroma
interpolation at the source edge repeats the final sample without
reading row padding. Interpolation rounding and chroma phase have
not been verified against physical silicon. AccuPak capture and
YUV-to-AccuPak compression remain unimplemented. See TRM figure 9-6
and sections 9.3.2.4 and 9.5.10.

V-Port capture controls are separate from the video-window compositor.
Revision B accepts CR50-CR54, CR56-CR57 and CR5C with documented
writable masks; CR55 remains reserved. CR58-CR5A and CR5E retain
their shared capture/playback roles. GR17 accepts programmable output,
feature-connector direction and interrupt control bits, but its
V-Port interrupt status stays clear. Capture-only writes, including
CR58[6:5], do not invalidate the playback surface.

The emulated V-Port is disconnected: writing CR51[3] arms the
capture control but cannot produce input clocks, VREF transitions,
VRAM writes, automatic buffer switches or capture interrupts.
No host camera, synthetic video stream or additional PCI device is
implied. CR3F capture status remains inactive. Capture input,
decimation, luminance-only capture and compression are not implemented.
See TRM sections 6.14-6.25, 8.26 and 9.6. The existing PCI no-interrupt
board configuration is unchanged.

Window enable and buffer selection take effect at the next host display
refresh rather than an exact guest VSYNC/window-start edge. Disabling
or moving the window restores the underlying graphics at the next
refresh. Color-key/chroma-key occlusion, horizontal and vertical
interpolation, LUT video, brightness adjustment, capture,
automatic buffer switching and the video write aperture are not yet
implemented. Unsupported formats and configurations do not composite
a window. See TRM chapter 6 and sections 9.3.2 and 9.5.

The CL-GD5422 does not have a hardware BitBLT engine, as documented in
Table 2-1 of the January 1994 CL-GD542X Technical Reference Manual.
The GD5426 introduces BitBLT and the GD5428 enhances it. On profiles
that implement the engine, the existing ``blitter=off`` property can
disable emulated acceleration without introducing another device type.

The unsuffixed GD5428 profile selects ISA. Cirrus Logic's January 1994
CL-GD542X Technical Reference Manual (feature table and host interface
section 2.3) documents ISA, MicroChannel and local-bus interfaces for
the GD5428, not native PCI. No GD5428 PCI variant is registered; a VLB
variant requires its own bus decoder. See
https://bitsavers.trailing-edge.com/components/cirrusLogic/graphics/CL-GD542X_Technical_Reference_Manual_Jan1994.pdf

Use the listed names in place of the former ``isa-cirrus-*`` and
``cirrus-gd*`` profiles. The default VGA selector ``-vga cirrus``
continues to choose the generic PCI or ISA implementation according
to the machine. Explicit device selection does not change chipset
registers, VRAM defaults, bus mappings or migration section names.

The experimental ``gd5430-pci`` profile uses PCI ID 1013:00a0,
CR27 identification 0xa0, PCI bus straps, a default of 2 MiB VRAM and a
16 MiB prefetchable BAR0. Both GD5430 bus variants accept
``vgamem_mb=1`` or ``vgamem_mb=2``. The February 1995 Alpine data book
also documents 512 KiB configurations, which require sub-MiB allocation
support not yet provided by the common VGA engine. The hardware ceiling
is 2 MiB; the larger 4 MiB configurations belong to the GD5434/GD5436.
The configured memory size determines the reset scratch-register value
and address mask; the PCI BAR and VLB window sizes are independent of
installed VRAM. It models the primary framebuffer aperture only,
with relocatable VGA I/O disabled, and does not expose the GD5446
dedicated MMIO BAR or high BitBLT aperture. The GD5430 PCI and VLB
variants both omit GR12-GR15, GR33 solid-fill and GR31 auto-start.
Other chipset-specific accelerator features and clocks are incomplete.

For a legacy PC guest, replace the existing primary VGA configuration
with::

    -vga none -device gd5430-pci

The GD5430 PCI profile uses the bundled SeaVGABIOS Cirrus ROM
(``vgabios-cirrus.bin``). With the normal PCI ROM BAR enabled, QEMU's
existing default-ROM loader adjusts the PCI device ID from 00b8 to
00a0 and updates the checksum in the loaded image. The ROM file
and SeaBIOS sources remain unchanged. A user-supplied compatible ROM
can still be selected with ``romfile=PATH``; an empty ``romfile=``
disables the ROM. Explicit ROM files are not patched by the default
ROM loader. The legacy ``rombar=0`` firmware path bypasses this
PCI header patching and has not been validated for GD5430.

The header adaptation alone does not establish boot or guest-driver
compatibility; GD5430 mode setup still requires runtime validation.
Keep the same device type and VRAM configuration when saving/restoring
a VM. Use a cold boot to change chipsets. The GD5446 precise timing
property is not available on GD5430.

Hardware reference: Cirrus Logic Alpine Family Technical Reference
Manual, February 1995, sections 4.14, 4.18-4.19, 9.27-9.30,
9.40 and 9.42, and Appendix D8.

Cirrus GD5446 BitBLT register behavior
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The GD5446 height register (GR22-GR23) holds an 11-bit scanline count
minus one, unlike the 13-bit width and pitch registers. Both indexed
I/O and MMIO use the same mask. Execution also applies the mask to
previously loaded register state. Other Cirrus chip profiles retain
their existing height masks pending separate hardware verification.
A solid-fill operation rejected by the existing geometry checks returns
the engine to idle, as do other rejected BitBLT operations. No new
command queue, pause scheduling or video-to-system transfer support is
introduced.

Hardware reference: CL-GD5446 Technical Reference Manual, November 1996,
sections 5.2-5.5 and 5.10.

Cirrus GD5446 FIFO handling
~~~~~~~~~~~~~~~~~~~~~~~~~~~

SR16 is the four-bit display refill threshold (TRM section 8.12).
GD5446 profiles mask the reserved high nibble on read, write and migration
load; reset clears the threshold. CR5C retains its alternate threshold
and capture controls on revision B. The display refill arbitration,
including the CR5C override during active video window scanlines, is not
yet simulated. No synthetic display starvation or host delay is added.

The system-to-screen BitBLT source FIFO is distinct from the display
FIFO. All GD5446 PCI profiles now retain the width of host writes to
the primary linear and banked apertures, rather than dispatching a
DWORD as four independent byte writes. After the last source byte,
padding in that bus cycle must not become a framebuffer write. The
revision B swap and alternate aperture behavior remains unchanged.
See TRM sections 5.10 and 9.4.5. GR31 bit 4 reports whether a buffered
command is waiting, not source FIFO occupancy; no new command queue
is introduced.

Cirrus GD5446 display timing
~~~~~~~~~~~~~~~~~~~~~~~~~~~

The named ``gd5446-pci``, ``gd5446a-pci`` and ``gd5446b-pci`` hardware
profiles enable precise display timing by default, including the default
desktop ``pc`` display. No extra command-line option is required. The
generic PCI aliases retain compatibility timing; to opt in explicitly
replace the existing primary VGA selection with::

    -vga none -device cirrus-vga-generic,precise-timing=on

Do not add this as a second VGA adapter. The precise timing model derives
the character clock from the selected VCLK synthesizer registers and
SR1 clocking mode, and computes standard CRTC blanking and vertical
retrace status from virtual time. The timing state is reconstructed
from the register values after reset and migration. All seven denominator
bits participate in the PLL calculation. The four PLL register pairs
have the documented power-on values in this mode. SR1F bit 6 selects
MCLK in place of the PLL, with SR1E bit 0 selecting the half-rate clock;
changes to either register update the derived timing immediately.
See the CL-GD5446 Technical Reference Manual (November 1996), sections
8.5, 8.17, 8.18 and 9.9: https://vgamuseum.info/images/doc/cirrus/cl-gd5446technical.pdf

The generic profiles, GD5430 and ISA/VLB variants retain their previous
retrace behavior. To reproduce the former timing of a named GD5446
device, use ``precise-timing=off`` on that device (or
``-global gd5446-pci.precise-timing=off`` for the default PC display).
The model does not yet implement extended/interlaced CRTC timing, PLL
lock latency, memory-clock arbitration, or BitBLT execution time.
It changes guest-visible status timing, not host display refresh
scheduling. Use a cold boot when changing timing policy and keep this
property consistent when restoring saved states.

Fixed-resource NE2000 ISA adapters
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The ``ne2k_isa`` device models a fixed-resource NE2000-compatible card,
not an ISA Plug and Play device. The default I/O base is 0x300 and the
adapter occupies 32 consecutive ports. The base must be aligned to 32
ports and must not overlap an already mapped I/O region. Supported IRQ
selections are 3, 4, 5, 9, 10, 11, 12, 14 and 15.

The generic default is IRQ10 on a PIIX machine and IRQ9 otherwise.
QEMU warns if a PIIX ACPI power-management function also uses IRQ9. IRQ2 is the AT interrupt
cascade and is not a separate selectable NIC interrupt. Select a free
IRQ and match the I/O base and IRQ in the guest's network adapter
properties. For example, IRQ3 is usable only if COM2 and any other
IRQ3 users are absent. IRQ5 may be occupied by a sound card, and IRQ10
and IRQ11 may be used by PCI interrupt steering.

The optional ``novell-ne2000`` profile models the documented jumper
choices of Eagle Technology assembly 810-149-00X. Its I/O bases are
0x300, 0x320, 0x340 and 0x360; its IRQs are 3 (default), 4, 5 and 9.
It exposes a 16 KiB packet memory window at 0x4000-0x7fff and byte/word
data-port transfers, without the shared RTL8029 identification responses.
The generic ISA and PCI profiles retain their existing behavior.

For example, using an otherwise unused IRQ3 and I/O base 0x300::

    -netdev user,id=net0 -device novell-ne2000,netdev=net0,irq=3

Replace the existing NIC attachment; do not add a second NIC using the
same resources. Select matching resources in the guest. The profile does
not automatically change the Windows driver name. Media/boot-ROM jumpers,
electrical bus aliasing, collision timing and complete DP8390 register
behavior are not modeled. Use matching profiles when restoring state.

References: Eagle Technology NE2000 assembly 810-149-00X jumper table
(https://stason.org/TULARC/pc/network-cards/E/EAGLE-TECHNOLOGY-Ethernet-NE2000-ASSY-810-149-00X.html)
and QNX 4.25 Net.ether1000 documentation
(https://staff.qnx.com/developers/docs/qnx_4.25_docs/qnx4/utils/n/netether1000.html).

The I/O overlap check detects devices mapped before the NIC is realized.
It is not a general resource allocator and does not prevent a later
device or reprogrammed PCI BAR from using the same range.

PIIX motherboard controller selection
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Intel's 82371FB/82371SB PCI ISA IDE Xcelerator datasheet (May 1996),
sections 3.7 and 3.8, specifies integrated 82C54 timer and cascaded
82C59 interrupt controller functions. These are chipset functions, not
separate discrete expansion cards.

The PIIX-family PC machines support an explicit controller selection::

    -machine pc,chipset-controllers=on

This selects the existing ``i8254`` software timer profile and two
``i8259a`` software PIC profiles instead of ``isa-pit`` and
``isa-i8259``, and two integrated ``piix-82c37`` DMA profiles instead
of ``i8257``. It retains the motherboard's existing IRQ cascade,
ELCR, HPET routing, PC speaker link, and I/O addresses. The ``pit=off``
and ``pic=off`` options still suppress their respective controllers.
The option is not a claim of complete 82C54/82C59 silicon emulation;
the PIC profiles currently share the same behavior. It is incompatible
with Xen and enabled in-kernel PIC/PIT emulation.

The default is on for ``pc`` when userspace PIC/PIT emulation is
available, and off for ``generic-pc``.
When Xen or an enabled in-kernel PIC/PIT is in use, the implicit
hardware-profile default falls back to the compatible controller set;
explicitly requesting ``chipset-controllers=on`` still reports an error.
Either profile accepts an explicit override. Use a cold boot when
changing the selection, and keep it consistent across saved-state or
migration endpoints. Do not add duplicate standalone timers, DMA
controllers or interrupt controllers.
CPU, RAM, RTC, storage, display and NIC selections are unchanged. The option
does not select a physical motherboard model or change Windows driver
names by itself.

PC speaker and system control port
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The motherboard speaker (``isa-pcspk``) retains its PIT channel 2
connection and port 61h. Bit 4 approximates normal ISA refresh
cycles by toggling every 15 microseconds of virtual time, independently
of the number of reads. This is not cycle-accurate ISA refresh arbitration
or a model of reprogrammed PIT channel 1. In PIT modes 2 and 3,
low GATE holds OUT high; raising GATE restarts the period. Port 61h
bit 5 reports the PIT output.

The mode-3 audio path uses unsigned PCM centered at 128, with
fractional phase maintained across partial writes. Unsupported modes
and out-of-band divisors supply silence. The existing 32 kHz rate
and 1792-byte buffer are unchanged. Reset mutes the voice; loading
speaker state reconstructs the audio voice activity from the PIT gate
and speaker-enable bit. The old refresh byte remains in the migration
stream for layout compatibility, but is no longer used for readback.
Cross-version migration and actual audio output require runtime testing.
NMI source controls/status, direct one-bit audio and other PIT audio
modes remain unimplemented. See Intel 82371FB/82371SB (May 1996),
sections 2.5.5.1 and 3.4.2.

Guest calendar and certificate validity
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Guest SSL/TLS providers such as Windows Schannel depend on the
guest's wall clock for certificate validity checks. The MC146818
RTC now refreshes the running calendar before a guest writes an
individual calendar register, preventing a deferred update timer
from causing the other date/time fields to revert to stale values.
SET mode and divider reset continue to allow frozen calendar writes.

The RTC qtests exercise BCD and binary calendar writes across the
1999/2000 boundary while the update-ended flag is left pending.
This is a clock consistency correction, not a change to certificate
validation, guest trust stores or supported SSL/TLS cipher suites.
Do not backdate a guest merely to bypass certificate errors.

References:

* `RFC 5280, section 4.1.2.5, certificate validity
  <https://www.rfc-editor.org/rfc/rfc5280#section-4.1.2.5>`_.
* `Microsoft Schannel security package
  <https://learn.microsoft.com/en-us/windows/win32/com/schannel>`_.

AMD PCnet Ethernet controllers
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The ``pcnet-generic`` PCI NIC preserves the previous generic behavior.
The unqualified ``pcnet`` now selects the AMD PCnet-PCI II-KT/2
reference adapter (also named ``pcnet-pci-ii-kt2``).
``am79c970a-pci`` selects the AMD Am79C970A PCnet-PCI II profile
(AMD publication 19436, revision E, June 2000). Both expose PCI
1022:2000 and CSR88/89 chip part number 2621h, a 32-byte I/O
BAR and a 32-byte memory BAR. The explicit model retains the
existing option ROM and network backend support, but implements
the documented CSR100 reset value 0600h, STOP/SPND write guards
for CSR46/47/100 and BCR22, and ignores CSR47 bits 3:0.
Its descriptor poll counter advances in approximately 30 ns clock
periods instead of multiplying elapsed nanoseconds, and rebases
the timestamp at each update. PCI cache-line size and configuration
offsets 40h-FFh are reserved.

The CSR100 timeout is currently register storage only; PCI bus
arbitration and timeout error signaling are not cycle accurate.
BCR22 aliases in PCI configuration space remain to be synchronized.
The hardware profiles interpret the migrated timer timestamp differently
from the compatibility profile. Use matching profiles at both migration
endpoints; migration or saved-state restore from older builds is untested.
Select ``pcnet-generic`` to retain the previous ``pcnet`` semantics. Do not substitute an ISA NIC merely because
Windows uses a shared PCI/ISA driver name. Am79C960, Am79C961,
Am79C961A and Am79C970 require separate hardware implementations.

PCI and ISA host topology
~~~~~~~~~~~~~~~~~~~~~~~~~

The i440FX machines already instantiate the Intel 82441FX PCI and memory
controller (8086:1237, ``i440FX``) through the host-facing
``i440FX-pcihost`` object. The default ISA bridge is Intel 82371SB PIIX3
(8086:7000, ``PIIX3``); it owns the ISA bus and its integrated devices.
The ``PCI`` and ``ISA`` bus types describe reusable interconnect
infrastructure, not additional guest-visible generic bridges. In particular,
``isabus-bridge`` is not instantiated on this PCI-based machine.
The host-facing QOM path, PCI bus and ISA bus names remain unchanged.

The named ``pc`` and ``laptop-pc`` profiles now enable the existing
``strict-timing-config`` property and the new
``strict-reserved-config`` property of the native 82441FX function.
The former restores the documented DBC, DRAMT and CLT register reset
values and writable masks; the latter clears reserved configuration
bytes and ignores writes to them, including on reset and state load.
See Intel 440FX PCIset datasheet 290549-001 (May 1996), Table 1 and
sections 3.2.13, 3.2.17 and 3.2.22. These controls are register-level
accuracy improvements, not cycle-accurate memory or PCI bus timing.

The generic and versioned profiles keep the previous register behavior.
For a controlled comparison, override either property independently::

    -machine pc -global i440FX.strict-timing-config=off
    -machine pc -global i440FX.strict-reserved-config=off

The FX masks do not apply to the experimental 440BX or IGD passthrough
host functions. The legacy coreboot RAM-size handoff at offset 57h,
PAM mapping, PCI addresses, PIIX3 routing and DMA wiring remain unchanged.
SMRAM lock/reset and data-versus-code access behavior, complete DRAM
configuration, actual DBX transactions and PCI arbitration still require
separate work. PIIX3 with ACPI enabled also uses a compatibility PIIX4
PM function rather than a fully faithful original PIIX3 package.

PIIX3 PCI-to-ISA bridge configuration
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The Intel 82371SB function 0 (8086:7000) uses the type-0
multifunction header, class 060100h, and has no PCI BARs, subsystem
IDs, expansion ROM or interrupt line. The Command register's I/O,
memory and bus-master bits are hardwired to one. The Special Cycle
Enable and SERR Enable bits are writable; the remaining bits are
reserved or unimplemented. Status reports medium DEVSEL timing and
implements the documented write-one-to-clear error bit mask.
Special-cycle broadcasting and delayed-transaction error signaling
are not implemented by these register changes.

See Intel 82371FB/82371SB datasheet (May 1996), Table 2 and
sections 2.2.3-2.2.7. PIIX4 and other PCI functions retain their
existing header behavior. Older PIIX3 migration streams with
generic header values are normalized on load; cross-version
migration requires validation.

PIIX3 interrupt controller I/O aliasing
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Windows 95/98 can list ports 0022h-003Fh as "In use by unknown
device" in the Computer Properties I/O resource view. The same
reservation appears in the contemporary Sony VAIO PCV-E204 System
Reference (System I/O Address Map). A reservation alone does not
establish that an additional peripheral is present or responds to
every port in that interval.

Intel 82371FB/82371SB datasheet (290550-001, May 1996), Table 5,
specifies the master and slave PIC command/mask decode as
001x xx00/001x xx01 and 101x xx00/101x xx01 in the low address
byte, respectively, with the upper byte zero. Thus the canonical
pairs 20h/21h and A0h/A1h have mirrors every four bytes up to
3Ch/3Dh and BCh/BDh. Addresses ending in binary 10 or 11 are
not PIC registers; in particular B2h/B3h are APM registers on PIIX3.

The named software PIC pair now exposes seven additional two-byte
aliases per controller when PIIX3 and chipset-controllers=on are
selected. Each alias targets the canonical MemoryRegion, so there is
no duplicate IRQ, mask, initialization or EOI state. Generic PIC,
PIIX4, Q35 and in-kernel PIC mappings remain unchanged. The ACPI
PNP0000 _CRS describes each realized pair individually. A separate
one-byte fw_cfg file etc/piix3-pic-aliases-v1 (value 1) advertises
the complete realized alias pair to SeaBIOS, leaving the existing
core inventory format unchanged. The matching SeaBIOS publishes
the same sparse ranges only when ACPI is absent.

The remaining holes are not PIC resources, and Windows may still
reserve them. Keep the machine selection consistent across migration
endpoints. QTests exercise shared masks, poll/EOI, holes and reset.

For diagnosis, HMP ``info mtree``, ``info qtree`` and
``info pic`` distinguish the runtime port map, device ownership
and controller state. A running guest's ACPI mode and exact
Windows resource database still need to be checked before
attributing the displayed entry to any particular firmware table.
Do not write arbitrary PIC ports in a running guest.

References:

* https://dtsheet.com/doc/492211/intel-sb82371 (Table 5, pp. 27-28)
* https://www.manualslib.com/manual/231247/Sony-Vaio-Pcv-E204.html

ACPI 1.0 family table consistency
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The original ACPI release dates to December 1996; revision 1.0b
(February 1999) clarifies the same legacy table formats. Sections
5.2.2-5.2.8 define the RSDP, RSDT, FADT, FACS, DSDT and MADT.
Section 6.2 specifies resource descriptions and PCI interrupt routing.

On the PIIX ACPI path the RSDP is revision zero (20 bytes), FADT
is revision one (116 bytes), FACS is 64 bytes, and DSDT is revision
one. QEMU supplies the table blobs and relocation/checksum commands;
SeaBIOS places them in guest memory. A revision-one header alone
does not establish that every AML object or power transition is
ACPI 1.0 compatible.

With ``-global PIIX4_PM.strict-acpi1-fadt=on``, the FADT flags
exclude post-1.0 flag bits and now clear RTC_S4 (bit 7) when
``-global PIIX4_PM.disable_s4=1`` suppresses the DSDT _S4 object.
ACPI 1.0b Table 5-6 defines RTC_S4 as wake capability specifically
from S4; the flag must not advertise a disabled state. This is a
consistency correction, not validation of RTC wake from enabled S4.
Compatibility mode retains its previous flags.

The fw_cfg regressions inspect the serialized FADT reserved bytes,
block lengths and flags, and compare both PIC resource layouts
against the explicit controller selection and firmware marker.
SeaBIOS relocation, checksum and AML execution still require
guest-level tests. Do not switch an installed Windows 98 guest
between ACPI and non-ACPI enumeration simply to test these changes.

Reference: Advanced Configuration and Power Interface Specification,
revision 1.0b, sections 5.2 and 6.2:
https://uefi.org/sites/default/files/resources/ACPI_1_Errata_B.pdf

DSDT fixed ISA device inventory
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

ACPI 1.0b sections 6.1 and 6.2 describe identification and current
resource objects for devices that are not independently enumerable.
The April 1997 ACPI Implementers' Guide includes PNP0200 (DMA) and
PNP0100 (system timer) motherboard examples (pp. 3-99--3-100).

The PIIX named-controller configuration now adds one DMA0 device
(PNP0200) for the realized standard pair of piix-82c37 controllers,
and TMR (PNP0100) for a realized i8254 at port 40h. Both report
_STA=0Fh and fixed _CRS resource templates. DMA0 describes
00h-0Fh, 81h-83h, 87h, 89h-8Bh, 8Fh and C0h-DFh, plus DMA
channel 4 (cascade, compatibility, 16-bit). Channels 0-3 and 5-7
remain available for peripheral DMA. TMR describes 40h-43h and
IRQ0; it is absent with pit=off. The resources match the existing
SeaBIOS fixed PnP BIOS nodes, without duplicating those nodes when
ACPI is present. No additional hardware decoding is introduced.

Generic controller selection and Q35 retain their prior AML.
The RTC's existing broader ACPI reservation (70h-77h for the
standard base, only 70h-71h implemented) is a separate policy
and is not modified here. No timer mirrors or extra DMA page
registers are inferred from historical examples.

The fw_cfg tests check the actual serialized IDs and resource
templates, suppression when PIT is absent, compatibility mode,
and the existing firmware inventory mask. Full guest enumeration
remains a separate integration test.

References:

* https://uefi.org/sites/default/files/resources/ACPI_1_Errata_B.pdf
* https://www.baldwin.cx/~phoenix/reference/docs/acpi_impguide.pdf

PIIX DMA controller registers
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Intel 82371FB/82371SB documentation (May 1996), sections 2.5.1.1
and 2.5.1.4-2.5.1.6, and the 82371AB PIIX4 documentation, describe
two integrated 82C37-compatible DMA groups. DMA1 serves channels 0-3,
DMA2 channels 4-7, with channel 4 reserved for the cascade.
With ``chipset-controllers=on`` the PIIX-specific pair exposes the
all-channel mask at 0x0f and 0xde with only four implemented bits.
Master clear sets those four bits. The write-only request register
does not expose the old mask alias (reads return zero in this model).
The group-disable command inhibits service, including DMA1 when DMA2
is disabled or channel 4 is masked. Enabling a group or unmasking the
cascade rechecks pending requests.

The common ISA DMA transfer API, I/O locations and migration fields
are retained. This is a partial 82C37 register and scheduling model,
not a discrete 8257 or complete 8237A simulation. Terminal-count
masking, autoinitialization, separate software/hardware request latches,
address wrapping, decrement transfers, and electrical arbitration
are not corrected by this change. Existing machine defaults are
unchanged; use the same controller selection at both migration
endpoints. Windows may still identify the standard DMA class with
a generic driver name.

Explicit ISA timer profiles
~~~~~~~~~~~~~~~~~~~~~~~~~~~

The software PIT exposes a generic ``isa-pit`` profile and fixed-model
``i8253`` and ``i8254`` profiles. They share the existing counter engine.
The chip-specific profiles select the existing model-specific behavior;
BCD counting, gate timing and deferred reloads are not fully modeled.
The legacy Windows system timer identity remains unchanged.

For isolated testing, disable the motherboard PIT and HPET first::

    -machine pc,pit=off,hpet=off -device i8254

Explicit attachment defaults to I/O ports 0x40-0x43 and IRQ0. Only one
system PIT is permitted on the ISA bus. These explicit configurations
are not equivalent to motherboard initialization: the PC speaker and
HPET wiring are not automatically recreated. For normal PC guests, keep
the motherboard PIT and select a model using::

    -global isa-pit.model=i8254

Existing machine defaults and the KVM in-kernel PIT remain unchanged.

Creative Sound Blaster AWE32
~~~~~~~~~~~~~~~~~~~~~~~~~~~

The Windows 9x SB16/AWE32 driver name describes a shared PCM interface,
not proof of an EMU8000. The existing ``sb16-generic`` profile remains the
legacy ISA DSP/mixer implementation. The ``awe32`` profile is reserved
and deliberately rejects realization until the synthesizer and sound
memory are implemented. It does not register an audio backend or claim
any I/O, DMA or IRQ resources.

The legacy AWE32 board should compose the SB16-compatible PCM engine
with a distinct EMU8000 component. For a DSP base of 0x220, the three
synthesis I/O windows are 0x620-0x623, 0xa20-0xa23 and 0xe20-0xe23.
The pointer register at 0xe22 selects a register and channel; accesses
are 16-bit words or pairs of words, not byte-wide DSP commands. Later
ISA PnP boards can assign the synth base independently of the DSP.

Implement the EMU8000 register decoding, sample ROM/RAM, voice timing,
envelopes, filters and effects separately from the SB16 DSP. Keep the
ISA PnP enumeration and activation separate from legacy board wiring.
Validate each I/O window with the ISA resource API before mapping it.
Do not fabricate a successful hardware detection or silently substitute
FM or host MIDI for the wavetable engine. Sample ROM images must be
provided from an appropriate authorized source; none are bundled here.

Reference: E-mu/Creative, AWE32/EMU8000 Programmer's Guide (1994-1996),
sections 1-3, https://www.dosdays.co.uk/media/creative/emu8kpgm.pdf.

Historical ATA HDD identity profiles
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The generic ``ide-hd`` remains unchanged. Three optional IDE disk types
supply manufacturer model strings in IDENTIFY DEVICE words 27-46 and
revision-specific capability limits. Spindle speeds below are historical
reference data, not reported in the later word 217:

* ``seagate-st31640a``: ST31640A, 5376 RPM, original 3175200 sectors.
* ``seagate-st32140a``: ST32140A, 5376 RPM, original 4127760 sectors.
* ``ibm-dtta-351010``: IBM-DTTA-351010, 5400 RPM, original 19807200 sectors.

For example, with an existing disk image and an available IDE unit::

    -drive if=none,id=hdd0,file=/path/to/disk.img,format=raw \
        -device seagate-st32140a,bus=ide.0,unit=0,drive=hdd0

Replace the original attachment rather than attaching the image twice.
The image format must match the actual image. Capacity and geometry
continue to follow the backend and existing geometry options; the profiles
never resize an image. Model, serial and firmware revision can still be overridden using the
existing properties.

The Medalists use an ATA-2 compatibility subset, with words 69-255
cleared as reserved or vendor-specific and no UDMA. The Deskstar uses
ATA/ATAPI-4 major word 0x001e and minor word 0x0017 (IBM figure 81),
with UDMA modes 0-2. Both reject LBA48 and TRIM commands and invalid
transfer modes. Initial images must be smaller than 2^28 sectors;
resized images are limited to the representable LBA28 sector count.
These are not complete vendor implementations: seek timing, original
firmware, security, queued DMA, and vendor commands remain absent or
incomplete. The generic engine's multiple-sector limit is retained.
Cold boot when upgrading these profiles; do not mix saved states from
before and after the capability change.

References: Seagate Medalist 1640 and 2140 Product Manual, January 1996,
sections 1.1 and 3.2 (https://www.seagate.com/support/disc/manuals/ata/36314-21.pdf);
IBM DTTA-3xxxxx OEM specifications, sections 1 and 3.2
(https://www.manualowl.com/m/IBM/DTTA-351010/Manual/335209).

ACPI root bridge identities
---------------------------

PCI, PCIe and CXL root bridges share the PNP0A03 hardware or compatible
ID in the x86 ACPI namespace. Their persistent ``_UID`` values must be
distinct. The primary PCI root retains its machine-version-specific UID;
expander bridges retain their bus-number-based UIDs. QEMU rejects an
ACPI-enabled configuration that would publish a duplicate root UID,
rather than silently renumbering a bridge. For example, machine types
5.1 and older use primary UID 1; choose an unused expander ``bus_nr``
other than 1. Existing valid configurations and ACPI-disabled guests
are unchanged. This does not alter the identities of ISA devices.

See ACPI Specification 6.4, section 6.1.12 (_UID):
https://uefi.org/htmlspecs/ACPI_Spec_6_4_html/06_Device_Configuration/Device_Configuration.html

Legacy serial compatible identifiers
------------------------------------

On current PC machine types, a FIFO-capable ISA UART publishes
``_HID = EisaId("PNP0501")`` and ``_CID = EisaId("PNP0500")`` on the
same ACPI device. The fallback identifies the standard COM programming
interface; it does not create a second serial port. Non-FIFO UARTs
already use PNP0500 as their HID and do not repeat it as a CID. The
existing COM index UID, resources, and migration state are unchanged.
PC compatibility machine types 11.0 and earlier retain the previous AML
by default. The device property ``acpi-legacy-cid`` allows an explicit
override (for example, ``-global isa-serial.acpi-legacy-cid=on``).

ACPI 1.0 section 6.1.2 defines compressed EISA compatible identifiers;
the PC 98 System Design Guide recommends PNP0500 for standard COM ports
and PNPB003 for SB16-compatible sound devices. Do not advertise the
latter on an invented ACPI audio node for an independently enumerated
ISA PnP card. Preserve PCI and PCIe root bridge compatible IDs and do not
introduce aliases that claim unsupported hardware functionality.

References:

* https://uefi.org/sites/default/files/resources/ACPI_1.pdf
* https://techshelps.github.io/MSDN/PC98/HTML/03bas98_3.htm

Diagnosing legacy guest clock drift
-----------------------------------

The host monotonic clock, virtual clock, PIT output and PIC interrupt
acknowledgment are separate stages. On macOS the ordinary host clock
already uses CLOCK_MONOTONIC. Changing to raw Mach time without matching
pause, suspend and migration semantics is not a timer-delivery fix.

For a short diagnostic boot, append::

    -trace enable=pit_irq_deadline -trace enable=pic_interrupt

The PIT trace records its scheduled virtual nanosecond deadline and the
actual virtual time when the callback is dispatched, along with mode and
divisor. Repeated deadlines dispatched at almost the same actual time can
indicate scheduler delays; the PIC trace shows acknowledged vectors
(including BIOS IRQ0 at 08h, or the guest's remapped vector). Neither trace
changes timer rate or injects extra interrupts. Trace only briefly because
logging itself affects timing. Compare against the same guest's RTC time
and host elapsed time while the VM is running. The diagnostic requires a
trace backend that emits these events.

The named motherboard ``i8254`` in ``pc`` and ``laptop-pc`` enables
``strict-programming`` by default. After a new control word the counter
holds the initial OUT level (low in mode 0, high otherwise) and cancels
the previous IRQ deadline until the complete initial count is written.
This avoids reusing an obsolete divisor while the guest writes the
low and high bytes. The null-count status, gate handling, HPET legacy
IRQ handoff and restored timer deadline respect this waiting state.
Generic and versioned profiles retain their previous programming
behavior. For a controlled comparison, disable only this change::

    -machine pc -global i8254.strict-programming=off

The equivalent machine-level override is
``-machine pc,pit-strict-programming=off``.

The oscillator remains 1193182 Hz, with guest-programmed divisors and
absolute virtual-clock deadlines. The BIOS divisor 65536 produces about
18.2065 Hz, while divisor 1193 gives about 1000.15 Hz. These are not
guarantees of real-time host dispatch or guest IRQ acknowledgment.
Overdue edges can still be dispatched together, and the PIC may merge
unacknowledged requests. Do not alter the oscillator or inject synthetic
interrupts to compensate for host contention. For PIT-only diagnostics,
``-machine pc,hpet=off`` bypasses the HPET legacy routing path.
Intel 8254 datasheet, modes 0-3 and figures 15-18, documents the initial
OUT levels and periodic operation. The modeled count-load epoch is still
immediate, not a cycle-accurate oscillator phase; deferred reloads
without a new control word are not addressed here.

Modes 4 and 5 now produce an active-low strobe at the modeled terminal
count, instead of an inverted pulse. The existing immediate count-load
epoch is unchanged; deferred loads, gate pause and mode 5 trigger arming
still require separate work. This is a polarity repair, not a confirmed
fix for periodic Windows clock drift. See Intel 8254 datasheet figures
19 and 20 (https://www.scs.stanford.edu/20wi-cs140/pintos/specs/8254.pdf).

macOS background execution
--------------------------

Cocoa window focus controls input capture, not VM run state. The display
backend requests an NSProcessInfo user-initiated activity allowing idle
system sleep while the VM is running. This prevents App Nap from deferring
ongoing emulation solely because the application is inactive. A VM state
callback acquires or releases the token on resume or stop, and display
cleanup unregisters the callback and releases any outstanding token.
There is one activity per Cocoa process, not one per guest display.
No real-time scheduling priority, clock multiplier, timer injection or
sleep-prevention assertion is requested.

The default is ``-display cocoa,background-run=on``. For a comparison,
repeat the same test with ``background-run=off`` (do not change the guest
machine, RTC mode or CPU model). In Activity Monitor enable the App Nap
column, then switch to another application or hide all QEMU windows for
several minutes. Compare guest elapsed time and the PIT deadline trace
with host elapsed time; use QMP query-status to distinguish a stopped VM
from a running but delayed VM. An explicitly paused VM should release the
activity; after resume it should reacquire it. Actual system sleep and
host resource contention may still delay guest execution.

Reference: Apple Energy Efficiency Guide for Mac Apps, Prioritize Work
at the App Level:
https://developer.apple.com/library/archive/documentation/Performance/Conceptual/power_efficiency_guidelines_osx/PrioritizeWorkAtTheAppLevel.html


SST parallel system ROM chips
-----------------------------

PCI PC machines can opt into one of three SST39SF parallel NOR devices::

    qemu-system-i386 -M pc,rom-chip=sst39sf020a -bios bios-256k.bin

The supported models are ``sst39sf010a`` (128 KiB), ``sst39sf020a``
(256 KiB), and ``sst39sf040`` (512 KiB). Each has an 8-bit data bus,
4 KiB erase sectors and its own JEDEC identification. The source is
Microchip data sheet DS20005022F, sections 3 and 4.

The image must fit the physical chip; shorter images are right-aligned
with erased (0xff) padding, preserving the reset vector. The chip is
mapped below 4 GiB and the top 128 KiB is aliased into the legacy BIOS
window, subject to chipset PAM controls. Programming and erasure are
volatile within the VM: the original BIOS file is never modified.
Typical program and erase intervals are modeled using virtual time.
Electrical behavior and flash wear are not modeled.

The default ``rom-chip=auto`` retains the existing raw BIOS or pflash
configuration. Explicit SST selection cannot be combined with pflash
or confidential guests and is not available on ISA-only PC machines.
A 128 KiB chip requires a BIOS image of at most 128 KiB.


PC IDE drive profiles
---------------------

On the Intel 440FX desktop (``pc-i440fx``, currently aliased as ``pc``)
machine, automatic
IDE hard disk attachment through ``-hda``, ``-hdb`` or ``-drive if=ide``
uses ``ide-hd-model=auto``. This chooses an existing historical ATA profile
only for an exact native capacity match:

* Seagate ST31640A: 3,175,200 sectors (1,625,702,400 bytes).
* Seagate ST32140A: 4,127,760 sectors (2,113,413,120 bytes).
* IBM DTTA-351010: 19,807,200 sectors (10,141,286,400 bytes).

These values come from Seagate's Medalist 1640/2140 product manual
36314-21, section 1.1.1, and IBM's DTTA OEM specification S00K-0286-02,
figure 1. Other sizes retain the generic ATA device; no image is resized.
The profile can be explicitly selected, including for a custom image
size within the historical LBA28 addressing range::

    qemu-system-i386 -M pc,ide-hd-model=ibm-dtta-351010 -hda disk.img

Use ``ide-hd-model=ide-hd`` to retain the generic hard disk behavior.
The desktop PC legacy optical attachment now defaults to
``toshiba-xm-6202b``, a CD-only compatibility profile. Toshiba announced
the ATAPI drive on 12 November 1997, and the archived 1999 Disk/Trend
specification lists a 32x maximum data rate of 4.8 MB/s, a 256 KiB
cache and PIO mode 4. The profile reports those values, uses the observed
ATA model string ``TOSHIBA CD-ROM XM-6202B``, and supplies Toshiba INQUIRY
identity fields. DMA is conservatively not advertised or accepted:
Linux's libata has a model-specific NODMA quirk. The original firmware,
mechanical seek delays, speed throttling and physical cache are not
emulated; host I/O buffers and batching are unchanged.

References:

* https://www.global.toshiba/ww/news/corporate/1997/11/pr1201.html
* https://www.bitsavers.org/pdf/toshiba/cdrom/specs/Toshiba_1999_Specs.pdf
* Linux drivers/ata/libata-core.c, XM-6202B DMA quirk.

Legacy Linux CD boot and installation exercise two different paths:
BIOS El Torito reads the boot record at LBA 17 and the boot catalog, then
the kernel's IDE-CD driver probes capacity, session TOC and reads data
using ATAPI PIO. The legacy READ TOC format in CDB byte 9 returns a
single data session beginning at LBA 0 (absolute MSF 00:02:00).
The default Toshiba profile has a qtest covering secondary-master IRQ15,
descriptor and catalog reads, 32 KiB PIO phases and recovery from an
out-of-range READ(12). The fixture is synthetic, not a bootable Linux ISO.

For task-file PIO, ATAPI publishes the byte count, interrupt reason and
DRQ before notifying the host, and issues only one completion notification.
The Toshiba regressions also check that alternate status preserves IRQ15
and regular status acknowledges it. This removes redundant interrupt
routing work without changing the PIO transfer width or advertised speed.
The asynchronous read bounce buffer remains necessary for reset safety.

The desktop PIIX3 IDE controller enables ``strict-timing-regs``: primary
and secondary IDETIM (40h and 42h) and SIDETIM (44h) retain guest timing
configuration with reserved bits masked and reset to zero. PIIX3 has no
PIIX4 UDMA timing registers. These are PCI configuration semantics only:
IDE decode, physical IORDY sampling, prefetch and cycle pacing are not
modeled by this policy. Generic and versioned machines retain the
previous default. The policy can be disabled with
``-global piix3-ide.strict-timing-regs=off``.

The desktop also enables ``piix3-ide.strict-header`` (Intel 290550-001,
sections 2.3.3-2.3.9). In PCICMD only I/O space and bus master enable
latch. In PCISTS only the three abort bits clear when 1
is written, and fast back-to-back capable reads as 1. MLT keeps bits
7:4. HEDT reads 00h. The reserved bytes 0Ch, 0Fh-1Fh and 24h-3Fh read
zero, so there are no subsystem IDs and no interrupt line. A bus-master
DMA cycle that is not claimed sets PCISTS master-abort, and one that a
target refuses sets received target-abort. Both also set BMISX error.
With BME clear, no cycle reaches PCI and PCISTS is unchanged. PCICMD
bit 1 (memory space) reads 0. The datasheet marks it "Not Implemented"
with a 0000h default, but the same entry also calls it "hardwired to
1". lspci reports from real 82371SB boards show function 1 as
``Mem-``, which rules out the "hardwired to 1" reading. Disable the
policy with
``-global piix3-ide.strict-header=off``.

``PIIX3.strict-config-regs`` (also desktop-only) applies Intel
290550-001 Table 2 and sections 2.2.8-2.2.24 to function 0 above 4Bh.
IORT, XBCS, PIRQRC, TOM, MSTAT, MBIRQ0, MBDMA, PCSC, APICBASE, DLC,
SMICNTL, SMIEN, SEE, FTMR, SMIREQ, CTLTMR and CTHTMR latch only their
documented bits. Every reserved byte and bit reads zero, including
71h, which is MBIRQ1 on PIIX only. One exception: MBDMA bit 3 is
reserved on PIIX3 but keeps its documented default of 1. On reset,
MSTAT returns to its per-bit defaults (0). Loading an older migration
stream clears any reserved values it carries. This is register
storage only: SMI, STPCLK#, the fast-off timer and type F DMA are not
modeled. Disable the policy with ``-global PIIX3.strict-config-regs=off``.

PIIX3 creates its IDE function when the object is built. When the
machine runs with ``ide=off`` (or uses another disk controller), that
function is removed instead of being left unrealized. Before this fix,
``-M pc,ide=off`` with SCSI, SATA or a separate IDE controller aborted
at startup with ``Assertion `dev->realized' failed``.

References: Intel 82371FB/82371SB, 290550-002, IDETIM and SIDETIM;
Linux drivers/ata/ata_piix.c, PIO timing programming.

* https://www.alldatasheet.com/html-pdf/66091/INTEL/82371SB/6676/51/82371SB.html
* https://ratatoskr.run/lkml/2002/09/484803 (lspci of a PIIX3 board)
* https://github.com/torvalds/linux/blob/master/drivers/ata/ata_piix.c

The ATAPI sense lifecycle also clears both sense key and additional sense
code after retrieval, expires ordinary sense on subsequent I/O, preserves
pending unit attention across INQUIRY and reports command completion with
CoD and IO set. A separate Toshiba qtest covers empty media, insertion,
repeated unit attention, zero allocation and invalid PIO byte counts.

Historical implementation references:

* SFF-8020i, CD-ROM Packet Commands, REQUEST SENSE and unit attention:
  https://www.jmargolin.com/project/SFF8020i.pdf

* https://qemu.googlesource.com/seabios/+/refs/heads/1.10-stable/src/cdrom.c
* https://kernel.googlesource.com/pub/scm/linux/kernel/git/ralf/linux/+/refs/tags/linux-2.3.99-pre7/drivers/ide/ide-cd.c
* https://www.kernel.org/doc/html/v5.17/ide/changelogs.html
* https://kernel.googlesource.com/pub/scm/linux/kernel/git/ralf/linux/+/refs/tags/linux-2.5.30/drivers/ide/ide-cd.c
* https://kernel.googlesource.com/pub/scm/linux/kernel/git/ralf/linux/+/linux-3.4/drivers/ide/ide-atapi.c

Select the generic optical drive for DVD media or DMA workloads::

    qemu-system-i386 -M pc,ide-cd-model=ide-cd -cdrom install.iso

As for the Oak profiles, cooked images are classified using the existing
CD/DVD size heuristic. To select an experimental Oak controller profile::

    qemu-system-i386 -M pc,ide-cd-model=oti-910 -cdrom install.iso

The alternate ``oti-011`` profile has early NEC CDR-260 identification
behavior. These are compatibility profiles, not complete vendor firmware
or mechanical timing emulations. An explicit ``-device`` still controls
its own model independently. The ``generic-pc``, ``laptop-pc``, Q35 and
versioned machine types retain their previous automatic drive behavior.


CPU-specific SeaBIOS builds
---------------------------

The matching X86-Firmware fork supports explicit compiler CPU profiles
without changing its calling conventions or ROM layout policy. With the
updated firmware source selected, build optional 256 KiB images using::

    make -C roms seabios-pentium
    make -C roms seabios-pentium-mmx

Each image uses a separate build directory and retains the same device
configuration as the regular 256 KiB BIOS. Select the P55C image explicitly::

    qemu-system-i386 -M pc -cpu pentium_mmx \\
        -bios pc-bios/bios-pentium-mmx-256k.bin -smp 1

The P54C image is named ``bios-pentium-256k.bin``. The firmware build
uses the corresponding ``-march`` and ``-mtune`` while disabling automatic
MMX/SSE generation to protect guest register state. The i386 baseline
remains unchanged. These optional images are not yet Meson default
outputs, bundled prebuilt blobs, or automatically selected by CPU model.
Use the regular BIOS if the selected compiler cannot build the CPU
profile. Compiler tuning does not model a CPU's cycle rate, implement
VME, or guarantee faster TCG execution. Validate ROM size and cold boot
before adopting a CPU-specific image as a machine default.

The shared LLVM bootstrap also publishes an ``i586-none-elf-`` companion
prefix alongside ``i386-none-elf-``. Both use the same host LLVM binaries,
ELF32 EM_386 objects and elf_i386 linker emulation. The Pentium build
rules prefer the companion only when its complete tool suite is executable;
external toolchains may specify ``SEABIOS_I586_CROSS_PREFIX``. Without
that prefix the named CPU flags remain mandatory. Direct ``make -C roms``
builds also prefer a complete ``i386-none-elf-`` suite on PATH, preserving
the native or host cross-compiler fallback and explicit prefix overrides. CPU-specific binaries remain opt-in; this is not a new
ISA backend or an automatic change to the guest CPU selection.


Windows 9x Cirrus display-driver diagnostics
-------------------------------------------

The Microsoft Windows 95 installation media and later DirectX
distributions contain separate ``CIRRUS.DRV`` and ``CIRRUSMM.DRV``
display drivers. Microsoft KB Q140237 associates the latter with
GD5429/5430/5434 and documents a 640x480, 256-color drawing issue for
which the generic Cirrus driver was a workaround. Q188481 and Q234854
also associate the MM driver with GD5436 and GD5446. Q190929 lists
companion DLLs and the separate CIRRUSLG family. These records do not
establish that all listed chips implement the same feature set or that
all copies of the driver are interchangeable.

For GD5446B testing, select ``-vga none -device gd5446b-pci`` and keep
the CPU, RAM, VGA ROM, VRAM size and Windows/DirectX version constant.
Record the active display driver and associated INF installation
section, hardware ID and file versions, rather than assuming that a
file present on the installation media is active. Compare the generic
and model-specific driver only if Windows offers both for that card.
Use an authorized disposable guest copy or snapshot for driver changes.

Suggested comparison:

* GDI: 640x480 at 256 colors, palette changes, text, clipping,
  patterned brushes, overlapping copies, cursor and screen redraw.
* DirectDraw: enumerate hardware capabilities, exercise primary and
  offscreen surfaces, color keys, locks and blits.
* Video: test overlays, YUV and RGB formats, scaling and buffer
  selection only where the driver reports support.
* Record failures with the active driver and exact mode; a failure
  also present on physical hardware is not automatically a QEMU bug.

Relevant implementation and tests:

* ``hw/display/cirrus_vga.c``: chip identification, register decoding,
  framebuffer access and BitBLT. The GD5446 manual (5.9) reserves
  GR30[1] and specifies display memory as the destination; the generic
  video-to-CPU stub is not a missing GD5446 hardware feature.
* ``hw/display/cirrus_vga_rop.h`` and ``cirrus_vga_rop2.h``:
  raster operations, color expansion and pattern fills.
* ``hw/display/cirrus_vga_overlay.h``: partial GD5446 video-window
  implementation. Horizontal scaling, key-enabled modes and several
  pixel formats are not yet rendered by its decoder.
* ``hw/display/cirrus_vga_vport.h``: video-port register behavior.
* ``tests/qtest/display-vga-test.c`` and
  ``tests/unit/test-cirrus-overlay.c``: existing device and overlay
  regression coverage. Passing these does not certify Windows drivers.

Indexed-color redraw investigation
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

AOL 4.0's reported blue-to-pink splash at 256 colors on GD5446B
remains a guest regression target, not a diagnosed driver defect.
The 8-bit framebuffer stores palette indices, not RGB values.
The November 1996 CL-GD5446 Technical Reference Manual sections
4.9-4.13 specify pixel-mask lookup and RGB palette transactions.
Existing tests cover register readback and indexed color expansion,
but do not prove that the final host image matches the guest pixels.

The shared VGA scanout dirty query previously used the difference
between inclusive first and last byte offsets as its length. This
omitted the last byte, including when the final byte alone occupied
a new dirty page or wrapped to offset zero. The redraw path now
queries the complete byte span and splits it at the VRAM boundary.
It does not change the palette, BitBLT engine, VGA ROM or driver.
The standalone scanout unit test covers single-byte ranges,
page boundaries and exhaustive bounded wrap cases.

This correction can prevent stale scanout pixels, but it does not
establish the cause of the AOL palette corruption. For a fresh
reproduction, compare the host screenshot, actual VRAM indices,
palette entries, mask, HDR, SR07 and GR05 before and after the
color change. If the indices differ, investigate BitBLT and
CPU memory writes; if only RGB lookup changes, investigate DAC
and driver palette realization. A full redraw that corrects the
image implicates scanout invalidation rather than stored colors.

Reference: https://bitsavers.org/components/cirrusLogic/_dataSheets/385446-002_CL-GD5446_Technical_Reference_199611.pdf

Windows 98 Cirrus legacy identifier
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Microsoft's Hardware Design Guide for Windows 95, Appendix B,
Table B.8, assigns PNP0905 to Cirrus Logic VGA and PNP0900 to
VGA-compatible displays. A reported *PNP0905 identifier alone
does not establish that an ISA card is present. Distinguish a
driver matching ID from an independent device instance in
HKLM\Enum\ROOT, HKLM\Enum\PCI or another enumerator branch.
A persisted ROOT record can remain after hardware changes;
it does not prove current firmware enumeration.

The GD5446B's PCI identity is 1013:00B8 and its VGA-compatible
I/O and A0000h-BFFFFh aperture belong to the same card.
Do not disable those ranges to hide a presumed second adapter.
The current PIIX ACPI generator has no PNP0905/PNP0900 VGA
device declaration. The pinned SeaBIOS fixed PnP nodes describe
PCI/ISA buses, PIC, DMA, PIT and RTC only; its built-in VGA ROM
header has a zero PnP expansion-header pointer. A custom option
ROM or different installed firmware still needs verification.

The fw_cfg/pci-vga/no-legacy-hid QTest checks that the GD5446B
configuration's serialized DSDT contains neither ID in EisaId
integer or NUL-terminated string form. It complements the
existing PCI single-identity and firmware VGA identity tests;
it is a byte-level guard, not a guest AML enumeration test.

For the reported AOL color fault, inspect the Windows registry
read-only: record the exact Enum instance path, HardwareID,
CompatibleIDs, Driver and ConfigFlags if present, and follow
Driver to HKLM\System\CurrentControlSet\Services\Class\Display
to identify the selected INF section and driver files. Record
whether Device Manager shows two display instances and their
resource/status entries. Do not delete registry entries or
switch ACPI mode without an authorized disposable guest copy.
A duplicate active device is a hypothesis, not a confirmed cause.

Reference: https://www.bitsavers.org/pdf/microsoft/windows_95/Hardware_Design_Guide_for_Windows_95_1994.pdf
(Table B.8, printed page 296).

Shared virtual display driver (VxD)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The DirectX 6 file list (Q190929) contains CIRRUS.VXD alongside the
CIRRUS and CIRRUSMM driver files, but does not prove that both packages
load the same VxD. Check the actual Windows 98 INF AddReg/CopyFiles
sections, installed display class registry values (including
``minivdd`` if present), Device Manager and file versions before
assigning the pairing. A present file is not necessarily loaded.

The Windows 95 DDK VDD_Register_Virtual_Port service describes
switching the memory controller between packed-pixel and planar VGA
states and trapping accelerator ports. This is a distinct compatibility
path from GDI drawing. On Windows 98, test full-screen DOS switching,
windowed planar DOS graphics, and repeated return to the desktop with
the same installed adapter driver. Record bank, palette, cursor,
BitBLT status and display mode before and after a transition. The
GD5446B qtest ``/display/pci/cirrus-gd5446b-vdd-context`` covers
the SR07 packed/planar transition, both bank aliases, plane-selective
writes and VRAM preservation without any Microsoft binaries. It does
not execute a VxD or exercise CPU I/O trapping.

* https://techshelps.github.io/MSDN/WIN95DDK/HTML/S282A.HTM
* https://techshelps.github.io/MSDN/WIN95DDK/HTML/S27F2.HTM
* https://learn.microsoft.com/en-us/windows-hardware/drivers/stream/video-port-based-capture

PCI bus enumeration (PCI.VXD)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Windows 98's PCI bus enumerator and Configuration Manager can access
PCI configuration space and coordinate resource assignment. Legacy
VGA I/O and memory windows on the GD5446 are compatibility decodes of
the same PCI function, not an ISA device. PCI vendor/device 1013:00b8,
class 030000, and the resident PCIR option ROM identity must agree.
Revision B repurposes SR17[5:4] as reserved bits and SR17[3] as a
subsystem-ID write enable; do not infer ISA attachment from those bits.

The hardware-oriented ``pc`` machine enables PCI-controlled legacy
decoding for the GD5446 family. Older compatibility profiles retain
their historical decode defaults. The firmware regression compares
PCI BIOS enumeration and BAR0 reads against configuration mechanism
1 (CF8/CFC), then clears PCI_COMMAND.IO through INT 1Ah and checks
that the VGA sequencer port stops responding until restored. It also
checks the sole VGA function and resident ROM identity. Run it against
the built firmware, for example::

    python3 roms/seabios/scripts/test-pci-routing.py --vga-identity \\
        --vga-model gd5446b-pci --qemu /path/to/qemu-system-i386 \\
        --bios /path/to/bios.bin

This tests the firmware/device contract, not execution of PCI.VXD.
Compare the Windows Device Manager PCI hardware ID and resources with
the guest-visible configuration registers. Do not assign a fictitious
VGA IRQ to fix PCI steering; GD5446B reports no PCI interrupt pin.
Microsoft documents configuration access and IRQ steering separately
in KB Q140730 and Q182604:

* https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/140730
* https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/182604

Configuration Manager (CONFIGMG.VXD)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The Windows 9x Configuration Manager coordinates enumerators and
resource arbitrators. Compare PCI configuration space, PCI BIOS
services, motherboard PnP nodes, and (when present) ACPI AML rather
than inferring device identity from its legacy I/O addresses.

The experimental SeaBIOS runtime PnP interface is opt-in and is not
published when ACPI is present. Its fixed motherboard nodes depend on
the realized QEMU inventory in ``etc/isa-pnp-core-v1``. The PCI root
node reserves CF8-CFF; the ISA root does not claim the entire I/O
space. The Cirrus expansion card must be enumerated through PCI, not
invented as another motherboard PnP node. This follows the Plug and
Play BIOS Specification 1.0A sections 4.1, 4.2 and 4.5.2.

The firmware regression suite now checks the PCI root resource
descriptor in the same boot as GD5446B PCI enumeration, including
invalid current/boot control flags and a segment-crossing output
buffer. Run with a ROM built using CONFIG_PNPBIOS_RUNTIME=y::

    python3 roms/seabios/scripts/test-isa-pnp.py \\
        --qemu /path/to/qemu-system-i386 --bios /path/to/bios.bin

This is not a Windows driver execution test. ACPI resource methods
(_CRS, _PRS, _PRT), PCI IRQ routing and optional ESCD storage need
separate checks; do not enable runtime PnP alongside ACPI just to
make another device visible. On an existing guest, inspect Device
Manager by connection and resources, and the hardware enumeration
registry keys without deleting entries or modifying the disk image.

References:

* https://www.osdever.net/documents/PNPBIOSSpecification-v1.0a.pdf
* https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/140730
* https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/262557
* https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/195218

Do not change PCI or CRTC identity merely to force a particular driver.
Verify register semantics against the appropriate chip manual before
extending hardware support. No Microsoft driver binary is required by
the emulator build or these tests.

References (archived Microsoft KB articles):

* https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/140237
* https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/188481
* https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/234854
* https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/143327
* https://jeffpar.github.io/kbarchive/kb/190/Q190929/


Windows 98 keyboard identification
----------------------------------

The desktop PC creates an ISA i8042-compatible motherboard controller
with a PS/2 keyboard and auxiliary mouse. The keyboard reports MF2
identity AB 83 (AB 41 with controller translation enabled). ACPI
advertises PNP0303 with I/O ports 60h and 64h and the configured
keyboard IRQ (1 by default). The Windows 98 description Standard
101/102-Key or Microsoft Natural Keyboard is a shared compatibility
driver name, not evidence of a particular physical keyboard or an
enumeration failure (Microsoft KB Q183318).

The IBM PS/2 Model 50/60 Technical Reference, keyboard chapter,
pages 6-26 through 6-28, specifies that F5/F6 retain the LED state
and a new command cancels an unfinished ED or F3 option transaction.
The PS/2 keyboard implementation now preserves those behaviors.
The i8042 identification regression checks raw and translated IDs,
command interruption, scan-code defaults and reset acknowledgment.
The F3 repeat rate is still acknowledged without a guest-controlled
typematic timer; scan-code set 3 key-type commands are also incomplete.
This is an MF2 compatibility model, not a named Microsoft or IBM
keyboard firmware image.

References:

* https://www.ardent-tool.com/docs/pdf/ps2_50-60_techref_ch6_keyboard.pdf
* https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/183318


CMOS shutdown and resume codes
------------------------------

The hardware-oriented ``pc`` profile enables the RTC's
``strict-shutdown-code`` property. The Motorola MC146818A RESET input
does not clear CMOS RAM. The firmware, rather than the RTC device,
consumes the PC/AT shutdown byte at index 0Fh, including OS-written
05h and 0Ah return-vector requests. QEMU reserves FEh as its virtual
S3 wakeup convention: strict mode writes it during a wakeup reset,
not at suspend entry, and clears a stale FEh on an ordinary cold
reset. Historical machine profiles retain their previous behavior.
Snapshot-load reset does not rewrite the strict-mode shutdown byte.

The RTC qtests under ``/rtc/shutdown-code`` cover strict and legacy
reset behavior and the PIIX4 S3 wakeup path. They do not execute
SeaBIOS's return-vector handler; end-to-end firmware restart and
Windows 98 APM behavior require separate validation.

References: Motorola MC146818A technical data, RESET input; IBM
PC AT Technical Reference (March 1984), shutdown status byte.


System board resources
----------------------

Windows 98 may label PNP0C01 as System board or System board extension,
and PNP0C02 as Motherboard resources. These are resource descriptions,
not additional physical boards. The i440FX/PIIX PC has a PCI host
bridge and ISA bridge; expansion devices retain their own identities.
Do not assign legacy VGA ranges or PCI BARs to a fictitious system
board. Check the actual hardware ID and resource list in the guest.

The hardware-oriented ``pc`` machine now reserves System Control Port A
(92h, one I/O byte) with a PNP0C02 ACPI node named SCTA. The port
controls fast A20 and reset. Only the realized port92 device emits
the resource, so disabling the default i8042 also omits it under the
current board wiring. Compatibility profiles retain the old AML;
``-global port92.acpi-reserve=off`` disables only the reservation,
not the hardware. No new PNP0C01 device is synthesized.

The fw_cfg board-port92 tests compare the AML resource descriptor with
actual I/O decode, including the disabled and compatibility cases.
This does not change non-ACPI PnP BIOS enumeration.

References:

* https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/250534
* https://kernel.org/doc/html/v6.5/PCI/acpi-info.html


Intel 440FX chipset identity
----------------------------

Intel's VS440FX Technical Product Specification (281812-003,
October 1996, section 1.7) describes the 82440FX PCIset as the
82441FX PMC, 82442FX DBX, and 82371SB PIIX3. The DBX is a companion
data-path chip, not an independently enumerable PCI function.
Its modeled behavior belongs to the host-bridge implementation.

The hardware-oriented ``pc`` profile defaults to the 82441FX PCI
host bridge (8086:1237) and PIIX3 ISA/IDE/USB functions
(8086:7000/7010/7020). When ACPI is enabled, QEMU adds the PIIX4
power-management function (8086:7113) at function 3 of the same
slot. This is a compatibility extension, not an authentic 82371SB
function. The explicit ``x-south-bridge=piix4`` choice is a different
southbridge configuration and does not turn the FX PMC into a BX.

To examine the original chipset's PCI topology, use a separate
test guest with::

    -M pc,x-south-bridge=piix3,acpi=off,usb=on

This disables the ACPI extension, including the virtual PM1 control
port used by the current SeaBIOS APM power-off implementation.
It is not a complete recreation of an Intel VS440FX motherboard
and does not guarantee authentic APM behavior. Do not change ACPI
mode on an existing Windows 98 installation merely to change the
displayed chipset name. Windows may have selected different hardware
enumeration paths at setup time.

The piix-config qtests check the PMC and PIIX3 function identities,
absence of an extra DBX PCI function, and the conditional PIIX4 PM
function before and after reset. Remaining work includes the PMC
Turbo Reset Control register (PCI offset 93h), DBX buffering and
the board-level reset signal topology. Intel 290549-001 section 3.2.26
recommends using PIIX3 I/O port CF9h for hard reset on this pairing.

References:

* https://www.infania.net/misc/moboarchive/Intel/VS440FX_28181203.pdf
* https://www.bitsavers.org/components/intel/_dataSheets/290549-001_440FX_PCIset_82441FX_82442FX_Prelim_199605.pdf


440BX host-bridge register storage
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The experimental AGP-disabled ``pc-i440bx`` profile reports 8086:7192
and uses PIIX4-family southbridge functions rather than mixing PIIX3
with a PIIX4 PM function. The current PIIX4 implementation is not a
separately validated 82371EB stepping model. Do not change 82441FX
identification to 82443BX without selecting the distinct BX machine.

Intel 82443BX datasheet 290633-001, Table 3-1 and sections 3.3.8,
3.3.27 and 3.3.38, specifies the eight-byte BIOS scratchpad at D0h-D7h
and the master latency timer at 0Dh. The scratchpad now accepts byte,
word and dword accesses and clears at reset. The latency timer retains
bits 7:3 and clears at reset; no cycle-level arbitration is modeled.
The Intel-reserved 71h byte and suspend refresh register 7Bh-7Ch
report their documented reset values (1Fh and 0038h). The latter is
still read-only in this model: programmable suspend refresh remains
unimplemented. No AGP aperture or new PCI device is synthesized.

Reference: https://media.digikey.com/pdf/Data%20Sheets/Intel%20PDFs/82443BX.pdf


440FX family data paths and audio investigation
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Intel 290549-001 (May 1996), sections 3.2 and 4.4, describes the
82441FX PMC and 82442FX DBX as the two cooperating host-bridge
chips. The PMC controls PCI and DRAM transactions, while DBX
provides the data path and buffering. The original I/O companion
is the 82371SB PIIX3. This combination is not specific to Venus:
Intel AP440FX, DB440FX and PD440FX specifications, section 1.7,
also identify these components. Board-specific memory population
and audio devices must not be inferred from the common chipset.

In the current source, hw/pci-host/i440fx.c owns PMC configuration
and memory mappings. Its native PCI identity is 8086:1237; do not
create a fictitious independently enumerable 82442FX function.
The strict timing policy includes the following configuration
registers:

* 0Dh MLT: master latency timer.
* 53h DBC: DBX buffer control (reset 80h).
* 58h DRAMT: DRAM timing.
* 70h MTT: multi-transaction timer.
* 71h CLT: CPU latency timer.

The strict native PMC now realizes a non-PCI child named ``dbx``
(type ``i82442fx-dbx``). DBC remains at PMC offset 53h with reset
80h and all eight bits writable. The child receives the value on
realization, config writes (including overlapping word/dword
writes), reset and migration post-load. Read-only QOM properties
expose DBC and its eight bit selections (DTE, CPIE, UWPIO, DTD,
CPWE, PDPE, BWCE, RAWE). DTD reflects the raw timer-disable bit;
the preliminary datasheet has a contradictory bit-4 polarity line.
No separate PCI function or extra firmware device is added.
The child is enabled by the existing native strict-timing policy;
legacy, versioned and derivative configurations keep their old
topology. Its derived state does not change the migration schema.

A host-side detected-error input on the DBX forwards the existing
row/severity event to the PMC error input when strict error
reporting is enabled. The PMC retains the status latches, SERR#
gating and legacy injection interface. No synthetic memory faults
are generated, and real ECC generation/checking is not yet wired.

These fields still provide configuration state, not a timed
PCI arbiter or DBX transaction queue. The datasheet's section 4.4
describes arbitration and allocation of bus bandwidth; register
readback alone does not demonstrate those behaviors.

For ISA audio, follow the actual path from main memory through
the PMC/DBX and PIIX3 integrated DMA controllers to the SB16
DSP and mixer. In QEMU the ISA DMA transfer implementation is
hw/dma/i8257.c; audio transfer and host backend pacing are in
hw/audio/sb16.c. Distinguish guest DMA byte position, terminal
count, completion interrupt and host audio frame acceptance.
Compare those events before attributing dropouts to the host
bridge. Do not impose an arbitrary PCI or DRAM delay on ISA
audio callbacks, or infer physical amplifier gain from chipset
bandwidth. A real transaction-timing implementation would need
a shared arbitration model and deterministic multi-device tests.

References:

* https://www.bitsavers.org/components/intel/_dataSheets/290549-001_440FX_PCIset_82441FX_82442FX_Prelim_199605.pdf
* https://www.elhvb.com/mboards/intel/files/1990s/TechnicalProductSpec/AP440FX.PDF
* https://www.infania.net/misc/moboarchive/POWER_UTILS/cd4/intel/28297101.pdf
* https://bitsavers.org/components/intel/_dataSheets/282952-001_PD440FX_Motherboard_Tech_199704.pdf

440FX deturbo and auxiliary configuration
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The canonical ``pc-i440fx`` desktop uses the native PMC's
``strict-timing-config`` policy. Intel 290549-001 sections 3.2.12
and 3.2.14 define DETURBO (52h) as an eight-bit counter setting
and AXC (54h) as two writable bits: RAS precharge selection
(bit 7) and lower memory-address buffer drive strength (bit 1).
Both registers reset to zero. Reserved AXC bits read zero and
ignore writes; migrated strict state is normalized to the same mask.
The adjacent DBX control register retains its independent state.

These changes implement configuration storage and reset behavior,
not BPRI# pipeline stalls, cache disabling, electrical drive
strength or cycle-accurate DRAM timing. The deturbo mode enable and
reset requests in TRC (93h) remain separate unimplemented work.
Do not infer a slower CPU from writing the counter alone.
The strict masks are applied only to native 82441FX devices;
generic compatibility and the distinct 82443BX remain unchanged.

Reference: Intel 440FX PCIset, 82441FX and 82442FX,
May 1996, order 290549-001, pp. 26-27.
https://www.bitsavers.org/components/intel/_dataSheets/290549-001_440FX_PCIset_82441FX_82442FX_Prelim_199605.pdf


Native 440FX power-management attachment
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Intel's VS440FX specification (281812-003, section 1.7) identifies
82441FX, 82442FX and 82371SB as the original chipset components.
The DBX has no independent PCI identity. PIIX3 functions 0, 1 and 2
remain the ISA bridge, IDE controller and optional UHCI controller.
Third-party PCI/ISA expansion cards are not chipset components.

The ``pc-i440fx`` desktop enables the PIIX3 ``native-apm``
property. With ``acpi=off``, PIIX3 itself now decodes byte I/O
ports B2h (APMC) and B3h (APMS). Both latch the last written byte,
reset to zero and have a dedicated migration subsection. With ACPI
enabled the existing PIIX4 PM function remains the sole owner of
these ports. Other PIIX profiles retain their existing defaults;
``-global PIIX3.native-apm=off`` restores previous non-ACPI decoding.

This implements only the native register storage portion of Intel
290550-002 sections 2.6.1 and 2.6.2. SMIEN, SMICNTL, SMIREQ,
STPCLK and board-specific ATX power-off still require implementation.
APM BIOS shutdown is not made functional solely by these latches.
The current ACPI default remains unchanged pending firmware and
guest validation. For chipset topology tests use
``-M pc-i440fx,x-south-bridge=piix3,acpi=off,usb=on``.

References:

* https://www.elhvb.com/mobokive/Archive/Intel/VS440FX_28181203.pdf
* https://www.bitsavers.org/components/intel/pci/290550-001_82371FB_82371SB_PCI_ISA_IDE_Xcelerator_199605.pdf


Experimental Intel VS440FX motherboard
---------------------------------------

The new ``pc-vs440fx`` machine is a distinct board-specific development
target, based on Intel Technical Product Specification 281812-003
(October 1996), rather than a rename of every 440FX-based machine.
It shares the current chipset and peripheral implementation with
``pc-i440fx``, but defaults to one CPU, 64 MiB RAM, PIIX3, ACPI off
and HPET off. RAM is limited to 8 through 256 MiB in 8 MiB increments;
actual paired SIMM population and row geometry are not yet enforced.
The temporary Pentium II CPU model is a P6-class surrogate, not an
authentic Socket 8 Pentium Pro implementation.

The board now places PIIX3 at PCI device 07h and permits root-bus
expansion only at 0Bh (J2F1), 0Fh (J2E1), 11h (J2D2) and 13h (J2D1),
as specified in Table 11. Automatic placement uses those connectors
in ascending device order. Other root slots are reserved, including
unused functions of the integrated chipset. The firmware handoff
``etc/vs440fx-pci-layout`` contains a single version byte (1).
The matching SeaBIOS recognizes the relocated PIIX3 for $PIR and
PnP BIOS publication; its slot numbers 1-4 are virtual labels.
Both QEMU and SeaBIOS retain the existing virtual PIRQ rotation;
the physical board's INTx wiring has not been verified. ACPI must
remain off because the generic ACPI paths assume device 01h.
National
PC87308/87307 Super I/O, optional Crystal CS4236 audio, management
extension ASIC, authentic ATX/APM shutdown and board firmware are
unfinished. No retail board SMBIOS identity is fabricated. Existing
default add-in VGA/network/storage choices are representative, not
claimed to be soldered onto the Intel board.

Use ``-M pc-vs440fx`` for a new experimental test guest; use
``-M pc-i440fx`` for the established chipset machine. The ``pc``
alias remains with the established machine pending board validation
and a deliberate default selection. This preserves existing VM
configurations while enabling other 440FX-based boards to be modeled
independently.

Reference: https://www.infania.net/misc/moboarchive/Intel/VS440FX_28181203.pdf

Venus audio connectors and speaker jumper
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Intel TPS 281812-003 sections 1.9 and 1.11 describe two separate
audio paths. The optional motherboard CS4236 codec drives the rear
line output; the POST speaker (onboard or external) does not receive
codec audio. Section 1.11.9.8 describes front-panel connector J10H1
pins 26-27: removing the jumper disconnects the onboard speaker and
allows an external speaker connection.

The ``pc-vs440fx`` machine exposes ``pcspk-jumper=on|off``, default
on. Off disconnects the standalone motherboard audio voice from
the PIT-generated signal without changing port 61h gate/data or
timer readback, refresh or NMI behavior. A separately attached
SB16 ``pcspk-in=on`` cable still receives the external speaker
signal. The generic PC defaults remain unchanged. For example::

    -M pc-vs440fx,pcspk-jumper=off -audiodev none,id=snd -device sb16-ct2230,audiodev=snd,pcspk-in=on

Do not configure ``pcspk-audiodev`` together with that cable;
the source permits only one backend owner. The jumper is immutable
machine configuration, not a migrated guest register. Reset does
not change it.

The optional CS4236 subsystem remains unimplemented. The published
preferred resources (section 1.9) are SB-compatible base 220h,
IRQ5/DMA0, WSS base 534h, IRQ9/DMA1, and MPU base 330h sharing
IRQ5. Its control range is FF0h-FFFh. These are not the CT2230
resource defaults. The codec has CD audio J1E2, wavetable J1E1
and telephony J1F1 inputs/connectors, and rear line-in, line-out
and microphone jacks. No speaker-level power rating is inferred
from the line output; the CT1740 amplifier specifications do not
apply to Venus. A CS4231A or SB16 is not a substitute identity for
the missing CS4236.

Reference: https://www.elhvb.com/mobokive/Archive/Intel/VS440FX_28181203.pdf
(sections 1.9, 1.11.1-1.11.3, 1.11.9.8, 1.11.10).

Legacy XFree86 Cirrus acceleration
---------------------------------

SuSE Linux 6.4 shipped XFree86 3.3.6. Its XF86_SVGA generation uses
legacy MMIO and host-source monochrome BitBLTs for accelerated glyphs.
An October 2026 upstream QEMU report by Christian Quante demonstrated
corruption and timeout loops with the same driver in SuSE Linux 7.0.
The fork already handles DWORD-padded glyph source rows. Legacy MMIO
coalescing now excludes GR2A and GR31 (B8012h and B8040h) so START and
autostart cannot be deferred past framebuffer source writes. Revision A
mirrors the register page; its entire 16 KiB MMIO window is excluded.
Other safe portions of the legacy window remain coalesced. The glyph
qtest exercises explicit START and autostart without an intervening
status read; it does not reproduce KVM coalescing or boot SuSE itself.

References:

* https://mail-archive.com/linuxers%40ilug-bom.org/msg04036.html
* https://lore-kernel.gnuweeb.org/qemu-devel/20261018050643.9288-6-christian@quante.one/T/


Dell AMD and ATI platform research
---------------------------------

Dell's Inspiron 1501 owner manual (chapter 14, page 131) identifies
AMD Turion or Sempron processors and the ATI RS485M/SB600 chipset.
The OptiPlex 580 setup guide identifies Phenom II, Athlon II or
Sempron processors and AMD 785G (RS880/SB710). These are distinct
platforms: an AMD CPU on an NVIDIA chipset, as in the OptiPlex 740,
does not imply AMD southbridge compatibility.

ATI announced SB600 in May 2006, before the AMD acquisition became
effective on October 25, 2006. The original chipset lineage and the
PCI vendor ID must be retained independently of later ownership.
See :doc:`../devices/amd-lineage` and :doc:`../devices/ati-lineage`.

The SB600 SMBus function is at 00:14.0 (PCI 1002:4385). AMD publication
46157, sections 5.1 and 5.2, describes its 16-byte I/O range, BAR at
10h and alternate configuration address at 90h, host enable at D2h
bit 0, and clock divider at I/O offset 0Eh. The default divider A0h
gives 103125 Hz for a 66 MHz A-Link clock. Divider FFh gives 64705 Hz
when rounded down to integer Hz.

The helper in ``hw/i2c/sb600-smbus.h`` implements BAR encoding,
valid enabled I/O base checking, and integer clock calculation.
It rejects zero dividers and out-of-range or unassigned port bases
as software policy. It does not implement configuration-space alias
writes, PCI resource allocation, bus transactions, interrupt routing,
or any registered SB600 device. The existing Intel SMBus controller
is not an SB600 identity. SB710 needs separate validation. No Dell
machine type or firmware image is supplied by this work.

References:

* `Dell Inspiron 1501 owner's manual
  <https://dl.dell.com/manuals/all-products/esuprt_laptop/esuprt_inspiron_laptop/inspiron-1501_owner%27s%20manual_en-us.pdf>`_
* `Dell OptiPlex 580 setup guide
  <https://downloads.dell.com/manuals/all-products/esuprt_desktop/esuprt_optiplex_desktop/optiplex-580_setup%20guide_en-us.pdf>`_
* `Dell OptiPlex 740 technical guide
  <https://i.dell.com/sites/content/business/solutions/engineering-docs/es/Documents/optiplex-740-technical-guidebook_la.pdf>`_
* `AMD SB600 BIOS Developer's Guide, publication 46157
  <https://www.amd.com/content/dam/amd/en/documents/archived-tech-docs/programmer-references/46157_sb600_bdg_pub_3_00.pdf>`_

DOS disk caching and SMARTDrive
------------------------------

Microsoft SMARTDrive 4.x/5.x is a guest DOS block-device cache; it is
not an ATA SMART service or the QEMU host block cache. Its cache and
optional double-buffering driver depend on correct guest XMS, BIOS
and controller behavior. See Microsoft KB Q82203 and the DOS 6.22
SMARTDRV help for version-specific behavior:

* https://jeffpar.github.io/kbarchive/kb/082/Q82203/
* https://www.infania.net/misc/dos622help/smartdrv.html

IDE state restoration decodes write-cache enable from ATA IDENTIFY
word 85 bit 5 (byte 170), rather than byte 85. This does not change the
migration stream or the guest's SMARTDrive configuration. It does not
flush dirty guest RAM or make a running DOS cache safe to discard.
For diagnosis on a disposable guest or snapshot overlay, compare a
fresh boot without SMARTDrive, then SMARTDRV /X (read caching only),
then the normal cache configuration. SMARTDRV /C flushes the DOS cache;
it is not a substitute for an orderly guest shutdown and safe host
storage settings. Do not use cache=unsafe to diagnose durability.

PIIX4 IDE compatibility decode
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The optional PIIX4 IDE strict-decode property implements the joint
PCI Command I/O enable and per-channel IDETIM bit 15 condition for
the legacy command and control port ranges. It shares the PIIX3
implementation. Reset disables both channels; writes to either
register and migration load recompute the port mappings. The bus-master
BAR continues to follow PCI I/O enable independently of IDETIM.

For a separate test guest::

    -M pc,x-south-bridge=piix4-isa -global piix4-ide.strict-decode=on

Existing defaults remain unchanged. The option also enables the
documented PIIX4 timing register masks. SeaBIOS initializes both
IDETIM words to compatible timing with decode enabled, and clears
PIIX4 UDMA control/timing before using its existing ATA path.
This does not implement electrical timing, UDMA negotiation, the
alternate primary drive-only channel topology, or a new ATA opcode.
Use matching properties on migration peers.

Reference: Intel 82371AB PIIX4, April 1997, sections 5.1.3,
5.1.10 and 5.1.12–13:
https://0x04.net/~mwk/doc/intel/82371ab.pdf

Pentium and PIIX3 numeric exception compatibility
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Intel 430HX and 430VX paired the P5 Pentium host bus with PIIX3
over PCI. The 440FX host bridge instead used the Pentium Pro
GTL+ host bus. The fork's pc-i440fx with a family-5 CPU is
therefore a synthetic compatibility configuration, not a
430HX or 430VX reconstruction. Neither a northbridge nor a
southbridge introduces the 1994 Pentium FDIV arithmetic erratum.

Intel 82371FB/82371SB section 2.5.4 specifies that a write to
port F0h negates IRQ13, but IGNNE# is asserted only when FERR#
is active. TCG previously set IGNNE unconditionally. Gate it
on the x87 exception summary bit and clear the latch when
FNCLEX or FNINIT clears the exception state. Environment
restoration clears the latch on the executing CPU, not
unconditionally on the BSP.

The system TCG regression pentium-piix3-ferr verifies CPUID,
PCI identity and legacy IRQ13 requests with no pending error,
an acknowledged pending error, FNCLEX and FNINIT. It exercises
the existing single-CPU PC FERR abstraction, not electrical
timing, XBCS gating or complete multiprocessor FERR routing.
No change to FDIV arithmetic, PCI identifiers, chipset defaults,
or guest disk data is made.

References:

* Intel 430HX PCIset, 82439HX TXC, order 290551-002,
  section 1.0:
  https://www.arl.wustl.edu/projects/archive/gigabitkits/References/SPC/430HX_TXC_Northbridge.pdf
* Intel 440FX PCIset, 290549-001, section 1.0:
  https://bitsavers.org/components/intel/_dataSheets/290549-001_82441FX_199605.pdf
* Intel 82371FB/82371SB, 290550-001, sections 2.5.4 and 3.8:
  https://www.alldatasheet.com/html-pdf/66091/INTEL/82371SB/9820/75/82371SB.html
