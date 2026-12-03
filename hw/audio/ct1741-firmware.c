/* SPDX-License-Identifier: GPL-2.0-or-later */
/* CT1741 experimental firmware transport and PCM hardware mailbox. */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/datadir.h"
#include "qemu/timer.h"
#include "hw/cpu/mcs51.h"
#include "ct1741-firmware.h"

#define CT1741_BATCH 64
#define CT1741_PERIOD_NS (64 * 1000)

struct CT1741Firmware {
    MCS51State cpu;
    uint8_t rom[8192];
    QEMUTimer *timer;
    bool reset;
    bool fault;
    bool input_ready;
    bool completion_enabled;
    bool processing;
    bool output_full;
    uint8_t input;
    uint8_t output;
    uint32_t midi_input;
    uint8_t packet[4];
    uint8_t packet_pos;
    uint8_t packet_count;
    uint8_t packet_written;
    bool midi_uart;
    bool midi_timestamp;
    bool midi_interrupt;
    bool midi_input_interrupt;
    bool midi_output_latched;
    bool uart_exit_pending;
    bool midi_input_ready;
    uint8_t args[4];
    uint8_t args_written;
    CT1741Action action;
    CT1741MidiRead midi_read;
    CT1741MidiIRQ midi_irq;
    void *action_opaque;
};

static uint8_t port_read(void *opaque, unsigned int port)
{
    CT1741Firmware *s = opaque;

    if (port == 1 && s->uart_exit_pending) {
        return 0;
    }
    return port == 1 ? ((s->output_full || s->packet_count) ? 1 : 0) |
                       (s->input_ready ? 2 : 0) |
                       (s->midi_output_latched ? 4 : 0) : 0xff;
}

static uint8_t xread(void *opaque, uint16_t addr)
{
    CT1741Firmware *s = opaque;

    if (s->uart_exit_pending) {
        return addr == 0x010b ? 0xa5 : 0xff;
    }
    if (addr == 0 && s->input_ready) {
        s->input_ready = false;
        s->processing = s->completion_enabled;
        return s->input;
    }
    if (addr == 0x0106) {
        /* Reserve the byte across MCU batches and guest routing changes. */
        if (!s->midi_input_ready && s->midi_read) {
            int64_t value = s->midi_read(s->action_opaque, true);

            if (value >= 0) {
                s->midi_input = value;
                s->midi_input_ready = true;
            }
        }
        return s->midi_input_ready ? 0xa5 : 0;
    }
    if (addr == 0x010b) {
        return 0;
    }
    if (addr >= 0x0108 && addr <= 0x010a && s->midi_input_ready) {
        return s->midi_input >> (8 * (addr - 0x0107));
    }
    if (addr == 0x0107 && s->midi_input_ready) {
        s->midi_input_ready = false;
        return s->midi_input;
    }
    return 0xff;
}

static void xwrite(void *opaque, uint16_t addr, uint8_t value)
{
    CT1741Firmware *s = opaque;

    if (s->uart_exit_pending) {
        if (addr == 0x010b && value == 0) {
            s->uart_exit_pending = false;
            s->midi_uart = false;
            s->midi_timestamp = false;
            s->midi_interrupt = false;
            s->processing = false;
            s->args_written = 0;
            s->midi_input_ready = false;
        }
        return;
    }
    if (addr >= 0x010c && addr <= 0x010f && s->midi_timestamp &&
        !s->output_full && !s->packet_count) {
        unsigned int index = addr - 0x010c;

        s->packet[index] = value;
        s->packet_written |= 1U << index;
        if (index == 3) {
            if (s->packet_written == 0x0f) {
                s->packet_pos = 0;
                s->packet_count = 4;
                if (s->midi_interrupt && s->midi_irq) {
                    s->midi_irq(s->action_opaque);
                }
            }
            s->packet_written = 0;
        }
        return;
    }
    if (addr == 0x0110 && s->midi_input_interrupt && !s->midi_uart &&
        !s->output_full && !s->packet_count) {
        s->output = value;
        s->output_full = true;
        s->midi_output_latched = true;
        if (s->midi_irq) {
            s->midi_irq(s->action_opaque);
        }
        return;
    }
    if (addr == 0 && !s->output_full && !s->packet_count) {
        s->output = value;
        s->output_full = true;
        s->midi_output_latched = false;
        if (s->midi_interrupt && s->midi_irq) {
            s->midi_irq(s->action_opaque);
        }
    } else if (addr == 0x0105) {
        if (value == 0xa5) {
            s->completion_enabled = true;
        } else if (value == 0 && s->completion_enabled) {
            s->processing = false;
        }
    } else if (addr >= 0x0101 && addr <= 0x0104) {
        unsigned int index = addr - 0x0101;

        s->args[index] = value;
        s->args_written |= 1U << index;
    } else if (addr == 0x0100) {
        if (s->args_written == 0x0f && s->action) {
            if (value == CT1741_ACTION_MIDI_INPUT_IRQ ||
                value == CT1741_ACTION_MIDI_POLL ||
                value == CT1741_ACTION_MIDI_TIMESTAMP ||
                value == CT1741_ACTION_MIDI_TIMESTAMP_IRQ ||
                value == CT1741_ACTION_MIDI_UART ||
                value == CT1741_ACTION_MIDI_UART_IRQ) {
                if (s->midi_output_latched) {
                    s->output_full = false;
                    s->midi_output_latched = false;
                }
                s->midi_input_ready = false;
            }
            if (value == CT1741_ACTION_MIDI_INPUT_IRQ) {
                s->midi_input_interrupt = s->args[0] != 0;
            } else if (value == CT1741_ACTION_MIDI_POLL) {
                s->midi_input_interrupt = false;
            }
            if (value == CT1741_ACTION_MIDI_TIMESTAMP ||
                value == CT1741_ACTION_MIDI_TIMESTAMP_IRQ ||
                value == CT1741_ACTION_MIDI_UART ||
                value == CT1741_ACTION_MIDI_UART_IRQ) {
                s->midi_uart = true;
                s->midi_timestamp = value == CT1741_ACTION_MIDI_TIMESTAMP ||
                                    value == CT1741_ACTION_MIDI_TIMESTAMP_IRQ;
                s->midi_interrupt = value == CT1741_ACTION_MIDI_UART_IRQ ||
                                    value == CT1741_ACTION_MIDI_TIMESTAMP_IRQ;
            }
            s->action(s->action_opaque, value, s->args);
        }
        s->args_written = 0;
        memset(s->args, 0, sizeof(s->args));
    }
}

static void tick(void *opaque)
{
    CT1741Firmware *s = opaque;

    if (s->reset || s->fault) {
        return;
    }
    for (unsigned int i = 0; i < CT1741_BATCH; i++) {
        uint16_t pc = s->cpu.pc;
        if (!mcs51_step(&s->cpu)) {
            s->fault = true;
            qemu_log_mask(LOG_GUEST_ERROR,
                          "ct1741: unsupported MCU execution at PC=0x%04x\n",
                          pc);
            return;
        }
    }
    timer_mod(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
              CT1741_PERIOD_NS);
}

CT1741Firmware *ct1741_fw_new(const char *filename, const char *model,
                              CT1741Action action, CT1741MidiRead midi_read,
                              CT1741MidiIRQ midi_irq, void *opaque,
                              Error **errp)
{
    const MCS51Model *profile = mcs51_model_find(model ? model : "intel-80c52");
    g_autofree CT1741Firmware *s = NULL;
    g_autofree char *provider_rom = NULL;
    FILE *fp;
    size_t size;
    int extra;
    bool failed;

    if (!profile || profile->rom_size != 8192) {
        error_setg(errp, "ct1741: dsp-cpu must be intel-8052 or intel-80c52");
        return NULL;
    }
    /* Explicit opt-in to the default provider image. Existing explicit
     * filenames remain literal paths, and no firmware is embedded here. */
    if (!strcmp(filename, "auto")) {
        provider_rom = qemu_find_file(QEMU_FILE_TYPE_BIOS,
                                      "seabios-ct1741.bin");
        if (!provider_rom) {
            error_setg(errp, "ct1741: SeaBIOS provider ROM seabios-ct1741.bin "
                       "not found; build whp-seabios-ct1741 or supply a ROM path");
            return NULL;
        }
        filename = provider_rom;
    }
    fp = fopen(filename, "rb");
    if (!fp) {
        error_setg_errno(errp, errno, "ct1741: cannot open DSP firmware");
        return NULL;
    }
    s = g_new0(CT1741Firmware, 1);
    size = fread(s->rom, 1, sizeof(s->rom), fp);
    extra = fgetc(fp);
    failed = ferror(fp);
    fclose(fp);
    if (failed || size != sizeof(s->rom) || extra != EOF) {
        error_setg(errp, "ct1741: DSP firmware must be exactly 8192 bytes");
        return NULL;
    }
    s->action = action;
    s->midi_read = midi_read;
    s->midi_irq = midi_irq;
    s->action_opaque = opaque;
    s->cpu.model = profile;
    s->cpu.rom = s->rom;
    s->cpu.opaque = s;
    s->cpu.port_read = port_read;
    s->cpu.xread = xread;
    s->cpu.xwrite = xwrite;
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, tick, s);
    ct1741_fw_reset(s, true);
    return g_steal_pointer(&s);
}

void ct1741_fw_free(CT1741Firmware *s)
{
    if (s) {
        timer_free(s->timer);
        g_free(s);
    }
}

void ct1741_fw_reset(CT1741Firmware *s, bool asserted)
{
    if (asserted) {
        timer_del(s->timer);
        mcs51_reset(&s->cpu);
        s->input_ready = false;
        s->output_full = false;
        s->midi_input_ready = false;
        s->midi_input = 0;
        s->packet_count = 0;
        s->packet_pos = 0;
        s->packet_written = 0;
        s->midi_uart = false;
        s->midi_timestamp = false;
        s->midi_interrupt = false;
        s->midi_input_interrupt = false;
        s->midi_output_latched = false;
        s->uart_exit_pending = false;
        s->input = 0;
        s->output = 0xff;
        s->fault = false;
        s->completion_enabled = false;
        s->processing = false;
        s->args_written = 0;
        memset(s->args, 0, sizeof(s->args));
    } else if (s->reset) {
        timer_mod(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  CT1741_PERIOD_NS);
    }
    s->reset = asserted;
}

bool ct1741_fw_uart_active(CT1741Firmware *s)
{
    return s->midi_uart;
}

bool ct1741_fw_uart_exit(CT1741Firmware *s, bool asserted)
{
    bool first = asserted && !s->uart_exit_pending;

    if (asserted) {
        timer_del(s->timer);
        s->input_ready = false;
        s->output_full = false;
        s->midi_input_ready = false;
        s->packet_count = 0;
        s->packet_written = 0;
        s->midi_output_latched = false;
        s->uart_exit_pending = true;
        s->reset = true;
    } else if (s->reset) {
        s->reset = false;
        timer_mod(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  CT1741_PERIOD_NS);
    }
    return first;
}

void ct1741_fw_write(CT1741Firmware *s, uint8_t value)
{
    if (!ct1741_fw_busy(s)) {
        s->input = value;
        s->input_ready = true;
    }
}

uint8_t ct1741_fw_read(CT1741Firmware *s)
{
    if (!ct1741_fw_ready(s)) {
        return 0xff;
    }
    if (s->packet_count) {
        s->packet_count--;
        return s->packet[s->packet_pos++];
    }
    s->output_full = false;
    s->midi_output_latched = false;
    return s->output;
}

bool ct1741_fw_busy(CT1741Firmware *s)
{
    return s->reset || s->fault || s->input_ready || s->processing ||
           s->uart_exit_pending;
}

bool ct1741_fw_ready(CT1741Firmware *s)
{
    return !s->reset && !s->fault && (s->output_full || s->packet_count);
}
