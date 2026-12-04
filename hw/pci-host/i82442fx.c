/* Intel 82442FX companion data bus accelerator.
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Intel 290549-001, section 3.2.13. The PMC owns PCI configuration
 * and drives the DBX control state. No independent PCI function.
 */
#include "qemu/osdep.h"
#include "hw/core/irq.h"
#include "hw/core/qdev.h"
#include "hw/pci-host/i82442fx.h"
#include "qemu/module.h"

OBJECT_DECLARE_SIMPLE_TYPE(I82442FXState, I82442FX)

struct I82442FXState {
    DeviceState parent_obj;
    uint8_t dbc;
    qemu_irq error[16];
};

void i82442fx_set_dbc(DeviceState *dev, uint8_t dbc)
{
    if (dev) {
        I82442FX(dev)->dbc = dbc;
    }
}

/* Already detected memory faults, not an ECC generator or fault injector
 * on the live RAM path. Row/severity encoding is the PMC model's ABI. */
static void i82442fx_detected_error(void *opaque, int n, int level)
{
    I82442FXState *s = opaque;

    if (level) {
        qemu_irq_pulse(s->error[n]);
    }
}

static void i82442fx_init(Object *obj)
{
    I82442FXState *s = I82442FX(obj);

    s->dbc = 0x80;
    object_property_add_uint8_ptr(obj, "buffer-control", &s->dbc,
                                  OBJ_PROP_FLAG_READ);
    qdev_init_gpio_in_named(DEVICE(obj), i82442fx_detected_error,
                            "detected-error", 16);
    qdev_init_gpio_out_named(DEVICE(obj), s->error, "error", 16);
}

#define DBC_PROPERTY(fn, bit) \
    static bool fn(Object *obj, Error **errp) \
    { \
        return !!(I82442FX(obj)->dbc & (1U << (bit))); \
    }

DBC_PROPERTY(dte, 7)
DBC_PROPERTY(cpie, 6)
DBC_PROPERTY(uwpio, 5)
DBC_PROPERTY(dtd, 4)
DBC_PROPERTY(cpwe, 3)
DBC_PROPERTY(pdpe, 2)
DBC_PROPERTY(bwce, 1)
DBC_PROPERTY(rawe, 0)

static void i82442fx_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "Intel 82442FX data bus accelerator (control and error wiring)";
    dc->user_creatable = false;
    dc->hotpluggable = false;
    object_class_property_add_bool(klass, "delayed-transaction-enable", dte, NULL);
    object_class_property_add_bool(klass, "ide-posting-enable", cpie, NULL);
    object_class_property_add_bool(klass, "uswc-posting-enable", uwpio, NULL);
    object_class_property_add_bool(klass, "delayed-timer-disable", dtd, NULL);
    object_class_property_add_bool(klass, "cpu-pci-posting-enable", cpwe, NULL);
    object_class_property_add_bool(klass, "pci-dram-pipeline-enable", pdpe, NULL);
    object_class_property_add_bool(klass, "burst-write-combine-enable", bwce, NULL);
    object_class_property_add_bool(klass, "read-around-write-enable", rawe, NULL);
    /* DBC is derived from the PMC's migrated PCI config, not separate VMState. */
}

static const TypeInfo i82442fx_info = {
    .name = TYPE_I82442FX,
    .parent = TYPE_DEVICE,
    .instance_size = sizeof(I82442FXState),
    .instance_init = i82442fx_init,
    .class_init = i82442fx_class_init,
};

static void i82442fx_register(void)
{
    type_register_static(&i82442fx_info);
}
type_init(i82442fx_register)
