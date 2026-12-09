/*
 * Adaptec AIC-6360 ISA selection and register probe.
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Adaptec AIC-6360 Data Book, sections 3 and 4.
 * CT1770 resource choices: Creative CT1770/CT1779 specification.
 */
#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/isa/isa.h"
#include "hw/scsi/scsi.h"
#include "migration/vmstate.h"

#define TYPE_AIC6360 "aic6360-isa"
OBJECT_DECLARE_SIMPLE_TYPE(AIC6360State, AIC6360)

enum {
    AIC_SCSISEQ = 0x00,
    AIC_SXFRCTL0 = 0x01,
    AIC_SXFRCTL1 = 0x02,
    AIC_SCSISIG = 0x03,
    AIC_SCSIRATE = 0x04,
    AIC_SCSIID = 0x05,
    AIC_SCSIDAT = 0x06,
    AIC_SCSIBUS = 0x07,
    AIC_STCNT0 = 0x08,
    AIC_STCNT1 = 0x09,
    AIC_STCNT2 = 0x0a,
    AIC_SSTAT0 = 0x0b,
    AIC_SSTAT1 = 0x0c,
    AIC_SSTAT2 = 0x0d,
    AIC_SIMODE0 = 0x10,
    AIC_SIMODE1 = 0x11,
    AIC_DMA_CONTROL0 = 0x12,
    AIC_DMA_CONTROL1 = 0x13,
    AIC_DMA_STATUS = 0x14,
    AIC_FIFO_STATUS = 0x15,
    AIC_REVISION = 0x1c,
    AIC_STACK = 0x1d,
};

#define AIC_TEMODEO 0x80
#define AIC_ENSELO 0x40
#define AIC_AUTOATNO 0x08
#define AIC_SCSIRSTO 0x01
#define AIC_CLRSTCNT 0x10
#define AIC_CLRCH 0x02
#define AIC_ENSTIMER 0x04
#define AIC_STIMESEL 0x18
#define AIC_SELDO 0x40
#define AIC_SELINGO 0x10
#define AIC_SELTO 0x80
#define AIC_SCSIRSTI 0x20
#define AIC_BUSFREE 0x08
#define AIC_ATN 0x10
#define AIC_SEL 0x08
#define AIC_BSY 0x04
#define AIC_SEMPTY 0x10

#define AIC_INTEN 0x04
#define AIC_SWINT 0x01
#define AIC_INTSTAT 0x20
#define AIC_FIFO_EMPTY 0x08
#define AIC_ENSTK32 0x40
#define AIC_PWRDWN 0x80

struct AIC6360State {
    ISADevice parent_obj;
    MemoryRegion io;
    SCSIBus bus;
    qemu_irq irq_out;
    uint32_t iobase;
    uint32_t irq;
    QEMUTimer *selection_timer;
    uint8_t sequence;
    uint8_t xfrctl0;
    uint8_t xfrctl1;
    uint8_t rate;
    uint8_t scsi_id;
    uint8_t selection_ids;
    uint8_t selected_id;
    uint8_t data_latch;
    uint8_t expected_phase;
    uint8_t simode0;
    uint8_t simode1;
    uint8_t status1;
    uint32_t transfer_count;
    bool selecting;
    bool connected;
    bool selection_done;
    bool atn;
    uint8_t control0;
    uint8_t control1;
    uint8_t stack_pos;
    uint8_t stack[32];
};

static uint8_t aic6360_status0(AIC6360State *s)
{
    return (s->selecting ? AIC_SELINGO : 0) |
           (s->selection_done ? AIC_SELDO : 0);
}

static bool aic6360_irq_pending(AIC6360State *s)
{
    return (s->control0 & AIC_SWINT) ||
           (aic6360_status0(s) & s->simode0) ||
           (s->status1 & s->simode1);
}

static void aic6360_update_irq(AIC6360State *s)
{
    qemu_set_irq(s->irq_out,
                 !(s->control1 & AIC_PWRDWN) &&
                 (s->control0 & AIC_INTEN) && aic6360_irq_pending(s));
}

static void aic6360_end_selection(AIC6360State *s)
{
    timer_del(s->selection_timer);
    s->selecting = false;
    s->sequence &= ~AIC_ENSELO;
    s->atn = false;
}

static void aic6360_disconnect(AIC6360State *s)
{
    aic6360_end_selection(s);
    s->connected = false;
    s->selection_done = false;
    s->selection_ids = 0;
    s->expected_phase = 0;
    s->data_latch = 0;
}

/* Selection owns only the ID, never a borrowed SCSIDevice pointer. */
static void aic6360_check_connection(AIC6360State *s)
{
    if (s->connected &&
        !scsi_device_find(&s->bus, 0, s->selected_id, 0)) {
        aic6360_disconnect(s);
        s->status1 |= AIC_BUSFREE;
        aic6360_update_irq(s);
    }
}

static void aic6360_selection_timeout(void *opaque)
{
    AIC6360State *s = opaque;

    if (!s->selecting || !(s->xfrctl1 & AIC_ENSTIMER)) {
        return;
    }
    aic6360_disconnect(s);
    s->status1 |= AIC_SELTO | AIC_BUSFREE;
    aic6360_update_irq(s);
}

static void aic6360_arm_selection(AIC6360State *s)
{
    unsigned int ms = 256 >> ((s->xfrctl1 & AIC_STIMESEL) >> 3);

    timer_del(s->selection_timer);
    if (s->selecting && (s->xfrctl1 & AIC_ENSTIMER)) {
        timer_mod(s->selection_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  (int64_t)ms * 1000000);
    }
}

static void aic6360_write_sequence(AIC6360State *s, uint8_t value)
{
    bool was_reset = s->sequence & AIC_SCSIRSTO;

    s->sequence = value;
    if (value & AIC_SCSIRSTO) {
        aic6360_disconnect(s);
        s->sequence = AIC_SCSIRSTO;
        if (!was_reset) {
            bus_cold_reset(BUS(&s->bus));
            s->status1 = AIC_SCSIRSTI;
        }
    } else if ((value & (AIC_ENSELO | AIC_TEMODEO)) == AIC_ENSELO &&
               !s->selecting && !s->connected) {
        unsigned int initiator = s->scsi_id >> 4;
        unsigned int target = s->scsi_id & 7;

        /* Latch the wire IDs at arbitration, not on subsequent reads. */
        s->selection_ids = (1U << initiator) | (1U << target);
        s->selection_done = false;
        s->atn = !!(value & AIC_AUTOATNO);
        s->sequence &= ~AIC_ENSELO;
        if (initiator != target &&
            scsi_device_find(&s->bus, 0, target, 0)) {
            /* Selection only: the target asserts BSY, not a fake REQ. */
            s->selected_id = target;
            s->connected = true;
            s->selection_done = true;
            s->selection_ids = 0;
        } else {
            s->selecting = true;
            aic6360_arm_selection(s);
        }
    }
    aic6360_update_irq(s);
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

    aic6360_check_connection(s);
    switch (addr) {
    case AIC_SCSISEQ:
        return s->sequence;
    case AIC_SXFRCTL0:
        return s->xfrctl0;
    case AIC_SXFRCTL1:
        return s->xfrctl1;
    case AIC_SCSISIG:
        return (s->selecting ? AIC_SEL : 0) |
               (s->connected ? AIC_BSY : 0) | (s->atn ? AIC_ATN : 0);
    case AIC_SCSIRATE:
        return s->rate;
    case AIC_SCSIID: /* SELID captures incoming selection/reselection only. */
        return 0;
    case AIC_SCSIDAT:
        return s->data_latch;
    case AIC_SCSIBUS:
        return s->selecting ? s->selection_ids : 0;
    case AIC_STCNT0:
    case AIC_STCNT1:
    case AIC_STCNT2:
        return (s->transfer_count >> (8 * (addr - AIC_STCNT0))) & 0xff;
    case AIC_SSTAT0:
        return aic6360_status0(s);
    case AIC_SSTAT1:
        return s->status1;
    case AIC_SSTAT2:
        return AIC_SEMPTY;
    case AIC_SIMODE0:
        return s->simode0;
    case AIC_SIMODE1:
        return s->simode1;
    case AIC_DMA_CONTROL0:
        return s->control0;
    case AIC_DMA_STATUS:
        return AIC_FIFO_EMPTY |
               (aic6360_irq_pending(s) ? AIC_INTSTAT : 0);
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
        if (s->control1 & AIC_PWRDWN) {
            aic6360_disconnect(s);
        }
        aic6360_update_irq(s);
        return;
    }
    if (s->control1 & AIC_PWRDWN) {
        return;
    }

    aic6360_check_connection(s);
    switch (addr) {
    case AIC_SCSISEQ:
        aic6360_write_sequence(s, value);
        break;
    case AIC_SXFRCTL0:
        if (value & (AIC_CLRSTCNT | AIC_CLRCH)) {
            s->transfer_count = 0;
        }
        s->xfrctl0 = value & 0xe8;
        break;
    case AIC_SXFRCTL1:
        if (s->xfrctl1 != (value & 0xfe)) {
            s->xfrctl1 = value & 0xfe;
            aic6360_arm_selection(s);
        }
        break;
    case AIC_SCSISIG:
        s->expected_phase = value & 0xe0;
        if ((s->selecting || s->connected) && (value & AIC_ATN)) {
            s->atn = true;
        }
        /* Manual SEL/BSY/REQ/ACK driving is not implemented. */
        break;
    case AIC_SCSIRATE:
        s->rate = value & 0x7f;
        break;
    case AIC_SCSIID:
        s->scsi_id = value & 0x77;
        break;
    case AIC_SCSIDAT:
        /* Storage only: no data transfer or handshake without REQ. */
        s->data_latch = value;
        break;
    case AIC_SCSIBUS:
        break;
    case AIC_STCNT0:
    case AIC_STCNT1:
    case AIC_STCNT2: {
        unsigned int shift = 8 * (addr - AIC_STCNT0);

        s->transfer_count = (s->transfer_count & ~(0xffU << shift)) |
                            ((uint32_t)value << shift);
        break;
    }
    case AIC_SSTAT0:
        if ((value & AIC_SELINGO) && s->selecting) {
            aic6360_disconnect(s);
            s->status1 |= AIC_BUSFREE;
        }
        if (value & AIC_SELDO) {
            s->selection_done = false;
        }
        aic6360_update_irq(s);
        break;
    case AIC_SSTAT1:
        s->status1 &= ~(value & (AIC_SELTO | AIC_SCSIRSTI | AIC_BUSFREE));
        if (value & 0x40) {
            s->atn = false;
        }
        aic6360_update_irq(s);
        break;
    case AIC_SIMODE0:
        s->simode0 = value & 0x7f;
        aic6360_update_irq(s);
        break;
    case AIC_SIMODE1:
        s->simode1 = value;
        aic6360_update_irq(s);
        break;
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

    aic6360_disconnect(s);
    s->sequence = 0;
    s->xfrctl0 = 0;
    s->xfrctl1 = 0;
    s->rate = 0;
    s->scsi_id = 0;
    s->expected_phase = 0;
    s->simode0 = 0;
    s->simode1 = 0;
    s->status1 = 0;
    s->transfer_count = 0;
    s->control0 = 0;
    s->control1 = 0;
    s->stack_pos = 0;
    memset(s->stack, 0, sizeof(s->stack));
    aic6360_update_irq(s);
}

/* No CDBs are submitted yet; target transport callbacks are not used. */
static const SCSIBusInfo aic6360_scsi_info = {
    .tcq = false,
    .max_channel = 0,
    .max_target = 7,
    .max_lun = 7,
};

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
    scsi_bus_init(&s->bus, sizeof(s->bus), dev, &aic6360_scsi_info);
    s->selection_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                       aic6360_selection_timeout, s);
    memory_region_init_io(&s->io, OBJECT(s), &aic6360_ops, s,
                          TYPE_AIC6360, 0x20);
    isa_register_ioport(isa, &s->io, s->iobase);
}

static void aic6360_unrealize(DeviceState *dev)
{
    AIC6360State *s = AIC6360(dev);

    timer_free(s->selection_timer);
    s->selection_timer = NULL;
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

    dc->desc = "Adaptec AIC-6360 ISA (experimental selection only)";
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
