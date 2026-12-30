/*
 * Explicit routing of legacy disk command-line shortcuts.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/error-report.h"
#include "qemu/option.h"
#include "hw/core/boards.h"
#include "hw/core/qdev-properties.h"
#include "hw/ide/ide-bus.h"
#include "system/legacy-drive.h"
#include "system/block-backend.h"

typedef struct LegacyDrive {
    QemuOpts *opts;
    DriveInfo *drive;
    int index;
    bool cdrom;
} LegacyDrive;

static GArray *legacy_drives;
static const char *controller_id;

void legacy_drive_select_controller(const char *id)
{
    if (!*id || controller_id) {
        error_report("-legacy-drive-controller requires one nonempty device ID");
        exit(1);
    }
    controller_id = id;
}

bool legacy_drive_has_controller(void)
{
    return controller_id != NULL;
}

void legacy_drive_record(QemuOpts *opts, int index, bool cdrom)
{
    LegacyDrive entry = {
        .opts = opts,
        .index = index,
        .cdrom = cdrom,
    };

    if (!opts) {
        exit(1);
    }
    if (!legacy_drives) {
        legacy_drives = g_array_new(false, false, sizeof(entry));
    }
    g_array_append_val(legacy_drives, entry);
}

/*
 * Called after machine properties are applied, before creating the board's
 * storage devices. A disabled default controller is not a request to move
 * legacy shortcuts to an optional controller.
 */
void legacy_drive_check_default_controller(bool enabled, const char *option,
                                           const char *hint)
{
    if (enabled || controller_id || !legacy_drives || !legacy_drives->len) {
        return;
    }

    error_report("legacy disk shortcuts require the default storage controller "
                 "(%s=on); %s", option, hint);
    exit(EXIT_FAILURE);
}

void legacy_drive_prepare(void)
{
    if (!controller_id || !legacy_drives) {
        return;
    }

    /*
     * The machine's built-in storage controller must not claim these drives.
     * Keep the shortcut's slot separately from the block backend index.
     */
    for (guint i = 0; i < legacy_drives->len; i++) {
        LegacyDrive *entry = &g_array_index(legacy_drives, LegacyDrive, i);

        qemu_opt_set(entry->opts, "if", "none", &error_abort);
        qemu_opt_unset(entry->opts, "index");
    }
}

void legacy_drive_record_backend(QemuOpts *opts, DriveInfo *drive)
{
    if (!controller_id || !legacy_drives) {
        return;
    }

    for (guint i = 0; i < legacy_drives->len; i++) {
        LegacyDrive *entry = &g_array_index(legacy_drives, LegacyDrive, i);

        if (entry->opts == opts) {
            entry->drive = drive;
            return;
        }
    }
}

static IDEBus *controller_bus(DeviceState *controller, int index)
{
    BusState *child;

    QLIST_FOREACH(child, &controller->child_bus, sibling) {
        if (object_dynamic_cast(OBJECT(child), TYPE_IDE_BUS) &&
            IDE_BUS(child)->bus_id == index) {
            return IDE_BUS(child);
        }
    }
    return NULL;
}

/*
 * Match documented native capacities, not rounded marketing sizes.
 * Seagate 36314-21 (January 1996), section 1.1.1; IBM S00K-0286-02
 * (1998), figure 1; Quantum 81-111394-02, table 3-3; Seagate
 * 20400075-001 Rev. B, section 1.1. Capacity is only a selection heuristic.
 * The TM2110AT and ST32110A share 4124736 sectors: leave them generic.
 */
const char *legacy_drive_resolve_hd_model(DriveInfo *drive, const char *model)
{
    if (!model || strcmp(model, "auto")) {
        return model;
    }

    switch (blk_getlength(blk_by_legacy_dinfo(drive))) {
    case INT64_C(3175200) * 512:
        return "seagate-st31640a";
    case INT64_C(4127760) * 512:
        return "seagate-st32140a";
    case INT64_C(19807200) * 512:
        return "ibm-dtta-351010";
    case INT64_C(3335472) * 512:
        return "quantum-fireball-tm1700at";
    case INT64_C(6281856) * 512:
        return "quantum-fireball-tm3200at";
    case INT64_C(6303024) * 512:
        return "seagate-st33221a";
    case INT64_C(8404830) * 512:
        return "seagate-st34321a";
    case INT64_C(12706470) * 512:
        return "seagate-st36531a";
    case INT64_C(16809660) * 512:
        return "seagate-st38641a";
    default:
        return "ide-hd";
    }
}

static bool attach_slot(DeviceState *controller, LegacyDrive *entry,
                        int units, int slot, bool optional)
{
    IDEBus *bus = controller_bus(controller, slot / units);
    int unit = slot % units;
    DeviceState *dev;
    g_autofree char *configured_model = NULL;
    const char *model = NULL;

    if (!bus || bus->max_units != units ||
        (unit == 0 ? bus->master != NULL : bus->slave != NULL)) {
        if (optional) {
            return false;
        }
        error_report("legacy disk slot %d is unavailable on controller '%s'",
                     slot, controller_id);
        exit(1);
    }

    if (blk_get_attached_dev(blk_by_legacy_dinfo(entry->drive))) {
        error_report("legacy drive backend is already attached to a device");
        exit(1);
    }

    /* Honor PC parallel IDE policy without imposing it on SATA. */
    if (units == 2) {
        Object *machine = OBJECT(current_machine);
        const char *prop = entry->cdrom ? "ide-cd-model" : "ide-hd-model";

        if (object_property_find(machine, prop)) {
            configured_model = object_property_get_str(machine, prop,
                                                       &error_fatal);
            model = configured_model;
        }
    }
    if (!entry->cdrom) {
        model = legacy_drive_resolve_hd_model(entry->drive, model);
    }

    dev = qdev_new(model ?: (entry->cdrom ? "ide-cd" : "ide-hd"));
    qdev_prop_set_uint32(dev, "unit", unit);
    qdev_prop_set_drive_err(dev, "drive", blk_by_legacy_dinfo(entry->drive),
                            &error_fatal);
    qdev_realize_and_unref(dev, &bus->qbus, &error_fatal);
    return true;
}

void legacy_drive_attach(void)
{
    DeviceState *controller;
    IDEBus *first;
    int units;
    static const int cd_slots[] = { 2, 3, 0, 1, 4, 5 };

    if (!controller_id) {
        g_clear_pointer(&legacy_drives, g_array_unref);
        return;
    }

    controller = qdev_find_recursive(sysbus_get_default(), controller_id);
    first = controller ? controller_bus(controller, 0) : NULL;
    if (!first || (first->max_units != 1 && first->max_units != 2)) {
        error_report("legacy drive controller '%s' must identify a realized "
                     "IDE or SATA controller with an IDE bus", controller_id);
        exit(1);
    }
    units = first->max_units;
    if (!legacy_drives) {
        return;
    }

    /* Hard disk slots are fixed, irrespective of command-line order. */
    for (guint i = 0; i < legacy_drives->len; i++) {
        LegacyDrive *entry = &g_array_index(legacy_drives, LegacyDrive, i);

        if (!entry->drive) {
            error_report("legacy drive backend was not initialized");
            exit(1);
        }
        if (!entry->cdrom) {
            attach_slot(controller, entry, units, entry->index, false);
        }
    }

    /* Prefer the historical CD-ROM slot, then use an available slot. */
    for (guint i = 0; i < legacy_drives->len; i++) {
        LegacyDrive *entry = &g_array_index(legacy_drives, LegacyDrive, i);
        bool attached = false;

        if (!entry->cdrom) {
            continue;
        }
        for (size_t j = 0; j < ARRAY_SIZE(cd_slots); j++) {
            if (attach_slot(controller, entry, units, cd_slots[j], true)) {
                attached = true;
                break;
            }
        }
        if (!attached) {
            error_report("no free CD-ROM slot on legacy drive controller '%s'",
                         controller_id);
            exit(1);
        }
    }
    g_clear_pointer(&legacy_drives, g_array_unref);
}
