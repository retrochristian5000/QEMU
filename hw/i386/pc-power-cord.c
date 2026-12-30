/*
 * PC mains power cord.
 *
 * Pulling the cord of a laptop whose battery is present and charged
 * switches it to battery power. Anything else loses all power (ACPI G3).
 * When power returns the board either boots or stays off:
 *   - ICH9: GEN_PMCON_3.AFTERG3_EN, 0 = return to S0, 1 = stay in S5
 *     (Intel 316972, 13.8.1.3); PWR_FLR records the failure;
 *   - other PC boards: an AC-loss circuit outside the chipset (PIIX4E
 *     designs route PS_POK to it), modelled as ac-power-loss-boot.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/error-report.h"
#include "qemu/main-loop.h"
#include "qapi/error.h"
#include "qapi/qapi-commands-acpi.h"
#include "qapi/qapi-visit-acpi.h"
#include "hw/core/boards.h"
#include "hw/i386/pc.h"
#include "hw/pci/pci_device.h"
#include "hw/southbridge/ich9.h"
#include "system/runstate.h"

static struct {
    bool connected;
    bool power_lost;            /* G3 since the cord was pulled */
    VMChangeStateEntry *vmse;
    QEMUBH *stop_bh;
} cord = { .connected = true };

static PCMachineState *pc_machine(Error **errp)
{
    Object *ms = qdev_get_machine();

    if (!ms || !object_dynamic_cast(ms, TYPE_PC_MACHINE)) {
        error_setg(errp, "This machine has no power cord model");
        return NULL;
    }
    return PC_MACHINE(ms);
}

static PCIDevice *ich9_lpc(void)
{
    Object *o = object_resolve_path_type("", TYPE_ICH9_LPC_DEVICE, NULL);

    return o ? PCI_DEVICE(o) : NULL;
}

/* The emulated battery, if one is present and holds charge. */
static BatteryInfo *charged_battery(void)
{
    Error *err = NULL;
    BatteryInfo *b = qmp_query_battery(&err);

    if (!b) {
        error_free(err);
        return NULL;
    }
    if (!b->present || b->charge_percent <= 0) {
        qapi_free_BatteryInfo(b);
        return NULL;
    }
    return b;
}

static void set_adapter(bool online)
{
    Error *err = NULL;

    qmp_ac_adapter_set_state(online, &err);
    error_free(err);            /* No AC adapter device: nothing to tell. */
}

static void set_battery(BatteryInfo *b, bool charging, bool discharging)
{
    Error *err = NULL;

    b->charging = charging;
    b->discharging = discharging;
    qmp_battery_set_state(b, &err);
    if (err) {
        warn_report_err(err);
    }
}

static void power_lost_stop(void *opaque)
{
    if (cord.power_lost && runstate_is_running()) {
        warn_report("No mains power: the power cord is unplugged");
        vm_stop(RUN_STATE_SHUTDOWN);
    }
}

/* Without power the machine cannot run, whoever starts it. */
static void power_cord_vm_state(void *opaque, bool running, RunState state)
{
    if (running && cord.power_lost) {
        qemu_bh_schedule(cord.stop_bh);
    }
}

void qmp_power_cord_set_state(bool connected, Error **errp)
{
    PCMachineState *pcms = pc_machine(errp);
    g_autoptr(BatteryInfo) battery = NULL;
    PCIDevice *lpc;

    if (!pcms || connected == cord.connected) {
        return;
    }
    if (!cord.vmse) {
        cord.stop_bh = qemu_bh_new(power_lost_stop, NULL);
        cord.vmse = qemu_add_vm_change_state_handler(power_cord_vm_state,
                                                     NULL);
    }
    lpc = ich9_lpc();
    battery = charged_battery();

    if (!connected) {
        if (battery) {
            cord.connected = false;
            set_adapter(false);
            set_battery(battery, false, true);
            return;
        }
        if (!runstate_is_running() && !runstate_check(RUN_STATE_SHUTDOWN)) {
            error_setg(errp, "Pull the power cord of a running or "
                       "powered-off machine only");
            return;
        }
        cord.connected = false;
        cord.power_lost = true;
        if (lpc) {
            lpc->config[ICH9_LPC_GEN_PMCON_3] |=
                ICH9_LPC_GEN_PMCON_3_PWR_FLR;
        }
        set_adapter(false);
        if (runstate_is_running()) {
            vm_stop(RUN_STATE_SHUTDOWN);
        }
        return;
    }

    cord.connected = true;
    set_adapter(true);
    if (!cord.power_lost) {
        if (battery) {
            set_battery(battery, battery->charge_percent < 100, false);
        }
        return;
    }
    cord.power_lost = false;
    if (lpc ? !(lpc->config[ICH9_LPC_GEN_PMCON_3] &
                ICH9_LPC_GEN_PMCON_3_AFTERG3_EN)
            : pcms->ac_power_loss_boot) {
        /*
         * RAM and core-well state are gone: a cold boot. As the main
         * loop does after a reset, leave the shutdown state first.
         */
        qemu_system_reset(SHUTDOWN_CAUSE_HOST_QMP_SYSTEM_RESET);
        runstate_set(RUN_STATE_PRELAUNCH);
        vm_start();
    }
}

PowerCordInfo *qmp_query_power_cord(Error **errp)
{
    PowerCordInfo *info;

    if (!pc_machine(errp)) {
        return NULL;
    }
    info = g_new0(PowerCordInfo, 1);
    info->connected = cord.connected;
    info->power_lost = cord.power_lost;
    return info;
}
