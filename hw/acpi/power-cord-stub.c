/*
 * Mains power cord - QMP stubs for machines without a cord model.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qapi/qapi-commands-acpi.h"

void qmp_power_cord_set_state(bool connected, Error **errp)
{
    error_setg(errp, "This machine has no power cord model");
}

PowerCordInfo *qmp_query_power_cord(Error **errp)
{
    error_setg(errp, "This machine has no power cord model");
    return NULL;
}
