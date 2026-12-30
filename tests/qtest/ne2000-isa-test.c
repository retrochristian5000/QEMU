/*
 * NE2000 ISA resource routing and reset regression tests.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#ifndef _WIN32
#include "qemu/sockets.h"
#endif

#define NE2K_BASE       0x300
#define NE2K_IRQ        9
#define NE2K_CR         (NE2K_BASE + 0x00)
#define NE2K_ISR        (NE2K_BASE + 0x07)
#define NE2K_RBCR0      (NE2K_BASE + 0x0a)
#define NE2K_RBCR1      (NE2K_BASE + 0x0b)
#define NE2K_IMR        (NE2K_BASE + 0x0f)
#define NE2K_RESET      (NE2K_BASE + 0x1f)

#define CR_START        0x02
#define CR_REMOTE_READ  0x08
#define CR_STOP_NODMA   0x21
#define ISR_RDC         0x40
#define ISR_RST         0x80

static void test_reset_irq(void)
{
    QTestState *s = qtest_init("-machine pc -nodefaults "
                              "-device ne2k_isa,iobase=0x300,irq=9");

    qtest_irq_intercept_in(s, "ioapic");
    qtest_outb(s, NE2K_CR, CR_STOP_NODMA);
    qtest_outb(s, NE2K_ISR, 0x7f);
    qtest_outb(s, NE2K_RBCR0, 0);
    qtest_outb(s, NE2K_RBCR1, 0);
    qtest_outb(s, NE2K_IMR, ISR_RDC);
    qtest_outb(s, NE2K_CR, CR_START | CR_REMOTE_READ);

    g_assert_cmphex(qtest_inb(s, NE2K_ISR), ==, ISR_RDC);
    g_assert_true(qtest_get_irq(s, NE2K_IRQ));

    qtest_inb(s, NE2K_RESET);
    g_assert_cmphex(qtest_inb(s, NE2K_ISR), ==, ISR_RST);
    g_assert_false(qtest_get_irq(s, NE2K_IRQ));
    qtest_outb(s, NE2K_RESET, 0);

    qtest_quit(s);
}

static void test_bus_reset(void)
{
    const uint16_t base = 0x320;
    const unsigned irq = 10;
    QTestState *s = qtest_init("-machine pc -nodefaults "
                              "-device ne2k_isa,iobase=0x320,irq=10");

    qtest_irq_intercept_in(s, "ioapic");
    g_assert_cmphex(qtest_inb(s, base), ==, CR_STOP_NODMA);

    qtest_outb(s, base + 0x07, 0x7f);
    qtest_outb(s, base + 0x0a, 0);
    qtest_outb(s, base + 0x0b, 0);
    qtest_outb(s, base + 0x0f, ISR_RDC);
    qtest_outb(s, base, CR_START | CR_REMOTE_READ);
    g_assert_cmphex(qtest_inb(s, base + 0x07), ==, ISR_RDC);
    g_assert_true(qtest_get_irq(s, irq));

    qtest_system_reset(s);
    g_assert_cmphex(qtest_inb(s, base), ==, CR_STOP_NODMA);
    g_assert_cmphex(qtest_inb(s, base + 0x07), ==, ISR_RST);
    g_assert_false(qtest_get_irq(s, irq));

    /* DMA completion must remain masked until the driver enables it. */
    qtest_outb(s, base + 0x0a, 0);
    qtest_outb(s, base + 0x0b, 0);
    qtest_outb(s, base, CR_START | CR_REMOTE_READ);
    g_assert_cmphex(qtest_inb(s, base + 0x07), ==, ISR_RDC);
    g_assert_false(qtest_get_irq(s, irq));
    qtest_outb(s, base + 0x0f, ISR_RDC);
    g_assert_true(qtest_get_irq(s, irq));
    qtest_outb(s, base + 0x07, ISR_RDC);
    g_assert_false(qtest_get_irq(s, irq));

    qtest_quit(s);
}

typedef struct ResourceConflict {
    const char *args;
    const char *diagnostic;
} ResourceConflict;

static const ResourceConflict conflicts[] = {
    {
        "-device ne2k_isa,isa-slot-width=8",
        "*ne2k_isa requires a 16-bit ISA slot*",
    }, {
        "-device novell-ne2000,isa-slot-width=8",
        "*novell-ne2000 requires a 16-bit ISA slot*",
    }, {
        "-device ne2k_isa,isa-slot-width=32",
        "*ne2k_isa requires a 16-bit ISA slot*",
    }, {
        "-chardev null,id=uart "
        "-device isa-serial,chardev=uart,isa-slot-width=8,irq=10",
        "*isa-serial: IRQ 10 unavailable on 8-bit AT ISA slot*",
    }, {
        "-chardev null,id=uart "
        "-device isa-serial,chardev=uart,isa-slot-width=8,irq=2",
        "*isa-serial: IRQ 2 unavailable on 8-bit AT ISA slot*",
    }, {
        "-chardev null,id=uart "
        "-device isa-serial,chardev=uart,isa-slot-width=32",
        "*isa-serial: ISA slot width must be 8 or 16*",
    },
    {
        "-device novell-ne2000,connector=8p8c-f",
        "*novell-ne2000: connector must be bnc-f or aui-da15-f*",
    }, {
        "-device novell-ne2000,connector=bnc-m",
        "*novell-ne2000: connector must be bnc-f or aui-da15-f*",
    }, {
        "-device novell-ne2000,iobase=0x280,irq=3",
        "*novell-ne2000: I/O base must be*",
    }, {
        "-device novell-ne2000,iobase=0x300,irq=10",
        "*novell-ne2000: IRQ must be*",
    }, {
        "-device novell-ne2000 -device ne2k_isa,irq=10",
        "*ne2k_isa: ISA I/O range 0x300-0x31f overlaps*",
    },
    {
        "-device ne2k_isa,iobase=0x301,irq=9",
        "*NE2000 ISA I/O base 0x301 must be aligned to 0x20*",
    }, {
        "-device ne2k_isa,iobase=0x300,irq=2",
        "*NE2000 ISA IRQ 2 is unsupported*",
    }, {
        "-device ne2k_isa,iobase=0x300,irq=9 "
        "-device ne2k_isa,iobase=0x300,irq=10",
        "*ne2k_isa: ISA I/O range 0x300-0x31f overlaps*",
    }, {
        "-device ne2k_isa,iobase=0x60,irq=10",
        "*ne2k_isa: ISA I/O range 0x60-0x7f overlaps*",
    }, {
        /* The start is unassigned, but COM1 occupies the last 8 ports. */
        "-serial null -device ne2k_isa,iobase=0x3e0,irq=10",
        "*ne2k_isa: ISA I/O range 0x3e0-0x3ff overlaps*at port 0x3f8*",
    }, {
        /* Reverse the creation order: the UART must reject the collision. */
        "-device ne2k_isa,iobase=0x3e0,irq=10 "
        "-chardev null,id=uart -device isa-serial,index=0,chardev=uart",
        "*isa-serial: ISA I/O range 0x3f8-0x3ff overlaps*at port 0x3f8*",
    }, {
        "-chardev null,id=uart -device isa-serial,iobase=0x10000,chardev=uart",
        "*isa-serial: invalid ISA I/O range*",
    }, {
        "-chardev null,id=uart -device isa-serial,irq=16,chardev=uart",
        "*isa-serial: COM1 IRQ 16 is not connected on this bus*",
    }, {
        "-chardev null,id=a -device isa-serial,index=0,chardev=a "
        "-chardev null,id=b -device isa-serial,index=0,chardev=b",
        "*isa-serial: COM1 is already assigned*",
    },
};

static void test_resource_conflict(gconstpointer opaque)
{
    const ResourceConflict *test = opaque;

    if (g_test_subprocess()) {
        QTestState *s = qtest_initf("-M pc -nodefaults %s", test->args);

        qtest_quit(s);
        return;
    }
    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr(test->diagnostic);
}

static void test_unassigned_io_root(void)
{
    QTestState *s = qtest_init("-M pc -nodefaults "
                              "-device ne2k_isa,iobase=0x300,irq=10");

    /* Free ports resolve to the root I/O fallback, not another device. */
    g_assert_cmphex(qtest_inb(s, 0x2ff), ==, 0xff);
    g_assert_cmphex(qtest_inb(s, 0x320), ==, 0xff);
    g_assert_cmphex(qtest_inb(s, NE2K_CR), ==, CR_STOP_NODMA);
    g_assert_cmphex(qtest_inb(s, NE2K_ISR), ==, ISR_RST);
    qtest_quit(s);
}

static void test_serial_automatic_io(void)
{
    QTestState *s = qtest_init("-M pc -nodefaults -serial none "
                              "-device ne2k_isa,iobase=0x3e0,irq=10 "
                              "-chardev null,id=uart "
                              "-device isa-serial,id=uartdev,chardev=uart");

    /* The NIC occupies both COM1 and COM3. The UART must select COM2. */
    qtest_outb(s, 0x2ff, 0x5a);
    g_assert_cmphex(qtest_inb(s, 0x2ff), ==, 0x5a);
    qtest_outb(s, 0x2ff, 0xa5);
    g_assert_cmphex(qtest_inb(s, 0x2ff), ==, 0xa5);
    g_assert_cmphex(qtest_inb(s, 0x3e0), ==, CR_STOP_NODMA);
    qtest_quit(s);
}

static void test_mixed_slot_widths(void)
{
    QTestState *s = qtest_init("-M pc -nodefaults "
                              "-chardev null,id=uart8 "
                              "-chardev null,id=uart16 "
                              "-device isa-serial,chardev=uart8,index=0,"
                              "isa-slot-width=8,irq=4 "
                              "-device isa-serial,chardev=uart16,index=1,"
                              "isa-slot-width=16,irq=11 "
                              "-device ne2k_isa,isa-slot-width=16,irq=10");

    qtest_outb(s, 0x3ff, 0x5a);
    qtest_outb(s, 0x2ff, 0xa5);
    g_assert_cmphex(qtest_inb(s, 0x3ff), ==, 0x5a);
    g_assert_cmphex(qtest_inb(s, 0x2ff), ==, 0xa5);
    g_assert_cmphex(qtest_inb(s, NE2K_CR), ==, CR_STOP_NODMA);
    qtest_system_reset(s);
    g_assert_cmphex(qtest_inb(s, NE2K_CR), ==, CR_STOP_NODMA);
    qtest_quit(s);
}

static void test_separate_io_windows(void)
{
    QTestState *s = qtest_init("-M pc -nodefaults "
                              "-device ne2k_isa,iobase=0x300,irq=10 "
                              "-device ne2k_isa,iobase=0x320,irq=11");

    qtest_outb(s, 0x300, CR_STOP_NODMA);
    qtest_outb(s, 0x320, CR_STOP_NODMA);
    qtest_outb(s, 0x307, 0x7f);
    qtest_outb(s, 0x327, 0x7f);
    qtest_outb(s, 0x30a, 0);
    qtest_outb(s, 0x30b, 0);
    qtest_outb(s, 0x300, CR_START | CR_REMOTE_READ);
    g_assert_cmphex(qtest_inb(s, 0x307), ==, ISR_RDC);
    g_assert_cmphex(qtest_inb(s, 0x327), ==, ISR_RST);
    qtest_inb(s, 0x31f);
    g_assert_cmphex(qtest_inb(s, 0x307), ==, ISR_RST);
    g_assert_cmphex(qtest_inb(s, 0x320), ==, CR_STOP_NODMA);
    qtest_quit(s);
}

static void ne2000_dma_word_setup(QTestState *s, uint16_t addr, bool write)
{
    qtest_outb(s, NE2K_CR, CR_STOP_NODMA);
    qtest_outb(s, NE2K_BASE + 0x0e, 0x49);
    qtest_outb(s, NE2K_BASE + 0x08, addr & 0xff);
    qtest_outb(s, NE2K_BASE + 0x09, addr >> 8);
    qtest_outb(s, NE2K_RBCR0, 2);
    qtest_outb(s, NE2K_RBCR1, 0);
    qtest_outb(s, NE2K_CR, CR_START | (write ? 0x10 : CR_REMOTE_READ));
}

static void test_ne2000_dma_endian(void)
{
    QTestState *s = qtest_init("-M pc -nodefaults "
                              "-device ne2k_isa,iobase=0x300,irq=9");

    ne2000_dma_word_setup(s, 0x4000, true);
    qtest_outw(s, NE2K_BASE + 0x10, 0x1234);
    ne2000_dma_word_setup(s, 0x4002, true);
    qtest_outw(s, NE2K_BASE + 0x10, 0xabcd);

    /* Inspect the raw bytes, rather than only round-tripping words. */
    ne2000_dma_word_setup(s, 0x4000, false);
    qtest_outb(s, NE2K_BASE + 0x0e, 0x48);
    qtest_outb(s, NE2K_RBCR0, 4);
    g_assert_cmphex(qtest_inb(s, NE2K_BASE + 0x10), ==, 0x34);
    g_assert_cmphex(qtest_inb(s, NE2K_BASE + 0x10), ==, 0x12);
    g_assert_cmphex(qtest_inb(s, NE2K_BASE + 0x10), ==, 0xcd);
    g_assert_cmphex(qtest_inb(s, NE2K_BASE + 0x10), ==, 0xab);

    ne2000_dma_word_setup(s, 0x4000, false);
    qtest_outb(s, NE2K_RBCR0, 4);
    g_assert_cmphex(qtest_inl(s, NE2K_BASE + 0x10), ==, 0xabcd1234);

    /* A DWORD starting at the last PROM word exceeds the decoded range. */
    ne2000_dma_word_setup(s, 0x001e, false);
    qtest_outb(s, NE2K_RBCR0, 4);
    g_assert_cmphex(qtest_inl(s, NE2K_BASE + 0x10), ==, UINT32_MAX);
    qtest_quit(s);
}

static void test_ne2000_board_profile(gconstpointer opaque)
{
    bool original = GPOINTER_TO_INT(opaque);
    QTestState *s = qtest_initf("-M pc -nodefaults -device %s,irq=5",
                              original ? "novell-ne2000" : "ne2k_isa");

    /* Only the generic profile retains the shared Realtek extensions. */
    g_assert_cmphex(qtest_inb(s, NE2K_RBCR0), ==, original ? 0 : 0x50);
    g_assert_cmphex(qtest_inb(s, NE2K_RBCR1), ==, original ? 0 : 0x43);
    qtest_outb(s, NE2K_CR, 0xe1);
    g_assert_cmphex(qtest_inb(s, NE2K_BASE + 5), ==, original ? 0 : 0x40);

    ne2000_dma_word_setup(s, 0x7ffe, true);
    qtest_outw(s, NE2K_BASE + 0x10, 0x1234);
    ne2000_dma_word_setup(s, 0x7ffe, false);
    g_assert_cmphex(qtest_inw(s, NE2K_BASE + 0x10), ==, 0x1234);

    /* 0x8000 is beyond the original board's modeled packet RAM. */
    ne2000_dma_word_setup(s, 0x8000, true);
    qtest_outw(s, NE2K_BASE + 0x10, 0x5678);
    ne2000_dma_word_setup(s, 0x8000, false);
    g_assert_cmphex(qtest_inw(s, NE2K_BASE + 0x10), ==,
                    original ? 0xffff : 0x5678);

    qtest_system_reset(s);
    g_assert_cmphex(qtest_inb(s, NE2K_CR), ==, CR_STOP_NODMA);
    g_assert_cmphex(qtest_inb(s, NE2K_RBCR0), ==, original ? 0 : 0x50);
    qtest_quit(s);
}

#ifndef _WIN32
static void test_ne2000_station_address(gconstpointer opaque)
{
    const char *model = opaque;
    const uint8_t prom[] = { 0x52, 0x54, 0, 0x12, 0x34, 0x56 };
    const uint8_t station[] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    const uint8_t broadcast[] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    const uint8_t *dest[] = { prom, station, broadcast };
    uint8_t frames[3][64] = { 0 };
    int sv[2];
    QTestState *s;
    int64_t deadline;

    g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    s = qtest_initf("-M pc -nodefaults -netdev socket,id=n0,fd=%d "
                    "-device %s,irq=5,netdev=n0,mac=52:54:00:12:34:56",
                    sv[1], model);
    closesocket(sv[1]);
    qtest_irq_intercept_in(s, "ioapic");

    /* Program the receive ring and a different station address. */
    qtest_outb(s, NE2K_CR, CR_STOP_NODMA);
    qtest_outb(s, NE2K_BASE + 1, 0x40);
    qtest_outb(s, NE2K_BASE + 2, 0x60);
    qtest_outb(s, NE2K_BASE + 3, 0x40);
    qtest_outb(s, NE2K_BASE + 0x0c, 0x04); /* Broadcast, not promiscuous. */
    qtest_outb(s, NE2K_BASE + 0x0e, 0x48); /* Byte-wide remote DMA. */
    qtest_outb(s, NE2K_ISR, 0x7f);
    qtest_outb(s, NE2K_IMR, 1);
    qtest_outb(s, NE2K_CR, 0x61);
    for (unsigned i = 0; i < sizeof(station); i++) {
        g_assert_cmphex(qtest_inb(s, NE2K_BASE + 1 + i), ==, prom[i]);
        qtest_outb(s, NE2K_BASE + 1 + i, station[i]);
        g_assert_cmphex(qtest_inb(s, NE2K_BASE + 1 + i), ==, station[i]);
    }
    qtest_outb(s, NE2K_BASE + 7, 0x41);
    qtest_outb(s, NE2K_CR, 0x22);

    /* Stream netdev uses a four-byte big-endian frame length. */
    for (unsigned i = 0; i < ARRAY_SIZE(dest); i++) {
        frames[i][3] = 60;
        memcpy(frames[i] + 4, dest[i], 6);
        frames[i][10] = 0x02; /* Source MAC. */
        frames[i][16] = 0x08; /* EtherType. */
    }
    g_assert_cmpint(send(sv[0], frames, sizeof(frames), 0),
                    ==, sizeof(frames));

    /* The trailing broadcast is a positive control after both unicasts. */
    qtest_outb(s, NE2K_CR, 0x62);
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (qtest_inb(s, NE2K_BASE + 7) != 0x43) {
        g_assert_cmpint(g_get_monotonic_time(), <, deadline);
        g_usleep(1000);
    }
    qtest_outb(s, NE2K_CR, 0x22);
    g_assert_cmphex(qtest_inb(s, NE2K_ISR) & 1, ==, 1);
    g_assert_true(qtest_get_irq(s, 5));

    /* The first accepted frame must target PAR, not the PROM address. */
    qtest_outb(s, NE2K_BASE + 8, 4);
    qtest_outb(s, NE2K_BASE + 9, 0x41);
    qtest_outb(s, NE2K_RBCR0, sizeof(station));
    qtest_outb(s, NE2K_RBCR1, 0);
    qtest_outb(s, NE2K_CR, CR_START | CR_REMOTE_READ);
    for (unsigned i = 0; i < sizeof(station); i++) {
        g_assert_cmphex(qtest_inb(s, NE2K_BASE + 0x10), ==, station[i]);
    }

    qtest_outb(s, NE2K_ISR, 0x7f);
    g_assert_false(qtest_get_irq(s, 5));
    qtest_system_reset(s);
    qtest_outb(s, NE2K_CR, 0x61);
    for (unsigned i = 0; i < sizeof(prom); i++) {
        g_assert_cmphex(qtest_inb(s, NE2K_BASE + 1 + i), ==, prom[i]);
    }
    closesocket(sv[0]);
    qtest_quit(s);
}
#endif

static void test_novell_connector(gconstpointer opaque)
{
    const char *connector = opaque;
    QTestState *s = qtest_initf("-M pc -nodefaults "
                              "-device novell-ne2000,id=nic0%s%s",
                              connector ? ",connector=" : "",
                              connector ? connector : "");
    QDict *reply = qtest_qmp(s, "{'execute':'qom-get',"
                                "'arguments':{'path':'/machine/peripheral/nic0',"
                                "'property':'connector'}}");

    g_assert_true(qdict_haskey(reply, "return"));
    g_assert_cmpstr(qdict_get_str(reply, "return"), ==,
                    connector ? connector : "bnc-f");
    qobject_unref(reply);

    /* The external jumper does not create Realtek page 3 registers. */
    qtest_outb(s, NE2K_CR, 0xe1);
    g_assert_cmphex(qtest_inb(s, NE2K_BASE + 5), ==, 0);
    qtest_system_reset(s);
    g_assert_cmphex(qtest_inb(s, NE2K_CR), ==, CR_STOP_NODMA);
    qtest_quit(s);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ne2000/isa/reset-irq", test_reset_irq);
#ifndef _WIN32
    qtest_add_data_func("/ne2000/isa/station-address", "ne2k_isa",
                        test_ne2000_station_address);
    qtest_add_data_func("/ne2000/isa/novell-station-address", "novell-ne2000",
                        test_ne2000_station_address);
#endif
    qtest_add_data_func("/ne2000/isa/connector-default", NULL,
                        test_novell_connector);
    qtest_add_data_func("/ne2000/isa/connector-bnc", "bnc-f",
                        test_novell_connector);
    qtest_add_data_func("/ne2000/isa/connector-aui", "aui-da15-f",
                        test_novell_connector);
    qtest_add_func("/ne2000/isa/dma-endian", test_ne2000_dma_endian);
    qtest_add_data_func("/ne2000/isa/generic-profile", GINT_TO_POINTER(0),
                        test_ne2000_board_profile);
    qtest_add_data_func("/ne2000/isa/novell-profile", GINT_TO_POINTER(1),
                        test_ne2000_board_profile);
    qtest_add_func("/ne2000/isa/bus-reset", test_bus_reset);
    qtest_add_func("/ne2000/isa/unassigned-io-root",
                   test_unassigned_io_root);
    qtest_add_func("/ne2000/isa/mixed-slot-widths", test_mixed_slot_widths);
    qtest_add_func("/ne2000/isa/separate-io-windows",
                   test_separate_io_windows);
    qtest_add_func("/ne2000/isa/serial-automatic-io",
                   test_serial_automatic_io);
    for (unsigned i = 0; i < ARRAY_SIZE(conflicts); i++) {
        g_autofree char *name = g_strdup_printf(
            "/ne2000/isa/resource-conflict/%u", i);

        qtest_add_data_func(name, &conflicts[i], test_resource_conflict);
    }

    return g_test_run();
}
