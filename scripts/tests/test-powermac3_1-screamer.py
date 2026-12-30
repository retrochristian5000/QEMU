#!/usr/bin/env python3
"""Static contract checks for the PowerMac3,1 Screamer/DAV model."""
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
AUDIO_KCONFIG = (ROOT / "hw/audio/Kconfig").read_text()
AUDIO_MESON = (ROOT / "hw/audio/meson.build").read_text()
PPC_KCONFIG = (ROOT / "hw/ppc/Kconfig").read_text()
MACIO_H = (ROOT / "include/hw/misc/macio/macio.h").read_text()
MACIO_C = (ROOT / "hw/misc/macio/macio.c").read_text()
MAC_NEWWORLD = (ROOT / "hw/ppc/mac_newworld.c").read_text()
SCREAMER_H = (ROOT / "include/hw/audio/screamer.h").read_text()
SCREAMER_C = (ROOT / "hw/audio/screamer.c").read_text()

def require(text: str, needle: str, label: str) -> None:
    if needle not in text:
        raise SystemExit(f"missing {label}: {needle}")

require(AUDIO_KCONFIG, "config SCREAMER", "Screamer Kconfig symbol")
require(AUDIO_MESON, "'CONFIG_SCREAMER'", "Screamer Meson selection")
MISC_KCONFIG = (ROOT / "hw/misc/Kconfig").read_text()
require(MISC_KCONFIG, "    select SCREAMER", "MacIO Screamer link dependency")
if "CONFIG_SCREAMER" in MACIO_H:
    raise SystemExit("device CONFIG_SCREAMER must not leak into public MacIO headers")
require(MACIO_H, "ScreamerState screamer;", "MacIO Screamer child")
require(MACIO_C, 'DEFINE_PROP_BOOL("has-screamer"', "MacIO Screamer gate")
require(MAC_NEWWORLD, 'qdev_prop_set_bit(dev, "has-screamer", sawtooth_topology);',
        "Sawtooth-only Screamer property")
if "#ifdef CONFIG_SCREAMER" in MAC_NEWWORLD:
    raise SystemExit("Sawtooth Screamer runtime property must not be compile-time gated")
require(MACIO_C, "memory_region_add_subregion(&s->bar, 0x14000,",
        "DAV MMIO mapping")
require(MACIO_C,
        "macio_screamer_register_dma(&ns->screamer, &s->dbdma, 0x10, 0x12);",
        "Screamer DB-DMA channels")
for irq in ("NEWWORLD_SCREAMER_IRQ    0x18",
            "NEWWORLD_SCREAMER_TX_IRQ 0x09",
            "NEWWORLD_SCREAMER_RX_IRQ 0x0a"):
    require(MACIO_H, irq, f"Screamer IRQ {irq}")
for rate in ("44100", "29400", "22050", "17640",
             "14700", "11025", "8820", "7350"):
    require(SCREAMER_C, rate, f"Screamer sample rate {rate}")
require(SCREAMER_C, "SCREAMER_CODEC_AMUTE", "output A mute")
require(SCREAMER_C, "SCREAMER_CODEC_CMUTE", "output C mute")
require(SCREAMER_C, "codec_ctrl_regs[2]", "output A attenuation")
require(SCREAMER_C, "codec_ctrl_regs[4]", "output C attenuation")
require(SCREAMER_C, ".big_endian = !(s->regs[SCREAMER_BYTE_SWAP] & 1)",
        "DAV byte-swap handling")
require(SCREAMER_C, "screamer_rx_dma", "capture DMA handler")
require(SCREAMER_C, "timer_mod_ns(s->rx_timer", "paced capture timer")
require(SCREAMER_C, "screamer_save_residual", "DB-DMA residual persistence")
QTEST = (ROOT / "tests/qtest/macio-timer-test.c").read_text()
require(QTEST, "map_sawtooth_keylargo", "Sawtooth downstream MacIO qtest mapping")
require(QTEST, "uninorth_select_cfa1", "UniNorth CFA1 downstream config access")
require(QTEST, "uninorth_read_cfa1", "Sawtooth KeyLargo PCI identity probe")
require(QTEST, "SAWTOOTH_BRIDGE_SLOT    13", "Sawtooth DEC 21154 root slot")
require(QTEST, "SAWTOOTH_MACIO_SLOT     7", "Sawtooth KeyLargo secondary slot")
require(SCREAMER_C, "dma_memory_write", "silence capture progression")
require(SCREAMER_H, "#define SCREAMER_BUFFER_SIZE 0x10000",
        "bounded playback buffer")
require(SCREAMER_H, "bool cell_enabled;", "KeyLargo audio-cell state")
require(SCREAMER_C, 'qdev_init_gpio_in_named(DEVICE(obj), screamer_set_cell_enable,',
        "KeyLargo cell-enable input")
require(SCREAMER_C, '"cell-enable", 1);', "named audio-cell control")
require(SCREAMER_C,
        "audio_be_set_active_out(s->audio_be, s->voice, s->cell_enabled);",
        "host voice follows KeyLargo cell state")
require(SCREAMER_C, "if (!s->cell_enabled) {", "DMA/output gating")
require(MACIO_C, "KL_FCR1_SCREAMER_POWER_MASK", "KeyLargo Screamer enable mask")
require(MACIO_C, "KL_FCR1_SCREAMER_DEFAULT_MASK", "Sawtooth Screamer firmware default")
require(MACIO_C, "keylargo_update_screamer(ns);", "FCR1 to Screamer propagation")
require(SCREAMER_C, ".unmigratable = 1", "migration safety guard")
# A four-byte stereo frame must not be split across host audio writes.
require(SCREAMER_C, "while (free_b >= SCREAMER_SAMPLE_BYTES)",
        "frame-sized host output loop")
require(SCREAMER_C, "if (s->tx_count < SCREAMER_SAMPLE_BYTES && s->dbdma)",
        "refill a partly buffered stereo frame")
require(SCREAMER_C, "len -= len % SCREAMER_SAMPLE_BYTES;",
        "never submit a partial frame")
require(SCREAMER_C, "uint8_t wrapped_frame[SCREAMER_SAMPLE_BYTES];",
        "wrap-safe stereo frame storage")
require(SCREAMER_C, "(s->tx_rpos + i) % SCREAMER_BUFFER_SIZE",
        "wrap-safe stereo frame gathering")
require(SCREAMER_C, "written / SCREAMER_SAMPLE_BYTES",
        "frame-count readback in complete frames")
require(QTEST, "0x2340", "Screamer selected codec readback runtime check")
require(SCREAMER_C, "MEMTXATTRS_UNSPECIFIED) != MEMTX_OK)",
        "DMA transaction failure checks")
if SCREAMER_C.count("DBDMA_fail(io);") != 2:
    raise SystemExit("both Screamer stream directions must report DMA faults")
DBDMA_C = (ROOT / "hw/misc/macio/mac_dbdma.c").read_text()
require(DBDMA_C, "void DBDMA_fail(DBDMA_io *io)", "DMA stream fault handler")
require(QTEST, "test_sawtooth_screamer_dma_fault", "DMA fault runtime check")
print("PowerMac3,1 Screamer contract: ok")
