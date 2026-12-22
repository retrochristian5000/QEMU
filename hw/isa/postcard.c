/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ISA POST diagnostic latch, inspired by port-80h POST cards. */
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/module.h"
#include "hw/isa/isa.h"
#include "migration/vmstate.h"
#include "ui/postcode.h"
#include "trace.h"

#define TYPE_ISA_POSTCARD "isa-postcard"
OBJECT_DECLARE_SIMPLE_TYPE(ISAPostcardState, ISA_POSTCARD)

struct ISAPostcardState {
    ISADevice parent_obj;
    MemoryRegion io;
    uint8_t code;
    uint8_t previous;
    uint64_t count;
};

static uint64_t postcard_read(void *opaque, hwaddr addr, unsigned size)
{
    /* Passive diagnostic latch does not drive the ISA read data bus. */
    return 0xff;
}

static void postcard_write(void *opaque, hwaddr addr, uint64_t val,
                           unsigned size)
{
    ISAPostcardState *s = opaque;

    s->previous = s->code;
    s->code = val;
    if (s->count != UINT64_MAX) {
        s->count++;
    }
    qemu_postcode_record(s->code);
    trace_isa_postcard_code(s->code, s->previous, s->count);
}

static const MemoryRegionOps postcard_ops = {
    .read = postcard_read,
    .write = postcard_write,
    .valid.min_access_size = 1,
    .valid.max_access_size = 1,
    .impl.min_access_size = 1,
    .impl.max_access_size = 1,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void postcard_reset(DeviceState *dev)
{
    ISAPostcardState *s = ISA_POSTCARD(dev);

    s->code = 0xff;
    s->previous = 0xff;
    s->count = 0;
}

static void postcard_init(Object *obj)
{
    ISAPostcardState *s = ISA_POSTCARD(obj);

    memory_region_init_io(&s->io, obj, &postcard_ops, s, TYPE_ISA_POSTCARD, 1);
    object_property_add_uint8_ptr(obj, "code", &s->code, OBJ_PROP_FLAG_READ);
    object_property_add_uint8_ptr(obj, "previous", &s->previous,
                                  OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "count", &s->count, OBJ_PROP_FLAG_READ);
}

static void postcard_realize(DeviceState *dev, Error **errp)
{
    ISAPostcardState *s = ISA_POSTCARD(dev);
    MemoryRegion *io = isa_address_space_io(ISA_DEVICE(dev));
    MemoryRegionSection section = memory_region_find_local(io, 0x80, 1);

    /* Only replace the PC's inert port-80h fallback, not another device. */
    if (section.mr) {
        bool busy = section.mr != io &&
                    strcmp(memory_region_name(section.mr), "ioport80");
        memory_region_unref(section.mr);
        if (busy) {
            error_setg(errp, "isa-postcard: port 0x80 is already occupied");
            return;
        }
    }

    isa_register_ioport(ISA_DEVICE(dev), &s->io, 0x80);
    qemu_postcode_enable();
}

static void postcard_unrealize(DeviceState *dev)
{
    ISAPostcardState *s = ISA_POSTCARD(dev);

    memory_region_del_subregion(isa_address_space_io(ISA_DEVICE(dev)), &s->io);
}

static int postcard_post_load(void *opaque, int version_id)
{
    ISAPostcardState *s = opaque;

    /* Restore the host inspector from the migrated diagnostic latch. */
    qemu_postcode_restore(s->code, s->previous, s->count);
    return 0;
}

static const VMStateDescription vmstate_postcard = {
    .name = TYPE_ISA_POSTCARD,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = postcard_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(code, ISAPostcardState),
        VMSTATE_UINT8(previous, ISAPostcardState),
        VMSTATE_UINT64(count, ISAPostcardState),
        VMSTATE_END_OF_LIST()
    },
};

static void postcard_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "ISA port 80h POST diagnostic card";
    dc->realize = postcard_realize;
    dc->unrealize = postcard_unrealize;
    dc->hotpluggable = false;
    dc->vmsd = &vmstate_postcard;
    device_class_set_legacy_reset(dc, postcard_reset);
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
}

static const TypeInfo postcard_info = {
    .name = TYPE_ISA_POSTCARD,
    .parent = TYPE_ISA_DEVICE,
    .instance_size = sizeof(ISAPostcardState),
    .instance_init = postcard_init,
    .class_init = postcard_class_init,
};

static void postcard_register_types(void)
{
    type_register_static(&postcard_info);
}

type_init(postcard_register_types)
