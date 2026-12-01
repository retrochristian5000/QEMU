/*
 * Shared AT&T PC 6300 keyboard board interface.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/input/att-kbd-board.h"
#include "qapi/error.h"
#include "system/address-spaces.h"
#include "system/memory.h"

/*
 * Provisional byte-level receive path: never remove a keyboard byte
 * until the shared UPI-41 data buffer is free. A loaded ROM instead owns
 * DBB transfers; never inject scan codes around the interpreter.
 */
void att_kbd_board_pump(Intel8741State *controller, qemu_irq irq)
{
    Intel8741Core *core = &controller->core;
    uint8_t value;

    if (controller->firmware_loaded) {
        bool had_output = core->status & INTEL_8741_OBF;

        intel_8741_run_firmware(controller);
        if (!had_output && (core->status & INTEL_8741_OBF)) {
            qemu_irq_raise(irq);
        }
        return;
    }

    if (!(intel_8741_status(core) & (INTEL_8741_IBF | INTEL_8741_OBF)) &&
        intel_8741_read_keyboard(controller, &value)) {
        bool accepted = intel_8741_mcu_write(core, value);

        assert(accepted);
        qemu_irq_raise(irq);
    }
}

uint8_t att_kbd_board_read(Intel8741State *controller, qemu_irq irq,
                           unsigned int port)
{
    uint8_t value = 0xff;

    if (controller->firmware_loaded) {
        att_kbd_board_pump(controller, irq);
    }
    if (att_kbd302_io_read(&controller->core, port, &value) &&
        port == ATT_KBD302_DATA_PORT) {
        /* End this IRQ before raising another for a queued byte. */
        qemu_irq_lower(irq);
        att_kbd_board_pump(controller, irq);
    }
    return value;
}

void att_kbd_board_write(Intel8741State *controller, qemu_irq irq,
                         unsigned int port, uint8_t value)
{
    if (att_kbd302_io_write(&controller->core, port, value) &&
        controller->firmware_loaded) {
        att_kbd_board_pump(controller, irq);
    }
}

bool att_kbd_board_port_available(unsigned int model, unsigned int port,
                                  Error **errp)
{
    MemoryRegion *io = get_system_io();
    MemoryRegionSection section = memory_region_find(io, port, 1);
    bool available = !section.mr || section.mr == io;

    if (!available) {
        error_setg(errp, "AT&T %u I/O port 0x%02x is already in use by %s",
                   model, port, memory_region_name(section.mr));
    }
    if (section.mr) {
        memory_region_unref(section.mr);
    }
    return available;
}
