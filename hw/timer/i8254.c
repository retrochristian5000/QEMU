/*
 * QEMU 8253/8254 interval timer emulation
 *
 * Copyright (c) 2003-2004 Fabrice Bellard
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

#include "qemu/osdep.h"
#include "hw/core/irq.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "hw/timer/i8254.h"
#include "hw/timer/hpet.h"
#include "hw/timer/i8254_internal.h"
#include "qom/object.h"
#include "trace.h"

//#define DEBUG_PIT

#define RW_STATE_LSB 1
#define RW_STATE_MSB 2
#define RW_STATE_WORD0 3
#define RW_STATE_WORD1 4

typedef struct PITClass PITClass;
typedef struct PITState PITState;
DECLARE_OBJ_CHECKERS(PITState, PITClass, PIT, TYPE_I8254)

struct PITState {
    PITCommonState parent_obj;
    char *model;
    bool is_8253;
    bool board_wired;
    bool strict_programming;
};

struct PITClass {
    PITCommonClass parent_class;

    DeviceRealize parent_realize;
    const char *fixed_model;
};

static void pit_irq_timer_update(PITChannelState *s, int64_t current_time);
static void pit_apply_count(PITCommonState *pit, PITChannelState *s, int val);

static bool pit_hardware_trigger(PITCommonState *pit, PITChannelState *s)
{
    PITState *ps = PIT(pit);
    unsigned mode = pit_effective_mode(s);

    return ps->strict_programming && !ps->is_8253 &&
           (mode == 1 || mode == 5);
}

/*
 * The existing migrated null-count bits also identify a channel waiting
 * for the first complete count after a control word. Do not run the
 * previous counting sequence under the newly selected mode.
 */
static bool pit_waiting_for_count(PITCommonState *pit, PITChannelState *s)
{
    PITState *ps = PIT(pit);

    return ps->strict_programming && !ps->is_8253 &&
           (pit->pending_initial_count & (1U << (s - pit->channels)));
}

/* Only the strict userspace 8254 exposes a programmed refresh source. */
static int pit_get_refresh(PITCommonState *pit)
{
    PITState *ps = PIT(pit);

    if (!ps->strict_programming || ps->is_8253) {
        return -1;
    }
    return pit_periodic_refresh(pit);
}

static void pit_preserve_refresh(PITCommonState *pit, PITChannelState *s)
{
    if (s == &pit->channels[1] && pit_get_refresh(pit) >= 0) {
        pit->refresh_parity = pit_periodic_refresh(pit);
    }
}

static int pit_programmed_out(PITChannelState *s)
{
    return pit_effective_mode(s) != 0;
}

static void pit_hold_initial_out(PITChannelState *s)
{
    s->next_transition_time = -1;
    if (s->irq_timer) {
        timer_del(s->irq_timer);
        if (!s->irq_disabled) {
            qemu_set_irq(s->irq, pit_programmed_out(s));
        }
    }
}

static int pit_get_programmed_out(PITCommonState *pit, PITChannelState *s,
                                  int64_t now)
{
    return pit_waiting_for_count(pit, s) ? pit_programmed_out(s) :
                                          pit_get_out(s, now);
}

static void pit_get_channel_info_programmed(PITCommonState *pit,
                                            PITChannelState *s,
                                            PITChannelInfo *info)
{
    pit_get_channel_info_common(pit, s, info);
    if (pit_waiting_for_count(pit, s)) {
        info->out = pit_programmed_out(s);
    }
}

static int pit_get_count(PITChannelState *s, bool is_8253)
{
    return pit_get_count_at(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL),
                            is_8253);
}

static bool pit_level_gate(PITCommonState *pit, PITChannelState *s)
{
    PITState *ps = PIT(pit);
    unsigned mode = pit_effective_mode(s);

    return ps->strict_programming && !ps->is_8253 &&
           (mode == 0 || mode == 4);
}

/* val must be 0 or 1 */
static void pit_set_channel_gate(PITCommonState *s, PITChannelState *sc,
                                 int val)
{
    if (pit_waiting_for_count(s, sc)) {
        sc->gate = val;
        return;
    }

    switch (pit_effective_mode(sc)) {
    default:
    case 0:
    case 4:
        /* Intel 231164-005, modes 0 and 4: GATE pauses the count. */
        if (pit_level_gate(s, sc) && sc->gate != val) {
            int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

            if (!val) {
                sc->gate_stop_time = MAX(now, sc->count_load_time);
                sc->gate_paused = true;
            } else if (sc->gate_paused) {
                if (now > sc->gate_stop_time) {
                    sc->count_load_time += now - sc->gate_stop_time;
                }
                sc->gate_paused = false;
            }
            sc->gate = val;
            pit_irq_timer_update(sc, now);
            return;
        }
        break;
    case 1:
    case 5:
        if (sc->gate < val) {
            /* A hardware trigger transfers CR to the counting element. */
            if (pit_hardware_trigger(s, sc)) {
                int count = sc->trigger_reload ? sc->trigger_reload : sc->count;

                sc->trigger_reload = 0;
                sc->trigger_wait = false;
                pit_apply_count(s, sc, count);
            } else {
                sc->count_load_time = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
                pit_irq_timer_update(sc, sc->count_load_time);
            }
        }
        break;
    case 2:
    case 3:
        if (sc->gate != val) {
            int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

            if (val) {
                /* Restart counting on the rising edge. */
                sc->count_load_time = now;
            }
            sc->gate = val;
            pit_irq_timer_update(sc, now);
        }
        return;
    }
    sc->gate = val;
}

static void pit_apply_count(PITCommonState *pit, PITChannelState *s,
                            int val)
{
    PITState *ps = PIT(pit);

    /* Undefined decimal digits retain legacy binary behavior. */
    s->bcd_active = ps->strict_programming && !ps->is_8253 &&
                    s->bcd && pit_bcd_decode(val);
    if (val == 0) {
        val = 0x10000;
    }
    s->count_load_time = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->count = val;
    s->gate_paused = pit_level_gate(pit, s) && !s->gate;
    s->gate_stop_time = s->gate_paused ? s->count_load_time : 0;
    pit_irq_timer_update(s, s->count_load_time);
}

static void pit_load_count(PITCommonState *pit, PITChannelState *s, int val)
{
    if (pit_hardware_trigger(pit, s)) {
        /* Intel 231164-005: a new CR takes effect only on a trigger. */
        s->trigger_reload = val ? val : 0x10000;
        return;
    }
    pit_apply_count(pit, s, val);
}

/* if already latched, do not latch again */
static void pit_latch_count(PITChannelState *s, bool is_8253)
{
    if (!s->count_latched) {
        s->latched_count = pit_get_count(s, is_8253);
        s->count_latched = s->rw_mode;
    }
}

static void pit_ioport_write(void *opaque, hwaddr addr,
                             uint64_t val, unsigned size)
{
    PITState *ps = PIT(opaque);
    PITCommonState *pit = &ps->parent_obj;
    int channel, access;
    PITChannelState *s;

    trace_pit_ioport_write(addr, val);

    addr &= 3;
    if (addr == 3) {
        channel = val >> 6;
        if (channel == 3) {
            /* Counter select 3 is reserved on the original 8253. */
            if (ps->is_8253) {
                return;
            }
            /* read back command */
            for(channel = 0; channel < 3; channel++) {
                s = &pit->channels[channel];
                if (val & (2 << channel)) {
                    if (!(val & 0x20)) {
                        pit_latch_count(s, ps->is_8253);
                    }
                    if (!(val & 0x10) && !s->status_latched) {
                        /* status latch */
                        /* Deferred reloads remain TODO. */
                        s->status =
                            (pit_get_programmed_out(pit, s,
                                qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL)) << 7) |
                            (((pit->pending_initial_count & (1U << channel)) ||
                              s->trigger_reload) ? 0x40 : 0) |
                            (s->rw_mode << 4) |
                            (s->mode << 1) |
                            s->bcd;
                        s->status_latched = 1;
                    }
                }
            }
        } else {
            s = &pit->channels[channel];
            access = (val >> 4) & 3;
            if (access == 0) {
                pit_latch_count(s, ps->is_8253);
            } else {
                pit_preserve_refresh(pit, s);
                /* Reprogramming releases any outstanding count latch. */
                s->count_latched = 0;
                /* Preserve the default model's historical status semantics. */
                if ((ps->model || ps->strict_programming) && !ps->is_8253) {
                    pit->pending_initial_count |= 1U << channel;
                }
                s->rw_mode = access;
                s->read_state = access;
                s->write_state = access;

                s->mode = (val >> 1) & 7;
                s->bcd = val & 1;
                s->trigger_reload = 0;
                s->trigger_wait = pit_hardware_trigger(pit, s);
                s->gate_paused = false;
                s->gate_stop_time = 0;
                if (pit_waiting_for_count(pit, s)) {
                    pit_hold_initial_out(s);
                }
            }
        }
    } else {
        s = &pit->channels[addr];
        if (s->write_state != RW_STATE_WORD0) {
            pit_preserve_refresh(pit, s);
        }
        switch(s->write_state) {
        default:
        case RW_STATE_LSB:
            pit->pending_initial_count &= ~(1U << addr);
            pit_load_count(pit, s, val);
            break;
        case RW_STATE_MSB:
            pit->pending_initial_count &= ~(1U << addr);
            pit_load_count(pit, s, val << 8);
            break;
        case RW_STATE_WORD0:
            s->write_latch = val;
            s->write_state = RW_STATE_WORD1;
            break;
        case RW_STATE_WORD1:
            pit->pending_initial_count &= ~(1U << addr);
            pit_load_count(pit, s, s->write_latch | (val << 8));
            s->write_state = RW_STATE_WORD0;
            break;
        }
    }
}

static uint64_t pit_ioport_read(void *opaque, hwaddr addr,
                                unsigned size)
{
    PITState *ps = PIT(opaque);
    PITCommonState *pit = &ps->parent_obj;
    int ret, count;
    PITChannelState *s;

    addr &= 3;

    if (addr == 3) {
        /* Mode/Command register is write only, read is ignored */
        return 0;
    }

    s = &pit->channels[addr];
    if (s->status_latched) {
        s->status_latched = 0;
        ret = s->status;
    } else if (s->count_latched) {
        switch(s->count_latched) {
        default:
        case RW_STATE_LSB:
            ret = s->latched_count & 0xff;
            s->count_latched = 0;
            break;
        case RW_STATE_MSB:
            ret = s->latched_count >> 8;
            s->count_latched = 0;
            break;
        case RW_STATE_WORD0:
            ret = s->latched_count & 0xff;
            s->count_latched = RW_STATE_MSB;
            break;
        }
    } else {
        switch(s->read_state) {
        default:
        case RW_STATE_LSB:
            count = pit_get_count(s, ps->is_8253);
            ret = count & 0xff;
            break;
        case RW_STATE_MSB:
            count = pit_get_count(s, ps->is_8253);
            ret = (count >> 8) & 0xff;
            break;
        case RW_STATE_WORD0:
            count = pit_get_count(s, ps->is_8253);
            ret = count & 0xff;
            s->read_state = RW_STATE_WORD1;
            break;
        case RW_STATE_WORD1:
            count = pit_get_count(s, ps->is_8253);
            ret = (count >> 8) & 0xff;
            s->read_state = RW_STATE_WORD0;
            break;
        }
    }

    trace_pit_ioport_read(addr, ret);

    return ret;
}

static void pit_irq_timer_update(PITChannelState *s, int64_t current_time)
{
    int64_t expire_time;
    int irq_level;

    if (!s->irq_timer || s->irq_disabled) {
        return;
    }
    pit_get_irq_timing(s, current_time, &irq_level, &expire_time);
    qemu_set_irq(s->irq, irq_level);
#ifdef DEBUG_PIT
    printf("irq_level=%d next_delay=%f\n",
           irq_level,
           (double)(expire_time - current_time) / NANOSECONDS_PER_SECOND);
#endif
    s->next_transition_time = expire_time;
    if (expire_time != -1)
        timer_mod(s->irq_timer, expire_time);
    else
        timer_del(s->irq_timer);
}

static void pit_irq_timer(void *opaque)
{
    PITChannelState *s = opaque;

    if (trace_event_get_state_backends(TRACE_PIT_IRQ_DEADLINE)) {
        int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        trace_pit_irq_deadline(s->next_transition_time, now,
                               pit_effective_mode(s), s->count);
    }
    pit_irq_timer_update(s, s->next_transition_time);
}

static void pit_reset(DeviceState *dev)
{
    PITCommonState *pit = PIT_COMMON(dev);
    PITChannelState *s;

    pit_reset_common(pit);

    s = &pit->channels[0];
    if (!s->irq_disabled) {
        timer_mod(s->irq_timer, s->next_transition_time);
    }
}

/* When HPET is operating in legacy mode, suppress the ignored timer IRQ,
 * reenable it when legacy mode is left again. */
static void pit_irq_control(void *opaque, int n, int enable)
{
    PITCommonState *pit = opaque;
    PITChannelState *s = &pit->channels[0];

    if (enable) {
        s->irq_disabled = 0;
        if (pit_waiting_for_count(pit, s)) {
            pit_hold_initial_out(s);
        } else {
            pit_irq_timer_update(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        }
    } else {
        s->irq_disabled = 1;
        timer_del(s->irq_timer);
    }
}

static const MemoryRegionOps pit_ioport_ops = {
    .read = pit_ioport_read,
    .write = pit_ioport_write,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void pit_post_load(PITCommonState *s)
{
    PITChannelState *sc = &s->channels[0];

    if (pit_waiting_for_count(s, sc) || sc->gate_paused) {
        sc->next_transition_time = -1;
        timer_del(sc->irq_timer);
    } else if (sc->next_transition_time != -1 && !sc->irq_disabled) {
        timer_mod(sc->irq_timer, sc->next_transition_time);
    } else {
        timer_del(sc->irq_timer);
    }
}

void i8254_pit_set_board_wiring(ISADevice *dev)
{
    PIT(dev)->board_wired = true;
}

static int pit_check_peer(DeviceState *peer, void *opaque)
{
    DeviceState *dev = opaque;

    if (peer != dev && qdev_is_realized(peer) &&
        qdev_get_parent_bus(peer) == qdev_get_parent_bus(dev) &&
        object_dynamic_cast(OBJECT(peer), TYPE_PIT_COMMON)) {
        return -1;
    }
    return 0;
}

static void pit_realizefn(DeviceState *dev, Error **errp)
{
    PITState *ps = PIT(dev);
    PITCommonState *pit = &ps->parent_obj;
    PITClass *pc = PIT_GET_CLASS(dev);
    PITChannelState *s;
    ISADevice *isadev = ISA_DEVICE(dev);
    ISABus *bus = isa_bus_from_device(isadev);

    if (pc->fixed_model) {
        if (ps->model && strcmp(ps->model, pc->fixed_model)) {
            error_setg(errp, "%s requires model=%s",
                       object_get_typename(OBJECT(dev)), pc->fixed_model);
            return;
        }
        if (!ps->model) {
            ps->model = g_strdup(pc->fixed_model);
        }
    }

    if (!ps->board_wired) {
        if (qbus_walk_children(BUS(bus), pit_check_peer,
                               NULL, NULL, NULL, dev)) {
            error_setg(errp, "%s: ISA bus already has a system PIT; "
                       "disable the motherboard PIT before adding another",
                       object_get_typename(OBJECT(dev)));
            return;
        }
        if (hpet_find()) {
            error_setg(errp, "%s: explicit ISA PIT requires HPET disabled; "
                       "the motherboard normally wires their interrupts",
                       object_get_typename(OBJECT(dev)));
            return;
        }
        if (pit->iobase == UINT32_MAX) {
            pit->iobase = 0x40;
        }
        if (!bus->irqs_in || !bus->irqs_in[0]) {
            error_setg(errp, "%s: ISA IRQ0 is not connected",
                       object_get_typename(OBJECT(dev)));
            return;
        }
        if (!isa_ioport_range_available(isadev, pit->iobase, 4, errp)) {
            return;
        }
    }

    if (ps->model && strcmp(ps->model, "i8253") == 0) {
        ps->is_8253 = true;
    } else if (ps->model && strcmp(ps->model, "i8254") != 0) {
        error_setg(errp, "Unsupported ISA PIT model '%s'; use i8253 or i8254",
                   ps->model);
        return;
    }

    s = &pit->channels[0];
    /* the timer 0 is connected to an IRQ */
    s->irq_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, pit_irq_timer, s);
    qdev_init_gpio_out(dev, &s->irq, 1);

    memory_region_init_io(&pit->ioports, OBJECT(pit), &pit_ioport_ops,
                          pit, "pit", 4);

    qdev_init_gpio_in(dev, pit_irq_control, 1);

    pc->parent_realize(dev, errp);
    if (!ps->board_wired) {
        isa_connect_gpio_out(isadev, 0, 0);
    }
}

static const Property pit_properties[] = {
    DEFINE_PROP_STRING("model", PITState, model),
    DEFINE_PROP_BOOL("strict-programming", PITState, strict_programming, false),
};

static void pit_class_initfn(ObjectClass *klass, const void *data)
{
    PITClass *pc = PIT_CLASS(klass);
    PITCommonClass *k = PIT_COMMON_CLASS(klass);
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_parent_realize(dc, pit_realizefn, &pc->parent_realize);
    dc->desc = "Generic ISA programmable interval timer (8253/8254 compatible)";
    dc->user_creatable = true;
    dc->hotpluggable = false;
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
    k->set_channel_gate = pit_set_channel_gate;
    k->get_channel_info = pit_get_channel_info_programmed;
    k->get_refresh = pit_get_refresh;
    k->post_load = pit_post_load;
    device_class_set_legacy_reset(dc, pit_reset);
    device_class_set_props(dc, pit_properties);
}

static const TypeInfo pit_info = {
    .name          = TYPE_I8254,
    .parent        = TYPE_PIT_COMMON,
    .instance_size = sizeof(PITState),
    .class_init    = pit_class_initfn,
    .class_size    = sizeof(PITClass),
};

static void pit_model_class_init(ObjectClass *klass, const void *data)
{
    PITClass *pc = PIT_CLASS(klass);
    DeviceClass *dc = DEVICE_CLASS(klass);

    pc->fixed_model = data;
    dc->desc = !strcmp(pc->fixed_model, "i8253") ?
        "Intel 8253 programmable interval timer" :
        "Intel 8254 programmable interval timer";
}

static const TypeInfo pit_8253_info = {
    .name = TYPE_INTEL_8253,
    .parent = TYPE_I8254,
    .class_init = pit_model_class_init,
    .class_data = "i8253",
};

static const TypeInfo pit_8254_info = {
    .name = TYPE_INTEL_8254,
    .parent = TYPE_I8254,
    .class_init = pit_model_class_init,
    .class_data = "i8254",
};

static void pit_register_types(void)
{
    type_register_static(&pit_info);
    type_register_static(&pit_8253_info);
    type_register_static(&pit_8254_info);
}

type_init(pit_register_types)
