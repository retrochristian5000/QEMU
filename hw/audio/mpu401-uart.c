/*
 * ISA MPU-401 UART-compatible MIDI interface (not intelligent mode).
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Creative Sound Blaster Series Hardware Programming Guide, chapter 5.
 * The backend transports raw MIDI bytes, not audio or parsed messages.
 */
#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "chardev/char-fe.h"
#include "hw/audio/mpu401-uart.h"
#include "waveblaster-synth.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/isa/isa.h"
#include "migration/vmstate.h"

OBJECT_DECLARE_SIMPLE_TYPE(MPU401UARTState, MPU401_UART)

#define MPU_RX_SIZE 256
#define MPU_HOST_TX_SIZE 256
#define MPU_BYTE_NS 320000 /* 31.25 kbaud, 8 data bits + start/stop. */
#define MPU_RX_EMPTY 0x80
#define MPU_TX_BUSY 0x40
#define MPU_ACK 0xfe

typedef struct MPUHostTx {
    uint8_t bytes[MPU_HOST_TX_SIZE];
    unsigned int head;
    unsigned int count;
    bool overflow_logged;
} MPUHostTx;

struct MPU401UARTState {
    ISADevice parent_obj;
    MemoryRegion io;
    CharFrontend chr;
    CharFrontend waveblaster;
    WaveBlasterSynth *synth;
    qemu_irq irq_out;
    QEMUTimer *tx_timer;
    QEMUTimer *rx_timer;
    QEMUTimer *host_tx_timer;
    MPUHostTx midi_tx;
    MPUHostTx wave_tx;
    int64_t rx_deadline;
    uint32_t iobase;
    uint32_t irq;
    uint8_t rx[MPU_RX_SIZE];
    uint32_t rx_timestamp[MPU_RX_SIZE];
    int64_t dsp_epoch;
    bool dsp_timestamp;
    bool dsp_saved_poll;
    unsigned int rx_head;
    unsigned int rx_count; /* Includes bytes awaiting serial completion. */
    unsigned int rx_ready;
    uint8_t tx_byte;
    bool tx_busy;
    bool tx_dsp;
    bool dsp_pending;
    uint8_t dsp_byte;
    bool uart;
    bool dsp_poll;
    bool ack_pending;
};

static void mpu_update_irq(MPU401UARTState *s)
{
    qemu_set_irq(s->irq_out, s->uart && (s->ack_pending || s->rx_ready));
}

static void mpu_tx_start(MPU401UARTState *s, uint8_t value, bool dsp)
{
    s->tx_byte = value;
    s->tx_busy = true;
    s->tx_dsp = dsp;
    timer_mod(s->tx_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + MPU_BYTE_NS);
}

static void mpu_tx_next(MPU401UARTState *s)
{
    s->tx_busy = false;
    s->tx_dsp = false;
    if (s->dsp_pending) {
        s->dsp_pending = false;
        mpu_tx_start(s, s->dsp_byte, true);
    }
}

static void mpu_rx_clear(MPU401UARTState *s)
{
    timer_del(s->rx_timer);
    s->rx_head = 0;
    s->rx_count = 0;
    s->rx_ready = 0;
    s->rx_deadline = 0;
}

static void mpu_reset(DeviceState *dev, bool whole_board)
{
    MPU401UARTState *s = MPU401_UART(dev);

    if (whole_board) {
        s->dsp_pending = false;
        timer_del(s->host_tx_timer);
        memset(&s->midi_tx, 0, sizeof(s->midi_tx));
        memset(&s->wave_tx, 0, sizeof(s->wave_tx));
    }
    if (whole_board || !s->tx_dsp) {
        timer_del(s->tx_timer);
        mpu_tx_next(s);
    }
    if (whole_board || s->uart) {
        mpu_rx_clear(s);
    }
    if (whole_board) {
        s->dsp_poll = false;
        s->dsp_timestamp = false;
        s->dsp_saved_poll = false;
    }
    s->uart = false;
    s->ack_pending = false;
    mpu_update_irq(s);
    if (!whole_board && s->dsp_poll) {
        qemu_chr_fe_accept_input(&s->chr);
    }
}

static void mpu_device_reset(DeviceState *dev)
{
    MPU401UARTState *s = MPU401_UART(dev);

    mpu_reset(dev, true);
    waveblaster_synth_reset(s->synth);
}

static int mpu_can_receive(void *opaque)
{
    MPU401UARTState *s = opaque;

    return (s->uart || s->dsp_poll) ? MPU_RX_SIZE - s->rx_count : 0;
}

/* Expose a raw MIDI byte only after its serial frame has arrived. */
static void mpu_rx_complete(void *opaque)
{
    MPU401UARTState *s = opaque;

    if ((!s->uart && !s->dsp_poll) || s->rx_ready == s->rx_count) {
        return;
    }
    if (s->dsp_timestamp && !s->uart) {
        unsigned int slot = (s->rx_head + s->rx_ready) % MPU_RX_SIZE;

        s->rx_timestamp[slot] =
            ((s->rx_deadline - s->dsp_epoch) / 1000000) & 0xffffff;
    }
    s->rx_ready++;
    if (s->rx_ready < s->rx_count) {
        s->rx_deadline += MPU_BYTE_NS;
        timer_mod(s->rx_timer, s->rx_deadline);
    }
    mpu_update_irq(s);
}

static void mpu_receive(void *opaque, const uint8_t *buf, int size)
{
    MPU401UARTState *s = opaque;
    bool idle = s->rx_ready == s->rx_count;

    while (size > 0 && (s->uart || s->dsp_poll) &&
           s->rx_count < MPU_RX_SIZE) {
        unsigned int tail = (s->rx_head + s->rx_count) % MPU_RX_SIZE;

        s->rx[tail] = *buf++;
        s->rx_count++;
        size--;
    }
    if (idle && s->rx_ready < s->rx_count) {
        s->rx_deadline = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + MPU_BYTE_NS;
        timer_mod(s->rx_timer, s->rx_deadline);
    }
}

/*
 * MIDI wire timing has no receiver flow control. Host character queues
 * are independent, bounded adapters, not extra guest UART registers.
 */
static bool mpu_tx_sink(CharFrontend *chr, const uint8_t *byte,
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
        qemu_log_mask(LOG_GUEST_ERROR, "MPU-401 UART: %s output failed\n",
                      name);
    }
    return true;
}

static void mpu_host_drain(CharFrontend *chr, MPUHostTx *q,
                           const char *name)
{
    while (q->count && mpu_tx_sink(chr, &q->bytes[q->head], name)) {
        q->head = (q->head + 1) % MPU_HOST_TX_SIZE;
        q->count--;
    }
}

static void mpu_host_enqueue(CharFrontend *chr, MPUHostTx *q,
                             const char *name, uint8_t value)
{
    if (!qemu_chr_fe_backend_connected(chr) ||
        !qemu_chr_fe_backend_open(chr)) {
        q->head = q->count = 0;
        return;
    }
    if (q->count == MPU_HOST_TX_SIZE) {
        if (!q->overflow_logged) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "MPU-401 UART: %s host queue full; dropping byte\n",
                          name);
            q->overflow_logged = true;
        }
        return;
    }
    q->bytes[(q->head + q->count) % MPU_HOST_TX_SIZE] = value;
    q->count++;
}

static void mpu_host_tx_retry(void *opaque)
{
    MPU401UARTState *s = opaque;

    mpu_host_drain(&s->chr, &s->midi_tx, "MIDI");
    mpu_host_drain(&s->waveblaster, &s->wave_tx, "Wave Blaster");
    if (s->midi_tx.count || s->wave_tx.count) {
        timer_mod(s->host_tx_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + MPU_BYTE_NS);
    } else {
        timer_del(s->host_tx_timer);
    }
}

static void mpu_tx_complete(void *opaque)
{
    MPU401UARTState *s = opaque;

    if (!s->tx_busy) {
        return;
    }

    waveblaster_synth_write(s->synth, s->tx_byte);
    /* Drain older frames first, then enqueue this completed wire byte. */
    mpu_host_drain(&s->chr, &s->midi_tx, "MIDI");
    mpu_host_drain(&s->waveblaster, &s->wave_tx, "Wave Blaster");
    mpu_host_enqueue(&s->chr, &s->midi_tx, "MIDI", s->tx_byte);
    mpu_host_enqueue(&s->waveblaster, &s->wave_tx, "Wave Blaster",
                     s->tx_byte);
    mpu_host_tx_retry(s);
    mpu_tx_next(s);
}

/* SB-MIDI shares the serial output, not the MPU command or IRQ state. */
bool mpu401_uart_dsp_busy(DeviceState *dev)
{
    MPU401UARTState *s = MPU401_UART(dev);

    return s->tx_dsp || s->dsp_pending;
}

bool mpu401_uart_dsp_write(DeviceState *dev, uint8_t value)
{
    MPU401UARTState *s = MPU401_UART(dev);

    if (mpu401_uart_dsp_busy(dev)) {
        return false;
    }
    if (s->tx_busy) {
        s->dsp_pending = true;
        s->dsp_byte = value;
    } else {
        mpu_tx_start(s, value, true);
    }
    return true;
}

void mpu401_uart_dsp_poll_set(DeviceState *dev, bool enabled)
{
    MPU401UARTState *s = MPU401_UART(dev);

    if (!enabled && s->dsp_poll && !s->uart) {
        mpu_rx_clear(s);
    }
    s->dsp_poll = enabled;
    if (enabled) {
        qemu_chr_fe_accept_input(&s->chr);
    }
}

void mpu401_uart_dsp_poll(DeviceState *dev)
{
    mpu401_uart_dsp_poll_set(dev, true);
}

void mpu401_uart_dsp_uart_enter(DeviceState *dev, bool timestamp)
{
    MPU401UARTState *s = MPU401_UART(dev);

    s->dsp_saved_poll = s->dsp_poll;
    s->dsp_timestamp = timestamp;
    s->dsp_epoch = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    if (!s->uart) {
        mpu_rx_clear(s);
    }
    mpu401_uart_dsp_poll(dev);
}

/* One receive owner at a time. MPU UART takes priority when enabled. */
int64_t mpu401_uart_dsp_read(DeviceState *dev, bool consume)
{
    MPU401UARTState *s = MPU401_UART(dev);
    int64_t value;

    if (!s->dsp_poll || s->uart || !s->rx_ready) {
        return -1;
    }
    value = s->rx[s->rx_head];
    if (s->dsp_timestamp) {
        value |= (int64_t)s->rx_timestamp[s->rx_head] << 8;
    }
    if (consume) {
        s->rx_head = (s->rx_head + 1) % MPU_RX_SIZE;
        s->rx_count--;
        s->rx_ready--;
        qemu_chr_fe_accept_input(&s->chr);
    }
    return value;
}

void mpu401_uart_dsp_reset(DeviceState *dev)
{
    MPU401UARTState *s = MPU401_UART(dev);

    if (s->dsp_poll && !s->uart) {
        mpu_rx_clear(s);
    }
    s->dsp_poll = false;
    s->dsp_timestamp = false;
    s->dsp_saved_poll = false;
    s->dsp_pending = false;
    if (s->tx_dsp) {
        timer_del(s->tx_timer);
        mpu_tx_next(s);
    }
}

void mpu401_uart_dsp_uart_exit(DeviceState *dev)
{
    MPU401UARTState *s = MPU401_UART(dev);
    bool restore = s->dsp_saved_poll;

    mpu401_uart_dsp_reset(dev);
    if (restore) {
        mpu401_uart_dsp_poll(dev);
    }
}

static uint64_t mpu_read(void *opaque, hwaddr addr, unsigned int size)
{
    MPU401UARTState *s = opaque;
    uint8_t value = 0xff;

    if (addr == 1) {
        return ((!s->ack_pending && !(s->uart && s->rx_ready)) ? MPU_RX_EMPTY : 0) |
               (s->tx_busy ? MPU_TX_BUSY : 0);
    }
    if (s->ack_pending) {
        s->ack_pending = false;
        value = MPU_ACK;
    } else if (s->uart && s->rx_ready) {
        value = s->rx[s->rx_head];
        s->rx_head = (s->rx_head + 1) % MPU_RX_SIZE;
        s->rx_count--;
        s->rx_ready--;
    }
    mpu_update_irq(s);
    qemu_chr_fe_accept_input(&s->chr);
    return value;
}

static void mpu_write(void *opaque, hwaddr addr, uint64_t value,
                      unsigned int size)
{
    MPU401UARTState *s = opaque;

    if (addr == 1) {
        if (value == 0xff) {
            mpu_reset(DEVICE(s), false);
            s->ack_pending = true;
        } else if (!s->uart && value == 0x3f) {
            /* Do not reinterpret queued SB-MIDI data as MPU data. */
            mpu_rx_clear(s);
            s->uart = true;
            s->ack_pending = true;
            mpu_update_irq(s);
            qemu_chr_fe_accept_input(&s->chr);
        }
        return;
    }
    if (!s->uart || s->tx_busy) {
        return;
    }
    mpu_tx_start(s, value, false);
}

static const MemoryRegionOps mpu_io_ops = {
    .read = mpu_read,
    .write = mpu_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 1 },
    .impl = { .min_access_size = 1, .max_access_size = 1 },
};

static void mpu_init(Object *obj)
{
    MPU401UARTState *s = MPU401_UART(obj);

    qdev_init_gpio_out_named(DEVICE(obj), &s->irq_out, "irq", 1);
    memory_region_init_io(&s->io, obj, &mpu_io_ops, s, TYPE_MPU401_UART, 2);
    s->tx_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, mpu_tx_complete, s);
    s->rx_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, mpu_rx_complete, s);
    s->host_tx_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, mpu_host_tx_retry, s);
}

static void mpu_finalize(Object *obj)
{
    MPU401UARTState *s = MPU401_UART(obj);

    timer_free(s->tx_timer);
    timer_free(s->rx_timer);
    timer_free(s->host_tx_timer);
}

static void mpu_realize(DeviceState *dev, Error **errp)
{
    MPU401UARTState *s = MPU401_UART(dev);
    ISADevice *isa = ISA_DEVICE(dev);

    if (s->irq != MPU401_UART_SHARED_IRQ && (s->irq < 3 || s->irq > 15)) {
        error_setg(errp, "MPU-401 UART: ISA IRQ must be 3 through 15");
        return;
    }
    if (!isa_ioport_range_available(isa, s->iobase, 2, errp)) {
        return;
    }
    if (s->irq != MPU401_UART_SHARED_IRQ) {
        qdev_connect_gpio_out_named(dev, "irq", 0,
                         isa_bus_get_irq(isa_bus_from_device(isa), s->irq));
    } else if (!qdev_get_gpio_out_connector(dev, "irq", 0)) {
        error_setg(errp, "MPU-401 UART: shared IRQ requires board wiring");
        return;
    }

    isa_register_ioport(isa, &s->io, s->iobase);
    qemu_chr_fe_set_handlers(&s->chr, mpu_can_receive, mpu_receive,
                             NULL, NULL, s, NULL, true);
}

bool mpu401_uart_attach_waveblaster(DeviceState *dev, AudioBackend *be,
                                   const char *soundfont,
                                   const uint8_t *mixer_regs, Error **errp)
{
    MPU401UARTState *s = MPU401_UART(dev);

    if (s->synth) {
        error_setg(errp, "MPU-401 UART: daughterboard already attached");
        return false;
    }
    s->synth = waveblaster_synth_new(be, soundfont, mixer_regs, errp);
    return s->synth != NULL;
}

void mpu401_uart_waveblaster_return(DeviceState *dev, int16_t frame[2])
{
    MPU401UARTState *s = MPU401_UART(dev);

    waveblaster_synth_get_return(s->synth, frame);
}

static void mpu_unrealize(DeviceState *dev)
{
    MPU401UARTState *s = MPU401_UART(dev);

    qemu_chr_fe_set_handlers(&s->chr, NULL, NULL, NULL, NULL, NULL, NULL, false);
    mpu_reset(dev, true);
    g_clear_pointer(&s->synth, waveblaster_synth_free);
    memory_region_del_subregion(isa_address_space_io(ISA_DEVICE(dev)), &s->io);
}

/* Raw backend and pending serial timing do not yet have a migration ABI. */
static const VMStateDescription vmstate_mpu = {
    .name = TYPE_MPU401_UART,
    .unmigratable = true,
};

static const Property mpu_properties[] = {
    DEFINE_PROP_UINT32("iobase", MPU401UARTState, iobase, 0x330),
    DEFINE_PROP_UINT32("irq", MPU401UARTState, irq, 9),
    DEFINE_PROP_CHR("chardev", MPU401UARTState, chr),
    DEFINE_PROP_CHR("waveblaster-chardev", MPU401UARTState, waveblaster),
};

static void mpu_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "MPU-401 UART-compatible ISA MIDI interface";
    dc->realize = mpu_realize;
    dc->unrealize = mpu_unrealize;
    dc->hotpluggable = false;
    dc->vmsd = &vmstate_mpu;
    device_class_set_legacy_reset(dc, mpu_device_reset);
    device_class_set_props(dc, mpu_properties);
    set_bit(DEVICE_CATEGORY_SOUND, dc->categories);
}

static const TypeInfo mpu_info = {
    .name = TYPE_MPU401_UART,
    .parent = TYPE_ISA_DEVICE,
    .instance_size = sizeof(MPU401UARTState),
    .instance_init = mpu_init,
    .instance_finalize = mpu_finalize,
    .class_init = mpu_class_init,
};

static void mpu_register_types(void)
{
    type_register_static(&mpu_info);
}

type_init(mpu_register_types)
