/*
 * Historical ATA hard disk identity profiles.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * These profiles inherit the generic ATA engine with revision-specific
 * command and identification restrictions. Vendor firmware and mechanical
 * timing are not reproduced.
 */
#include "qemu/osdep.h"
#include "qemu/module.h"
#include "hw/ide/ide-dev.h"

static void ata_hd_identity_init(Object *obj, const char *model, uint16_t rpm,
                                 IDEATARevision revision)
{
    IDEDevice *dev = IDE_DEVICE(obj);

    /* Instance defaults precede compatibility and user property overrides. */
    g_free(dev->model);
    dev->model = g_strdup(model);
    dev->rotation_rate = rpm;
    dev->ata_revision = revision;
}

static void st31640a_init(Object *obj)
{
    ata_hd_identity_init(obj, "ST31640A", 5376, IDE_ATA_2);
}

static void st32140a_init(Object *obj)
{
    ata_hd_identity_init(obj, "ST32140A", 5376, IDE_ATA_2);
}

static void dtta351010_init(Object *obj)
{
    ata_hd_identity_init(obj, "IBM-DTTA-351010", 5400, IDE_ATA_4);
}

/* Quantum 81-111394-02, October 1996, tables 3-3 and 4-1.
 * Model strings: contemporary Check Harddisk reports (1996).
 * Seagate 20400075-001 Rev. B, January 1999, sections 1.3 and 3.2.2.
 * These are revision-level compatibility profiles, not firmware dumps.
 */
static void tm1700at_init(Object *obj)
{
    ata_hd_identity_init(obj, "QUANTUM FIREBALL_TM1700A", 4500, IDE_ATA_2);
}

static void tm3200at_init(Object *obj)
{
    ata_hd_identity_init(obj, "QUANTUM FIREBALL_TM3200A", 4500, IDE_ATA_2);
}

static void st33221a_init(Object *obj)
{
    ata_hd_identity_init(obj, "ST33221A", 5400, IDE_ATA_4);
}

static void st34321a_init(Object *obj)
{
    ata_hd_identity_init(obj, "ST34321A", 5400, IDE_ATA_4);
}

static void st36531a_init(Object *obj)
{
    ata_hd_identity_init(obj, "ST36531A", 5400, IDE_ATA_4);
}

static void st38641a_init(Object *obj)
{
    ata_hd_identity_init(obj, "ST38641A", 5400, IDE_ATA_4);
}

static void ata_hd_identity_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->desc = data;
}

static const TypeInfo ata_hd_profiles[] = {
    {
        .name = "seagate-st31640a",
        .parent = "ide-hd",
        .instance_init = st31640a_init,
        .class_init = ata_hd_identity_class_init,
        .class_data = "Seagate Medalist 1640 (ATA-2 compatibility profile)",
    }, {
        .name = "seagate-st32140a",
        .parent = "ide-hd",
        .instance_init = st32140a_init,
        .class_init = ata_hd_identity_class_init,
        .class_data = "Seagate Medalist 2140 (ATA-2 compatibility profile)",
    }, {
        .name = "ibm-dtta-351010",
        .parent = "ide-hd",
        .instance_init = dtta351010_init,
        .class_init = ata_hd_identity_class_init,
        .class_data = "IBM Deskstar DTTA-351010 (ATA/ATAPI-4 compatibility profile)",
    }, {
        .name = "quantum-fireball-tm1700at",
        .parent = "ide-hd",
        .instance_init = tm1700at_init,
        .class_init = ata_hd_identity_class_init,
        .class_data = "Quantum Fireball TM 1700AT (ATA-2 compatibility profile)",
    }, {
        .name = "quantum-fireball-tm3200at",
        .parent = "ide-hd",
        .instance_init = tm3200at_init,
        .class_init = ata_hd_identity_class_init,
        .class_data = "Quantum Fireball TM 3200AT (ATA-2 compatibility profile)",
    }, {
        .name = "seagate-st33221a",
        .parent = "ide-hd",
        .instance_init = st33221a_init,
        .class_init = ata_hd_identity_class_init,
        .class_data = "Seagate Medalist 3221 (ATA-4 compatibility profile)",
    }, {
        .name = "seagate-st34321a",
        .parent = "ide-hd",
        .instance_init = st34321a_init,
        .class_init = ata_hd_identity_class_init,
        .class_data = "Seagate Medalist 4321 (ATA-4 compatibility profile)",
    }, {
        .name = "seagate-st36531a",
        .parent = "ide-hd",
        .instance_init = st36531a_init,
        .class_init = ata_hd_identity_class_init,
        .class_data = "Seagate Medalist 6531 (ATA-4 compatibility profile)",
    }, {
        .name = "seagate-st38641a",
        .parent = "ide-hd",
        .instance_init = st38641a_init,
        .class_init = ata_hd_identity_class_init,
        .class_data = "Seagate Medalist 8641 (ATA-4 compatibility profile)",
    },
};

DEFINE_TYPES(ata_hd_profiles)
