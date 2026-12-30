Hayes-compatible serial modem
=============================

QEMU provides a local Hayes-compatible modem character backend for serial
ports.  It is intended for operating-system modem detection, driver testing,
legacy dialer setup, and serial-control-line validation.

Attach the modem to a serial port with::

  -chardev modem,id=modem0 -serial chardev:modem0

The optional ``model`` property selects the emulated modem model::

  -chardev modem,id=modem0,model=hayes-accura-2400 \
    -serial chardev:modem0

Supported models are:

``modem-generic``
  Explicit generic AT-compatible data modem at an emulated 2400 bit/s.
  Reports QEMU identity rather than a manufacturer or firmware checksum.
  Only data service class 0 is accepted. Available both as a modem
  chardev model and as an ISA UART with an owned offline modem backend.
  The historical default is unchanged.

``hayes-accura-2400``
  The default data/fax profile.  It intentionally does not advertise voice
  service.

``rockwell-voice-14400``
  A Rockwell-compatible 14.4 Kbit/s voice/fax/data profile intended for
  Windows 9x voice-modem probing and telephony software.

``rockwell-rc288dpi``
  Offline 28.8 Kbit/s data controller reference profile, not a firmware ROM
  or analogue DSP emulation. ``ATI6`` identifies the chipset family with
  an explicit QEMU marker; no original revision or checksum is claimed.
  The ``&K0``, ``&K3`` and ``&K4`` commands share flow-control configuration
  with the DataPort profiles. ``S39?`` reports 0, 3 or 4 respectively;
  direct writes to S39 are accepted without changing this read-only status.
  ``&W0/1``, ``&Y0/1``, ``Z0/1`` and ``&F`` manage emulated profiles.
  S40 bits 6-7 select the requested MNP block size (``\A0`` through
  ``\A3``, 64 through 256 bytes, default 128); bits 3-5 select the
  BREAK policy (``\K0`` through ``\K5``, default 5). These fields are
  read-only status, saved with the profile, and are reported by ``&V``.
  The reference S40 factory value is 105 (non-MNP 10 table entry);
  other option bits are preserved but their functions are not emulated.
  This is deliberately distinct from DataPort's LAPM frame size
  (default 256). No MNP framing or BREAK transmission is performed.
  Compression selection (%C0-3) updates S41 bits 0-1 and S46
  (136 for %C0/1, 138 for %C2/3). S41 is read-only; S46 accepts
  136 or 138 independently. The reference default is S41=3, S46=138.
  Rockwell reliability modes (\N0-5) select asynchronous operating mode
  and configure S36/S48 according to the Rockwell reference; &Q0/5/6
  select operating mode independently. Factory negotiation defaults
  are S36=7, S48=7. These are requested settings, not negotiated links.
  The archived Zoom V.34X+ (2836) initialization sequence is a regression
  reference, not a Zoom firmware identity:
  `Zoom initialization strings <https://www.modemhelp.net/z/zoom.shtml>`_
  and `Zoom external V.34 command table <https://stason.org/TULARC/pc/modems-telephone-ISDN/U-Z/ZOOM-TELEPHONICS-INC-Modem-Fax-28-8K-EXTERNAL-V-34.html>`_.
  The Aztech AT2000 driver initialization requests W2 and \V1.
  The Rockwell reference accepts W0-2, and \V0 (normal reporting)
  or \V1 (single-line CONNECT reporting). These are stored preferences,
  visible through &V, not generated connection reports. Factory \V0
  is restored by &F. DataPort's command dialect is not changed.
  See the archived Aztech AT2000 setup files:
  https://manuals.plus/m/8702eece012d30d762a424ab570165ebf09e402f8eaa6e77fb5c7bec9f904267
  and the Rockwell RC288ACx/RC144ACx reference, section 3.2.4:
  https://manualzz.com/doc/29221493/rockwell-rc288acx--rc144acx-modem-reference-manual
  On the disconnected line, X0/X1/X3 blind dialing returns NO CARRIER;
  X2/X4 dial-tone detection returns NO DIALTONE. This models the call
  result, not analogue tone detection or dialing delays.
  No carrier, fax, voice or TCP line transport is provided by this profile.
  Reference: `Rockwell AT command reference <https://www.loescher-online.de/atcom.html>`_,
  sections 3.2.2, 3.2.4, 3.3.2 and 4.2 (S39 and S40).
  Compare the `Microcom DeskPorte 28.8S <https://arvutimuuseum.ee/th99/t/M-O/51616.htm>`_,
  `SupraFAXModem 288i <https://arvutimuuseum.ee/th99/t/C-D/53804.htm>`_
  and `DataPort Express 3740 <https://arvutimuuseum.ee/th99/t/A-B/51464.htm>`_
  hardware command tables.

``rockwell-v32bis``
  Offline RC144-family data command reference profile prompted by the
  AOL 4.0 selections "Rockwell (Standard) V32bis" and
  "Rockwell (Generic) V.32bis" observed in the guest. Keep these
  application-side names distinct: neither initialization record has
  been recovered, so their precise difference is unknown. This is a
  shared chipset reference profile, not a recovered AOL modem database
  entry or a particular OEM modem ROM. Do not invent distinct hardware
  identities or factory defaults from the labels alone.
  The shared Rockwell command subset covers &K, \N, %C, &Q,
  S36/S39/S40/S41/S46/S48 and stored profiles. Only the new profile
  implements the RC144 F0/1/3-10 and N0/1 modulation controls:
  F0/N1 enables automode (S31 bit 1), F1/F3-10 disable it and
  set S37 according to the reference table; F2 is unsupported.
  N0 preserves S37. F0 also preserves S37, ignored in automode.
  S31 and S37 are saved with the existing emulated profile and
  reported via &V. S31 resets to C2h (N1, W0, \V0); W0-2 update
  bits 3:2 and \V0/1 updates bit 0 independently of N0/1.
  S31 is treated as command-owned status; direct writes are accepted
  without modifying it, an emulation policy rather than verified
  original firmware behavior. B0/B1 record the Bell/CCITT preference.
  W0/1/2 request DTE-speed, full, or DCE-speed reporting respectively;
  the offline profile stores the selection but cannot generate genuine
  negotiated CONNECT reports.
  These are configuration settings only; no line handshake,
  actual DSP or negotiated speed is provided. ATI0 reports the
  14400 product code, ATI3 is synthetic. No firmware checksum,
  fax/voice classes, TCP or telephone line are exposed.
  X3 blind dialing returns NO CARRIER; X4 returns NO DIALTONE.
  The existing RC288DPi profile retains its existing modulation
  command behavior.

  Reference: Rockwell AT Command Reference Manual, RC144 family,
  Fn, Nn, S31 and S37 sections:
  https://www.loescher-online.de/atcom.html
  Rockwell RC288ACx/RC144ACx reference, section 4.2 (S31):
  https://manualzz.com/doc/29221493/rockwell-rc288acx--rc144acx-modem-reference-manual
  Intel documentation describes application-side MODEM.INI and MDM
  files in AOL 3.0, not the contents of either AOL 4.0 selection:
  https://www.somanuals.com/html/10/Intel-Network-Router-PRO-100-User-Manual.html

``rockwell-winrpi-v32bis``
  Offline Rockwell Protocol Interface command profile, prompted by the
  AOL 4.0 selection "Rockwell (WinRPI) V.32bis". Unlike full hardware
  ECC modems, RPI relies on software in the guest PC for error correction
  and compression. The historical WinRPI 14400 initialization reference is::

    AT&F&C1&D3&K3+H3

  +H0 disables the requested RPI mode; +H1, +H2 and +H3 request
  19200, 38400 and 57600 bit/s DTE rates respectively. The underlying
  telephone-line maximum remains 14400 bit/s. &V reports the requested
  mode and rate (zero for disabled, not the current UART baud).
  The request does not reprogram the emulated UART or establish an
  RPI session. +H11 (RPI+) is rejected by this original RPI profile
  but accepted by the separate enhanced-capability profile below. The mode is volatile and reset by &F and Z,
  a conservative emulation policy pending original firmware evidence.
  The conventional Rockwell V.32bis profile rejects +H commands.
  The shared RC144 command subset records other configuration
  preferences but supplies no onboard ECC; the initial compression
  preference is disabled. ATI3 identifies the RPI family explicitly
  as QEMU emulation. No RPI packet protocol, original firmware,
  fax/voice, physical line, or TCP transport is implemented.
  The precise AOL initialization record is still unrecovered.

  References: Rockwell RC288ACx/RC144ACx reference, introduction
  and section 3.2.5 (+Hn):
  https://manualzz.com/doc/29221493/rockwell-rc288acx--rc144acx-modem-reference-manual
  and historical Rockwell initialization strings:
  https://www.modemhelp.net/r/rockwell.shtml

``rockwell-winrpi-plus-v32bis``
  Enhanced RPI command profile corresponding to the user-observed AOL
  4.0 selection "Rockwell (WinRPI+) V.32bis". A period configuration
  archive gives the following reference (not the AOL record)::

    AT&F&C1&D3&K3+H11W2

  +H11 selects RPI+, a host/modem protocol mode supporting cooperation
  with the WinRPI or WinRPI95 driver for LAP-M, V.42bis and MNP2-5.
  Unlike +H1/2/3, +H11 does not select a fixed DTE rate. The command
  profile reports an unspecified requested DTE rate, not 211200 bit/s,
  and does not change UART settings. +H0/1/2/3 remain available.
  The requested mode is volatile and resets with &F or Z, as in the
  original RPI profile. No actual host-driver framing, error correction,
  compression, negotiated carrier or TCP transport is implemented.
  The conventional and original RPI profiles retain their existing
  capabilities. The Generic and Standard AOL selections remain
  separately recorded software labels with unknown initialization
  differences, rather than distinct emulated silicon.

  References: Rockwell RC288ACx/RC144ACx reference (+Hn):
  https://manualzz.com/doc/29221493/rockwell-rc288acx--rc144acx-modem-reference-manual
  and archived WinRPI+ initialization:
  https://www.modemhelp.net/r/rockwell.shtml

``att-lucent-v34plus``
  Offline data-only command reference prompted by the user-observed
  AOL 4.0 entry "AT&T/Lucent (Generic) V.34+". AT&T's technology
  operations became Lucent in 1996; Paradyne was divested separately
  in July 1996. The October 1996 V.34 revision supports 33600 bit/s;
  the DataPort Express 3740 remains a separate 28800 bit/s model.

  This partial profile uses Lucent's June 15, 1998 host-based
  controller AT command reference, not an identified AOL database
  record or verified hardware chip. S37 selects the requested rate
  ceiling (0 automatic, 2/3/5 through 19 valid; 1/4 reserved);
  17/18/19 correspond to 28800/31200/33600. S28 controls requested
  V.34 capability. S38 is restricted to zero because the profile
  supplies no K56flex or V.90 capability. N0/1 select fixed/fallback
  handshake preference independently from \N error control.
  Unlike the DataPort reference, &Q0 and &Q6 select buffered
  operation, not direct mode; &Q5 selects \N3. \N1 selects direct
  mode, \N2 MNP-only and \N4 V.42-only; \N5 and \N7 alias \N3.
  \N6 is rejected. &Q8/9 fallback modes remain unimplemented.
  &K0/3/4 and \Q0/1/3 configure local flow preferences; \Q2 is
  rejected. &W0 and Z0 reuse the in-memory profile store (not
  exact original firmware NVRAM semantics). &V and ATI3 are
  synthetic. No physical line, DSP, fax, PCM or TCP transport is
  supplied. Other generic AT parser behavior remains incomplete.

  References:

  * https://www.sec.gov/Archives/edgar/data/1006240/000095011702003045/a33915.htm
  * https://www.sec.gov/Archives/edgar/data/1081197/000090445400000117/0001.txt
  * https://www.itu.int/rec/T-REC-V.34-199610-S/en
  * https://manuzoid.com/manuals/PmlGw-Lucent%20Technologies%20Host-Based%20Controller%20Modem%20AT%20User%20manual
  * https://fitness.manualsonline.com/manuals/mfg/lucent_technologies/hostbased_controller_modem_at.html?p=33

``intel-14.4ex``
  External Intel 14.4 Kbit/s V.32bis data modem command profile. Historical
  initialization lists and IBM's OS/2 debugging handbook establish
  \N3, %C0/1, \Q0/1/3 and &W usage. \Q1 selects software flow control;
  \Q3 selects the requested RTS/CTS mode. \N0/3 select buffered or
  automatic reliability preferences. -J0/1 records the V.42 detection
  preference, corroborated by later Intel command documentation.
  &W (profile 0) stores settings in memory, Z restores them, and &F
  restores synthetic factory defaults without erasing the saved profile.
  &V reports the requested settings, not original Intel firmware output.
  ATI3 and %V are explicitly synthetic; no original checksum or PnP
  response is claimed. Only service class 0 is accepted. There is no
  telephone line, TCP transport, DSP, fax or real negotiation.
  The exact Windows 98 MDMINTEL.INF has not been recovered; the archived
  modem database references that filename and the model, including
  -J1. The original V1545 command reference remains unavailable.
  Other command values and nonvolatile persistence are not established.
  References:
  https://www.stason.org/TULARC/pc/modems-telephone-ISDN/I-L/INTEL-CORPORATION-Modem-14-4EX.html
  https://web.mit.edu/unna/mirrors/www.mug.jhmi.edu/mirrors/InfoAlley/1095/02/modem2.html
  https://www.bitsavers.org/pdf/ibm/pc/os2/OS2_3.x/SG24-4641_OS2_Debugging_Handbook_Vol_2_Using_the_Debug_Kernel_and_Dump_Formatter_Feb96.pdf
  https://www.autopack.com/Service/PLCxxxx/PLC_soft/Software/FPWIN%20Pro5/Manuals_and_Catalogues/ModemDataBase/InitStr.pdf
  https://manuzoid.com/manuals/R5ppE-Intel%20MD566X%20Modem%20User%20Manual

``creative-modem-blaster-14.4``
  Offline 14.4 Kbit/s command profile. The archived modem configuration
  database (page 6) associates the exact non-PCMCIA driver name with
  MDMDSI.INF and lists the following PC and PLC initialization
  strings::

    AT&FX3\N5%C0E0Q0
    AT&FX3&K0\N5%C0S0=1E0V0&W

  \N5 records a requested reliable mode, without assuming its precise
  negotiation protocol; \N0 returns to buffered operation as a
  compatibility choice. &K0 disables local flow control. %C0/1
  controls the requested compression state. &W stores profile 0
  in memory, Z restores it and &F restores synthetic defaults.
  X3 selects blind dialing; with no line attached it returns
  NO CARRIER, while X4 returns NO DIALTONE. &V reports requested
  settings; ATI3 is synthetic. No other &K values, original
  checksums, fax/voice services or line transport are claimed.
  S0 is stored but no incoming calls are generated.

  Microsoft KB172573 lists separate Modem Blaster 14.4 and 14.4
  PCMCIA driver names. Industry Canada's June 1995 Terminal Equipment
  List records the Blaster 14.4 PCMCIA and Digicom Scout 14.4 PCMCIA
  under certification 2315 6535 A. That is not an identification
  of the non-PCMCIA model's controller. Do not reuse a Scout CIS
  or assume Rockwell firmware based on the shared initialization
  commands. The original INF, exact board, firmware and chipset
  remain to be recovered.

  References:
  https://jeffpar.github.io/kbarchive/kb/172/Q172573/
  https://www.autopack.com/Service/PLCxxxx/PLC_soft/Software/FPWIN%20Pro5/Manuals_and_Catalogues/ModemDataBase/InitStr.pdf
  https://publications.gc.ca/collections/collection_2026/isde-ised/co23/Co23-8-61-1995.pdf

``packard-bell-f114``
  Offline 14.4 Kbit/s data-command profile for the Packard Bell
  F-114 modem/fax. An archived Internet Explorer MDMGVC.INF identifies
  Modem8 as UNIMODEM3F5F15FA and supplies the following initialization::

    ATE1V1&F\N6\Q3%C1S7=60

  The modem configuration database (page 23) supplies two further
  reference sequences::

    AT&FX3\N6%C0E0Q0
    AT&FX3&K0\N6%C0S0=1E0V0&W

  \N6 records the requested reliable mode; \N0 is a compatibility
  choice for buffered operation. \Q3 selects requested RTS/CTS flow
  control, while \Q0 and &K0 disable it. %C0/1 selects compression.
  &W stores profile 0 in memory, Z restores it, and &F restores
  synthetic defaults. &V reports settings and ATI3 is synthetic.
  X3 blind dialing on the disconnected line reports NO CARRIER;
  X4 reports NO DIALTONE. No calls or real handshakes are simulated.
  Fax capability is historically indicated by the product name, but
  the exact supported fax classes are unverified. Only class 0 is
  exposed by this initial profile; fax/voice services are not emulated.

  The GVC driver grouping does not establish the precise chipset.
  The original Windows 98 INF, firmware replies, DIP-switch map,
  ISA card wiring and physical line behavior remain unverified.
  This is a serial backend, not a board or Plug and Play identity.

  References:

  * https://files.mpoli.fi/unpacked/software/win16/net/www/dlfull21.exe/_iew31_2.cab/mdmgvc.inf
  * https://www.autopack.com/Service/PLCxxxx/PLC_soft/Software/FPWIN%20Pro5/Manuals_and_Catalogues/ModemDataBase/InitStr.pdf
  * https://www.modemhelp.net/g/gvc.shtml
  * https://www.oocities.org/sjg/upgrade/dismodem.html

``att-paradyne-dataport-3711``
  AT&T/Paradyne DataPort Express 3711 command profile. The historical 3711
  was an ISA 14.4 Kbit/s data/fax modem; QEMU models only its serial command
  interface, not the ISA board or a physical telephone line.

``att-paradyne-3740``
  Paradyne DataPort Express 3740 command profile. The historical 3740 was
  an external modem with a serial connection, 28.8 Kbit/s data and
  14.4 Kbit/s fax (Class 1 and Class 2).
  The previous model spelling ``att-paradyne-dataport-3740`` remains accepted.

An unsupported model name stops chardev creation with an error.

The default backend identifies as a Hayes Accura 2400-class modem and
implements the command sequences commonly used by DOS, Windows 9x Unimodem,
and dial-up clients.  Supported behavior includes:

* ``AT``, ``A/``, ``ATZ``, and ``AT&F``. In command mode, ``A/``
  repeats the previous AT command immediately upon the slash, even if
  the two bytes arrive separately; it needs no carriage return.
  Empty command lines are ignored. Hardware reset clears the history.
  See the AT&T DataPort PCX user guide, appendix B, page B-1:
  https://at-t.manymanuals.com/modems/dataport-pcx-modem/users-guide-22968/40
* ``ATE``, ``ATQ``, ``ATV``, ``ATW``, and ``ATX`` result controls
* ``ATI0`` through ``ATI10`` and ``AT%V`` identification
* ``ATD``, ``ATA``, ``ATH``, ``ATO``, and the ``+++`` escape sequence
* ``AT&C``, ``AT&D``, ``AT%C``, ``AT&Q``, and ``AT&T``
* S-register reads and writes, including ``S0``, ``S7``, ``S30``, and ``S95``
* ``ATSn`` selects the current register; ``AT?`` or ``ATS?`` reads it,
  and ``AT=n`` or ``ATS=n`` writes it through the normal register
  validation. Explicit successful reads/writes also select the register.
  Reset selects S0; the selector is not saved in user profiles.
  The read shorthand is documented in the
  `Intel 537EX manual <https://manualsdump.com/en/manuals/intel-537ex/110120/26>`_
  and the full syntax in the
  `Rockwell RC288ACx reference <https://manualzz.com/doc/29221493/rockwell-rc288acx--rc144acx-modem-reference-manual>`_.
  This is shared AT compatibility syntax, not a recovered DataPort ROM
  or Intel-specific modem profile.
* ``+FCLASS`` queries used during modem probing
* CTS, DSR, DCD, DTR, RTS, and modem-status interrupt behavior through the
  serial chardev ioctl interface

For example, the Windows 9x initialization string::

  AT&FE0V0W1&C1&D2S95=47

is accepted as a single combined command.

FreeBSD dialer compatibility
----------------------------

The FreeBSD Handbook, section 30.5.1, recommends ATX0&W and ATS7=45&W
for the historical Hayes dialer in tip. The basic result-code mode
now reports CONNECT without a rate, and maps BUSY and NO DIALTONE
to NO CARRIER, including numeric result code 3. X0 CONNECT retains
numeric code 1. Extended modes retain their existing reporting.
These basic Hayes semantics are also described by the DataPort PCX
and Rockwell command references. S7 is stored in the existing
profiles but this change does not implement a physical carrier
wait timer, call-progress tone detection, or extended rate codes.

Regression tests exercise the FreeBSD commands on the offline
3740 and Rockwell profiles, and basic CONNECT responses on the
legacy simulated generic and 3711 connections. This does not
establish successful PPP or actual FreeBSD guest compatibility.

References:

* https://docs.freebsd.org/en/books/handbook/serialcomms/#serial-dialout
* https://docs-archive.freebsd.org/doc/4.6.2-RELEASE/usr/share/doc/handbook/dialout.html
* https://at-t.manymanuals.de/modems/dataport-pcx-modem/users-guide-22968/51
* https://www.loescher-online.de/atcom.html

Windows NT RAS modem compatibility
----------------------------------

Microsoft's Windows NT Server 4.0 Networking Supplement (June 1996),
appendix C, pp. 333 and 338, includes S2=128 in a sample MODEM.INF
initialization command. AT&T's DEFINITY AUDIX installation manual,
585-300-118 (September 1995), p. B-15, explicitly uses S2=128 to lock
out the escape character on DataPort Express. Rockwell's RC288ACx
reference describes the conventional S2 default 43 and disabling
values above 127.

S2 now determines the data-mode escape byte in the common parser.
Values 0-127 select a byte; 128-255 disable escape recognition.
Interrupted one- or two-byte candidates are forwarded unchanged to
the TCP peer. The existing simplified three-byte escape detection
is retained: guard-time/S12 timing is not emulated. Profile restore
and factory reset include S2 through the existing S-register array.

Loopback TCP tests use the NT sample initialization, verify payload
preservation when S2=128, DTR disconnect, custom escape characters,
and stored/factory settings on both Express profiles. This is not
a recovered model-specific NT INF or an NT guest validation.

References:

* https://www.bitsavers.org/pdf/microsoft/windows_NT_4.0/69941-0696_Windows_NT_Server_4.0_Networking_Supplement_199606.pdf
* https://memorial.bellsystem.com/pdf/bsp/585300118_att_definity_audix_install_release_3.2.pdf
* https://manualzz.com/doc/29221493/rockwell-rc288acx--rc144acx-modem-reference-manual

OS/2 modem compatibility
-------------------------

IBM's OS/2 Warp Generation, Volume 1, chapter 14, documents the IBM
Works Personal Information Manager modem preferences: V0 for numeric
responses, M1 for monitoring until carrier, and L2 for medium volume.
Chapter 15 describes the Internet dialer's separate initialization
strings and serial connection settings. The AT&T Global Network
dialer uses MODEM.LST; IBM's Internet Access Kit uses MODEM.IAK.
A 1997 TCP/IP 4.0 update archive lists the latter file, but its
contents were not recovered during this research.

The DataPort PCX manual (October 1995, table B-1, pp. B-5/B-6)
documents L0-3 and M0-3. The 2001 DataPort table independently
documents L0-3 and M0-2. The Express and RC288DPi reference profiles
now retain L/M preferences, validate the conventional 0-3 range,
and show them in &V. The values are saved with user profiles.
L2/M1 are QEMU compatibility defaults; exact original Express
factory values and M3 support remain unverified. The generic
profile retains its earlier permissive behavior. Speaker audio
and telephone tones are not synthesized by these settings.

Regression tests exercise the documented IBM preferences, not a
recovered OS/2 driver or a claim of a successful OS/2 guest test.

References:

* https://manualzz.com/doc/1723562
* https://manualzz.com/doc/12108569/atandt-dataport-3705-user-manual
* https://www.scoug.com/os24u/2003/scoug307.download.html
* https://www.os2site.com/sw/upgrades/tcpip/tcpip40/index.html
* https://www.stason.org/TULARC/pc/modems-telephone-ISDN/P-R/PARADYNE-CORPORATION-Modem-asynchronous-DATAPORT-2.html

Packard Bell OEM comparison
---------------------------

Packard Bell sold Aztech ISA audio/modem combinations. A surviving Sound
II 336SP board has a Rockwell RCV288DPi (R6682-24), R6723-13 controller,
and R6674-16 speakerphone component. The board's reported firmware is
RCV336 ACI/SP Flash; the data pump marking alone does not establish its
line rate or firmware equivalence to DataPort.

Aztech's AT3300 and AT3500 driver archives also contain Rockwell serial
wave driver mappings. The AZT2320 modem entry maps *AZT0004 and
ISAPNP\AZT2320_DEV0004 to an Aztech installation section; these are
Aztech hardware identifiers, not DataPort modem identifiers.
See https://manuals.plus/m/971b88be0d26bc8eef9b71c6943e7a1f7861fce68225b577defb9e61333d0443
and https://manuals.plus/m/6d9ada440372d951dab0ad113f1302d5cfc2d2a8020e520622596c36e6c45477.

Microsoft KB Q177978 lists Packard Bell under MDMGVC.INF in Windows 95,
alongside GVC and other OEMs. Do not infer a single chipset from the
manufacturer entry or confuse those serial modems with the later Sound4
Windows-only modem (KB Q190554).

The archived Sound II 28.8 setup uses the Paradyne-style \Q3 and \N3.
A separate GVC-listed Packard Bell setup uses \N6 and &K0. Regression
tests exercise these overlapping command sequences on both DataPort
profiles without claiming identical reliability semantics or creating
a Packard Bell firmware identity. The Rockwell reference retains its
own \N and &K dialect.

References:

* https://mattpilz.com/revisiting-the-packard-bell-platinum-pro-tv-tuner-deep-dive/
* https://dosdays.co.uk/topics/Manufacturers/aztech/multimedia_audiotel_3200.php
* https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/177978
* https://ftp.zx.net.nz/pub/archive/ftp.microsoft.com/MISC/KB/en-us/190/554.HTM
* https://www.zipcon.net/modems.html
* https://www.autopack.com/Service/PLCxxxx/PLC_soft/Software/FPWIN%20Pro5/Manuals_and_Catalogues/ModemDataBase/InitStr.pdf
  (Packard Bell table, PDF page 23).

GVC/MAXTech comparison
----------------------

HylaFAX's gvc-288 and gvc-288-2 configurations identify the MAXTech
288 as RC288DPi-based, tested with firmware KA1131-00. They use the
same flow-control command numbers as DataPort (\Q0, \Q1, \Q3), not
the generic Rockwell &K dialect. This is strong independent evidence
that command dialect alone does not identify the silicon.

HylaFAX uses &D3 to reset the GVC modem on DTR deassertion. Rockwell's
RC288ACx reference documents a warm reset, and Cisco's DataPort
initialization table independently lists &D3. The Rockwell and DataPort
profiles accept &D0-3; &D3 on a falling DTR edge restores the selected
power-up profile, without resetting the attached UART or emitting a
command acknowledgement. &D2 still disconnects without restoring
configuration. Values above 3 are rejected on these profiles.
This is an inferred DataPort family compatibility behavior; original
3711/3740 firmware-specific reset semantics are not independently
verified. No GVC firmware identity is assigned.

References:

* https://fossies.org/linux/misc/hylafax-6.0.7.tar.gz/hylafax-6.0.7/config/gvc-288
* https://fossies.org/linux/misc/hylafax-6.0.7.tar.gz/hylafax-6.0.7/config/gvc-288-2
* https://manualzz.com/doc/29221493/rockwell-rc288acx--rc144acx-modem-reference-manual
* https://www.cisco.com/en/US/docs/ios/dial/configuration/guide/dia_modem_init_strngs_external_docbase_0900e4b1806fbb43_4container_external_docbase_0900e4b18212aff5.html
* https://www.modemhelp.net/g/gvc.shtml

Paradyne command character comparison
-------------------------------------

The COMSPHERE 3810Plus Quick Reference, S-register table (p. 20),
specifies S3 (command terminator, default 13), S4 (line feed,
default 10), and S5 (backspace, default 8), each with ASCII range
0-127. The DataPort PCX User's Guide, issue 3, October 1995,
pp. B-7/B-8, independently lists these register functions.

The shared parser now uses S3 for command termination and S5 for
command editing, and frames response lines with S3/S4. The
existing response framing convention (including numeric responses)
and default DEL-as-backspace compatibility are retained. Invalid
values above 127 are rejected. These settings are restored with
the stored S-register array on profiles supporting user storage.
The regression tests cover the two Express profiles and the
Rockwell reference. The Express ROM's precise framing behavior
has not been independently verified.

COMSPHERE-specific commands are not imported wholesale: for
example, the 3810Plus uses &V1 for saved active configuration and
&W2 for Customer 2, while the Express emulation has two numbered
user profiles. S12 guard-time enforcement remains a separate
transport/timing task.

References:

* https://manualzz.com/doc/1831595/paradyne-comsphere%01-3810plus-quick-reference
* https://www.manualshelf.com/manual/at-t/dataport-pcx-modem/user-s-guide-english.html

AT&T/Paradyne chipset evidence
-------------------------------

Keep the original DataPort, DataPort PCX and DataPort Express product
families distinct. The Navas modem FAQ identifies the original DataPort
as AT&T technology and the Express as a Rockwell-derived design. This
is family-level evidence, not a board-level parts list.

* Express 3715-A1-202 (external, 14.4 kbit/s): HylaFAX's
  att-dpexpress-2 configuration matches a Rockwell 144DPi fax model
  identifier and records ATI1 firmware level 091394, checksum 182050,
  version V1.15.07 SA. These are evidence for that firmware only.
  The same configuration uses &R, \D and \Q for serial flow control.
* Express 3711 (internal ISA, 14.4 kbit/s): the TH99 entry for the
  external 3715 directs readers to the 3711 command table. This
  corroborates command compatibility, not identical silicon or ROM.
* Express 3740 (external) and 3741 (internal ISA), 28.8 kbit/s:
  the 3741 TH99 entry refers to the 3740 command table. Both list
  V.34 and Rockwell V.FC. RC288DPi is a candidate, not a verified
  part number for either board.
* PCX 3705/3706: the 1995 AT&T user guide explicitly describes the
  Rockwell Protocol Interface (RPI), which offloads compression and
  error control to the host. RPI support does not identify the
  physical DSP or prove that Express modems use host-side processing.
* DataPort 3710, DataPort 2001 and KeepInTouch 3760-series: separate
  comparison targets, with no verified common chip assignment here.

Do not transplant the 3715 firmware checksum, ATI responses or model
identity into the 3711 or 3740. Obtain readable board markings or
model-specific identification transcripts before selecting a physical
DSP or controller. The RC288DPi reference profile remains separate.

References:

* https://modemfaq.navasgroup.com/faq_f.htm
* https://fossies.org/linux/misc/hylafax-6.0.7.tar.gz/hylafax-6.0.7/config/att-dpexpress-2
* https://www.elhvb.com/mobokive/th99/t/A-B/51463.htm
* https://www.elhvb.com/mobokive/th99/t/A-B/51465.htm
* https://www.manualslib.com/manual/800651/AtAndt-Dataport-Pcx-Modem.html

AT&T/Paradyne DataPort Express command profiles
------------------------------------------------

The DataPort Express profiles reuse the common AT command and serial
transport layer. Hayes compatibility describes command syntax, not
manufacturer identity. Model-specific ATI and AT%V responses are held in
the separate modem model table, rather than in the shared parser. The
3740 retains ERROR for unidentified ATI responses; it never substitutes
another manufacturer's identification. The documented DataPort %C0 and
%C1 compression settings are accepted; other values return ERROR.
They provide separate maximum *emulated* DCE speeds (14,400 and 28,800 bit/s),
model-specific identification strings clearly marked as QEMU emulation, and
profile-scoped Paradyne configuration commands:

* ``\N0`` through ``\N7`` on both models: select the requested
  asynchronous connection/reliability policy; bare ``\N`` selects 0.
  On the 3740, ``\N7`` is accepted for compatibility with the archived
  DataPort Express V.34 driver.
* ``&M0`` and ``&Q0`` select direct asynchronous mode; ``&Q5`` selects
  asynchronous error-control mode and ``&Q6`` selects buffered asynchronous
  mode. The external 3740 also accepts ``&M1`` through ``&M3`` and the
  equivalent ``&Q1`` through ``&Q3`` as synchronous configuration.
* ``\C0`` through ``\C2``: record the auto-reliable buffering
  policy (default 0); mode 0 discards incoming negotiation data, mode 1
  buffers it, and mode 2 discards it until the configured fallback
  character requests a transition to mode 1
* ``%A0`` through ``%A127``: record the ASCII fallback character
  (default 19; 0 disables character-based fallback). The default is
  ASCII DC3 (XOFF), but this negotiation control is distinct from
  online XON/XOFF flow control. AT&V explicitly reports whether the
  fallback character is configured or disabled.
* ``\Q0`` through ``\Q4``: record the configured flow-control mode
* ``&K0`` (or bare &K), ``&K3`` and ``&K4`` select disabled,
  hardware and software flow control using the same state as
  ``\Q0``, ``\Q3`` and ``\Q1`` respectively. &K4 also selects
  local XON/XOFF handling; these settings are stored in user profiles.
* ``\K0`` through ``\K5``: record the requested DTE BREAK policy
  (factory default 5, bare command selects 0); reported by AT&V and
  included in stored profiles
* ``%B<rate>``: select an attested discrete line-speed setting no higher than
  the selected model's maximum; invalid values return ``ERROR``
* ``\J0`` and ``\J1`` disable or enable requested serial/line rate
  adjustment (default 0). S76=0/1 enables/disables V.32bis auto-retrain;
  S78=0/1 enables/disables automatic remote modulation selection.
  Both registers default to 0 and reject other values on both Express
  profiles. These settings are saved with user profiles and reported by
  &V; no actual baud switching, retraining or modulation negotiation
  is simulated. See the
  `3711 <https://arvutimuuseum.ee/th99/t/A-B/51462.htm>`_ and
  `3740 <https://arvutimuuseum.ee/th99/t/A-B/51464.htm>`_ tables.
* ``\G0/1`` configures requested modem-port flow control (default 0),
  independently of the local ``\Q`` or ``&K`` setting. ``\T0-255``
  records an inactivity timeout in minutes (0 disables it). Both
  settings are stored with user profiles and displayed by &V.
  Neither line-side flow control nor timeout enforcement is implemented.
  S30 is not aliased to \T without model-specific evidence.
  IBM's Aptiva handbook, table 14, independently documents the command
  overlap (https://www.manualslib.com/manual/1694658/Ibm-Aptiva.html?page=179).
  Compare the Express 3711 and 3740 tables at
  https://arvutimuuseum.ee/th99/t/P-R/53811.htm and
  https://arvutimuuseum.ee/th99/t/P-R/53813.htm.
  The archived IBM Aptiva 14.4 initialization string is a regression
  reference (https://manuals.plus/m/fda28b3b6c3e56c01267ee634e3081cf0bdc78909dc43910a0aa9ea8c8346ccb),
  not a claim of identical firmware or chipset.
* ``AT&V``: inspect the current ``\N``, ``\Q``, and DCE speed settings
* ``AT&W0`` and ``AT&W1``: save the active data configuration to one
  of two emulated user profiles; bare &W saves profile 0
* ``AT&Y0`` and ``AT&Y1``: select the profile recalled by hardware reset;
  bare &Y selects profile 0
* ``ATZ0`` (or ``ATZ``) and ``ATZ1``: disconnect and recall the specified
  user profile
* ``AT&F``: restore active factory settings without changing stored
  profiles or the power-up selection

For example, to exercise a Windows 9x-style DataPort setup, attach::

  -chardev modem,id=modem0,model=att-paradyne-dataport-3711 \
    -serial chardev:modem0

Then send the following from the guest serial terminal::

  ATE1V1&F\N7\Q3%C1S7=60
  AT&V
  AT%B12000
  AT&V

The 3740 accepts ``%B28800``; the 3711 rejects that rate. Both accept
``\N7`` and reject ``\N8``. The generic Hayes and Rockwell profiles do
not acquire these Paradyne-specific commands.

Both Express hardware tables document AT%H as an immediate command
help display. It does not hang up (unlike ATH). AT%H and AT %H are
equivalent because the command parser ignores whitespace; the percent
prefix is required. The related DataPort PCX User's Guide (October
1995, chapter 5) confirms optional spaces in command strings.
The original Express help text is unavailable, so the response is
explicitly labeled QEMU command help and lists emulated features.
It does not claim actual line negotiation, and omits unimplemented
commands. The non-DataPort profiles retain ERROR for this command.
Regression coverage checks spacing, case, profile preservation and
return to online data mode after a help query.

The ISA UART receive FIFO has 16 entries independently of its
1/4/8/14-byte interrupt thresholds. At the threshold, the serial
frontend must continue accepting bytes until the FIFO is full.
Internal diagnostic loopback temporarily stops external reception;
leaving loopback resumes queued backend data. The PC16550D data
sheet sections 8.7 and 8.11 describe the hardware reference behavior.
Register-level qtests exercise AOL's reported opening sequence,
all four receive thresholds, and a queued identification reply
across loopback entry and exit, on both integrated and separately
attached 3740 profiles. These are byte-transport tests, not
electrical framing or Windows/AOL detection verification.

The logical RS-232 path also respects the UART's programmed 5/6/7/8
data bits in each direction. Reset propagates its actual LCR and
divisor to the backend (LCR=0 selects 5N1). The UART character-time
calculation accounts for 1.5 stop bits in 5-bit mode; the existing
integer-stop-bit backend ABI is unchanged. Diagnostic loopback
deasserts external DTR/RTS, ignores incoming external BREAK events
and uses the normal MSR delta latch and interrupt logic. RI's trailing
edge remains latched until MSR is read, including across a later
rising edge. Reference: National Semiconductor PC16550D data sheet,
sections 8.1, 8.8 and 8.9. Register-level tests cover word lengths
with and without FIFO, loopback status and interrupt transitions,
and an AT probe after 1200-baud 7N1 and 115200-baud 8N1 programming.
For in-process modem chardevs, MCR writes now sample the resulting
modem status synchronously, preserving CTS delta bits across short DTR
pulses even when the guest does not advance virtual time between writes.
Physical serial backends retain the existing character-time delay.
The DataPort 3740 reference documents the default CTS-follows-DTR
policy (see the 3740 command table below); this does not establish
an original firmware DTR debounce interval. Microsoft modem INF Init
guidance includes &D2 and &C1 for hangup and carrier tracking:
https://learn.microsoft.com/en-us/previous-versions/windows/hardware/modem/ff541624(v=vs.85).

Actual analogue RS-232/422 signaling, stick parity at the backend,
per-character transmission pacing, parity/framing mismatch errors
and modem autobaud remain outside this byte-level implementation.

AOL 4.0's reported initial commands (AT twice, ATH, AT, ATEQV1)
are covered by regression tests, with its separately observed &K3
probe. The basic commands follow ITU-T V.25ter (August 1995):
https://www.itu.int/rec/T-REC-V.25ter-199508-S/en.
Both Express hardware tables show &K3 in a flow-control example.
The related DataPort PCX User's Guide (October 1995, B-15) and
Rockwell reference manual 1048 describe &K0, &K3 and &K4 semantics.
The alias mapping is reference-based, not an original ROM comparison.
The PCX also documents &K5 and &K6, but Express support and the
corresponding transport behavior are unverified; these values return
ERROR in this implementation. Bare K is not a synonym for either
&K or \K. The existing 3740 receive-side RTS gate and software
flow-control logic are reused; transmit-side CTS throttling is not
implemented. No change is made to the separate \D CTS policy.
AOL's complete scan and detection algorithm remain unknown.
A 1996 Xircom technical bulletin (4064) describes AOL 3.0's separate
MODEM.INI and CLASS73.MDM files in AOL30/MPM, distributed with modem
installation media. The AT&T DataPort PCX user guide (page 26) lists
an AOL setup entry selecting the DataPort 14.4/FAX profile. These are
cross-model configuration references, not proof that AOL 4.0 has the
same script layout or that the Windows INF matches another device.
No original AOL 4.0 modem database was recovered in this comparison.

The user observed automatic selection of "Hayes Compatible (error
correcting)" for att-paradyne-3740 and a separate "Hayes Compatible
(default)" entry in AOL 4.0. The archived ModemHelp Hayes inventory
provides two independently documented reference strings::

  AT&FE1Q0V1&D2X4&C1
  AT&F&C1&D2&K3&Q5E1V1Q0X4

The second explicitly requests RTS/CTS and asynchronous error control.
Both converge on the same current synthetic 3740 factory settings
(&Q5, \N6, \Q3, %C1); the first does not disable error control.
The unit test checks both full strings and the &Q0/5/6 transitions.
The 3740 &V diagnostic distinguishes direct, buffered and requested
V.42/MNP modes without inventing the ambiguous \N6/\N7 fallback
semantics. It explicitly reports that line error control has not
been negotiated, even when a TCP byte transport is connected.
The Express hardware table documents V.42, V.42bis and MNP5, but
accepting a setup command or matching an AOL label is not proof of
original firmware identification or actual error-control processing.
The previously observed AOL setup AT&F&D0X4 remains a separate
observation, not an assumed match for either archived string.

The user also found "AT&T (Generic) V.34" in AOL 4.0. The Express
3740's documented 28800 bit/s V.34 support makes that a plausible
application-side compatibility selection, distinct from the later
AT&T/Lucent V.34+ profile. The generic AT&T V.34 reference listed
by Dew Associates is::

  AT&F0&D0S0=0

It shares factory reset and DTR-ignore configuration with the
previously observed AOL setup, but the actual AOL AT&T record
has not been recovered. USRobotics FAQ 3008 independently lists
AT&F\N1, AT&F\N and AT&F%C for the AT&T V.34 chipset. Regression
coverage checks these command sequences, factory reset of modified
settings, normal/direct mode selection, compression configuration,
and rejection of 31200/33600 bit/s requests. These are command
acceptance tests, not proof of negotiated error control or exact
chipset identity. The separate quote-prefixed H command in the
FAQ is not established for the 3740 and is not added. No new
device identity, firmware reply or production behavior is introduced.

References for generic AT&T initialization:

* https://www.dewassoc.com/modem-initialization-information/
* https://support.usr.com/support/doc-popup-template-itly.asp?loc=itly&url=faqs%2Fanalog%2F3008.htm

References:

* https://www.modemhelp.net/h/hayes.shtml
* https://stason.org/TULARC/pc/modems-telephone-ISDN/P-R/PARADYNE-CORPORATION-Modem-DATAPORT-EXPRESS-3740.html
* https://manualzilla.com/doc/7343442/atandt-dataport-pcx-modem-user-s-guide (B-17, &Q modes)


* https://support.dynabook.com/support/viewContentDetail?contentId=108465
* https://www.manualshelf.com/manual/at-t/dataport-pcx-modem/user-s-guide-english/page-26.html
* https://www.betaarchive.com/wiki/index.php/Windows_98/4.10.1525/Release_Notes

The user subsequently observed the actual AOL 4.0 setup string::

  AT&F&D0X4

It differs from the older DataPort PCX/RPI recommendation. The
terminator is carriage return (0x0d), not literal caret-M.
&F restores the emulated factory configuration including echo,
\C0 and %A19, then &D0 overrides DTR disconnect policy, and X4
requests extended result codes. The DTR policy remains separate
from the \D1 CTS policy. The setup regression checks a local TCP
connection survives DTR deassertion with RTS asserted and that
ordinary online data is not consumed as a negotiation fallback
character, with %A19 and %A0. No real error-control negotiation
or dial-tone/busy detection is established by the setup string.

The operating-mode mappings follow the related DataPort PCX User's
Guide (October 1995, B-16/B-17) and Rockwell RC288ACx reference
manual 1048 (3.2.2). The original 3740 firmware mappings are unverified.
The Express hardware table identifies ``\N0`` as normal, ``\N1`` as direct,
and 2 through 6 as error-control policies; 7 remains accepted.
For consistent state, ``\N0`` selects &Q6, ``\N1`` selects &Q0, and
``\N2`` through ``\N7`` select &Q5. &Q5 retains an existing reliable
policy or restores the current emulation default (6). Synchronous
selection retains the last asynchronous policy as inactive. The
most recent valid operating-mode command wins; bare &M and &Q mean
0. Backslash-Q is independent DTE flow control. &Q4 (Rockwell AutoSync)
is not supported by the related PCX table and is rejected. The 3711
does not expose synchronous DTE clocking in this emulation.

AT&V reports the requested operating mode; profile save and reset
include it. Synchronous DTE clocking, DTR dialing, talk/data switching,
S27 bit mapping and physical direct-mode timing are not implemented.
A data dial in a requested synchronous mode returns NO CARRIER rather
than establishing a misleading TCP byte connection. A synchronous
mode cannot be selected during an active or pending connection.
The existing asynchronous TCP substitute and non-DataPort profiles
are unchanged.

At 300 bit/s, ATB0%B300 requests V.21 and ATB1%B300 requests Bell
103. B0/B1 follow the related Rockwell RC288ACx reference manual 1048
(section 3.2.1); B1 is the US reference default, not a verified 3740
firmware default. The B setting is saved with the other profile fields.
AT&V reports the requested 300 bit/s modulation, not an established
physical link. Other B-command effects and S27 mapping are unverified.

The separate modem-v21 module implements phase-continuous 300 bit/s
binary FSK generation at 9600 PCM samples/s, and tone classification
of already symbol-aligned windows. Channel 1 uses 980/1180 Hz
(mark/space), and channel 2 uses 1650/1850 Hz. Reference: ITU-T V.21
(1988), https://www.itu.int/rec/T-REC-V.21-198811-I and RFC 4734.
It is not connected to the TCP byte transport, audio hardware or SIP.
Carrier acquisition, timing recovery, call establishment, physical
line levels and asynchronous framing remain unimplemented. Bell 103
waveforms and T.30 fax framing are separate future work.

MNP Class 5 uses compression over an MNP link, not LAPM error
correction. The DataPort hardware table defines \\N2 as MNP only,
\\N3 as MNP with normal-mode fallback, and %C0/%C1 as compression
disabled/enabled. These differ from generic Rockwell command mappings.
AT&V describes MNP5 eligibility for these explicit MNP modes; no
negotiated compression is claimed. Modes 6/7 remain unresolved.

The separate modem-mnp5 module implements the 257 rank codewords
(including the flush token), with exact-length validation and no
unbounded allocation. Tests check published codeword examples, all
ranks, incomplete codewords and malformed input. References:
https://www.ece.unb.ca/tervo/ece4253/mnp5.shtml and
https://d-modem.github.io/D-Modem/mnp/mnp5/.
Adaptive ranking, run-length coding, streaming bit packing, link
negotiation and retransmission are not implemented by this module.
No raw TCP payload is compressed or changed.

Both DataPort Express hardware tables identify \A0 through \A3 as
maximum LAP-M information sizes of 64, 128, 192 and 256 characters,
with \A3 as the factory default:
https://arvutimuuseum.ee/th99/t/P-R/53811.htm and
https://arvutimuuseum.ee/th99/t/P-R/53813.htm.
Rockwell reference manual 1048 section 3.3.2 instead describes its
\A command as an MNP block-size control, defaulting to 128. Do not
import that default or MNP semantics into the Express profiles
without model-specific evidence. The Express setting is reported by
AT&V and stored with user profiles. It is a requested maximum, not
a negotiated LAPM information-field length or a TCP buffer limit.
The omitted-argument form is not documented in the Express tables;
the existing requirement for an explicit number is retained.
Regression coverage exercises all four values, invalid values,
compression independence and profile restoration.

The Express hardware reference lists V.42bis as well as MNP5.
For the documented V.42 policies (\N4 and \N5), %C1 makes V.42bis
eligible and %C0 disables the request. AT&V distinguishes this
from MNP5 eligibility; synchronous, normal and direct operation
do not acquire a compression claim. Modes 6/7 are left unchanged
because the source table is ambiguous.

ITU-T V.42bis (January 1990),
https://www.itu.int/rec/T-REC-V.42bis-199001-I/en, sections 7.2,
7.8.3, 8 and 9, defines the transparent-mode escape mechanism.
The separate modem-v42bis module implements literal escape encoding,
increment modulo 256, RESET signalling and a byte-at-a-time decoder
which reports ECM and rejects reserved commands without emitting
payload. Independent directional state is required. The decoder
stops at ECM or invalid input; a future dictionary/bitstream layer
must handle mode changes and reset events. This is not a complete
V.42bis codec: dictionary updates (including in transparent mode),
XID negotiation, compressed codewords and link integration are
unimplemented. The raw TCP stream is unchanged. Standalone tests
exercise fixed wire vectors, all octet values, RESET, ECM and reserved
commands.

The auto-reliable settings are included in AT&V and saved profiles.
They are manufacturer-specific controls related to error correction,
not AT commands defined by ITU-T V.42. The historical reference is
ITU-T V.42 (March 1993), https://www.itu.int/rec/T-REC-V.42-199303-S/en.
No detection exchange, LAPM framing, retransmission, MNP fallback,
V.42bis compression or negotiation-time buffering is implemented by
these settings. The fallback character does not intercept ordinary
online payload. The EC indicator remains unsupported; TCP reliability
does not establish V.42 negotiation. The hardware tables disagree on
the exact modes 6 and 7; their existing numeric acceptance is retained.

The BREAK policy is documented for both the 3711 and 3740 hardware
tables. The six values describe discard, priority or ordered BREAK
handling and whether to enter command mode. Only the modem policy
configuration is implemented; the backend does not yet act on a
received BREAK, discard buffers or enter command mode because of it.
No synthetic bytes are sent to the TCP peer. The separate &K command
controls flow rather than BREAK.

The 3740 recognizes ``AT\\B`` and ``AT\\B1`` through ``AT\\B25``.
The archived BREAK SEND table specifies tenths of a second, with a
default of 3 (300 ms). Invalid values return ERROR. Valid requests
are traced as ``dataport_3740_break_request`` with duration in
milliseconds. A disconnected or non-data session returns NO CARRIER;
a connected raw TCP session returns ERROR without dropping the
connection or injecting bytes. These are explicit emulator policies:
the 3740 reference does not establish its original failure responses,
and raw TCP has no separate BREAK signaling channel. The command
does not change the saved BREAK policy or UART LCR. A future line
transport must support an independent BREAK event before success can
be reported. Other modem profiles retain their existing behavior.

Reference: https://arvutimuuseum.ee/th99/t/A-B/51464.htm
(BREAK SEND).

At the UART boundary, LCR bit 6 forces spacing on the external output.
While asserted, ordinary transmit bytes are suppressed for in-process
modems, but the UART transmitter still drains and reports THRE/TEMT.
MCR loopback forces the external output to mark: entering loopback
releases an external BREAK and leaving it restores the LCR-selected
state. Physical serial backend byte writes retain their existing
behavior. This models output selection, not BREAK duration or internal
loopback BREAK reception. The DataPort register tests cover suppression
with and without FIFO, release and reset on both attachment paths.

References: PC16550D data sheet sections 8.1 and 8.8,
https://www.alldatasheet.com/html-pdf/9301/NSC/PC16550D/641/15/PC16550D.html
and https://www.alldatasheet.jp/html-pdf/9301/NSC/PC16550D/770/18/PC16550D.html;
DataPort 3740 BREAK TYPE and BREAK SEND:
https://www.stason.org/TULARC/pc/modems-telephone-ISDN/P-R/PARADYNE-CORPORATION-Modem-DATAPORT-EXPRESS-3740.html.

Both user profiles initially contain factory defaults. Stored settings
include the emulated writable S-registers, data reliability, compression,
flow control, DCE rate and modulation, and result and control-line
policies. Connection state, pending payload, DTE wiring and fax/voice
session settings are not stored. AT&V reports the power-up selection
along with the active configuration. Invalid profile numbers return
ERROR. The profiles are instance-local memory: they survive ATZ,
AT&F and the owned UART hardware reset, but not QEMU process exit.
No host NVRAM file is created. The exact 3740 NVRAM field layout
and power-cycle persistence are not implemented.

Reference: the 3740 hardware table uses &W with S76, S78 and %M;
Rockwell reference manual 1048 sections 3.2.1 and 3.2.2 documents
two user profiles and reset selection. The related DataPort PCX
user guide (October 1995, B-18/B-19) confirms &W and &Y.
This is reference-based behavior, not a verified original ROM dump.

Macintosh initialization is also supported at the command level. Apple's
MacPPP documentation gives the following string for the related 14.4 kbit/s
DataPort, which both Express profiles accept::

  AT\N7%C1&C1&D0\Q3

This selects reliability mode 7, enables the compression setting,
makes DCD follow the connection, ignores DTR changes for connection
control, and selects hardware flow control. Regression coverage checks
the configured settings and continued reception over the TCP substitute
after DTR falls while RTS remains asserted. The CTS policy selected by
``\D`` remains independent of ``&D``. This is not a recovered 3740 CCL
script or proof of electrical RS-422, compression or reliability
negotiation.

Windows modem detection is separate from command initialization. An archived
``MDMATT.INF`` lists the DataPort Express V.34 (28.8) as ``UNIMODEM3C89963B``
and requests ``\N7`` during initialization. This is evidence for accepting
that command, not proof of original 3740 firmware responses or a successful
Windows 98 automatic match. The 3740 command reference repeats ``\N6``
for two reliability modes; the exact firmware semantics remain unverified.
No original hardware ID or serial PnP packet is invented.

The legacy Unimodem detection procedure (Microsoft patent US5815682A)
probes with ``ATE0Q0V1``, then derives a CRC-based device identifier
from normalized replies to ``ATI0`` through ``ATI10`` and ``AT%V``.
The archived INF's identifier is a target for comparison, not a string
to return in an AT reply. For the 3740, ATI0 reports the reference
Rockwell product code 28800, corroborated by HylaFAX's rc288dpi-1
configuration. ATI3 is a descriptive emulation identity including
the documented V.34 and V.FC modulation families, not a firmware dump.
AT%V retains its explicitly synthetic model-specific response.

ATI1, ATI2 and ATI4 through ATI7 return ERROR until the OEM checksum,
OEM identifier, country, data-pump and DAA information can
be established. ATI8 and higher also return ERROR rather than invented
identification text; the Rockwell reference command range is I0-I7.
These errors describe the limitations of this emulation, not verified
original 3740 responses. In particular, ATI2 does not assert a valid
ROM checksum where no ROM is emulated. Result codes honor Q/V settings.
The related HylaFAX att-dpexpress-2 configuration documents a
customized ATI1 format for a 3715, so its firmware values are not
transferred to the 3740. Other modem profiles retain their existing
responses. Original firmware responses and the Windows 98 FE INF
match still need verification.

References:

* Rockwell reference manual 1048, revision 3, section 3.2.1:
  https://manualzz.com/doc/29221493/rockwell-rc288acx--rc144acx-modem-reference-manual
* HylaFAX rc288dpi-1:
  https://sources.debian.org/src/hylafax/1%3A4.1.1-3.1/config/rc288dpi-1
* HylaFAX att-dpexpress-2:
  https://fossies.org/linux/misc/hylafax-6.0.7.tar.gz/hylafax-6.0.7/config/att-dpexpress-2

To inspect only the 3740 identification, serial parameters and modem
control-line changes, enable the following opt-in trace events::

    -trace 'dataport_3740_*'

The trace records virtual-clock nanoseconds. Identification query numbers
0 through 10 mean ATI0 through ATI10; -1 denotes AT%V. Control values
use the CHR_TIOCM bit definitions in include/chardev/char-serial.h.
No dial strings or carrier data are traced by these events. The trace
shows when a reply is queued, not when the guest has consumed it.

The Cocoa Modem Indicators window also includes an optional, read-only
AT command transcript. Enable Capture AT commands and replies to record
completed guest AT commands, the escape sequence and modem-generated
reply lines, including numerical result codes. This is a command-level
view, not a byte-exact serial trace: echo, incomplete commands and online
payload are excluded. Command text can contain dialed telephone numbers.
The transcript is limited to 16 KiB per supported 3740 backend; older
complete lines are discarded. Capture starts off, and Clear, disabling
capture or closing the window discards the collected text. No host log
file is written. The capture does not modify the guest's AT result-code
verbosity. Reply lines are captured when generated, not when the guest
consumes them.

Reference: https://patents.google.com/patent/US5815682A

DataPort family comparison
~~~~~~~~~~~~~~~~~~~~~~~~~~

The external 3740 and ISA 3741 are 28.8 kbit/s models; the 3741
configuration reference explicitly points to the 3740 command summary.
The ISA 3711 is a 14.4 kbit/s Express model. The PCX 3705/3706 manual
is useful for identification command semantics (e.g. ATI3 reports
firmware, model and interface), but does not establish Express firmware
strings. The archived MDMATT.INF distinguishes the Express internal,
external and V.34 entries by identifiers ADA0F3F6, 401EA6EE and
3C89963B respectively, despite their identical initialization strings.
Those labels alone do not prove a one-to-one mapping to board models.

Both implemented Express models support ``\\D0`` (force CTS high) and
``\\D1`` (CTS follows DTR, default), and ``\\A0`` through ``\\A3``
(request 64, 128, 192 or 256 byte LAP-M frames, default 256). Only the
3740 accepts ``%M0`` (both V.34 and V.FC), ``%M1`` (V.34), and ``%M2``
(V.FC). These modulation and frame settings are configuration state,
not implemented data-pump behavior. ``AT&V`` reports them and ``AT&F``
restores defaults. ``AT%V`` identifies each emulated Express model
without claiming a genuine firmware revision. The 3741 is evidence for
shared commands, not an additional emulated device in this change.

* 3741: https://www.stason.org/TULARC/pc/modems-telephone-ISDN/P-R/PARADYNE-CORPORATION-Modem-DATAPORT-EXPRESS-3741.html
* PCX manual: https://manualmachine.com/att/dataportpcxmodem/19730026-user-manual/

DataPort 3740 modulation configuration
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The 3740 reference distinguishes ``%B`` from ``%BL``: the latter
selects a legacy modulation/rate combination (2400 through 14400
bit/s in 2400 bit/s steps), rather than the V.34-capable rate path.
The requested rate and legacy selector are retained independently
of the ``%M`` preference. ``S76`` (V.32bis auto-retrain) and
``S78`` (automatic modulation) accept only 0 (enabled) and 1
(disabled), defaulting to 0.

``AT&V`` reports these requested settings and a diagnostic
``VFC CONFIGURED RATE`` field. Eligibility means only that the
configured rate is a Rockwell V.FC rate (14400 through 28800
bit/s in 2400 bit/s steps), the legacy selector is not active,
and the preference does not exclude V.FC. It is not evidence of
a negotiated modulation, and does not constrain possible fallback
or TCP throughput. The 3740 source describes %M at 28.8 kbit/s;
behavior at lower rates is not independently established.
No carrier is generated from these settings alone, and no artificial
delay is added to AT commands. Factory reset restores the original
rate and selection. Other modem profiles do not gain %BL support.

References:

* 3740 command table: https://arvutimuuseum.ee/th99/t/P-R/53813.htm
* Rockwell AT Command Reference Manual 1048 (1996), V.FC rate table:
  https://manualzz.com/doc/29221493/rockwell-rc288acx--rc144acx-modem-reference-manual

DataPort 3740 fax discovery
~~~~~~~~~~~~~~~~~~~~~~~~~~

The 3740 hardware reference establishes a 14400 bit/s maximum fax rate
independent of its 28800 bit/s data rate, with V.17, V.29 and V.27ter
fax modulation. The 3740 exposes data (0), fax Class 1 (1) and fax
Class 2 (2) through ``+FCLASS``. Class 2.0 and voice are not supported.
Class 1 modulation test queries (``+FTM=?``, ``+FRM=?``, ``+FTH=?``
and ``+FRH=?``) use the documented Rockwell 14400 bit/s code list.
Class 2 provides manufacturer/model/revision queries and ``+FDCC``
read, write and test forms; the latter uses the Rockwell reference's
example parameter ranges and defaults, with rate code 5 denoting
14400 bit/s. These are provisional command-layer values, not a
verified original 3740 firmware transcript or negotiated T.30 session.
The fax settings do not change the data rate. Factory reset restores
data class and fax configuration defaults.

The configuration/discovery layer does not transmit fax data. Class 1
send/receive commands and Class 2 transfer commands return ERROR.
With no line, dialing reports the existing no-dial-tone/no-carrier
result; even with a TCP endpoint, fax-mode dialing returns NO CARRIER
rather than entering a raw data stream. No other modem profile's fax
capability report is expanded by this change.

References: 3740 hardware table and Rockwell command manual 1048,
sections 5.2, 6.2 and 6.5 (links above). Windows' original Unimodem
fingerprint is still unverified.

DataPort XON/XOFF pass-through
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Both Express models document ``\X0`` (default, local processing only)
and ``\X1`` (local processing plus forwarding). With ``\Q1``
selected in online data mode, DTE XOFF (0x13) pauses delivery of
received payload to the guest, and XON (0x11) resumes it.
With ``\X1`` the same byte also enters the TCP transmit queue.
The existing receive buffer is retained and TCP backpressure applies
when it fills. No characters are intercepted under hardware flow
control (``\Q3``) or in command mode. Changing the setting does not
alter the ordinary Hayes X result-code control. ``AT&V`` reports the
pass-through setting, and factory or hardware reset restores ``\X0``.
Hangup and leaving online data mode clear the paused state.

This implements guest-to-modem software pacing and optional forwarding
over the TCP substitute, not full bidirectional XON/XOFF generation,
remote modem negotiation or analogue flow control. The reference's
example uses \X7, but its command table documents only 0 and 1;
other values return ERROR. Other modem profiles remain unchanged.

DataPort 3740 serial connector and receive pacing
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The hardware table identifies CN3 as RS-232/422, CN1 as line out,
CN2 as line in, CN4 as DC power, and SW1 as the power switch.
The related DataPort Express installation guide (3715-A2-GB13-00)
describes a 25-pin modem serial plug for PC cables, a Macintosh
hardware-handshake cable, and separate PHONE and LINE jacks.
The exact 3740 RS-422 pin assignment and synchronous clock wiring
remain unverified. Do not equate the computer serial interface
with a telephone line, or the UART DTE speed with the DCE rate.

The external 3740 chardev accepts ``cable=full`` (default) or
``cable=three-wire``. The full cable passes the asynchronous data and
modem-control signals without crossover. The three-wire diagnostic
profile passes TXD and RXD but removes DTR, RTS, CTS, DSR, DCD and RI.
Unconnected control inputs are modeled as deasserted, not floating
voltages. With the default RTS-gated receive flow control, a three-wire
cable cannot deliver online payload until that flow control is disabled.
AT replies remain available. The owned UART convenience device retains
the full cable. Other modem models do not accept the cable option.

Example of a deliberately incomplete cable for detection testing::

    -serial none \
    -chardev modem,id=dp,model=att-paradyne-3740,cable=three-wire \
    -device ns16550a,index=1,chardev=dp,acpi-legacy-irq=on

Use ``cable=full`` for the normal PC modem connection. A null-modem
crossover is for DTE-to-DTE connections and is not modeled here.
The cable selection is a logical wiring abstraction, not a recovered
3740-specific pinout or an RS-422 electrical simulation.

References: DataPort Express quick installation guide 3715-A2-GB13-00
(link below) and Columbia University Kermit serial cable reference,
https://www1.columbia.edu/kermit/cable.html.


The logical interface uses DTE-relative signal names: TXD, DTR and
RTS travel from the computer to the modem; RXD, CTS, DSR, DCD and
RI travel in the reverse direction. OUT1 and OUT2 are UART auxiliary
outputs, not independent modem cable signals. UART loopback isolates
the external data and modem-control inputs (PC16550D sections 8.8
and 8.9). After each successful transmit to an in-process modem,
the UART now samples the resulting status as well as on MCR writes.
This preserves CTS and DCD delta bits when AT commands toggle those
signals before the next polling interval. Asynchronous line changes
still use the existing poll path. No electrical voltage, parity
error or BREAK waveform behavior is inferred from this byte interface.

References for the logical interface:

* National Semiconductor PC16550D, sections 8.8 and 8.9:
  https://www.alldatasheet.jp/html-pdf/9301/NSC/PC16550D/770/18/PC16550D.html
* DataPort 3740 command table:
  https://arvutimuuseum.ee/th99/t/P-R/53813.htm


For the 3740, the default ``\\Q3`` mode now honors the DTE RTS
signal for line-to-guest payload. Deasserting RTS holds received
payload in a separate 64 KiB FIFO; asserting RTS resumes delivery
without a timer. The original AT reply FIFO is retained and
remains independent, including CONNECT and command-mode replies.
TCP backpressure applies when the payload FIFO fills. Escaping
to command mode holds pending line data until returning online;
hangup discards remaining line payload. Other profiles retain
their previous behavior. ``\\Q1`` software pacing still works,
and the documented ``\\D0``/ ``\\D1`` CTS behavior is unchanged.
This is receive-side logical handshaking, not a complete RTS/CTS
transmit-side implementation or an electrical RS-422 transceiver.

References:

* 3740: https://arvutimuuseum.ee/th99/t/P-R/53813.htm
* DataPort Express quick installation guide:
  https://manuzoid.com/manuals/eN66a-Paradyne%20DataPort%20Quick%20start%20guide

External modem indicators
~~~~~~~~~~~~~~~~~~~~~~~~~

In Cocoa (Core Graphics or Metal), View > Modem Indicators opens a
separate optional window for the external 3740 front panel. It shows
one labeled row per backend, including the automatically created
backend of the ISA UART convenience device. Closing this window
does not stop the guest. Internal drive indicators are unchanged.

The nine red labels follow the hardware reference: TST, HS, EC, CD,
OH, RD, SD, TR and MR. MR indicates a powered emulated modem, TR
follows DTR, and CD/OH represent simulated carrier/line engagement
(not a physical telephone line or forced DCD under &C0).
RD and SD observe delivered serial bytes and accepted guest bytes,
including AT traffic. Cocoa retains a flash for 180 ms using host
time; activity counters do not introduce emulated delays.
TST, HS and EC are shown as unavailable until their operating
states are implemented. No claim about electrical GPIO wiring or
negotiated data-pump rates is made.

The observer copies state under BQL and holds no backend pointers.
Polling occurs only while the inspector is open. No guest display,
migration state or VM configuration is changed.

**Scope:** Settings for flow control and reliability are retained and
reported, but transmit-side CTS throttling, V.42/MNP negotiation,
compression, analogue signaling, fax frames, real manufacturer ROM responses,
and historical bus-level hardware are **not** implemented by this patch.
The existing TCP carrier simulation remains the only data path. ``ATI``
identification is emulated, not a byte-for-byte firmware fingerprint.
Do not equate the selected DCE setting with actual network throughput.

Reference evidence for these profile boundaries:

* DataPort Express 3711: https://stason.org/TULARC/pc/modems-telephone-ISDN/P-R/PARADYNE-CORPORATION-Modem-DATAPORT-EXPRESS-3711.html
* DataPort Express 3740: https://stason.org/TULARC/pc/modems-telephone-ISDN/P-R/PARADYNE-CORPORATION-Modem-DATAPORT-EXPRESS-3740.html
* Archived DataPort Express V.34 initialization: https://files.mpoli.fi/unpacked/software/win16/net/www/dlfull21.exe/_iew31_2.cab/mdmatt.inf

Voice control-plane compatibility
---------------------------------

The ``rockwell-voice-14400`` profile additionally advertises service class 8.
It accepts both ``+FCLASS=8`` and the Rockwell-style ``#CLS=8`` alias.  Voice
configuration currently covers ``+VIP``, ``+VLS``, ``+VSM``, ``+VGR``, and
``+VGT`` together with their query forms.  The initial voice format is kept
intentionally small: 8-bit linear samples at 8000 Hz.

This support is a control-plane compatibility layer.  ``+VTX``, ``+VRX``, and
``+VTR`` return ``ERROR`` because voice sample playback, recording, and duplex
transport have not yet been connected to QEMU audio.  Advertising those states
before a sample path exists would let guest software enter a mode the backend
cannot fulfill.

TCP data transport
------------------

The modem can use a TCP connection as its emulated telephone-line data path.
Configure a destination with both ``host`` and ``port``::

  -chardev modem,id=modem0,model=hayes-accura-2400,host=127.0.0.1,port=2323 \
    -serial chardev:modem0

With a TCP destination configured, ``ATD`` starts a non-blocking TCP
connection.  The guest receives ``CONNECT`` only after the connection is
established and ``NO CARRIER`` if the connection fails or the remote endpoint
closes it.  While online, serial payload bytes are forwarded bidirectionally
between the guest UART and the TCP stream.  ``+++`` returns to command mode and
``ATH`` closes the TCP connection.

The dialed Hayes number is intentionally kept separate from the TCP endpoint.
This lets DOS, Windows and other legacy dialers continue to issue ordinary
telephone-number strings while QEMU maps that emulated line to a host TCP
service.  A phonebook/number-to-endpoint mapping can therefore be added later
without replacing the transport ABI.

If ``host`` and ``port`` are omitted, ``ATD`` and ``ATA`` retain the
existing local-carrier behavior used by modem-detection tests.  Incoming TCP
ringing/``ATA`` service is not implemented yet; this first transport layer is
outbound dialing only.  Voice sample transport also remains separate.


Windows 98 Dial-Up Networking and device naming
------------------------------------------------

Microsoft Dial-Up Adapter is a Windows software network interface installed
by Dial-Up Networking (Microsoft KB Q181599 and Q311357), not an emulated
ISA or PCI Ethernet card. Keep it separate from Unimodem, the COM UART,
and the modem command profile. Do not add a QOM network device or invent a
PnP identifier to replace this guest software component.

Follow the SB16 distinction between generic compatibility models, named
hardware profiles, and aliases. A named modem profile describes only its
implemented command and transport behavior; it is not proof of an exact
physical modem or recovered firmware. The integrated 3740 device is a
convenience combination of an ISA UART and the external modem profile,
not evidence that the historical 3740 was an ISA card. To represent an
external modem separately, attach its chardev to an existing COM port::

  -chardev modem,id=modem0,model=att-paradyne-3740 \\
    -serial chardev:modem0

The generic alternative is ``model=modem-generic`` or the convenience device
``-device modem-generic``. Neither changes the existing default Hayes model
or the established DataPort alias. Use one UART for one connection; do
not instantiate an additional integrated modem on the same COM resources.

A successful AT probe or local simulated CONNECT is not a PPP connection.
The raw TCP transport passes bytes to an explicitly configured endpoint;
for dial-up IP networking it needs a compatible PPP peer at the other end.
PPP LCP, authentication and IPCP belong to the guest and peer, not to the
AT command parser. There is no automatic ISP, host PPP service or telephone
network in this backend. Test modem detection, carrier establishment and
PPP negotiation separately before diagnosing a Windows Dial-Up Adapter fault.

References:

* https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/181599
* https://www.betaarchive.com/wiki/index.php/Microsoft_KB_Archive/311357


AT&T Microelectronics data-pump research
----------------------------------------

The Windows 98 label "Victory 14400 E (AT&T chipset)" is a useful
board identification lead, but the original INF, board markings
and firmware have not been recovered. Do not register it as a
DataPort alias or assume a specific AT command dialect.

AT&T's 1993 product selection guide distinguishes the DSP16A-based
data pump from complete modem chipsets containing a controller and
firmware. The V.32bis generation uses a separate interface chip,
DSP and line codec; the HSM144xD family is a candidate for 14.4
Kbit/s modem designs, not an identification of this board.
The V32PID interface is a separate PCMCIA attachment option.

The reusable header ``include/hw/cpu/dsp16a-arith.h``
implements fixed-point arithmetic primitives from the January 1989
WE DSP16/DSP16A information manual, section 2.5.1:

* signed 16-by-16 multiplication (x and the high half of y);
* product alignment controlled by AUC[1:0], including rejection
  of the reserved fourth encoding;
* sign extension and raw 36-bit accumulator addition;
* optional saturation to signed 32-bit range on accumulator transfer.

The deterministic unit test covers every x word against six boundary
multipliers, both low halves of y, product alignments, accumulator
wrap and saturation. This is not an instruction decoder, complete
DSP execution engine, original modem firmware, or V.32bis data pump.
Status flags, parallel/serial interfaces and cycle timing remain
unimplemented. Existing modem profiles are unchanged.

References:

* AT&T Microelectronics, 1993 Product Selection Guide, data
  communications section:
  https://www.bitsavers.org/components/att/1993_ATT_Microelectronic_Products_Selection_Guide.pdf
* AT&T, WE DSP16 and DSP16A Digital Signal Processor Information
  Manual, January 1989, sections 2.5 and 3.4:
  https://www.bitsavers.org/components/att/dsp/WE_DSP-16_DSP_Information_Manual_Jan89.pdf
* US5809068A, example PCMCIA modem using the AT&T data pump:
  https://patents.google.com/patent/US5809068A/en


Modem chipset family boundaries
-------------------------------

The following are hardware research targets, not new selectable models.
A common modulation standard, package or maximum line rate does not
establish register compatibility, a common instruction set or an OEM
firmware identity.

Rockwell
~~~~~~~~

* RC96DPi and RC144DPi: desktop V.32 and V.32bis data pumps,
  respectively. RC96DPL and RC144DPL are low-power relatives.
  RC144DPG is a 3.3 V variant; RC144DPi-LL supports leased lines.
* RC288DPi/VFC and RC288DPi: distinguish V.FC from V.34.
  RCV336DPi is a later 33.6 Kbit/s data/fax/voice data pump.
* RC144ACi/ACL and RC288ACi/ACL: integrated modem device sets.
  The RC144ACF/SP, RC144ATF/SP, RC288ACF/SP and RC288ATF/SP
  variants have separate designer documentation.

The existing RC288DPi, V.32bis and WinRPI command profiles are not
register-level implementations of these data pumps. Keep command
dialects, pump registers and host-assisted protocols separate.

References:

* Rockwell AT command reference, section 1.2, document 1048:
  https://www.manualzz.com/doc/o/nuant/rockwell-rc288acx--rc144acx-modem-reference-manual-1.-introduction
* Archived Rockwell data-sheet indexes (RC96DPi/RC144DPi, DPL,
  DPG, leased-line and V.FC variants):
  https://www.datasheetarchive.com/?q=rc144dp
  https://lb-pub.se.aws.datasheetarchive.com/?q=v23hdx
  https://lb-pub.se.aws.datasheetarchive.com/?q=rockwell+modem+rc
  https://lb-pub.se.aws.datasheetarchive.com/?q=rc96dpi
  https://lb-pub.se.aws.datasheetarchive.com/?q=data+cabinets

AT&T Microelectronics
~~~~~~~~~~~~~~~~~~~~~

The January 1996 product selection guide, tables 1-4, identifies
separate data-pump, complete modem and controllerless families:

* HSM192DD/LD/PD: 19.2 Kbit/s data pumps using the 16A32-MJ
  DSP and V.32 interface, with desktop, laptop and PCMCIA variants.
  The codec differs by package.
* HSM288DD/PD: 28.8 Kbit/s V.34 data pumps using 16345-AC and
  VALV 34; the +D variants use 16345-AD for simultaneous voice
  and data. HSM288PD+C uses the VALV 31 interface.
* HSM288DC/PC: complete controller-based modem chipsets.
* HSM192DW+S and HSM288DW+S: controllerless chipsets requiring
  host driver logic, not an ordinary external Hayes modem.

The catalog lists CSP1027 and CSP1635 codecs, and the optional PID2
bus interface and 2560ABL optical DAA. Verify each constituent's
register and timing documentation before implementing it. The WE DSP16A
arithmetic helper is a starting point, not proof that every later DSP
has identical instruction semantics.

Reference:

* AT&T Microelectronics, Product Selection Guide, January 1996,
  pages 2-6 through 2-10 (file archived as 1995):
  https://www.bitsavers.org/components/att/1995_ATT_Product_Selection_Guide.pdf

Other documented families
~~~~~~~~~~~~~~~~~~~~~~~~~

* Cirrus Logic CL-MD1414UXX: 14.4 Kbit/s data/fax/voice device
  sets; CL-MD1414BA combines modem and sound-card functionality.
* Texas Instruments TMS320C54V90: embedded V.90 modem DSP.
  Do not substitute the WE DSP16A instruction set for TMS320C54x.

References:

* Cirrus Logic data-sheet index:
  https://www.datasheetarchive.com/?q=cl1+adpcm
* EDN, June 1, 1994, CL-MD1414BA:
  https://www.edn.com/chipset-combines-modem-sound-card/
* Texas Instruments TMS320C54V90 product documentation:
  https://www.ti.com/product/TMS320C54V90

Implementation order
~~~~~~~~~~~~~~~~~~~~

Prioritize documented arithmetic and register semantics, then DSP
interfaces, codec sample transport, and line state. Reuse modulation
and framing algorithms only where supported by the relevant standard;
keep board-specific controller firmware and bus attachment separate.
Test each variant against its documented limits and reset behavior.
Do not add aliases or advertise hardware capabilities on the basis of
this research alone.


HSM192 data-pump variants
------------------------

The January 1996 AT&T guide, table 1, lists nine 19.2 Kbit/s
data-pump variants using the 16A32-MJ DSP and V.32 interface.
HSM192DD uses the T7525 codec. HSM192LD and HSM192PD use CSP1027;
each has +3 (3.3 V), +C (cellular) and +C3 (both) variants.
HSM192DW+S instead uses 1632-MS and host-side controller logic.
Do not equate its firmware with the MJ data pump.

The DSP16A arithmetic helper now models the AUC-controlled register
transfers from the January 1989 WE DSP16/DSP16A information manual,
section 2.5, tables 2-1 and 2-2. High-word writes to Y, A0 and A1
independently clear or preserve the low word; accumulator high-word
writes sign-extend the guard bits. Low-word writes preserve the upper
bits. Accumulator reads apply the selected accumulator's active-low
SAT control before selecting either bus word. The test exhausts the
16-bit input word space and all 128 AUC settings, including the
independence of CLR and SAT fields. These are base DSP16A primitives,
not verified MJ firmware execution or a complete HSM192 device.
The companion ``include/hw/cpu/dsp16a-psw.h`` implements PSW
guard-bit access (table 2-1) and DAU result flags (section 3.3).
It separates 36-bit logical overflow from 32-bit mathematical
overflow, and computes sign and zero from the wrapped result.
Explicit PSW writes replace both guard nibbles while preserving
the low 32 bits of each accumulator. A0[V] and A1[V] remain
independently writable status bits; their automatic instruction
update rules are not modeled. Reserved bits read zero and ignore
writes as an emulator policy. Add/subtract helpers accept raw
36-bit operands and use a wide signed intermediate. Ordinary
register transfers do not recompute DAU flags.

The standalone PSW test exercises every 16-bit register image,
signed overflow boundaries, prior flag replacement and accumulator
status preservation. AUC reset retention, instruction-level
overflow latch behavior, peripheral timing and the V.32 interface
remain unimplemented.

References:

* AT&T Microelectronics, Product Selection Guide, January 1996,
  tables 1 and 3:
  https://www.bitsavers.org/components/att/1995_ATT_Product_Selection_Guide.pdf
* AT&T, WE DSP16 and DSP16A Digital Signal Processor Information
  Manual, January 1989, section 2.5:
  https://www.bitsavers.org/components/att/dsp/WE_DSP-16_DSP_Information_Manual_Jan89.pdf
