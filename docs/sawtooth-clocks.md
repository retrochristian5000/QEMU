# Sawtooth clock consistency

References:
- Apple, Power Mac G4 Computer developer note, chapter 2, pp. 26-29:
  https://leopard-adc.pepas.com/documentation/Hardware/Developer_Notes/Macintosh_CPUs-G4/Original_PowerMac_G4/Original_G4.pdf
- Motorola MPC7400 User's Manual, time base and decrementer:
  https://www.nxp.com/docs/en/reference-manual/MPC7400UM.pdf
- Rockwell R6522 VIA data sheet, timer operation, pp. 2-42 to 2-45:
  https://www.princeton.edu/~mae412/HANDOUTS/Datasheets/6522.pdf

Use the 100 MHz bus divided by four as TCG's 25 MHz timebase.
Pass the selected timebase rate consistently to CPU/DEC, fw_cfg and
MacIO. Select the original 400 MHz SKU for Sawtooth's TCG firmware
clock-frequency property; this is nominal metadata, not a TCG speed cap.
Generic mac99 retains the historical 900 MHz property.

The PMU and CUDA timers now both initialize to 4700000 / 6 Hz, rather
than treating the approximately 1276 ns cycle period as a frequency.
Set the parent frequency before reset. Initialize the Timer 2 reset
counter and timestamp, leaving its deadline inactive until programming.

CUDA's legacy calibration factor is unchanged, but use a 128-bit
intermediate and convert calibrated tick deadlines back to virtual
nanoseconds. Retain the existing migrated load_time representation.
Older snapshots may have stale scheduled deadlines until reprogrammed.

No oscillator, CPU cycle, VIA pulse-count or complete one-shot timer
model is added. The physical VIA clock rate and KeyLargo clock domains
merit separate verification. QTests cover elapsed counts and Timer 2
interrupt assertion at a nonzero virtual epoch and beyond the previous
64-bit multiplication overflow threshold.
