/*
 * Adaptec AIC-6360 ISA register probe (no SCSI targets).
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Adaptec AIC-6360 Data Book, sections 3 and 4.
 * CT1770 resource choices: Creative CT1770/CT1779 specification.
 */
#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/isa/isa.h"
#include "migration/vmstate.h"

#define TYPE_AIC6360 "aic6360-isa"
OBJECT_DECLARE_SIMPLE_TYPE(AIC6360State, AIC6360)

enum {
    AIC_DMA_CONTROL0 = 0x12,
    AIC_DMA_CONTROL1 = 0x13,
    AIC_DMA_STATUS = 0x14,
    AIC_FIFO_STATUS = 0x15,
    AIC_REVISION = 0x1c,
    AIC_STACK = 0x1d,
};

#define AIC_INTEN 0x04
#define AIC_SWINT 0x01
#define AIC_INTSTAT 0x20
#define AIC_FIFO_EMPTY 0x08
#define AIC_ENSTK32 0x40
#define AIC_PWRDWN 0x80

struct AIC6360State {
    ISADevice parent_obj;
    MemoryRegion io;
    qemu_irq irq_out;
    uint32_t iobase;
    uint32_t irq;
    uint8_t control0;
    uint8_t control1;
    uint8_t stack_pos;
    uint8_t stack[32];
};

static void aic6360_update_irq(AIC6360State *s)
{
    qemu_set_irq(s->irq_out,
                 !(s->control1 & AIC_PWRDWN) &&
                 (s->control0 & AIC_INTEN) && (s->control0 & AIC_SWINT));
}

static unsigned int aic6360_stack_mask(AIC6360State *s)
{
    return s->control1 & AIC_ENSTK32 ? 31 : 15;
}

static unsigned int aic6360_stack_next(AIC6360State *s)
{
    unsigned int pos = s->stack_pos;

    s->stack_pos = (pos + 1) & aic6360_stack_mask(s);
    return pos;
}

static uint64_t aic6360_read(void *opaque, hwaddr addr, unsigned size)
{
    AIC6360State *s = opaque;

    if (addr == AIC_DMA_CONTROL1) {
        return s->control1;
    }
    if (s->control1 & AIC_PWRDWN) {
        return 0xff;
    }

    switch (addr) {
    case AIC_DMA_CONTROL0:
        return s->control0;
    case AIC_DMA_STATUS:
        return AIC_FIFO_EMPTY |
               (s->control0 & AIC_SWINT ? AIC_INTSTAT : 0);
    case AIC_FIFO_STATUS:
        return 0;
    case AIC_REVISION:
        return 1;
    case AIC_STACK:
        return s->stack[aic6360_stack_next(s)];
    default:
        qemu_log_mask(LOG_UNIMP, "aic6360: unimplemented read 0x%x\n",
                      (unsigned int)addr);
        return 0xff;
    }
}

static void aic6360_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size)
{
    AIC6360State *s = opaque;

    if (addr == AIC_DMA_CONTROL1) {
        s->control1 = value & (AIC_PWRDWN | AIC_ENSTK32);
        s->stack_pos = value & aic6360_stack_mask(s);
        aic6360_update_irq(s);
        return;
    }
    if (s->control1 & AIC_PWRDWN) {
        return;
    }

    switch (addr) {
    case AIC_DMA_CONTROL0:
        /* RSTFIFO self-clears; data transfers are not yet implemented. */
        s->control0 = value & 0xfd;
        aic6360_update_irq(s);
        if (value & 0x80) {
            qemu_log_mask(LOG_UNIMP, "aic6360: data transfer unsupported\n");
        }
        break;
    case AIC_STACK:
        s->stack[aic6360_stack_next(s)] = value;
        break;
    case AIC_DMA_STATUS:
    case AIC_FIFO_STATUS:
    case AIC_REVISION:
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "aic6360: unimplemented write 0x%x\n",
                      (unsigned int)addr);
        break;
    }
}

static const MemoryRegionOps aic6360_ops = {
    .read = aic6360_read,
    .write = aic6360_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 1 },
    .impl = { .min_access_size = 1, .max_access_size = 1 },
};

static void aic6360_reset(DeviceState *dev)
{
    AIC6360State *s = AIC6360(dev);

    s->control0 = 0;
    s->control1 = 0;
    s->stack_pos = 0;
    memset(s->stack, 0, sizeof(s->stack));
    aic6360_update_irq(s);
}

static void aic6360_realize(DeviceState *dev, Error **errp)
{
    AIC6360State *s = AIC6360(dev);
    ISADevice *isa = ISA_DEVICE(dev);
    ISABus *bus = isa_bus_from_device(isa);
    BusChild *kid;

    if (s->iobase != 0x140 && s->iobase != 0x340) {
        error_setg(errp, "aic6360: I/O base must be 0x140 or 0x340");
        return;
    }
    if (s->irq < 9 || s->irq > 12) {
        error_setg(errp, "aic6360: IRQ must be 9, 10, 11 or 12");
        return;
    }
    s->irq_out = isa_bus_get_irq(bus, s->irq);
    if (!s->irq_out) {
        error_setg(errp, "aic6360: no ISA IRQ %u route", s->irq);
        return;
    }
    QTAILQ_FOREACH(kid, &BUS(bus)->children, sibling) {
        DeviceState *child = DEVICE(kid->child);

        if (child != dev && child->realized &&
            object_property_find(OBJECT(child), "irq") &&
            object_property_get_uint(OBJECT(child), "irq", NULL) == s->irq) {
            error_setg(errp, "aic6360: ISA IRQ %u already in use", s->irq);
            return;
        }
    }
    if (!isa_ioport_range_available(isa, s->iobase, 0x20, errp)) {
        return;
    }
    memory_region_init_io(&s->io, OBJECT(s), &aic6360_ops, s,
                          TYPE_AIC6360, 0x20);
    isa_register_ioport(isa, &s->io, s->iobase);
}

static void aic6360_unrealize(DeviceState *dev)
{
    AIC6360State *s = AIC6360(dev);

    qemu_irq_lower(s->irq_out);
    memory_region_del_subregion(isa_address_space_io(ISA_DEVICE(dev)), &s->io);
    object_unparent(OBJECT(&s->io));
}

static const Property aic6360_properties[] = {
    DEFINE_PROP_UINT32("iobase", AIC6360State, iobase, 0x340),
    DEFINE_PROP_UINT32("irq", AIC6360State, irq, 11),
};

static const VMStateDescription vmstate_aic6360 = {
    .name = TYPE_AIC6360,
    .unmigratable = true,
};

static void aic6360_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "Adaptec AIC-6360 ISA (experimental register probe only)";
    dc->realize = aic6360_realize;
    dc->unrealize = aic6360_unrealize;
    dc->hotpluggable = false;
    dc->vmsd = &vmstate_aic6360;
    device_class_set_legacy_reset(dc, aic6360_reset);
    device_class_set_props(dc, aic6360_properties);
    set_bit(DEVICE_CATEGORY_STORAGE, dc->categories);
}

static const TypeInfo aic6360_info = {
    .name = TYPE_AIC6360,
    .parent = TYPE_ISA_DEVICE,
    .instance_size = sizeof(AIC6360State),
    .class_init = aic6360_class_init,
};

static void aic6360_register_types(void)
{
    type_register_static(&aic6360_info);
}

type_init(aic6360_register_types)
