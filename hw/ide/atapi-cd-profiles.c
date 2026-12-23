/*
 * Historical ATAPI CD-ROM compatibility profiles.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/module.h"
#include "hw/ide/ide-dev.h"

/*
 * Toshiba XM-6202B: Toshiba announcement (1997-11-12) and 1999
 * Disk/Trend specification, Toshiba table, XM-6202B column.
 * Linux libata identifies this model with ATA_HORKAGE_NODMA.
 * Report documented capabilities without fabricating firmware timing.
 */
static void xm6202b_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    IDEDeviceClass *k = IDE_DEVICE_CLASS(klass);

    dc->desc = "Toshiba XM-6202B (32x ATAPI CD-ROM compatibility profile)";
    k->atapi_cd_only = true;
    /*
     * Toshiba's 1997-11-12 drive announcement and support bulletin
     * 107963 explicitly identify CD-R and CD-RW read compatibility.
     * Images expose cooked data, not physical recording metadata.
     */
    k->atapi_read_recordable = true;
    k->atapi_report_media_type = true;
    /*
     * The XM-6202B specification lists 8.5 W average, 9 W maximum
     * and 0.5 W standby (5 V/12 V rails). Model the ATA-visible state,
     * not analog power consumption or made-up spin-up delays.
     */
    k->atapi_power_modes = true;
    k->atapi_default_model = "TOSHIBA CD-ROM XM-6202B";
    k->atapi_inquiry_vendor = "TOSHIBA";
    k->atapi_inquiry_product = "CD-ROM XM-6202B";
    k->atapi_read_speed = 4800;
    k->atapi_buffer_kib = 256;
    k->atapi_pio_only = true;
    /* The CD-ROM does not implement disk write-cache or other HDD
     * SET FEATURES subcommands (SFF-8020i rev 2.6, Table 23). */
    k->atapi_strict_set_features = true;
}

static const TypeInfo xm6202b_info = {
    .name = "toshiba-xm-6202b",
    .parent = "ide-cd",
    .class_init = xm6202b_class_init,
};

static void atapi_cd_register_types(void)
{
    type_register_static(&xm6202b_info);
}

type_init(atapi_cd_register_types)
