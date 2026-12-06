.. _Network_Emulation:

Network emulation
-----------------

QEMU can simulate several network cards (e.g. PCI or ISA cards on the PC
target) and can connect them to a network backend on the host or an
emulated hub. The various host network backends can either be used to
connect the NIC of the guest to a real network (e.g. by using a TAP
devices or the non-privileged user mode network stack), or to other
guest instances running in another QEMU process (e.g. by using the
socket host network backend).

Ethernet controller families
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The PC Ethernet devices are grouped by nominal hardware capabilities, not
by host backend or attachment bus:

* Legacy 10 Mb/s Ethernet: NE2000 ISA and PCI, Novell/Eagle NE2000,
  AMD PCnet-PCI II (including the Am79C970A profile) and LANCE.
  The 10BASE-T physical layer was introduced by IEEE 802.3i;
  legacy controllers may also represent coaxial or AUI hardware.
* Fast Ethernet (10/100 Mb/s): RTL8139, Intel PRO/100 (i8255x),
  AMD PCnet-FAST (Am79C971) and DEC Tulip. IEEE 802.3u introduced 100BASE-TX and other 100 Mb/s
  media.
* Gigabit Ethernet (10/100/1000 Mb/s): Intel e1000, e1000e and igb.
  IEEE 802.3ab defines 1000BASE-T.
* Paravirtual Ethernet: virtio-net and vmxnet3. These do not emulate
  a particular copper PHY; their link reporting follows their device
  interface specifications.

These groupings do not guarantee support for every medium, link mode,
or physical-layer timing behavior. Device-specific register semantics,
duplex and negotiation capabilities remain with the individual models.
A shared packet backend does not imply a shared PHY. Ethernet II
EtherType framing and IEEE 802.2 LLC/SNAP framing are also independent
of the nominal link rate; see :rfc:`894` and :rfc:`1042`.

For the historical IEEE amendments, see
`IEEE Ethernet Through the Years
<https://standards.ieee.org/beyond-standards/ethernet-50th-anniversary/>`_.

Physical Ethernet connectors
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Connector form and gender are independent of the Ethernet MAC, nominal
rate and host backend. For example, an 8P8C jack (commonly called RJ45)
can carry several different twisted-pair Ethernet standards. A BNC jack
on a 10BASE2 adapter connects to the male stem of a T-piece on a
50-ohm coaxial segment. An AUI DTE uses a female DA-15 connector
(often called DB-15), mating with a male transceiver or cable plug.
AUI is an interface to a medium attachment unit, not itself a particular
coaxial Ethernet medium.

The ``novell-ne2000`` ISA profile represents the Eagle 810-149-00X
assembly with its JP1-JP8 media selection jumpers:

* ``connector=bnc-f`` (default): BNC female, 10BASE2, jumpers 2-3.
* ``connector=aui-da15-f``: AUI DA-15 female, external transceiver,
  jumpers 1-2.

These are immutable board configuration choices, not additional guest
I/O registers or separate network backends. The default is an emulator
configuration choice, not a claim about the factory jumper setting.
Electrical signaling, coaxial termination, collisions and external
transceiver presence are not simulated by this property. Use the same
board configuration at both ends of migration. Generic NE2000 clones
do not acquire the Novell-specific jumper property.

The AMD Am79C970A supports an integrated 10BASE-T interface and AUI,
but the connectors fitted to a particular board depend on its design.
Do not infer a particular board connector from the controller alone.

References:

* `Eagle NE2000 assembly 810-149-00X jumper settings
  <https://stason.org/TULARC/pc/network-cards/E/EAGLE-TECHNOLOGY-Ethernet-NE2000-ASSY-810-149-00X.html>`_.
* `Centre for Computing History: Novell Ethernet Controller
  <https://www.computinghistory.org.uk/det/46118/Novell-Ethernet-Controller/>`_.
* `AMD Am79C970A data sheet, publication 19436
  <https://www.amd.com/content/dam/amd/en/documents/archived-tech-docs/datasheets/19436.pdf>`_.

Shared Ethernet controller silicon
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The AMD Am7990 LANCE and Am79C970A PCnet-PCI II are related but
not interchangeable chips. The SPARC ``lance`` device uses the
LANCE-compatible NCR92C990 core represented in the NCR89C100
SBus I/O chip; the PCI PCnet family uses the later register model.
They share packet and descriptor code.

The LANCE register address port has only two selector bits;
bits 15-2 read as zero. Its wrapper limits the guest-visible
register bank to CSR0-CSR3, including after loading a migration
stream produced by a version with a wider selector. PCI PCnet
retains its seven-bit selector and extended chip-ID registers.
The PCI vendor/device ID alone does not identify every PCnet
silicon revision.

The LANCE correction does not implement the NCR-specific
programmable interpacket gap, all reset and DMA differences,
or additional PCnet chip variants.

Reference: `SPARCclassic Engine OEM Technical Manual, Part Three:
I/O Chipset, April 1993, page 4-16
<https://www.bitsavers.org/pdf/sun/sparc/801-3137-10_SPARCclassic_Engine_OEM_Technical_Manual_Part_Three_IO_Chipset_Apr1993.pdf>`_.

AMD PCnet-PCI II board and compatibility models
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The unqualified ``pcnet`` device selects the AMD PCnet-PCI II-KT/2
reference adapter, also available as ``pcnet-pci-ii-kt2``.
Both inherit the Am79C970A controller profile. Use
``am79c970a-pci`` to select the controller without a named board,
or ``pcnet-generic`` for the previous generic PCnet behavior.

Existing configurations using ``-device pcnet`` or
``-nic user,model=pcnet`` must select ``pcnet-generic`` explicitly
if the old register and polling semantics are required. Migration
and saved-state restore across the profile change are not guaranteed.
The PCnet device names do not change the host network backend.
Physical media of the reference board are not separately modeled.

The named board uses a 64-word, 16-bit Microwire EEPROM model
(93C46-compatible, an emulator configuration choice). The initial
image is synthesized from the configured MAC and controller defaults,
not a dump of the original board. The 18-word configuration area
uses the AMD Table 11 byte checksum; address PROM accesses target
shadow registers. BCR19 provides serial access, validity and detection
status, and an immediate PREAD reload. Hardware reset reloads the
configuration; software reset preserves EEPROM state. The generic
and bare controller profiles retain their previous behavior.

Serial operation timings, PCI retries during PREAD, exact factory
configuration, EEPROM persistence across QEMU process restarts and
PCI configuration aliases are not modeled. The shared EEPROM helper
registers migration state, but cross-version migration is unverified.
See `AMD Am79C970A data sheet, publication 19436, Table 11 and BCR19
<https://www.amd.com/content/dam/amd/en/documents/archived-tech-docs/datasheets/19436.pdf>`_.

DOS network client compatibility
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Microsoft Network Client 3.0 for MS-DOS uses an NDIS 2 real-mode
adapter driver. AMD's PCnet driver is PCNTND.DOS (DriverName=PCNTND$).
NET.EXE starts the network client; it does not directly implement
the PCnet hardware interface. NETBIND.COM and NET.EXE can exercise
protocol binding, depending on the client configuration.

The Am79C970A profiles clear TXON and RXON on CSR0 STOP, as
specified in AMD publication 19436 (CSR0). The DOS-oriented qtest
checks STOP, STRT, CSR15 DTX/DRX and software reset without requiring
a proprietary guest binary. It does not prove NDIS binding or SMB
interoperability. The generic profile retains its legacy behavior.

For a guest test with an installed and licensed DOS network client,
use an isolated test network, check driver load and NET START,
then test IP configuration and a read-only share on an explicitly
configured legacy-compatible test server. Do not expose legacy SMB
to an untrusted network. Compare the same guest setup with
``pcnet`` and ``pcnet-generic`` to isolate model differences.

References:

* `AMD PCnet Family Network Driver Installation Guide
  <https://manualzilla.com/doc/5697941/pcnet%E2%84%A2-family---janich-and-klass>`_.
* `Microsoft KB Q128800, additional NDIS2 drivers for Network Client 3.0
  <https://www.infania.net/misc/kbarchive/kb/128/Q128800/index.html>`_.
* `AMD Am79C970A data sheet, publication 19436
  <https://www.amd.com/content/dam/amd/en/documents/archived-tech-docs/datasheets/19436.pdf>`_.

IEEE 802.3 LLC and NetBEUI framing
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Microsoft NetBIOS Frames (NBF), also called NetBEUI, uses IEEE 802.2
LLC over a local Ethernet segment. PCnet transports these bytes
without interpreting the upper-layer protocol. The IEEE 802.3 length
field counts LLC data, not Ethernet padding or FCS.

The Am79C970A profiles implement CSR4 APAD_XMT (bit 11) for short
transmissions using the generated-FCS path. Padding consists of zero
octets and does not change the length field. ASTRP_RCV (bit 10)
strips padding and FCS from complete received frames with a length
field below 46; the receive descriptor count reflects the delivered
bytes. Ethernet II and length fields of 46 or more are not stripped.
The explicit guest-supplied FCS diagnostic path and physical CRC
timing remain incomplete.

The DOS-style descriptor qtests use the NetBIOS multicast address
03:00:00:00:00:01 and LLC SAP F0 with promiscuous mode disabled.
They cover the programmed hash filter, short-frame padding and
stripping, the length-46 boundary and an Ethernet II control case.
These are synthetic framing checks, not a complete NBF session.

Use a private Ethernet segment (for example, paired socket backends)
for guest-to-guest NBF testing. An IP-oriented user-mode NAT backend
is not a transparent NetBEUI bridge. Generic PCnet behavior remains
unchanged.

References:

* `AMD Am79C970A data sheet, publication 19436, Automatic Pad Stripping
  and CSR4 <https://www.amd.com/content/dam/amd/en/documents/archived-tech-docs/datasheets/19436.pdf>`_.
* `Microsoft RFC 2097, NetBIOS Frames Control Protocol
  <https://www.rfc-editor.org/rfc/rfc2097.html>`_.

PCI interrupt sharing on PCnet
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Windows 95 OSR2 and Windows 98 display an IRQ Holder for PCI
Steering for an IRQ reserved for PCI mode. The holder is not a
separate interrupt source (Microsoft KB Q182604). Several PCI
devices may share a level-triggered IRQ.

For the Am79C970A profiles, CSR4 UINT (bit 6) remains an interrupt
cause until acknowledged with a write-one-to-clear or reset/STOP.
CSR0 IENA masks delivery without discarding this pending status.
CSR0 INTR continues to report the pending cause.

The PCnet qtests exercise four NICs sharing IRQ10 through distinct
PIIX PIRQs and through one shared PIRQ. They check repeated route
writes, moving an active route to IRQ11 and back, acknowledgment of
individual peers, and interrupt masking and reenabling. They do not
execute Windows drivers or validate the BIOS routing table.
See AMD publication 19436, CSR0 and CSR4, and
`Microsoft KB Q182604 <https://helparchive.huntertur.net/document/105286>`_.

Windows TCP/IP and initialization DMA
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

VTCP.386 implements TCP/UDP transport above the Windows 9x NDIS
adapter path. It is not an AMD hardware driver. Incompatible
Windows for Workgroups TCP/IP binaries can also cause Windows
95/98 TCP/IP failures (Microsoft KB Q140903).

A PCnet initialization-block DMA failure now leaves the controller
stopped, with MERR set and IDON clear. A combined INIT/STRT write
does not start the engines after a failed fetch. The previous
station address and ring configuration are not replaced by failed
DMA data. Software may acknowledge MERR and retry INIT with a
valid block. This applies to the shared core, including generic
models, because failed DMA cannot supply valid configuration data.

The tests exercise the named PCI II board in styles 0 and 2, with
MERR masked and unmasked, and verify subsequent successful INIT.
The failure mapping is an emulator approximation, not cycle-accurate
PCI master-abort or parity-error handling. These qtests do not load
VTCP.386 or verify the Windows TCP/IP stack.

References:

* `Microsoft KB Q140903
  <https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/140903>`_.
* `AMD Am79C970A data sheet, publication 19436, initialization and CSR0
  <https://www.amd.com/content/dam/amd/en/documents/archived-tech-docs/datasheets/19436.pdf>`_.

Ethernet MTU and transmit babble
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The standard untagged Ethernet payload MTU is 1500 bytes; the
14-byte Ethernet header and four-byte FCS make the frame 1518
bytes. This is independent of PCnet's internal staging allocation
and descriptor buffer sizes. The controller does not fragment
IP packets or negotiate a path MTU.

The Am79C970A profiles now latch CSR0 BABL when a non-loopback
transmission exceeds 1518 bytes including any generated FCS.
CSR3 BABLM masks interrupt delivery, not the pending status.
The status is cleared by write-one-to-clear, STOP or reset.
The emulator reports the condition at frame completion, without
truncating the frame or changing descriptor completion semantics.
This is not a cycle-accurate MAC timeout, VLAN capability claim,
or a new receive-side maximum; internal loopback and the generic
profile are unchanged. Backend frames remain FCS-free in the
ordinary generated-FCS path.

The MTU qtests cover 1514/1515-byte transmit buffers with generated
FCS, 1518/1519-byte buffers with generation disabled, styles 0
and 2, BABL masking, acknowledgement and a subsequent normal
transmit. They test controller status rather than backend
delivery or guest TCP/IP path MTU discovery.

Reference: `AMD Am79C970A data sheet, publication 19436, CSR0 BABL
and CSR15 DXMTFCS
<https://www.amd.com/content/dam/amd/en/documents/archived-tech-docs/datasheets/19436.pdf>`_.

Legacy SSL/TLS payload integrity
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Internet Explorer's historical 40-bit export cipher capability is
a property of the guest SSL/TLS provider, not the Ethernet NIC.
RFC 2246 documents the historical export suites; RFC 9325 prohibits
their negotiation in modern TLS. Neither the PCnet controller nor
the ordinary user-network TCP forwarding path should reinterpret
cipher suites or change encrypted payload bytes.

The Am79C970A profiles generate the complemented reflected Ethernet
CRC in little-endian byte order when synthesizing an FCS for host
receive or generated-FCS loopback. Other profiles retain previous
behavior. This does not validate an original wire FCS removed by a
backend, and guest-supplied diagnostic FCS handling remains incomplete.

The qtests use deterministic SSL 3.0 and TLS 1.0 record-shaped byte
fixtures split across transmit and receive descriptors, comparing
the exact bytes, FCS and receive count. These are not valid TCP
sessions or cipher negotiations, and enable no legacy cryptography.

References: `RFC 2246 <https://www.rfc-editor.org/rfc/rfc2246.html>`_,
`RFC 9325 <https://www.rfc-editor.org/rfc/rfc9325.html>`_.

x86 TCG port input and MMIO
~~~~~~~~~~~~~~~~~~~~~~~~~~

The x86 INS translator previously performed a zero store to the
destination before reading the port. This could issue an extra MMIO
register write, or modify RAM before the actual input. Both x86
translator variants now probe the destination write access (including
a crossed page) without writing data before the port read. This
retains the emulator's pre-I/O fault checking; it is not a claim
that all physical x86 processors have identical exception ordering.

The i386 system TCG test ``pcnet-ins`` maps the named PCnet board's
I/O and MMIO BARs and transfers an APROM word to CSR4 via INSW.
An unintended zero write would close the PCI II EN124 first-write
latch before the intended value arrives. The test also checks
forward and backward REP INSW, zero count and register updates.
No network peer or guest Windows driver is required.

Reference: `Intel 80386 Programmer's Reference Manual, INS
<https://pdos.lcs.mit.edu/6.828/2016/readings/i386/INS.htm>`_.

GIF payload and loopback FCS integrity
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

GIF89a is a binary stream; its data sub-blocks and trailer must
survive Ethernet transport unchanged. The Am79C970A loopback path
with DXMTFCS set and ADD_FCS clear now checks the supplied FCS
using the reflected CRC residue of the entire frame. It no longer
reads beyond the supplied frame or appends another FCS merely
because the supplied frame is short. The generic and FAST paths
retain their previous behavior.

Three qtests carry a complete 43-byte GIF89a fixture in a synthetic
Ethernet payload split across two receive descriptors. They compare
every byte, the descriptor count, the receive status and an adjacent
sentinel byte for generated, valid supplied and invalid supplied FCS.
These are NIC loopback tests, not HTTP downloads or GIF decoder tests.

References: `GIF89a specification
<https://giflib.sourceforge.net/gifstandard/GIF89a.html>`_
and `AMD Am79C970A data sheet, CSR15 DXMTFCS
<https://www.amd.com/content/dam/amd/en/documents/archived-tech-docs/datasheets/19436.pdf>`_.

AMD PCnet-FAST
~~~~~~~~~~~~~~

The ``am79c971-pci`` device is a distinct controller profile using the
shared PCnet descriptor and packet engine. It has PCI ID 1022:2000,
PCI revision 21h and internal part ID 2623h. The modeled chip
version is 1. BCR32-35 expose the MII management interface.

The integrated PHY at address 31 reports only 10BASE-T capabilities.
The default external PHY at address 0 uses a simplified DP83840
10/100BASE-TX management-register model. It can be omitted with
``external-phy=off``. The PHY address and register fields are
independent; other PHY addresses return FFFFh on reads.

This is a silicon profile and synthetic board configuration, not a
replica of a named commercial adapter. The PHY register model does
not implement exact negotiation timing, port-manager interrupts,
all vendor-specific PHY registers, electrical power states, or
100 Mb/s SRAM/FIFO timing. Internal PHY identity registers are
currently incomplete. Use matching board configuration for migration.

Reference: `AMD Am79C971 PCnet-FAST datasheet, publication 20550 Rev E,
May 2000 <https://www.amd.com/content/dam/amd/en/documents/archived-tech-docs/datasheets/20550.pdf>`_,
PCI configuration, CSR88/89, BCR32-35 and Appendix E.

PC Card and CardBus controller reuse
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Controller silicon, package, operating mode, bus wrapper and board
identity are independent. The Am79C961A PCnet-ISA II supports a
16-bit PC Card interface in the 144-pin TQFP package via its
PCMCIA_MODE pin; the 132-pin PQFP package does not. Its PC Card
mode uses local packet memory and programmed I/O or shared memory,
not the PCI bus-master interface of PCnet-PCI.

The historical Linux pcnet_cs driver supports NE2000-compatible
PC Cards; its name alone does not establish AMD PCnet silicon.
ASIX AX88190 and DL10019 cards have chip-specific differences.
CardBus is a separate 32-bit PCI-derived interface; the DEC
Tulip-compatible Xircom CardBus adapter is an example.

The Intel 82092AA bridge in this fork implements 16-bit PC Card,
not CardBus. Its I/O callbacks pass the actual byte or word card
transaction width to the device. In an 8-bit window a host word
access is split into two byte transactions; in a 16-bit window
it remains one word transaction. This enables a future Ethernet
wrapper to distinguish byte-wide registers from packet data ports.
It does not itself add an Ethernet PC Card or emulate a CardBus
bridge. Common-memory callbacks also preserve the requested byte
or word width; attribute memory remains byte-addressed. This does
not yet model every ExCA memory-window width or timing selection.

References:

* `AMD Am79C961A PCnet-ISA II, publication 19364 Rev D
  <https://www.amd.com/content/dam/amd/en/documents/archived-tech-docs/datasheets/19364.pdf>`_,
  pages 40-43 (PCMCIA mode).
* `Linux historical pcnet_cs driver
  <https://kernel.googlesource.com/pub/scm/linux/kernel/git/ralf/linux/+/refs/tags/linux-2.3.99-pre7/drivers/net/pcmcia/pcnet_cs.c>`_.
* `Linux historical Xircom CardBus driver
  <https://kernel.googlesource.com/pub/scm/linux/kernel/git/ralf/linux/+/refs/tags/linux-2.3.99-pre7/drivers/net/pcmcia/xircom_tulip_cb.c>`_.

Noteworthy NWCOMB01 Ethernet/modem research
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Toshiba's T2400CS/CT accessory catalog lists NWCOMB01/T as a
14,400 bps XJack Ethernet/modem PC Card. The archived Megahertz
driver package lists the hardware identifier
``PCMCIA\\NOTEWORTHY-ETHERNET/MODEM_COMBO-798C`` and separate
network and modem interfaces. The same package supports the
Megahertz EM1144 and XJEM1144 family and contains MFMHZ.INF,
NETMHZ.INF, MDMMHZ.INF and MHZC92.VXD.

The Linux smc91c92_cs driver identifies related Megahertz
EM1144T and XJEM1144/CCEM1144 products. This makes the SMC
LAN91C9x family a strong Ethernet-controller candidate, not a
verified NWCOMB01 chip marking. The exact controller revision,
modem DSP, UART implementation and retail CIS are unknown.
The existing LAN91C111 model is a later controller with a
different revision register and 8 KiB packet-buffer model;
do not merely rename it as a LAN91C92 or LAN91C94.

A future combination card needs a single physical PC Card
with separate network and serial functions, card-specific
configuration registers, I/O decode and interrupt arbitration.
CISTPL_LONGLINK_MFC (06h) is the standard multifunction CIS
link tuple; its presence in the original NWCOMB01 CIS has not
been verified. Keep the card's actual CIS and configuration
layout distinct from any reconstructed test profile.

References:

* `Toshiba T2400CS/CT accessory catalog
  <https://conventionalmemories.com/Toshiba/TECHaccess/tech2hpp.htm>`_.
* `Archived Megahertz driver inventory
  <https://www.driverguide.com/driver/detail.php?driverid=95495>`_.
* `Linux smc91c92_cs driver
  <https://sources.debian.org/src/linux/3.16.7-ckt9-2/drivers/net/ethernet/smsc/smc91c92_cs.c>`_.
* `PCMCIA Programmer's Guide, CIS definitions
  <https://pcmcia-cs.sourceforge.net/ftp/doc/PCMCIA-PROG-4.html>`_.

PCI and PCI Express attachment
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Conventional PCI models include NE2000 PCI, PCnet, RTL8139, PRO/100,
Tulip and e1000. The e1000 (82540EM) is a PCI 2.2 controller;
the 82544GC and 82545EM also support PCI-X 1.0a in hardware
(Intel 8254x developer manual, section 1.3.1). QEMU currently
models these three devices in conventional PCI mode, not PCI-X.
The e1000e and igb models are PCI Express devices.

Use ``x-strict-nic-bus=on`` to validate Ethernet controller
attachment. PCIe-only NICs require a PCIe bus. Conventional-only
NICs require a conventional bus or a root-complex integrated
endpoint on a PCIe root bus. Dual-interface models remain eligible
for either bus. The property defaults to off for compatibility.

For example, on a q35 machine::

    -device pcie-root-port,id=rp,chassis=1,slot=1
    -device e1000e,bus=rp,x-strict-nic-bus=on

A conventional PCI NIC can instead use a PCIe-to-PCI bridge::

    -device pcie-pci-bridge,id=br,bus=pcie.0
    -device e1000,bus=br,x-strict-nic-bus=on

This validates the logical attachment only; physical keying,
signaling voltage, PCI bus width and clock rate are not simulated.
See the PCI Express placement guidelines in ``docs/pcie.txt`` and
the `Intel 8254x developer manual
<https://www.intel.com/content/dam/doc/manual/pci-pci-x-family-gbe-controllers-software-dev-manual.pdf>`_.

Ethernet power reporting
~~~~~~~~~~~~~~~~~~~~~~~~

The Intel ``i82559b``, ``i82559c`` and ``i82559er`` models report
the silicon-specific maximum power values via the PCI Power Management
Data Select, Data Scale and Intel-specific Data byte at PCI offset E2h.
The scale is 10 mW per
unit for selectors 0 through 8; reserved selectors return zero
with scale zero.

=================  =================  =================
Model              Consumption        Dissipation
=================  =================  =================
i82559b            D0 580 mW          D0 580 mW
                   D1-D3 400 mW       D1-D3 400 mW
i82559c            D0 600 mW          D0 600 mW
                   D1-D3 420 mW       D1-D3 420 mW
i82559er           D0 600 mW          D0 580 mW
                   D1-D3 420 mW       D1-D3 400 mW
=================  =================  =================

These values describe the controller, not host power usage, board
power draw or power delivered through a network connector. Reporting
does not implement PCI power-state transitions, wake-up or electrical
simulation. Earlier 82557/82558 variants do not implement this data
register; other models retain their existing behavior pending
model-specific verification.

References: Intel 82559 datasheet section 8.1.22, tables 10 and 11
(`datasheet <https://www.bitsavers.org/components/intel/ethernet/82599_Fast_Ethernet_Controller_Datasheet_Rev_2.5_200508.pdf>`_);
Intel 82559ER datasheet section 6.1.20
(`datasheet <https://www.intel.cn/content/dam/doc/datasheet/82559er-fast-ethernet-pci-datasheet.pdf>`_).

Using TAP network interfaces
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

This is the standard way to connect QEMU to a real network. QEMU adds a
virtual network device on your host (called ``tapN``), and you can then
configure it as if it was a real ethernet card.

Linux host
^^^^^^^^^^

A distribution will generally provide specific helper scripts when it
packages QEMU. By default these are found at ``/etc/qemu-ifup`` and
``/etc/qemu-ifdown`` and are called appropriately when QEMU wants to
change the network state.

If QEMU is being run as a non-privileged user you may need properly
configure ``sudo`` so that network commands in the scripts can be
executed as root.

You must verify that your host kernel supports the TAP network
interfaces: the device ``/dev/net/tun`` must be present.

See :ref:`sec_005finvocation` to have examples of command
lines using the TAP network interfaces.

Windows host
^^^^^^^^^^^^

There is a virtual ethernet driver for Windows 2000/XP systems, called
TAP-Win32. But it is not included in standard QEMU for Windows, so you
will need to get it separately. It is part of OpenVPN package, so
download OpenVPN from : https://openvpn.net/.

Using the user mode network stack
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

By using the option ``-net user`` (default configuration if no ``-net``
option is specified), QEMU uses a completely user mode network stack
(you don't need root privilege to use the virtual network). The virtual
network configuration is the following::

        guest (10.0.2.15)  <------>  Firewall/DHCP server <-----> Internet
                              |          (10.0.2.2)
                              |
                              ---->  DNS server (10.0.2.3)
                              |
                              ---->  SMB server (10.0.2.4)

The QEMU VM behaves as if it was behind a firewall which blocks all
incoming connections. You can use a DHCP client to automatically
configure the network in the QEMU VM. The DHCP server assign addresses
to the hosts starting from 10.0.2.15.

In order to check that the user mode network is working, you can ping
the address 10.0.2.2 and verify that you got an address in the range
10.0.2.x from the QEMU virtual DHCP server.

Note that ICMP traffic in general does not work with user mode
networking. ``ping``, aka. ICMP echo, to the local router (10.0.2.2)
shall work, however. If you're using QEMU on Linux >= 3.0, it can use
unprivileged ICMP ping sockets to allow ``ping`` to the Internet. The
host admin has to set the ping_group_range in order to grant access to
those sockets. To allow ping for GID 100 (usually users group)::

   echo 100 100 > /proc/sys/net/ipv4/ping_group_range

When using the built-in TFTP server, the router is also the TFTP server.

When using the ``'-netdev user,hostfwd=...'`` option, TCP, UDP or UNIX
connections can be redirected from the host to the guest. It allows for
example to redirect X11, telnet or SSH connections.

When using the fork's proxy-enabled bundled libslirp, an explicit
``proxy=`` setting controls outbound TCP connections selected for proxying.
Host ``NO_PROXY`` and ``no_proxy`` environment variables do not override
that selection. Destinations on the guest-visible virtual subnet retain
the existing local routing behavior. An HTTP proxy must support CONNECT
tunnels; QEMU does not interpret the guest's HTTP response as a separate
HTTP client. UDP and ICMP are unaffected by this TCP proxy setting.

Guest HTTPS remains an end-to-end TLS session between the guest client
and the destination. An ``http://`` proxy can carry HTTPS traffic via
CONNECT; an ``https://`` proxy is different because the connection to
the proxy itself is protected by TLS. The current socket handoff cannot
preserve that outer TLS layer, so HTTPS proxy URIs are rejected rather
than downgraded to plaintext. Guest certificate validation, supported
TLS versions and cipher suites remain the guest client's responsibility.
The host's TLS implementation does not upgrade legacy guest browsers.

On macOS, builds with the required Network.framework path-monitor API
also observe host network changes while unrestricted user networking is
active. A shared monitor wakes the QEMU main loop to repoll sockets.
It does not replace libslirp's transport stack, change guest DNS or DHCP
settings, reconnect TCP sessions, or bypass proxy and forwarding policy.
Restricted user networking does not acquire the monitor. Builds without
the required API retain the existing socket polling behavior.

On supported macOS builds, enable the host path trace with::

    -trace enable=slirp_host_path_update

The event records the Network.framework path status and whether the
path supports IPv4 and IPv6. A satisfied path does not prove Internet
or DNS reachability. A WAN outage should not by itself be interpreted
as loss of the guest's virtual Ethernet carrier. See Apple's
Network.framework path-monitor documentation:

https://developer.apple.com/documentation/network/nwpathmonitor

Using native shared networking on macOS
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

When built with vmnet support, QEMU can use Apple's vmnet.framework
shared networking instead of the libslirp user-mode backend. The
guest NIC model does not need to change. For example, on a PC with
an RTL8139 driver installed::

    -netdev vmnet-shared,id=net0 -device rtl8139,netdev=net0

The equivalent libslirp configuration uses ``-netdev user,id=net0``.
Use one backend per NIC, not both. The vmnet backend provides native
shared networking and address assignment; it does not use libslirp's
virtual gateway, DNS addresses, forwarding rules or proxy settings.
Configure the guest to obtain its network settings again after changing
backends.

The vmnet backend requires the framework and appropriate macOS
authorization. Do not automatically switch backends after an error:
their network isolation and service configuration can differ. See
Apple's vmnet documentation at https://developer.apple.com/documentation/vmnet
for framework requirements.

Residential IPv4 gateway regression profile
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

AT&T documents the BGW320 fiber gateway at 192.168.1.254:

https://www.att.com/support/article/internet/000092497/
https://www.att.com/device-support/article/152239/

To exercise a similar high-address gateway without accessing a physical
router, use an isolated libslirp configuration with an existing PCnet NIC::

    -netdev user,id=net0,restrict=on,ipv4=on,ipv6=off,net=192.168.1.0/24,host=192.168.1.254,dns=192.168.1.3,dhcpstart=192.168.1.64 -device pcnet,netdev=net0

The DNS address is a virtual test endpoint, not an AT&T DNS address.
Libslirp provides 16 DHCP addresses (.64 through .79 in this example).
This configuration does not reproduce the gateway firmware, Wi-Fi
transport, or external Internet access. The subnet is explicitly /24
because a prefix omitted from a private IPv4 network can select a wider
legacy default.

The QTest case ``/usernet/residential-gateway`` checks configuration
acceptance and rejection at the upper subnet boundary. It does not
exercise a live DHCP exchange.

Historical AT&T WorldNet regression profile
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

AT&T WorldNet Service was included in the Windows 98 Online Services
(OLS) components. The archived Microsoft CD-ROM directory listing
(KB188428 and KB188438) identifies the OLS directory and ATTSETUP.EXE
in WIN98_59.CAB. KB189112 identifies the optional WorldNet component.
KB185386 describes WorldNet configuration using Windows Dial-Up
Networking and PPP.

https://mskb.pkisolutions.com/kb/188428
https://helparchive.huntertur.net/document/106771
https://helparchive.huntertur.net/document/106196
https://helparchive.huntertur.net/document/99643

The modem unit test ``/modem/paradyne/worldnet-ppp-3740`` uses the
existing DataPort Express 3740 model and a local TCP byte transport.
It checks bidirectional transmission of a synthetic asynchronous PPP
LCP Configure-Request frame (RFC 1661 and RFC 1662) and DTR hangup.
The fixture does not establish a PPP session, reproduce WorldNet
authentication or contact any real dial-up service. The modem model
is a test choice, not a requirement of WorldNet.

https://www.rfc-editor.org/rfc/rfc1661
https://www.rfc-editor.org/rfc/rfc1662

Keep this historical serial test separate from the modern AT&T Fiber
Ethernet regression profile.

Historical AT&T DSL regression profile
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Traditional AT&T DSL supported PPP over Ethernet (PPPoE), including
software clients such as Enternet 300. Later AT&T DSL variants did not
necessarily use PPPoE. See the provider's public documentation:

https://www.att.com/support/article/internet/KM1044640/
https://www.att.com/support/smallbusiness/article/smb-internet/KM1195460/
https://www.att.com/support/smallbusiness/article/internet/KM1195656/

RFC 2516 defines PPPoE discovery (EtherType 0x8863) and session
(EtherType 0x8864) frames. A standard 1500-byte Ethernet payload
allows a 1492-byte PPP IP packet after encapsulation. RFC 4638
describes optional negotiation of larger payloads.

https://www.rfc-editor.org/rfc/rfc2516
https://www.rfc-editor.org/rfc/rfc4638

The ``/pcnet/pppoe/`` QTest group exercises broadcast PADI discovery
and unicast PPP session frames carrying 1491- and 1492-byte IPv4
packets on the Am79C970A and Am79C971 models. It checks receive
descriptor status, frame length and payload preservation with
receive padding stripping enabled. The tests use internal loopback,
synthetic addresses and no external traffic.

This fixture does not emulate a DSL modem, PPPoE access concentrator,
authentication, WAN path MTU discovery or the provider's network.
A routed DSL gateway can terminate PPPoE outside the guest; its LAN
then uses ordinary Ethernet/IP. Keep the DSL fixture distinct from
the WorldNet serial PPP and Fiber Ethernet profiles.

BellSouth FastAccess (AT&T historical DSL track)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

AT&T acquired BellSouth Corporation on December 29, 2006. Retain
BellSouth as a historical provider reference within the AT&T track,
rather than treating its earlier services as AT&T-branded deployments.

https://investors.att.com/stockholder-services/cost-basis-guide/worksheet/bellsouth-corporation

The 3Com HomeConnect 3CP3617B installation manual documents BellSouth
FastAccess PPPoA and bridged PPPoE choices on Windows 95, 98, Me and
2000. D-Link's DSL-520B support table lists BellSouth VPI 8, VCI 35
and PPPoE LLC.

https://www.manualslib.com/manual/204310/3com-3cp3617b.html
https://legacy.us.dlink.com/pages/article.aspx?id=cd1eda9fabf5416eb069853a23ef2b5e

The existing AT&T DSL QTest group ``/pcnet/pppoe/`` additionally
covers unicast PADO, PADR, PADS and PADT frames on Am79C970A and
Am79C971. Synthetic RFC 2516 frames exercise receive address match,
descriptor completion, frame length and byte preservation, including
session IDs and discovery tags. These are independent loopback cases,
not a live discovery exchange or access concentrator.

PPPoA uses ATM AAL5 (RFC 2364), not Ethernet framing. ATM virtual
circuit parameters belong to the DSL modem/access layer, not PCnet.
The Ethernet tests do not implement PPPoA, DSL signaling or BellSouth
authentication.

https://www.rfc-editor.org/rfc/rfc2364

Cellular residential gateway regression profile
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

T-Mobile's Arcadyan KVD21 and Nokia 5G21 gateways use the management
address 192.168.12.1. T-Mobile Home Internet also documents dynamic
addressing and limitations on gateway DNS, bridge mode and port forwarding:

https://www.t-mobile.com/support/home-internet/arcadyan-gateway/
https://www.t-mobile.com/support/home-internet/nokia-gateway.html
https://www.t-mobile.com/support/home-internet/connect

Use an isolated, synthetic IPv4 LAN to exercise the lower-address
gateway boundary with PCnet::

    -netdev user,id=net0,restrict=on,ipv4=on,ipv6=off,net=192.168.12.0/24,host=192.168.12.1,dns=192.168.12.3,dhcpstart=192.168.12.100 -device pcnet,netdev=net0

The /24 subnet, DNS endpoint and 16-address DHCP pool are test
configuration choices, not claims about every T-Mobile gateway.
The QTest case ``/usernet/cellular-gateway`` covers valid pools,
gateway and DNS collisions, broadcast boundaries, and backend
recreation with IPv6 enabled. It does not simulate the cellular
radio, carrier NAT, address changes, or live WAN connectivity.

For a separate live test on an authorized host connection, use the
normal unrestricted user backend with its default virtual subnet to
avoid overlapping the physical LAN. Observe host path changes with
``-trace enable=slirp_host_path_update`` on supported macOS builds.
Do not expose a legacy guest directly to the WAN.

Cable residential gateway regression profile
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Spectrum documents separate modem and router installation, residential
192.168.0.x and 192.168.1.x addressing, and DNS configuration:

https://www.spectrum.net/support/internet/self-installation-spectrum-internet-wifi/
https://www.spectrum.net/support/internet/connect-to-wifi-network
https://www.spectrum.net/support/internet/wifi-router-troubleshooting-0
https://www.spectrum.net/support/internet/advanced-wifi-advanced-settings

The following isolated PCnet configuration uses a synthetic cable
residential LAN with an explicit subnet mask::

    -netdev user,id=net0,restrict=on,ipv4=on,ipv6=off,net=192.168.0.0/24,host=192.168.0.1,dns=192.168.0.3,dhcpstart=192.168.0.100 -device pcnet,netdev=net0

A second fixture uses 192.168.1.0/24 with corresponding host, DNS and
DHCP addresses. These addresses and pool limits are test choices,
not universal Spectrum settings.

The QTest case ``/usernet/cable-gateway`` checks both subnets, dotted
and CIDR masks, rejection of off-subnet gateway, DNS and DHCP
addresses in restricted mode, and concurrent backend lifecycle.
It does not reproduce DOCSIS signaling, modem provisioning,
proprietary firmware or live ISP traffic. Modem WAN outages and
guest Ethernet carrier changes are distinct conditions.

Historical AOL LAN access regression profile
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

America Online supported access over an existing TCP/IP connection
in addition to its modem-based service. Archived Microsoft Knowledge
Base articles 306478 and 230233 describe AOL LAN access and Internet
Connection Sharing (ICS), respectively. Article 238135 documents the
Windows 98 Second Edition ICS gateway and DNS configuration.

https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/306478
https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/230233
https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/238135

Regional AOL clients are attested in Windows 98 build 1525 release
notes (AOL30US.EXE, AOL30CA.EXE and AOL30UK.EXE). Microsoft KB235704
also identifies the Windows 98 SE OLS/AOL directories AOL40US,
AOLCA and AOLUK. AOL Canada's testimony to the CRTC on November 24,
1998 confirms that it offered Canadian online and Internet services.

https://www.betaarchive.com/wiki/index.php/Windows_98/4.10.1525/Release_Notes
https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/235704
https://crtc.gc.ca/eng/transcripts/1998/tb1124.htm

The modem tests ``/modem/paradyne/aol-canada-3740`` and
``/modem/paradyne/aol-uk-3740`` reuse the existing AOL 4.0 setup
fixture with illustrative Canadian and British dial strings. The
strings are not historical AOL access numbers. Calls use only the
configured loopback TCP peer; the modem does not dial a telephone
network or implement regional telephone routing. These cases check
the same command, carrier and data behavior regardless of dial text.
They do not execute the regional AOL installers or establish that
their initialization sequences are identical.

Use a synthetic, isolated IPv4 network for the Ethernet access case::

    -netdev user,id=net0,restrict=on,ipv4=on,ipv6=off,net=192.168.0.0/24,host=192.168.0.1,dns=192.168.0.3,dhcpstart=192.168.0.16 -device pcnet,netdev=net0

The DNS address and DHCP pool are synthetic. Unlike ICS, this
libslirp configuration requires distinct gateway and DNS addresses.
For an optional packet-batching fixture, append::

    -object filter-buffer,id=aol-buffer,netdev=net0,queue=all,interval=100000

The interval is in microseconds and controls periodic queue releases;
it does not simulate a fixed propagation delay or modem bitrate.
The QTest case ``/usernet/legacy-aol`` checks the address constraint,
backend recreation and buffer configuration at 100, 250 and 500 ms.
It does not transmit packets, run the AOL client or contact AOL servers.

Actual serial modem access is a separate test path. Standard PPP
(RFC 1661) can be used for independent dial-up interoperability
tests; it should not be assumed to reproduce AOL's historical
proprietary access protocols. No service authentication, telephone
dialing or live ISP access is required by this fixture.

https://www.rfc-editor.org/rfc/rfc1661

Historical MSN dial-up regression profile
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Microsoft KB192088 identifies MSN version 2.52 on the Windows 98
CD-ROM and its installer WIN98/OLS/MSN/MSNSETUP/MSNSTART.EXE.
KB153473 lists modem-specific connection workarounds, including
the &Q6&K3 command sequence for certain Rockwell 14.4 kbit/s modems.
KB168307 documents a separate incorrect modem driver problem.

https://jeffpar.github.io/kbarchive/kb/192/Q192088/
https://jeffpar.github.io/kbarchive/kb/153/Q153473/
https://jeffpar.github.io/kbarchive/kb/168/Q168307/

The unit test ``/modem/msn/rockwell-init`` exercises the existing
Rockwell V.32bis command profile using the documented sequence.
It verifies operating mode and flow control readback, saved
configuration recall, and the disconnected-line dial response.
The profile is a command-family fixture, not an exact firmware
match for the modem revisions listed by Microsoft. It does not
execute MSN, negotiate a carrier or PPP session, or contact a
real ISP. Keep it separate from the WorldNet PPP transport and
AOL client-inspired fixtures.

Satellite broadband regression profile
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

HughesNet uses geostationary satellites. RFC 2488 (January 1999)
describes the resulting propagation delay and its effects on TCP.
A GEO ground-to-ground path takes approximately 240 to 280 ms in
one direction before additional network delays. HughesNet Fusion
combines satellite and terrestrial wireless paths and should not
be treated as equivalent to a satellite-only path.

https://www.hughesnet.com/about-hughesnet-satellite-internet/how-satellite-internet-works
https://www.hughesnet.com/fusion
https://www.rfc-editor.org/rfc/rfc2488

The QTest group ``/netfilter/satellite/`` exercises 250, 300 and
500 ms periodic release intervals using virtual time and local
socket transport. Each case sends two synthetic Ethernet frames,
checks for no output before the rearmed timer expires, and compares
the released length-prefixed frames byte for byte and in order.

An optional isolated PCnet packet-batching fixture is::

    -netdev user,id=net0,restrict=on,ipv4=on,ipv6=off -device pcnet,netdev=net0
    -object filter-buffer,id=sat-buffer,netdev=net0,queue=all,interval=300000

The interval is in microseconds. Periodic release is not a fixed
one-way propagation delay or a guaranteed round-trip time. The
fixtures do not reproduce satellite modulation, congestion,
packet loss, TCP acceleration, proprietary firmware or live ISP
traffic. The guest's Ethernet carrier remains independent of
satellite WAN availability.

Using passt as the user mode network stack
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

passt_ can be used as a simple replacement for SLIRP (``-net user``).
passt doesn't require any capability or privilege. passt has
better performance than ``-net user``, full IPv6 support and better security
as it's a daemon that is not executed in QEMU context.

passt_ can be used in the same way as the user backend (using ``-net passt``,
``-netdev passt`` or ``-nic passt``) or it can be launched manually and
connected to QEMU either by using a socket (``-netdev stream``) or by using
the vhost-user interface (``-netdev vhost-user``).

Using ``-netdev stream`` or ``-netdev vhost-user`` will allow the user to
enable functionalities not available through the passt backend interface
(like migration).

See `passt(1)`_ for more details on passt.

.. _passt: https://passt.top/
.. _passt(1): https://passt.top/builds/latest/web/passt.1.html

To use the passt backend interface
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

There is no need to start the daemon as QEMU will do it for you.

By default, passt will be started in the socket-based mode.

.. parsed-literal::
   |qemu_system| [...OPTIONS...] -nic passt

   (qemu) info network
   e1000e.0: index=0,type=nic,model=e1000e,macaddr=52:54:00:12:34:56
    \ #net071: index=0,type=passt,stream,connected to pid 24846

.. parsed-literal::
   |qemu_system| [...OPTIONS...] -net nic -net passt,tcp-ports=10001,udp-ports=10001

   (qemu) info network
   hub 0
    \ hub0port1: #net136: index=0,type=passt,stream,connected to pid 25204
    \ hub0port0: e1000e.0: index=0,type=nic,model=e1000e,macaddr=52:54:00:12:34:56

.. parsed-literal::
   |qemu_system| [...OPTIONS...] -netdev passt,id=netdev0 -device virtio-net,mac=9a:2b:2c:2d:2e:2f,id=virtio0,netdev=netdev0

   (qemu) info network
   virtio0: index=0,type=nic,model=virtio-net-pci,macaddr=9a:2b:2c:2d:2e:2f
    \ netdev0: index=0,type=passt,stream,connected to pid 25428

To use the vhost-based interface, add the ``vhost-user=on`` parameter and
select the virtio-net device:

.. parsed-literal::
   |qemu_system| [...OPTIONS...] -nic passt,model=virtio,vhost-user=on

   (qemu) info network
   virtio-net-pci.0: index=0,type=nic,model=virtio-net-pci,macaddr=52:54:00:12:34:56
    \ #net006: index=0,type=passt,vhost-user,connected to pid 25731

To use socket based passt interface:
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Start passt as a daemon::

   passt --socket ~/passt.socket

If ``--socket`` is not provided, passt will print the path of the UNIX domain socket QEMU can connect to (``/tmp/passt_1.socket``, ``/tmp/passt_2.socket``,
...). Then you can connect your QEMU instance to passt:

.. parsed-literal::
   |qemu_system| [...OPTIONS...] -device virtio-net-pci,netdev=netdev0 -netdev stream,id=netdev0,server=off,addr.type=unix,addr.path=~/passt.socket

Where ``~/passt.socket`` is the UNIX socket created by passt to
communicate with QEMU.

To use vhost-based interface:
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Start passt with ``--vhost-user``::

   passt --vhost-user --socket ~/passt.socket

Then to connect QEMU:

.. parsed-literal::
   |qemu_system| [...OPTIONS...] -m $RAMSIZE -chardev socket,id=chr0,path=~/passt.socket -netdev vhost-user,id=netdev0,chardev=chr0 -device virtio-net,netdev=netdev0 -object memory-backend-memfd,id=memfd0,share=on,size=$RAMSIZE -numa node,memdev=memfd0

Where ``$RAMSIZE`` is the memory size of your VM ``-m`` and ``-object memory-backend-memfd,size=`` must match.

Migration of passt:
^^^^^^^^^^^^^^^^^^^

When passt is connected to QEMU using the vhost-user interface it can
be migrated with QEMU and the network connections are not interrupted.

As passt runs with no privileges, it relies on passt-repair to save and
load the TCP connections state, using the TCP_REPAIR socket option.
The passt-repair helper needs to have the CAP_NET_ADMIN capability, or run as root. If passt-repair is not available, TCP connections will not be preserved.

Example of migration of a guest on the same host
________________________________________________

Before being able to run passt-repair, the CAP_NET_ADMIN capability must be set
on the file, run as root::

   setcap cap_net_admin+eip ./passt-repair

Start passt for the source side::

   passt --vhost-user --socket ~/passt_src.socket --repair-path ~/passt-repair_src.socket

Where ``~/passt-repair_src.socket`` is the UNIX socket created by passt to
communicate with passt-repair. The default value is the ``--socket`` path
appended with ``.repair``.

Start passt-repair::

   passt-repair ~/passt-repair_src.socket

Start source side QEMU with a monitor to be able to send the migrate command:

.. parsed-literal::
   |qemu_system| [...OPTIONS...] [...VHOST USER OPTIONS...] -monitor stdio

Start passt for the destination side::

   passt --vhost-user --socket ~/passt_dst.socket --repair-path ~/passt-repair_dst.socket

Start passt-repair::

   passt-repair ~/passt-repair_dst.socket

Start QEMU with the ``-incoming`` parameter:

.. parsed-literal::
   |qemu_system| [...OPTIONS...] [...VHOST USER OPTIONS...] -incoming tcp:localhost:4444

Then in the source guest monitor the migration can be started::

   (qemu) migrate tcp:localhost:4444

A separate passt-repair instance must be started for every migration. In the case of a failed migration, passt-repair also needs to be restarted before trying
again.

Hubs
~~~~

QEMU can simulate several hubs. A hub can be thought of as a virtual
connection between several network devices. These devices can be for
example QEMU virtual ethernet cards or virtual Host ethernet devices
(TAP devices). You can connect guest NICs or host network backends to
such a hub using the ``-netdev
hubport`` or ``-nic hubport`` options. The legacy ``-net`` option also
connects the given device to the emulated hub with ID 0 (i.e. the
default hub) unless you specify a netdev with ``-net nic,netdev=xxx``
here.

Connecting emulated networks between QEMU instances
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Using the ``-netdev socket`` (or ``-nic socket`` or ``-net socket``)
option, it is possible to create emulated networks that span several
QEMU instances. See the description of the ``-netdev socket`` option in
:ref:`sec_005finvocation` to have a basic
example.
