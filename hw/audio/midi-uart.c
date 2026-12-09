/*
 * Shared MIDI UART host output adapter.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "midi-uart.h"

/*
 * MIDI wire timing has no receiver flow control. Host character queues
 * are independent, bounded adapters, not extra guest UART registers.
 */
static bool midi_tx_sink(CharFrontend *chr, const uint8_t *byte,
                        const char *name)
{
    int ret;

    if (!qemu_chr_fe_backend_connected(chr) ||
        !qemu_chr_fe_backend_open(chr)) {
        return true;
    }
    ret = qemu_chr_fe_write(chr, byte, 1);
    if (ret == 0 || (ret < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))) {
        return false;
    }
    if (ret < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "MIDI UART: %s output failed\n",
                      name);
    }
    return true;
}

void midi_host_drain(CharFrontend *chr, MIDIHostTx *q,
                           const char *name)
{
    while (q->count && midi_tx_sink(chr, &q->bytes[q->head], name)) {
        q->head = (q->head + 1) % MIDI_HOST_TX_SIZE;
        q->count--;
    }
}

void midi_host_enqueue(CharFrontend *chr, MIDIHostTx *q,
                             const char *name, uint8_t value)
{
    if (!qemu_chr_fe_backend_connected(chr) ||
        !qemu_chr_fe_backend_open(chr)) {
        q->head = q->count = 0;
        return;
    }
    if (q->count == MIDI_HOST_TX_SIZE) {
        if (!q->overflow_logged) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "MIDI UART: %s host queue full; dropping byte\n",
                          name);
            q->overflow_logged = true;
        }
        return;
    }
    q->bytes[(q->head + q->count) % MIDI_HOST_TX_SIZE] = value;
    q->count++;
}

