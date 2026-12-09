/*
 * Shared MIDI UART wire timing and bounded host output adapter.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_AUDIO_MIDI_UART_H
#define HW_AUDIO_MIDI_UART_H

#include "chardev/char-fe.h"
#include "qemu/timer.h"

#define MIDI_FRAME_NS 320000 /* 31250 baud, 8N1. */
#define MIDI_HOST_TX_SIZE 256

typedef struct MIDIHostTx {
    uint8_t bytes[MIDI_HOST_TX_SIZE];
    uint32_t head;
    uint32_t count;
    bool overflow_logged;
} MIDIHostTx;

void midi_host_drain(CharFrontend *chr, MIDIHostTx *q, const char *name);
void midi_host_enqueue(CharFrontend *chr, MIDIHostTx *q, const char *name,
                       uint8_t value);

static inline void midi_uart_arm_frame(QEMUTimer *timer)
{
    timer_mod(timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + MIDI_FRAME_NS);
}

#endif
