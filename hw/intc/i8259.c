/*
 * QEMU 8259 interrupt controller emulation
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
#include "hw/intc/i8259.h"
#include "hw/core/irq.h"
#include "hw/isa/isa.h"
#include "qemu/timer.h"
#include "qemu/log.h"
#include "qemu/bitops.h"
#include "qemu/host-utils.h"
#include "hw/isa/i8259_internal.h"
#include "trace.h"
#include "qom/object.h"

/*#define DEBUG_IRQ_LATENCY*/

#define TYPE_I8259A "i8259a"
/* Generic ISA-compatible profile, not the original Intel 8259 silicon. */
#define TYPE_I8259_COMPAT "isa-i8259"
typedef struct PICClass PICClass;
DECLARE_CLASS_CHECKERS(PICClass, PIC,
                       TYPE_I8259A)

/**
 * PICClass:
 * @parent_realize: The parent's realizefn.
 */
struct PICClass {
    PICCommonClass parent_class;

    DeviceRealize parent_realize;
};

#ifdef DEBUG_IRQ_LATENCY
static int64_t irq_time[16];
#endif
PICCommonState *isa_pic;
static PICCommonState *slave_pic;

/* return the highest priority found in mask (highest = smallest
   number). Return 8 if no irq */
static int get_priority(PICCommonState *s, int mask)
{
    uint8_t rotated;

    if (mask == 0) {
        return 8;
    }

    /*
     * Rotate the current priority base onto bit 0, then find the first
     * pending interrupt without a data-dependent eight-step probe loop.
     */
    rotated = ror8(mask, s->priority_add);
    return ctz32(rotated);
}

/* return the pic wanted interrupt. return -1 if none */
static int pic_get_irq(PICCommonState *s)
{
    int mask, cur_priority, priority;

    /*
     * Intel 231468-003, Figure 6: normal interrupt delivery starts only
     * after the final initialization command word. Do not present a
     * request using a partially programmed vector or priority mode.
     */
    if (s->init_state &&
        object_get_class(OBJECT(s)) == object_class_by_name(TYPE_I8259A)) {
        return -1;
    }

    mask = s->irr & ~s->imr;
    priority = get_priority(s, mask);
    if (priority == 8) {
        return -1;
    }
    /* compute current priority. If special fully nested mode on the
       master, the IRQ coming from the slave is not taken into account
       for the priority computation. */
    mask = s->isr;
    if (s->special_mask) {
        mask &= ~s->imr;
    }
    if (s->special_fully_nested_mode && s->master) {
        /*
         * SFNM exempts the cascade in-service bit only for another
         * cascade request. Other master inputs retain their ordinary
         * priority against IRQ2 (Intel 8259A, special fully nested mode).
         * Preserve the generic ISA controller's compatibility behavior.
         */
        if (((priority + s->priority_add) & 7) == 2 ||
            object_get_class(OBJECT(s)) != object_class_by_name(TYPE_I8259A)) {
            mask &= ~(1 << 2);
        }
    }
    cur_priority = get_priority(s, mask);
    if (priority < cur_priority) {
        /* higher priority found: an irq should be generated */
        return (priority + s->priority_add) & 7;
    } else {
        return -1;
    }
}

/* Update INT output. Must be called every time the output may have changed. */
static void pic_update_irq(PICCommonState *s)
{
    int irq;

    irq = pic_get_irq(s);
    if (irq >= 0) {
        trace_pic_update_irq(s->master, s->imr, s->irr, s->priority_add);
        qemu_irq_raise(s->int_out[0]);
    } else {
        qemu_irq_lower(s->int_out[0]);
    }
}

/* The named PC chipset PIC uses ELCR instead of standalone LTIM. */
static bool pic_uses_chipset_elcr(PICCommonState *s)
{
    return s->elcr_addr != UINT32_MAX &&
           object_get_class(OBJECT(s)) == object_class_by_name(TYPE_I8259A);
}

/* Intel 290550-001, sections 2.5.3.9-10 and 3.8.2. */
static inline bool i8259_irq_is_level_triggered(PICCommonState *s, int mask)
{
    return (!pic_uses_chipset_elcr(s) && s->ltim) || (s->elcr & mask);
}

/*
 * IRQ inputs carry resolved logical assertions, not raw pin voltages.
 * External bias, active-low PIRQ#/IRQ8# wiring and driver contention
 * belong to the board/interconnect, not to the PIC edge latch.
 */
static void pic_set_irq(void *opaque, int irq, int level)
{
    PICCommonState *s = opaque;
    int mask = 1 << irq;
    int irq_index = s->master ? irq : irq + 8;

    trace_pic_set_irq(s->master, irq, level);
    pic_stat_update_irq(irq_index, level);

#ifdef DEBUG_IRQ_LATENCY
    if (level) {
        irq_time[irq_index] = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    }
#endif

    if (i8259_irq_is_level_triggered(s, mask)) {
        /* level triggered */
        if (level) {
            s->irr |= mask;
            s->last_irr |= mask;
        } else {
            s->irr &= ~mask;
            s->last_irr &= ~mask;
        }
    } else {
        /* edge triggered */
        if (level) {
            if ((s->last_irr & mask) == 0) {
                s->irr |= mask;
            }
            s->last_irr |= mask;
        } else {
            s->last_irr &= ~mask;
        }
    }
    pic_update_irq(s);
}

/* acknowledge interrupt 'irq' */
static void pic_intack(PICCommonState *s, int irq)
{
    if (s->auto_eoi) {
        if (s->rotate_on_auto_eoi) {
            s->priority_add = (irq + 1) & 7;
        }
    } else {
        s->isr |= (1 << irq);
    }
    /* We don't clear a level sensitive interrupt here */
    if (!i8259_irq_is_level_triggered(s, 1 << irq)) {
        s->irr &= ~(1 << irq);
    }
    pic_update_irq(s);
}

/*
 * A cascade request is edge-triggered at the master. If the slave still
 * has an eligible interrupt after acknowledgment, INT must transition low
 * and high again so the master can latch the next request.
 */
static void pic_rearm_cascade(PICCommonState *s)
{
    if (pic_get_irq(s) >= 0) {
        qemu_irq_lower(s->int_out[0]);
        pic_update_irq(s);
    }
}

int pic_read_irq(PICCommonState *s)
{
    int irq, intno;

    irq = pic_get_irq(s);
    if (irq >= 0) {
        int irq2;

        if (irq == 2) {
            irq2 = pic_get_irq(slave_pic);
            if (irq2 >= 0) {
                pic_intack(slave_pic, irq2);
            } else {
                /* spurious IRQ on slave controller */
                irq2 = 7;
            }
            intno = slave_pic->irq_base + irq2;
            pic_intack(s, irq);
            /* Rearm only after clearing the master's edge latch. */
            pic_rearm_cascade(slave_pic);
            irq = irq2 + 8;
        } else {
            intno = s->irq_base + irq;
            pic_intack(s, irq);
        }
    } else {
        /* spurious IRQ on host controller */
        irq = 7;
        intno = s->irq_base + irq;
    }

#ifdef DEBUG_IRQ_LATENCY
    printf("IRQ%d latency=%0.3fus\n",
           irq,
           (double)(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) -
                    irq_time[irq]) * 1000000.0 / NANOSECONDS_PER_SECOND);
#endif

    trace_pic_interrupt(irq, intno);
    return intno;
}

static void pic_init_reset(PICCommonState *s)
{
    pic_reset_common(s);
    pic_update_irq(s);
}

static void pic_reset(DeviceState *dev)
{
    PICCommonState *s = PIC_COMMON(dev);

    s->elcr = 0;
    s->ltim = 0;
    pic_init_reset(s);
}

static void pic_ioport_write(void *opaque, hwaddr addr64,
                             uint64_t val64, unsigned size)
{
    PICCommonState *s = opaque;
    uint32_t addr = addr64;
    uint32_t val = val64;
    int priority, cmd, irq;

    trace_pic_ioport_write(s->master, addr, val);

    if (addr == 0) {
        if (val & 0x10) {
            if (pic_uses_chipset_elcr(s)) {
                uint8_t inputs = s->last_irr;

                /* ICW1 resets edge latches, not the physical input levels. */
                pic_reset_common(s);
                s->last_irr = inputs;
                s->irr = inputs & s->elcr;
                s->ltim = 0;
                /* Mask output before publishing retained level inputs. */
                s->init_state = 1;
                pic_update_irq(s);
            } else {
                pic_init_reset(s);
                s->ltim = val & 8;
            }
            s->init_state = 1;
            s->init4 = val & 1;
            s->single_mode = val & 2;
        } else if (val & 0x08) {
            if (val & 0x04) {
                s->poll = 1;
            }
            if (val & 0x02) {
                s->read_reg_select = val & 1;
            }
            if (val & 0x40) {
                uint8_t special_mask = (val >> 5) & 1;

                if (s->special_mask != special_mask) {
                    s->special_mask = special_mask;
                    pic_update_irq(s);
                }
            }
        } else {
            cmd = val >> 5;
            switch (cmd) {
            case 0:
            case 4:
                s->rotate_on_auto_eoi = cmd >> 2;
                break;
            case 1: /* end of interrupt */
            case 5:
                /* Intel 231468-003, p. 15: masked ISR bits are
                 * excluded from non-specific EOI in Special Mask Mode. */
                if (s->special_mask &&
                    object_get_class(OBJECT(s)) ==
                    object_class_by_name(TYPE_I8259A)) {
                    priority = get_priority(s, s->isr & ~s->imr);
                } else {
                    priority = get_priority(s, s->isr);
                }
                if (priority != 8) {
                    irq = (priority + s->priority_add) & 7;
                    s->isr &= ~(1 << irq);
                    if (cmd == 5) {
                        s->priority_add = (irq + 1) & 7;
                    }
                    pic_update_irq(s);
                }
                break;
            case 3:
                irq = val & 7;
                s->isr &= ~(1 << irq);
                pic_update_irq(s);
                break;
            case 6:
                s->priority_add = (val + 1) & 7;
                pic_update_irq(s);
                break;
            case 7:
                irq = val & 7;
                s->isr &= ~(1 << irq);
                s->priority_add = (irq + 1) & 7;
                pic_update_irq(s);
                break;
            default:
                /* no operation */
                break;
            }
        }
    } else {
        bool initializing = s->init_state != 0;

        switch (s->init_state) {
        case 0:
            /* normal mode */
            s->imr = val;
            pic_update_irq(s);
            break;
        case 1:
            s->irq_base = val & 0xf8;
            s->init_state = s->single_mode ? (s->init4 ? 3 : 0) : 2;
            break;
        case 2:
            if (s->init4) {
                s->init_state = 3;
            } else {
                s->init_state = 0;
            }
            break;
        case 3:
            s->special_fully_nested_mode = (val >> 4) & 1;
            s->auto_eoi = (val >> 1) & 1;
            s->init_state = 0;
            break;
        }
        if (initializing && !s->init_state &&
            object_get_class(OBJECT(s)) == object_class_by_name(TYPE_I8259A)) {
            pic_update_irq(s);
        }
    }
}

static uint64_t pic_ioport_read(void *opaque, hwaddr addr,
                                unsigned size)
{
    PICCommonState *s = opaque;
    int ret;

    if (s->poll) {
        ret = pic_get_irq(s);
        if (ret >= 0) {
            pic_intack(s, ret);
            if (!s->master) {
                /* Polling the slave is also an interrupt acknowledgment. */
                pic_rearm_cascade(s);
            }
            ret |= 0x80;
        } else {
            ret = 0;
        }
        s->poll = 0;
    } else {
        if (addr == 0) {
            if (s->read_reg_select) {
                ret = s->isr;
            } else {
                ret = s->irr;
            }
        } else {
            ret = s->imr;
        }
    }
    trace_pic_ioport_read(s->master, addr, ret);
    return ret;
}

int pic_get_output(PICCommonState *s)
{
    return (pic_get_irq(s) >= 0);
}

static void elcr_ioport_write(void *opaque, hwaddr addr,
                              uint64_t val, unsigned size)
{
    PICCommonState *s = opaque;
    uint8_t old = s->elcr;
    uint8_t level;

    s->elcr = val & s->elcr_mask;
    if (!pic_uses_chipset_elcr(s)) {
        return;
    }

    /*
     * For live reprogramming, newly level-sensitive requests follow the
     * sampled input. Preserve existing requests when returning to edge
     * mode, without manufacturing another rising edge.
     */
    level = s->elcr & ~old;
    s->irr = (s->irr & ~level) | (s->last_irr & level);
    pic_update_irq(s);
}

static uint64_t elcr_ioport_read(void *opaque, hwaddr addr,
                                 unsigned size)
{
    PICCommonState *s = opaque;
    return s->elcr;
}

static const MemoryRegionOps pic_base_ioport_ops = {
    .read = pic_ioport_read,
    .write = pic_ioport_write,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

static const MemoryRegionOps pic_elcr_ioport_ops = {
    .read = elcr_ioport_read,
    .write = elcr_ioport_write,
    .impl = {
        .min_access_size = 1,
        .max_access_size = 1,
    },
};

static void pic_realize(DeviceState *dev, Error **errp)
{
    PICCommonState *s = PIC_COMMON(dev);
    PICClass *pc = PIC_GET_CLASS(dev);

    memory_region_init_io(&s->base_io, OBJECT(s), &pic_base_ioport_ops, s,
                          "pic", 2);
    memory_region_init_io(&s->elcr_io, OBJECT(s), &pic_elcr_ioport_ops, s,
                          "elcr", 1);

    qdev_init_gpio_out(dev, s->int_out, ARRAY_SIZE(s->int_out));
    qdev_init_gpio_in(dev, pic_set_irq, 8);

    pc->parent_realize(dev, errp);
}

static qemu_irq *i8259_init_pair(ISABus *bus, qemu_irq parent_irq_in,
                                const char *type)
{
    qemu_irq *irq_set;
    DeviceState *dev;
    ISADevice *isadev;
    int i;

    irq_set = g_new0(qemu_irq, ISA_NUM_IRQS);

    isadev = i8259_init_chip(type, bus, true);
    dev = DEVICE(isadev);

    qdev_connect_gpio_out(dev, 0, parent_irq_in);
    for (i = 0 ; i < 8; i++) {
        irq_set[i] = qdev_get_gpio_in(dev, i);
    }

    isa_pic = PIC_COMMON(dev);

    isadev = i8259_init_chip(type, bus, false);
    dev = DEVICE(isadev);

    qdev_connect_gpio_out(dev, 0, irq_set[2]);
    for (i = 0 ; i < 8; i++) {
        irq_set[i + 8] = qdev_get_gpio_in(dev, i);
    }

    slave_pic = PIC_COMMON(dev);

    return irq_set;
}

qemu_irq *i8259_init(ISABus *bus, qemu_irq parent_irq_in)
{
    return i8259_init_pair(bus, parent_irq_in, TYPE_I8259_COMPAT);
}

qemu_irq *i8259_init_8259a(ISABus *bus, qemu_irq parent_irq_in)
{
    return i8259_init_pair(bus, parent_irq_in, TYPE_I8259A);
}

/* PIIX3 Table 5: A[4:2] are don't-care, A1 must be zero. */
void i8259_enable_piix3_aliases(ISABus *bus)
{
    BusChild *kid;

    QTAILQ_FOREACH(kid, &BUS(bus)->children, sibling) {
        DeviceState *dev = DEVICE(kid->child);
        PICCommonState *s;

        if (!dev->realized ||
            object_get_class(OBJECT(dev)) != object_class_by_name(TYPE_I8259A)) {
            continue;
        }
        s = PIC_COMMON(dev);
        if (s->piix3_aliases || s->iobase != (s->master ? 0x20 : 0xa0)) {
            continue;
        }
        for (unsigned int n = 0; n < ARRAY_SIZE(s->alias_io); n++) {
            memory_region_init_alias(&s->alias_io[n], OBJECT(s),
                                     "piix3-pic-alias", &s->base_io, 0, 2);
            memory_region_add_subregion(isa_address_space_io(ISA_DEVICE(s)),
                                        s->iobase + 4 * (n + 1),
                                        &s->alias_io[n]);
        }
        s->piix3_aliases = true;
    }
}

static void i8259a_class_init(ObjectClass *klass, const void *data)
{
    PICClass *k = PIC_CLASS(klass);
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "Intel 8259A-compatible programmable interrupt controller";
    dc->user_creatable = false;
    device_class_set_parent_realize(dc, pic_realize, &k->parent_realize);
    device_class_set_legacy_reset(dc, pic_reset);
}

static const TypeInfo i8259a_info = {
    .name       = TYPE_I8259A,
    .instance_size = sizeof(PICCommonState),
    .parent     = TYPE_PIC_COMMON,
    .class_init = i8259a_class_init,
    .class_size = sizeof(PICClass),
};

static void i8259_compat_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "Generic ISA 8259-compatible programmable interrupt controller";
}

/* Preserve existing board-selected type identity and inherited VMState. */
static const TypeInfo i8259_compat_info = {
    .name = TYPE_I8259_COMPAT,
    .parent = TYPE_I8259A,
    .class_init = i8259_compat_class_init,
};

static void pic_register_types(void)
{
    type_register_static(&i8259a_info);
    type_register_static(&i8259_compat_info);
}

type_init(pic_register_types)
