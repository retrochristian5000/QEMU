/*
 * AT&T PC 6300 Model 301 keyboard profile
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Hardware reference: AT&T PC 6300 Service Manual, System Overview,
 * Input/Output Peripheral Interfaces and Keyboard sections.
 * https://bitsavers.org/pdf/att/6300/ATT_PC_6300_Service_Manual.pdf
 *
 * The original keyboard is connected through the 8041/8741 controller.
 * It is not an AT/PS/2 keyboard. Reuse an explicit controller or own
 * a private controller independently of machine defaults. The experimental
 * board register interface is opt-in and never overlays occupied I/O ports.
 * Share the existing PC 6300 motherboard register decoder with the 302;
 * the 301 scan map remains independent and provisional.
 * Optional controller ROM execution is polling-only; serial timing is absent.
 */

#include "qemu/osdep.h"
#include "hw/core/qdev.h"
#include "hw/core/boards.h"
#include "hw/core/irq.h"
#include "hw/isa/isa.h"
#include "hw/input/att-kbd-board.h"
#include "migration/blocker.h"
#include "qapi/error.h"
#include "system/address-spaces.h"
#include "system/memory.h"
#include "system/reset.h"
#include "ui/input.h"
#include "hw/core/qdev-properties.h"
#include "hw/input/att-kbd301.h"
#include "qemu/error-report.h"
#include "qemu/module.h"

#define TYPE_ATT_KBD301 "att-kbd301"
OBJECT_DECLARE_SIMPLE_TYPE(AttKbd301State, ATT_KBD301)

struct AttKbd301State {
    DeviceState parent_obj;
    AttKbd301Core core;
    Intel8741State *controller;
    char *controller_id;
    char *controller_firmware;
    bool io_enabled;
    bool require_controller_firmware;
    MemoryRegion data_io;
    MemoryRegion command_io;
    qemu_irq irq;
    QemuInputHandlerState *input;
    Error *migration_blocker;
};

static bool att_kbd301_read_byte(void *opaque, uint8_t *value)
{
    AttKbd301State *s = opaque;

    return att_kbd301_core_read(&s->core, value);
}

static void att_kbd301_input(DeviceState *dev, QemuConsole *src,
                             QemuInputEvent *evt)
{
    AttKbd301State *s = ATT_KBD301(dev);

    if (evt->type == INPUT_EVENT_KIND_KEY &&
        att_kbd301_core_linux_key(&s->core, evt->key.key, evt->key.down)) {
        att_kbd_board_pump(s->controller, s->irq);
    }
}

static const QemuInputHandler att_kbd301_input_handler = {
    .name = "AT&T 301 experimental keyboard",
    .mask = INPUT_EVENT_MASK_KEY,
    .event = att_kbd301_input,
};

static uint64_t att_kbd301_data_read(void *opaque, hwaddr addr, unsigned size)
{
    AttKbd301State *s = opaque;

    return att_kbd_board_read(s->controller, s->irq, ATT_KBD302_DATA_PORT);
}

static uint64_t att_kbd301_status_read(void *opaque, hwaddr addr, unsigned size)
{
    AttKbd301State *s = opaque;

    return att_kbd_board_read(s->controller, s->irq, ATT_KBD302_COMMAND_PORT);
}

static void att_kbd301_data_write(void *opaque, hwaddr addr,
                                  uint64_t value, unsigned size)
{
    AttKbd301State *s = opaque;

    att_kbd_board_write(s->controller, s->irq, ATT_KBD302_DATA_PORT,
                        value);
}

static void att_kbd301_command_write(void *opaque, hwaddr addr,
                                     uint64_t value, unsigned size)
{
    AttKbd301State *s = opaque;

    att_kbd_board_write(s->controller, s->irq, ATT_KBD302_COMMAND_PORT,
                        value);
}

static const MemoryRegionOps att_kbd301_data_ops = {
    .read = att_kbd301_data_read,
    .write = att_kbd301_data_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 1 },
    .impl = { .min_access_size = 1, .max_access_size = 1 },
};

static const MemoryRegionOps att_kbd301_command_ops = {
    .read = att_kbd301_status_read,
    .write = att_kbd301_command_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 1 },
    .impl = { .min_access_size = 1, .max_access_size = 1 },
};

static char *att_kbd301_active_controller(Object *obj, Error **errp)
{
    AttKbd301State *s = ATT_KBD301(obj);

    return s->controller ? object_get_canonical_path(OBJECT(s->controller))
                         : g_strdup("");
}

static bool att_kbd301_host_input_enabled(Object *obj, Error **errp)
{
    return ATT_KBD301(obj)->input != NULL;
}

static bool att_kbd301_irq_connected(Object *obj, Error **errp)
{
    return ATT_KBD301(obj)->irq != NULL;
}

static void att_kbd301_reset(DeviceState *dev)
{
    AttKbd301State *s = ATT_KBD301(dev);

    att_kbd301_core_reset(&s->core);
    qemu_irq_lower(s->irq);
}

static void att_kbd301_realize(DeviceState *dev, Error **errp)
{
    AttKbd301State *s = ATT_KBD301(dev);

    if (s->io_enabled &&
        (!att_kbd_board_port_available(301, ATT_KBD302_DATA_PORT, errp) ||
         !att_kbd_board_port_available(301, ATT_KBD302_COMMAND_PORT, errp))) {
        return;
    }

    s->controller = intel_8741_attach_keyboard(dev, s->controller_id,
                                               s->controller_firmware,
                                               att_kbd301_read_byte,
                                               s, errp);
    if (!s->controller) {
        return;
    }

    if (s->require_controller_firmware && !s->controller->firmware_loaded) {
        error_setg(errp, "AT&T 301 requires a controller ROM; "
                   "set controller-firmware or attach a controller with firmware");
        intel_8741_detach_keyboard(dev, s->controller, s);
        s->controller = NULL;
        return;
    }

    att_kbd301_reset(dev);
    device_cold_reset(DEVICE(s->controller));
    if (!s->io_enabled) {
        qemu_register_resettable(OBJECT(dev));
        /* Attachment-only mode does not own guest ports or host input. */
        return;
    }

    error_setg(&s->migration_blocker,
               "AT&T 301 experimental I/O state cannot be migrated");
    if (migrate_add_blocker(&s->migration_blocker, errp) < 0) {
        intel_8741_detach_keyboard(dev, s->controller, s);
        s->controller = NULL;
        return;
    }
    memory_region_init_io(&s->data_io, OBJECT(dev), &att_kbd301_data_ops,
                          s, "att-kbd301-data", 1);
    memory_region_init_io(&s->command_io, OBJECT(dev), &att_kbd301_command_ops,
                          s, "att-kbd301-command", 1);
    memory_region_add_subregion(get_system_io(), ATT_KBD302_DATA_PORT,
                                &s->data_io);
    memory_region_add_subregion(get_system_io(), ATT_KBD302_COMMAND_PORT,
                                &s->command_io);
    qdev_connect_gpio_out_named(dev, "irq1", 0,
                                isa_io_get_irq(get_system_io(), ATT_KBD302_IRQ));
    if (s->controller->firmware_loaded) {
        warn_report("AT&T 301 experimental I/O enabled: polling firmware "
                    "subset only; keyboard serial input is not implemented");
    } else {
        s->input = qemu_input_handler_register(dev, &att_kbd301_input_handler);
        warn_report("AT&T 301 experimental I/O enabled: no controller ROM; "
                    "commands are latched but not executed; "
                    "set controller-firmware or attach a controller with firmware");
    }
    qemu_register_resettable(OBJECT(dev));
    if (!s->irq && !object_dynamic_cast(qdev_get_machine(),
                                        MACHINE_TYPE_NAME("none"))) {
        warn_report("AT&T 301 IRQ1 is not connected to a motherboard "
                    "interrupt input");
    }
}

static void att_kbd301_unrealize(DeviceState *dev)
{
    AttKbd301State *s = ATT_KBD301(dev);

    qemu_unregister_resettable(OBJECT(dev));
    if (s->io_enabled) {
        g_clear_pointer(&s->input, qemu_input_handler_unregister);
        qemu_irq_lower(s->irq);
        qdev_connect_gpio_out_named(dev, "irq1", 0, NULL);
        memory_region_del_subregion(get_system_io(), &s->command_io);
        memory_region_del_subregion(get_system_io(), &s->data_io);
        migrate_del_blocker(&s->migration_blocker);
    }
    intel_8741_detach_keyboard(dev, s->controller, s);
    s->controller = NULL;
}

static void att_kbd301_init(Object *obj)
{
    AttKbd301State *s = ATT_KBD301(obj);

    qdev_init_gpio_out_named(DEVICE(obj), &s->irq, "irq1", 1);
}

static const Property att_kbd301_properties[] = {
    DEFINE_PROP_STRING("controller-id", AttKbd301State, controller_id),
    DEFINE_PROP_STRING("controller-firmware", AttKbd301State,
                       controller_firmware),
    DEFINE_PROP_BOOL("io", AttKbd301State, io_enabled, false),
    DEFINE_PROP_BOOL("require-controller-firmware", AttKbd301State,
                     require_controller_firmware, false),
};

static void att_kbd301_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = "AT&T 301 keyboard (Intel UPI-41; experimental I/O optional)";
    dc->realize = att_kbd301_realize;
    dc->unrealize = att_kbd301_unrealize;
    device_class_set_legacy_reset(dc, att_kbd301_reset);
    dc->hotpluggable = false;
    device_class_set_props(dc, att_kbd301_properties);
    object_class_property_set_description(klass, "controller-firmware",
        "1024-byte ROM for a private UPI-41 controller");
    object_class_property_set_description(klass, "io",
        "Enable experimental guest I/O; otherwise attach only");
    object_class_property_set_description(klass, "require-controller-firmware",
        "Reject realization without a loaded controller ROM");
    object_class_property_add_str(klass, "active-controller",
                                  att_kbd301_active_controller, NULL);
    object_class_property_add_bool(klass, "host-input-enabled",
                                   att_kbd301_host_input_enabled, NULL);
    object_class_property_set_description(klass, "host-input-enabled",
        "Whether host keyboard events are registered");
    object_class_property_add_bool(klass, "irq1-connected",
                                   att_kbd301_irq_connected, NULL);
    object_class_property_set_description(klass, "irq1-connected",
        "Whether the keyboard IRQ1 output has a connected input");
    set_bit(DEVICE_CATEGORY_INPUT, dc->categories);
}

static const TypeInfo att_kbd301_info = {
    .name = TYPE_ATT_KBD301,
    .parent = TYPE_DEVICE,
    .instance_size = sizeof(AttKbd301State),
    .instance_init = att_kbd301_init,
    .class_init = att_kbd301_class_init,
};

static void att_kbd301_register_types(void)
{
    type_register_static(&att_kbd301_info);
}

type_init(att_kbd301_register_types)
