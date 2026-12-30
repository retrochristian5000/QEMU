/*
 * Shared original Intel UPI-41 peripheral controller implementation.
 * Intel MCS-48 and UPI-41 Assembly Language Reference Manual, 9800255D,
 * December 1978, sections 1 and 4.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/input/intel-8741-device.h"
#include "qapi/error.h"
#include "hw/core/loader.h"
#include "hw/core/qdev-properties.h"
#include "qemu/datadir.h"
#include "qemu/error-report.h"
#include "qemu/module.h"
#include "system/reset.h"

void intel_8741_connect_keyboard(Intel8741State *s,
                                 Intel8741KeyboardRead read_byte,
                                 void *opaque)
{
    assert(!s->keyboard_read);
    assert(read_byte);
    s->keyboard_read = read_byte;
    s->keyboard_opaque = opaque;
}

typedef struct Intel8741Search {
    Intel8741State *available;
    unsigned int total;
    unsigned int free;
} Intel8741Search;

static int intel_8741_find_controller(Object *obj, void *opaque)
{
    Intel8741Search *search = opaque;
    Intel8741State *s =
        (Intel8741State *)object_dynamic_cast(obj, TYPE_INTEL_UPI41);

    if (s && DEVICE(s)->realized) {
        search->total++;
        if (!s->keyboard_read) {
            search->available = s;
            search->free++;
        }
    }
    return 0;
}

Intel8741State *intel_8741_attach_keyboard(DeviceState *owner,
                                          const char *controller_id,
                                          const char *controller_firmware,
                                          Intel8741KeyboardRead read_byte,
                                          void *opaque, Error **errp)
{
    Intel8741State *s = NULL;
    Intel8741Search search = { 0 };
    Object *obj;

    if (controller_firmware && controller_id) {
        error_setg(errp, "controller-firmware cannot be combined with controller-id; "
                   "set firmware on the explicit controller instead");
        return NULL;
    }
    if (controller_firmware && !*controller_firmware) {
        error_setg(errp, "controller-firmware must not be empty");
        return NULL;
    }

    if (controller_id) {
        obj = object_resolve_path_component(
            machine_get_container("peripheral"), controller_id);
        s = obj ? (Intel8741State *)object_dynamic_cast(obj, TYPE_INTEL_UPI41)
                : NULL;
        if (!s || !DEVICE(s)->realized) {
            error_setg(errp, "Intel UPI-41 controller '%s' is not available",
                       controller_id);
            return NULL;
        }
        if (s->keyboard_read) {
            error_setg(errp, "Intel UPI-41 controller '%s' already has a keyboard",
                       controller_id);
            return NULL;
        }
    } else if (!controller_firmware) {
        object_child_foreach(machine_get_container("peripheral"),
                             intel_8741_find_controller, &search);
        object_child_foreach(machine_get_container("peripheral-anon"),
                             intel_8741_find_controller, &search);
        if (search.free > 1) {
            error_setg(errp, "Multiple Intel UPI-41 controllers are available; "
                       "select one using controller-id");
            return NULL;
        }
        if (search.total && !search.free) {
            error_setg(errp, "All explicit Intel UPI-41 controllers already "
                       "have keyboards");
            return NULL;
        }
        s = search.available;
    }

    if (s) {
        object_ref(OBJECT(s));
        intel_8741_connect_keyboard(s, read_byte, opaque);
        return s;
    }

    /* Keep the existing QOM child path for an implicit controller. */
    s = INTEL_8741(qdev_new(TYPE_INTEL_8741));
    if (controller_firmware) {
        qdev_prop_set_string(DEVICE(s), "firmware", controller_firmware);
    }
    object_property_add_child(OBJECT(owner), "controller", OBJECT(s));
    intel_8741_connect_keyboard(s, read_byte, opaque);
    if (!qdev_realize(DEVICE(s), NULL, errp)) {
        s->keyboard_read = NULL;
        s->keyboard_opaque = NULL;
        object_unparent(OBJECT(s));
        object_unref(OBJECT(s));
        return NULL;
    }
    return s;
}

void intel_8741_detach_keyboard(DeviceState *owner, Intel8741State *s,
                               void *opaque)
{
    if (!s) {
        return;
    }

    if (s->keyboard_opaque == opaque) {
        s->keyboard_read = NULL;
        s->keyboard_opaque = NULL;
    }
    if (object_resolve_path_component(OBJECT(owner), "controller") ==
        OBJECT(s)) {
        qdev_unrealize(DEVICE(s));
        object_unparent(OBJECT(s));
    }
    object_unref(OBJECT(s));
}

bool intel_8741_read_keyboard(Intel8741State *s, uint8_t *value)
{
    return DEVICE(s)->realized && s->keyboard_read &&
           s->keyboard_read(s->keyboard_opaque, value);
}

void intel_8741_run_firmware(Intel8741State *s)
{
    if (!s->firmware_loaded || s->firmware_fault) {
        return;
    }

    /* Polling firmware must not monopolize the guest I/O thread. */
    for (unsigned int i = 0; i < 256; i++) {
        Intel8741StepResult result;

        if (s->core.status & INTEL_8741_OBF) {
            return;
        }
        result = intel_8741_program_step(&s->program, &s->core,
                                        s->rom, sizeof(s->rom));
        if (result == INTEL_8741_STEP_HANDSHAKE) {
            return;
        }
        if (result != INTEL_8741_STEP_OK) {
            s->firmware_fault = true;
            if (result == INTEL_8741_STEP_UNSUPPORTED &&
                s->program.pc < sizeof(s->rom)) {
                warn_report("%s firmware stopped at PC 0x%03x: "
                            "unsupported opcode 0x%02x",
                            object_get_typename(OBJECT(s)), s->program.pc,
                            s->rom[s->program.pc]);
            } else {
                warn_report("%s firmware stopped at PC 0x%03x "
                            "(instruction result %d)",
                            object_get_typename(OBJECT(s)),
                            s->program.pc, result);
            }
            return;
        }
    }
}

static bool intel_8741_firmware_loaded(Object *obj, Error **errp)
{
    return INTEL_UPI41(obj)->firmware_loaded;
}

static bool intel_8741_firmware_fault(Object *obj, Error **errp)
{
    return INTEL_UPI41(obj)->firmware_fault;
}

static bool intel_8741_keyboard_attached(Object *obj, Error **errp)
{
    return INTEL_UPI41(obj)->keyboard_read != NULL;
}

static void intel_8741_reset(DeviceState *dev)
{
    Intel8741State *s = INTEL_UPI41(dev);

    intel_8741_core_reset(&s->core);
    intel_8741_program_reset(&s->program);
    s->firmware_fault = false;
}

static void intel_8741_realize(DeviceState *dev, Error **errp)
{
    Intel8741State *s = INTEL_UPI41(dev);

    if (s->firmware && !*s->firmware) {
        error_setg(errp, "Intel UPI-41 firmware must not be empty");
        return;
    }
    if (s->firmware) {
        uint8_t image[INTEL_8741_PROGRAM_SIZE + 1];
        g_autofree char *filename =
            qemu_find_file(QEMU_FILE_TYPE_BIOS, s->firmware);
        ssize_t size;

        if (!filename) {
            error_setg(errp, "Intel UPI-41 firmware '%s' not found",
                       s->firmware);
            return;
        }
        size = load_image_size(filename, image, sizeof(image));
        if (size != INTEL_8741_PROGRAM_SIZE) {
            error_setg(errp, "Intel UPI-41 firmware '%s' must be a readable "
                       "1024-byte ROM", s->firmware);
            return;
        }
        memcpy(s->rom, image, sizeof(s->rom));
        s->firmware_loaded = true;
    }
    /* An explicitly declared controller may acquire its keyboard later. */
    intel_8741_reset(dev);
    /* Busless controllers are not reached through the system bus. */
    qemu_register_resettable(OBJECT(dev));
}

static void intel_8741_unrealize(DeviceState *dev)
{
    Intel8741State *s = INTEL_UPI41(dev);

    qemu_unregister_resettable(OBJECT(dev));
    s->firmware_loaded = false;
    s->firmware_fault = false;
}

static const Property intel_upi41_properties[] = {
    DEFINE_PROP_STRING("firmware", Intel8741State, firmware),
};

static void intel_upi41_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    object_class_property_add_bool(klass, "keyboard-attached",
                                   intel_8741_keyboard_attached, NULL);
    device_class_set_props(dc, intel_upi41_properties);
    object_class_property_set_description(klass, "firmware",
        "1024-byte UPI-41 ROM path or firmware search name");
    object_class_property_add_bool(klass, "firmware-loaded",
                                   intel_8741_firmware_loaded, NULL);
    object_class_property_add_bool(klass, "firmware-fault",
                                   intel_8741_firmware_fault, NULL);
    dc->realize = intel_8741_realize;
    dc->unrealize = intel_8741_unrealize;
    device_class_set_legacy_reset(dc, intel_8741_reset);
    dc->hotpluggable = false;
    set_bit(DEVICE_CATEGORY_BRIDGE, dc->categories);
}

static const TypeInfo intel_upi41_info = {
    .name = TYPE_INTEL_UPI41,
    .parent = TYPE_DEVICE,
    .instance_size = sizeof(Intel8741State),
    .abstract = true,
    .class_init = intel_upi41_class_init,
};

static void intel_upi41_register_types(void)
{
    type_register_static(&intel_upi41_info);
    type_register_static(&intel_8041_info);
    type_register_static(&intel_8741_info);
}

type_init(intel_upi41_register_types)
