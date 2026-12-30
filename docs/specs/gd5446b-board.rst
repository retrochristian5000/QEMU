CL-GD5446 revision B PCI profile
================================

The gd5446b-pci device models the CL-GD5446 revision B controller, not a
specific retail card. Its PCI interface, VGA core, RAMDAC, clock
synthesizer, BitBLT, cursor, video overlay, V-Port and DDC controller
are integrated functions. Shared helpers do not imply a substitute chip.

Integrated RAMDAC
-----------------

The revision B profile models the HDR power-down selections and GRE[2:1]
static sync controls as display blanking. Clearing both restores the existing
palette and framebuffer contents. See the TRM sections 8.24 and 8.37.
This does not yet implement physical clock gating, static sync pin voltage,
or GRE-controlled GR33 protection.

System-level power management
-----------------------------

GRE[4] inhibits host display-memory access and blanks scanout (TRM 8.24).
The direct RAM aliases are removed while this bit is set; memory reads
return all ones and writes are discarded. Register access remains available
for wake-up, and clearing the bit restores the unchanged VRAM and palette.
CRTC status polling continues for the first power-down stage. GRE[3]
static-clock mode additionally blocks palette I/O and reports a stable
blanked display status in the precise timing model. Clearing GRE[3]
restores register access to the palette; clearing GRE[4] restores VRAM
access and scanout. Exact stopped counter phase, DCLK output division
and physical DRAM refresh timing remain unmodeled. Internal video-to-video
BitBLT is not suspended.

Signal levels are distinct from supply voltage: MISC[7:6] selects sync
polarity, and GRE[2:1] selects static sync outputs (TRM 4.5 and 8.24).
The analog monitor-sense bit in Input Status 0 (TRM 4.7) is not modeled
as a voltage comparator; the virtual monitor is described by DDC EDID.
No analog pin voltages or supply-voltage faults are simulated.

Electrical specifications (TRM 11.1-11.3): nominal VCC 5 V, operating range
4.75-5.25 V, absolute maximum dissipation 2 W, nominal DAC IREF -6.67 mA,
and maximum analog output current 30 mA per output. The digital ICC limit
is not specified. These are reference data, not an emulated board current
budget or a basis for introducing synthetic voltage-drop failures.

Clock and blanking timing
-------------------------

The revision B precise timing model honors CR1A[5:4] and CR1A[7:6]
as horizontal and vertical blank-end extensions when either CR1B[7]
or CR1B[5] is set (TRM table 4-2 and section 8.32). Writes to either
register recalculate the timing immediately. This extends the blanking
comparators, not the frame dimensions or PLL rate.

CR17[2] divides the vertical scanline counter clock by two (TRM 4.44).
The revision B timing model doubles the frame and vertical retrace edge
periods in horizontal-clock units without changing horizontal blanking.
The display line counter, status port and pending display-start latch
use the same divider. The clock phase remains virtual-time derived.

Display FIFO and memory bandwidth
---------------------------------

SR16[3:0] and CR5C retain the programmed primary and alternate refill
threshold controls (TRM 8.12 and 6.25). The revision B SR1[5] full-bandwidth
mode blanks scanout without modifying VRAM or stopping CRTC sync (TRM
4.16). CPU and BitBLT access are not delayed artificially. Physical
FIFO occupancy, memory arbitration, underflow artifacts, and the buffered
BitBLT command queue are not modeled.

Brightness and color intensity
------------------------------

AR12[3:0] controls the enabled inputs to the attribute palette (TRM
4.63). On revision B, changes invalidate rendered planar graphics even
when VRAM has not changed. The guest's palette and existing DAC expansion
convention are unchanged.

CR5B[4:0] is the unsigned video-window brightness adjustment (TRM 6.24).
Add it to YUV luminance with saturation at 255 before RGB conversion,
including AccuPak playback. It has no effect on RGB overlays or the
primary VGA palette. Changes invalidate the active overlay; this is not
a monitor backlight or global gamma adjustment.

External components
-------------------

* Display DRAM: modeled as 4 MiB. Historical 8 and 16 MiB backing
  allocations are compatibility settings, not installed DRAM.
  CPU, BitBLT and scanout must use the physical limit. The 1, 2 and
  3 MiB hardware configurations are not implemented.
* Option ROM: SeaVGABIOS is compatible firmware, not an original
  manufacturer-specific ROM or physical ROM chip identification.
* Subsystem identity: set board-subsystem-id to the documented board
  ROM-derived value when known. The compatibility default does not
  identify a particular retail card.
* Generated DDC EDID represents a virtual attached monitor, not a
  graphics-card configuration EEPROM. No such EEPROM is modeled.
* No external video decoder or capture source is connected. The
  CL-PX4072 interface does not establish that every board has that chip.

Reference: Cirrus Logic, CL-GD5446 Technical Reference Manual,
November 1996, sections 2.2-2.7, 7.2, 7.4-7.8, 8.36 and appendices
A2, B2 and B3:
https://bitsavers.org/components/cirrusLogic/_dataSheets/385446-002_CL-GD5446_Technical_Reference_199611.pdf
