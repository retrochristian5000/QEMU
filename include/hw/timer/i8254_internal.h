/*
 * QEMU 8253/8254 - internal interfaces
 *
 * Copyright (c) 2011 Jan Kiszka, Siemens AG
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#ifndef QEMU_I8254_INTERNAL_H
#define QEMU_I8254_INTERNAL_H

#include "hw/isa/isa.h"
#include "hw/timer/i8254.h"
#include "qemu/timer.h"

typedef struct PITChannelState {
    int count; /* can be 65536 */
    uint16_t latched_count;
    uint8_t count_latched;
    uint8_t status_latched;
    uint8_t status;
    uint8_t read_state;
    uint8_t write_state;
    uint8_t write_latch;
    uint8_t rw_mode;
    uint8_t mode; /* Raw control-word mode bits for status read-back. */
    uint8_t bcd; /* Programmed control-word bit. */
    bool bcd_active; /* Loaded count uses packed decimal. */
    uint8_t gate; /* timer start */
    int64_t count_load_time;
    int64_t gate_stop_time;
    bool gate_paused;
    bool trigger_wait; /* Modes 1/5 await the initial GATE edge. */
    int32_t trigger_reload; /* Pending CR, zero if already transferred. */
    /* irq handling */
    int64_t next_transition_time;
    QEMUTimer *irq_timer;
    qemu_irq irq;
    uint32_t irq_disabled;
} PITChannelState;

struct PITCommonState {
    ISADevice dev;
    MemoryRegion ioports;
    uint32_t iobase;
    PITChannelState channels[3];
    /* Bit per counter waiting for its initial count after a control word. */
    uint8_t pending_initial_count;
    bool refresh_parity;
};

struct PITCommonClass {
    DeviceClass parent_class;

    void (*set_channel_gate)(PITCommonState *s, PITChannelState *sc, int val);
    void (*get_channel_info)(PITCommonState *s, PITChannelState *sc,
                             PITChannelInfo *info);
    int (*get_refresh)(PITCommonState *s);
    void (*pre_save)(PITCommonState *s);
    void (*post_load)(PITCommonState *s);
};

/* Mode encodings 6 and 7 select modes 2 and 3, respectively. */
static inline uint8_t pit_effective_mode(const PITChannelState *s)
{
    return s->mode >= 6 ? s->mode - 4 : s->mode;
}

int pit_periodic_refresh(PITCommonState *pit);
unsigned pit_bcd_decode(unsigned raw);
int pit_get_count_at(PITChannelState *s, int64_t current_time, bool is_8253);
int pit_get_out(PITChannelState *s, int64_t current_time);
void pit_get_irq_timing(PITChannelState *s, int64_t current_time,
                        int *out, int64_t *next_transition);
int64_t pit_get_next_transition_time(PITChannelState *s, int64_t current_time);
void pit_get_channel_info_common(PITCommonState *s, PITChannelState *sc,
                                 PITChannelInfo *info);
void pit_reset_common(PITCommonState *s);

#endif /* QEMU_I8254_INTERNAL_H */
