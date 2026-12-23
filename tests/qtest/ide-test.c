/*
 * IDE test cases
 *
 * Copyright (c) 2013 Kevin Wolf <kwolf@redhat.com>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "qemu/osdep.h"


#include "libqtest.h"
#include "libqos/libqos.h"
#include "libqos/pci-pc.h"
#include "libqos/malloc-pc.h"
#include "qobject/qdict.h"
#include "qemu/bswap.h"
#include "hw/pci/pci_ids.h"
#include "hw/pci/pci_regs.h"

/* Specified by ATA (physical) CHS geometry for ~64 MiB device.  */
#define TEST_IMAGE_SIZE ((130 * 16 * 63) * 512)

#define IDE_PCI_DEV     1
#define IDE_PCI_FUNC    1

#define IDE_BASE 0x1f0
#define IDE_BASE2 0x3f6
#define IDE_PRIMARY_IRQ 14

#define IDE_CTRL_RESET 0x04

#define ATAPI_BLOCK_SIZE 2048

/* How many bytes to receive via ATAPI PIO at one time.
 * Must be less than 0xFFFF. */
#define BYTE_COUNT_LIMIT 5120

enum {
    reg_data        = 0x0,
    reg_feature     = 0x1,
    reg_error       = 0x1,
    reg_nsectors    = 0x2,
    reg_lba_low     = 0x3,
    reg_lba_middle  = 0x4,
    reg_lba_high    = 0x5,
    reg_device      = 0x6,
    reg_status      = 0x7,
    reg_command     = 0x7,
};

enum {
    BSY     = 0x80,
    DRDY    = 0x40,
    DF      = 0x20,
    DRQ     = 0x08,
    ERR     = 0x01,
};

/* Error field */
enum {
    ABRT    = 0x04,
};

enum {
    DEV     = 0x10,
    LBA     = 0x40,
};

enum {
    bmreg_cmd       = 0x0,
    bmreg_status    = 0x2,
    bmreg_prdt      = 0x4,
};

enum {
    CMD_DSM         = 0x06,
    CMD_DEVICE_RESET = 0x08,
    CMD_DIAGNOSE    = 0x90,
    CMD_INIT_DP     = 0x91,  /* INITIALIZE DEVICE PARAMETERS */
    CMD_READ_DMA    = 0xc8,
    CMD_WRITE_DMA   = 0xca,
    CMD_FLUSH_CACHE = 0xe7,
    CMD_IDENTIFY    = 0xec,
    CMD_PACKET      = 0xa0,
    CMD_PACKET_IDENTIFY = 0xa1,
    CMD_READ_NATIVE = 0xf8,  /* READ NATIVE MAX ADDRESS */
    CMD_READ_NATIVE_EXT = 0x27,

    CMDF_ABORT      = 0x100,
    CMDF_NO_BM      = 0x200,
    CMDF_NO_WAIT    = 0x400,
    CMDF_SLAVE      = 0x800,
};

enum {
    BM_CMD_START    =  0x1,
    BM_CMD_WRITE    =  0x8, /* write = from device to memory */
};

enum {
    BM_STS_ACTIVE   =  0x1,
    BM_STS_ERROR    =  0x2,
    BM_STS_INTR     =  0x4,
};

enum {
    PRDT_EOT        = 0x80000000,
};

#define assert_bit_set(data, mask) g_assert_cmphex((data) & (mask), ==, (mask))
#define assert_bit_clear(data, mask) g_assert_cmphex((data) & (mask), ==, 0)

static QPCIBus *pcibus = NULL;
static QGuestAllocator guest_malloc;

static char *tmp_path[2];
static char *debug_path;

G_GNUC_PRINTF(1, 2)
static QTestState *ide_test_start(const char *cmdline_fmt, ...)
{
    QTestState *qts;
    g_autofree char *full_fmt = g_strdup_printf("-machine pc %s", cmdline_fmt);
    va_list ap;

    va_start(ap, cmdline_fmt);
    qts = qtest_vinitf(full_fmt, ap);
    va_end(ap);

    pc_alloc_init(&guest_malloc, qts, 0);

    return qts;
}

static void ide_test_quit(QTestState *qts)
{
    if (pcibus) {
        qpci_free_pc(pcibus);
        pcibus = NULL;
    }
    alloc_destroy(&guest_malloc);
    qtest_quit(qts);
}

/*
 * The PIIX3 IDE function implements only IOSE and BME in PCICMD; MSE reads
 * 0 (Intel 290550-001, 2.3.3). qpci_device_enable() requires MSE to latch.
 */
static void piix3_ide_enable(QPCIDevice *dev)
{
    uint16_t cmd = qpci_config_readw(dev, PCI_COMMAND);

    qpci_config_writew(dev, PCI_COMMAND,
                       cmd | PCI_COMMAND_IO | PCI_COMMAND_MASTER);
    cmd = qpci_config_readw(dev, PCI_COMMAND);
    assert_bit_set(cmd, PCI_COMMAND_IO | PCI_COMMAND_MASTER);
    assert_bit_clear(cmd, PCI_COMMAND_MEMORY);
}

static QPCIDevice *get_pci_device(QTestState *qts, QPCIBar *bmdma_bar,
                                  QPCIBar *ide_bar)
{
    QPCIDevice *dev;
    uint16_t vendor_id, device_id;

    if (!pcibus) {
        pcibus = qpci_new_pc(qts, NULL);
    }

    /* Find PCI device and verify it's the right one */
    dev = qpci_device_find(pcibus, QPCI_DEVFN(IDE_PCI_DEV, IDE_PCI_FUNC));
    g_assert(dev != NULL);

    vendor_id = qpci_config_readw(dev, PCI_VENDOR_ID);
    device_id = qpci_config_readw(dev, PCI_DEVICE_ID);
    g_assert(vendor_id == PCI_VENDOR_ID_INTEL);
    g_assert(device_id == PCI_DEVICE_ID_INTEL_82371SB_1);

    /* Map bmdma BAR */
    *bmdma_bar = qpci_iomap(dev, 4, NULL);

    *ide_bar = qpci_legacy_iomap(dev, IDE_BASE);

    piix3_ide_enable(dev);

    return dev;
}

static void ide_wait_intr(QTestState *qts, int irq);

static void free_pci_device(QPCIDevice *dev)
{
    /* libqos doesn't have a function for this, so free it manually */
    g_free(dev);
}

typedef struct PrdtEntry {
    uint32_t addr;
    uint32_t size;
} QEMU_PACKED PrdtEntry;

#define assert_bit_set(data, mask) g_assert_cmphex((data) & (mask), ==, (mask))
#define assert_bit_clear(data, mask) g_assert_cmphex((data) & (mask), ==, 0)

static uint64_t trim_range_le(uint64_t sector, uint16_t count)
{
    /* 2-byte range, 6-byte LBA */
    return cpu_to_le64(((uint64_t)count << 48) + sector);
}

static uint8_t wait_dma_completion(QTestState *qts, QPCIDevice *dev,
                                   QPCIBar bmdma_bar, QPCIBar ide_bar)
{
    uint8_t status;

    /* Wait for the DMA transfer to complete */
    do {
        status = qpci_io_readb(dev, bmdma_bar, bmreg_status);
    } while ((status & (BM_STS_ACTIVE | BM_STS_INTR)) == BM_STS_ACTIVE);

    g_assert_cmpint(qtest_get_irq(qts, IDE_PRIMARY_IRQ), ==,
                    !!(status & BM_STS_INTR));

    /* Check IDE status code */
    assert_bit_set(qpci_io_readb(dev, ide_bar, reg_status), DRDY);
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), BSY | DRQ);

    /* Reading the status register clears the IRQ */
    g_assert(!qtest_get_irq(qts, IDE_PRIMARY_IRQ));

    /* Stop DMA transfer if still active */
    if (status & BM_STS_ACTIVE) {
        qpci_io_writeb(dev, bmdma_bar, bmreg_cmd, 0);
    }

    return status;
}

static int send_dma_request_dev(QTestState *qts, QPCIDevice *dev,
                                QPCIBar bmdma_bar, QPCIBar ide_bar, int cmd,
                                uint64_t sector, int nb_sectors,
                                PrdtEntry *prdt, int prdt_entries,
                                void(*post_exec)(QPCIDevice *dev,
                                                 QPCIBar ide_bar,
                                                 uint64_t sector,
                                                 int nb_sectors))
{
    uintptr_t guest_prdt;
    size_t len;
    bool from_dev;
    uint8_t status;
    int flags;

    flags = cmd & ~0xff;
    cmd &= 0xff;

    switch (cmd) {
    case CMD_READ_DMA:
    case CMD_PACKET:
        /* Assuming we only test data reads w/ ATAPI, otherwise we need to know
         * the SCSI command being sent in the packet, too. */
        from_dev = true;
        break;
    case CMD_DSM:
    case CMD_WRITE_DMA:
        from_dev = false;
        break;
    default:
        g_assert_not_reached();
    }

    if (flags & CMDF_NO_BM) {
        qpci_config_writew(dev, PCI_COMMAND,
                           PCI_COMMAND_IO | PCI_COMMAND_MEMORY);
    }

    /* Select the requested device on the primary channel. */
    qpci_io_writeb(dev, ide_bar, reg_device,
                   LBA | ((flags & CMDF_SLAVE) ? DEV : 0));

    /* Stop any running transfer, clear any pending interrupt */
    qpci_io_writeb(dev, bmdma_bar, bmreg_cmd, 0);
    qpci_io_writeb(dev, bmdma_bar, bmreg_status, BM_STS_INTR);

    /* Setup PRDT */
    len = sizeof(*prdt) * prdt_entries;
    guest_prdt = guest_alloc(&guest_malloc, len);
    qtest_memwrite(qts, guest_prdt, prdt, len);
    qpci_io_writel(dev, bmdma_bar, bmreg_prdt, guest_prdt);

    /* ATA DMA command */
    if (cmd == CMD_PACKET) {
        /* Enables ATAPI DMA; otherwise PIO is attempted */
        qpci_io_writeb(dev, ide_bar, reg_feature, 0x01);
    } else {
        if (cmd == CMD_DSM) {
            /* trim bit */
            qpci_io_writeb(dev, ide_bar, reg_feature, 0x01);
        }
        qpci_io_writeb(dev, ide_bar, reg_nsectors, nb_sectors);
        qpci_io_writeb(dev, ide_bar, reg_lba_low,    sector & 0xff);
        qpci_io_writeb(dev, ide_bar, reg_lba_middle, (sector >> 8) & 0xff);
        qpci_io_writeb(dev, ide_bar, reg_lba_high,   (sector >> 16) & 0xff);
    }

    qpci_io_writeb(dev, ide_bar, reg_command, cmd);

    if (post_exec) {
        post_exec(dev, ide_bar, sector, nb_sectors);
    }

    /* Start DMA transfer */
    qpci_io_writeb(dev, bmdma_bar, bmreg_cmd,
                   BM_CMD_START | (from_dev ? BM_CMD_WRITE : 0));

    if (flags & CMDF_ABORT) {
        qpci_io_writeb(dev, bmdma_bar, bmreg_cmd, 0);
    }

    if (flags & CMDF_NO_WAIT) {
        return 0;
    }

    status = wait_dma_completion(qts, dev, bmdma_bar, ide_bar);

    return status;
}

static int send_dma_request(QTestState *qts, int cmd, uint64_t sector,
                            int nb_sectors, PrdtEntry *prdt, int prdt_entries,
                            void(*post_exec)(QPCIDevice *dev, QPCIBar ide_bar,
                                             uint64_t sector, int nb_sectors))
{
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint8_t status;

    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    status = send_dma_request_dev(qts, dev, bmdma_bar, ide_bar,
                                  cmd, sector, nb_sectors, prdt, prdt_entries,
                                  post_exec);
    free_pci_device(dev);

    return status;
}

static QTestState *test_bmdma_setup(void)
{
    QTestState *qts;

    qts = ide_test_start(
        "-drive file=%s,if=ide,cache=writeback,format=raw "
        "-global ide-hd.serial=%s -global ide-hd.ver=%s",
        tmp_path[0], "testdisk", "version");
    qtest_irq_intercept_in(qts, "ioapic");

    return qts;
}

static void test_bmdma_teardown(QTestState *qts)
{
    ide_test_quit(qts);
}

static void test_bmdma_simple_rw(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint8_t status;
    uint8_t *buf;
    uint8_t *cmpbuf;
    size_t len = 512;
    uintptr_t guest_buf;
    PrdtEntry prdt[1];

    qts = test_bmdma_setup();

    guest_buf  = guest_alloc(&guest_malloc, len);
    prdt[0].addr = cpu_to_le32(guest_buf);
    prdt[0].size = cpu_to_le32(len | PRDT_EOT);

    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    buf = g_malloc(len);
    cmpbuf = g_malloc(len);

    /* Write 0x55 pattern to sector 0 */
    memset(buf, 0x55, len);
    qtest_memwrite(qts, guest_buf, buf, len);

    status = send_dma_request(qts, CMD_WRITE_DMA, 0, 1, prdt,
                              ARRAY_SIZE(prdt), NULL);
    g_assert_cmphex(status, ==, BM_STS_INTR);
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), DF | ERR);

    /* Write 0xaa pattern to sector 1 */
    memset(buf, 0xaa, len);
    qtest_memwrite(qts, guest_buf, buf, len);

    status = send_dma_request(qts, CMD_WRITE_DMA, 1, 1, prdt,
                              ARRAY_SIZE(prdt), NULL);
    g_assert_cmphex(status, ==, BM_STS_INTR);
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), DF | ERR);

    /* Read and verify 0x55 pattern in sector 0 */
    memset(cmpbuf, 0x55, len);

    status = send_dma_request(qts, CMD_READ_DMA, 0, 1, prdt, ARRAY_SIZE(prdt),
                              NULL);
    g_assert_cmphex(status, ==, BM_STS_INTR);
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), DF | ERR);

    qtest_memread(qts, guest_buf, buf, len);
    g_assert(memcmp(buf, cmpbuf, len) == 0);

    /* Read and verify 0xaa pattern in sector 1 */
    memset(cmpbuf, 0xaa, len);

    status = send_dma_request(qts, CMD_READ_DMA, 1, 1, prdt, ARRAY_SIZE(prdt),
                              NULL);
    g_assert_cmphex(status, ==, BM_STS_INTR);
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), DF | ERR);

    qtest_memread(qts, guest_buf, buf, len);
    g_assert(memcmp(buf, cmpbuf, len) == 0);

    free_pci_device(dev);
    g_free(buf);
    g_free(cmpbuf);

    test_bmdma_teardown(qts);
}

/*
 * A completed DMA must be ready to acknowledge as soon as IRQ14 rises.
 * Masked completion must not keep the DMA engine active or lose the data.
 */
static void test_bmdma_irq_completion(void)
{
    QTestState *qts = test_bmdma_setup();
    QPCIBar bmdma_bar, ide_bar;
    QPCIDevice *dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    uint8_t expected[512], actual[512];
    uintptr_t guest_buf = guest_alloc(&guest_malloc, sizeof(expected));
    PrdtEntry prdt = {
        .addr = cpu_to_le32(guest_buf),
        .size = cpu_to_le32(sizeof(expected) | PRDT_EOT),
    };

    memset(expected, 0x5a, sizeof(expected));
    qtest_memwrite(qts, guest_buf, expected, sizeof(expected));
    g_assert_cmphex(send_dma_request_dev(qts, dev, bmdma_bar, ide_bar,
                        CMD_WRITE_DMA, 0, 1, &prdt, 1, NULL), ==, BM_STS_INTR);

    for (unsigned masked = 0; masked < 2; masked++) {
        int64_t deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
        uint8_t status;

        qtest_outb(qts, IDE_BASE2, masked ? 0x02 : 0);
        memset(actual, 0, sizeof(actual));
        qtest_memwrite(qts, guest_buf, actual, sizeof(actual));
        send_dma_request_dev(qts, dev, bmdma_bar, ide_bar,
                             CMD_READ_DMA | CMDF_NO_WAIT, 0, 1, &prdt, 1, NULL);

        /* No normal Status read or fixed delay before observing completion. */
        do {
            status = qpci_io_readb(dev, bmdma_bar, bmreg_status);
            g_assert_cmpint(g_get_monotonic_time(), <, deadline);
        } while (masked ? (status & BM_STS_ACTIVE) :
                           !qtest_get_irq(qts, IDE_PRIMARY_IRQ));

        status = qpci_io_readb(dev, bmdma_bar, bmreg_status);
        assert_bit_clear(status, BM_STS_ACTIVE | BM_STS_ERROR);
        status = qtest_inb(qts, IDE_BASE2);
        assert_bit_set(status, DRDY);
        assert_bit_clear(status, BSY | DRQ | ERR);
        qtest_memread(qts, guest_buf, actual, sizeof(actual));
        g_assert_cmpmem(actual, sizeof(actual), expected, sizeof(expected));

        if (masked) {
            g_assert_false(qtest_get_irq(qts, IDE_PRIMARY_IRQ));
            qtest_outb(qts, IDE_BASE2, 0);
        }
        g_assert_true(qtest_get_irq(qts, IDE_PRIMARY_IRQ));
        assert_bit_set(qpci_io_readb(dev, bmdma_bar, bmreg_status), BM_STS_INTR);

        /* W1C clears the edge latch, not the still-pending ATA INTRQ. */
        qpci_io_writeb(dev, bmdma_bar, bmreg_status, BM_STS_INTR);
        g_assert_true(qtest_get_irq(qts, IDE_PRIMARY_IRQ));
        qtest_outb(qts, IDE_BASE2, 0);
        assert_bit_clear(qpci_io_readb(dev, bmdma_bar, bmreg_status),
                         BM_STS_INTR);
        qtest_inb(qts, IDE_BASE + reg_status);
        g_assert_false(qtest_get_irq(qts, IDE_PRIMARY_IRQ));
        qpci_io_writeb(dev, bmdma_bar, bmreg_cmd, 0);
    }

    guest_free(&guest_malloc, guest_buf);
    free_pci_device(dev);
    test_bmdma_teardown(qts);
}

/*
 * Stopping bus mastering must preserve a full-sector write on either
 * drive. Exercise both possible recorded DMA owners on one channel.
 */
static void test_bmdma_stop_owner(void)
{
    QTestState *qts = ide_test_start(
        "-drive if=ide,index=0,file=%s,format=raw,cache=writeback "
        "-drive if=ide,index=1,file=%s,format=raw,cache=writeback",
        tmp_path[0], tmp_path[1]);
    QPCIBar bmdma_bar, ide_bar;
    QPCIDevice *dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    uint8_t expected[512], actual[512];
    uintptr_t guest_buf = guest_alloc(&guest_malloc, sizeof(expected));
    PrdtEntry prdt = {
        .addr = cpu_to_le32(guest_buf),
        .size = cpu_to_le32(sizeof(expected) | PRDT_EOT),
    };

    qtest_irq_intercept_in(qts, "ioapic");
    /* Write distinct patterns before reading either drive back. */
    for (unsigned unit = 0; unit < 2; unit++) {
        int flags = unit ? CMDF_SLAVE : 0;

        memset(expected, unit ? 0xa5 : 0x5a, sizeof(expected));
        qtest_memwrite(qts, guest_buf, expected, sizeof(expected));
        g_assert_cmphex(send_dma_request_dev(qts, dev, bmdma_bar, ide_bar,
                            CMD_WRITE_DMA | CMDF_ABORT | flags, 0, 1,
                            &prdt, 1, NULL), ==, BM_STS_INTR);
        assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), DF | ERR);
        assert_bit_clear(qpci_io_readb(dev, bmdma_bar, bmreg_status),
                         BM_STS_ACTIVE | BM_STS_ERROR);
    }
    for (unsigned unit = 0; unit < 2; unit++) {
        int flags = unit ? CMDF_SLAVE : 0;

        memset(expected, unit ? 0xa5 : 0x5a, sizeof(expected));
        memset(actual, 0, sizeof(actual));
        qtest_memwrite(qts, guest_buf, actual, sizeof(actual));
        g_assert_cmphex(send_dma_request_dev(qts, dev, bmdma_bar, ide_bar,
                            CMD_READ_DMA | CMDF_ABORT | flags, 0, 1,
                            &prdt, 1, NULL), ==, BM_STS_INTR);
        assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), DF | ERR);
        qtest_memread(qts, guest_buf, actual, sizeof(actual));
        g_assert_cmpmem(actual, sizeof(actual), expected, sizeof(expected));
    }

    guest_free(&guest_malloc, guest_buf);
    free_pci_device(dev);
    ide_test_quit(qts);
}

static void test_bmdma_trim(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint8_t status;
    const uint64_t trim_range[] = { trim_range_le(0, 2),
                                    trim_range_le(6, 8),
                                    trim_range_le(10, 1),
                                  };
    const uint64_t bad_range = trim_range_le(TEST_IMAGE_SIZE / 512 - 1, 2);
    size_t len = 512;
    uint8_t *buf;
    uintptr_t guest_buf;
    PrdtEntry prdt[1];

    qts = test_bmdma_setup();

    guest_buf = guest_alloc(&guest_malloc, len);
    prdt[0].addr = cpu_to_le32(guest_buf),
    prdt[0].size = cpu_to_le32(len | PRDT_EOT),

    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    buf = g_malloc(len);

    /* Normal request */
    *((uint64_t *)buf) = trim_range[0];
    *((uint64_t *)buf + 1) = trim_range[1];

    qtest_memwrite(qts, guest_buf, buf, 2 * sizeof(uint64_t));

    status = send_dma_request(qts, CMD_DSM, 0, 1, prdt,
                              ARRAY_SIZE(prdt), NULL);
    g_assert_cmphex(status, ==, BM_STS_INTR);
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), DF | ERR);

    /* Request contains invalid range */
    *((uint64_t *)buf) = trim_range[2];
    *((uint64_t *)buf + 1) = bad_range;

    qtest_memwrite(qts, guest_buf, buf, 2 * sizeof(uint64_t));

    status = send_dma_request(qts, CMD_DSM, 0, 1, prdt,
                              ARRAY_SIZE(prdt), NULL);
    g_assert_cmphex(status, ==, BM_STS_INTR);
    assert_bit_set(qpci_io_readb(dev, ide_bar, reg_status), ERR);
    assert_bit_set(qpci_io_readb(dev, ide_bar, reg_error), ABRT);

    free_pci_device(dev);
    g_free(buf);
    test_bmdma_teardown(qts);
}

static void test_bmdma_trim_split_descriptor(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    PrdtEntry prdt[2];
    uint8_t payload[512] = { 0 };
    uint64_t entry;
    uintptr_t first, second;
    uint8_t status;

    qts = test_bmdma_setup();
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    /*
     * A 512-byte DSM payload can use multiple DMA PRDs. Split its first
     * 8-byte TRIM range in half: neither PRD contains a complete range.
     * The descriptor must be decoded across the PRD boundary.
     */
    first = guest_alloc(&guest_malloc, 4);
    second = guest_alloc(&guest_malloc, sizeof(payload) - 4);
    prdt[0].addr = cpu_to_le32(first);
    prdt[0].size = cpu_to_le32(4);
    prdt[1].addr = cpu_to_le32(second);
    prdt[1].size = cpu_to_le32((sizeof(payload) - 4) | PRDT_EOT);

    /* The whole split descriptor describes an out-of-range discard. */
    entry = trim_range_le(TEST_IMAGE_SIZE / 512 - 1, 2);
    memcpy(payload, &entry, sizeof(entry));
    qtest_memwrite(qts, first, payload, 4);
    qtest_memwrite(qts, second, payload + 4, sizeof(payload) - 4);

    status = send_dma_request(qts, CMD_DSM, 0, 1, prdt,
                              ARRAY_SIZE(prdt), NULL);
    g_assert_cmphex(status, ==, BM_STS_INTR);
    assert_bit_set(qpci_io_readb(dev, ide_bar, reg_status), ERR);
    assert_bit_set(qpci_io_readb(dev, ide_bar, reg_error), ABRT);

    /* The same split across PRDs must also accept an in-range descriptor. */
    entry = trim_range_le(0, 1);
    memcpy(payload, &entry, sizeof(entry));
    qtest_memwrite(qts, first, payload, 4);
    qtest_memwrite(qts, second, payload + 4, sizeof(payload) - 4);

    status = send_dma_request(qts, CMD_DSM, 0, 1, prdt,
                              ARRAY_SIZE(prdt), NULL);
    g_assert_cmphex(status, ==, BM_STS_INTR);
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), DF | ERR);

    free_pci_device(dev);
    test_bmdma_teardown(qts);
}

static void test_bmdma_trim_reset(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar, ide_bar2;
    uint8_t status;
    const uint64_t trim_range[] = {
        trim_range_le(0, 2),
        trim_range_le(6, 8),
    };
    size_t len = 512;
    uint8_t *buf;
    uintptr_t guest_buf;
    PrdtEntry prdt[1];

    qts = ide_test_start(
        "-blockdev file,filename=%s,node-name=img "
        "-blockdev blkdebug,image=img,node-name=dbg,discard=unmap,"
        "inject-error.0.event=none,inject-error.0.iotype=discard,"
        "inject-error.0.errno=0,inject-error.0.delay-ns=1000000 "
        "-device ide-hd,drive=dbg,bus=ide.0",
        tmp_path[0]);
    qtest_irq_intercept_in(qts, "ioapic");

    guest_buf = guest_alloc(&guest_malloc, len);
    prdt[0].addr = cpu_to_le32(guest_buf),
    prdt[0].size = cpu_to_le32(len | PRDT_EOT),

    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    ide_bar2 = qpci_legacy_iomap(dev, IDE_BASE2);

    buf = g_malloc(len);

    /* TRIM request with two segments */
    *((uint64_t *)buf) = trim_range[0];
    *((uint64_t *)buf + 1) = trim_range[1];

    qtest_memwrite(qts, guest_buf, buf, 2 * sizeof(uint64_t));

    send_dma_request_dev(qts, dev, bmdma_bar, ide_bar, CMD_DSM | CMDF_NO_WAIT, 0, 1, prdt,
                     ARRAY_SIZE(prdt), NULL);

    /* Reset the device while the first segment is in flight */
    qpci_io_writeb(dev, ide_bar2, 0, IDE_CTRL_RESET);

    status = wait_dma_completion(qts, dev, bmdma_bar, ide_bar);
    g_assert_cmphex(status, ==, BM_STS_INTR);
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), DF | ERR);

    free_pci_device(dev);
    g_free(buf);
    test_bmdma_teardown(qts);
}

/*
 * This test is developed according to the Programming Interface for
 * Bus Master IDE Controller (Revision 1.0 5/16/94)
 */
static void test_bmdma_various_prdts(void)
{
    int sectors = 0;
    uint32_t size = 0;

    for (sectors = 1; sectors <= 256; sectors *= 2) {
        QTestState *qts = NULL;
        QPCIDevice *dev = NULL;
        QPCIBar bmdma_bar, ide_bar;

        qts = test_bmdma_setup();
        dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

        for (size = 0; size < 65536; size += 256) {
            uint32_t req_size = sectors * 512;
            uint32_t prd_size = size & 0xfffe; /* bit 0 is always set to 0 */
            uint8_t ret = 0;
            uint8_t req_status = 0;
            uint8_t abort_req_status = 0;
            PrdtEntry prdt[] = {
                {
                    .addr = 0,
                    .size = cpu_to_le32(size | PRDT_EOT),
                },
            };

            /* A value of zero in PRD size indicates 64K */
            if (prd_size == 0) {
                prd_size = 65536;
            }

            /*
             * 1. If PRDs specified a smaller size than the IDE transfer
             * size, then the Interrupt and Active bits in the Controller
             * status register are not set (Error Condition).
             *
             * 2. If the size of the physical memory regions was equal to
             * the IDE device transfer size, the Interrupt bit in the
             * Controller status register is set to 1, Active bit is set to 0.
             *
             * 3. If PRDs specified a larger size than the IDE transfer size,
             * the Interrupt and Active bits in the Controller status register
             * are both set to 1.
             */
            if (prd_size < req_size) {
                req_status = 0;
                abort_req_status = 0;
            } else if (prd_size == req_size) {
                req_status = BM_STS_INTR;
                abort_req_status = BM_STS_INTR;
            } else {
                req_status = BM_STS_ACTIVE | BM_STS_INTR;
                abort_req_status = BM_STS_INTR;
            }

            /* Test the request */
            ret = send_dma_request(qts, CMD_READ_DMA, 0, sectors,
                                   prdt, ARRAY_SIZE(prdt), NULL);
            g_assert_cmphex(ret, ==, req_status);
            assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), DF | ERR);

            /* Now test aborting the same request */
            ret = send_dma_request(qts, CMD_READ_DMA | CMDF_ABORT, 0,
                                   sectors, prdt, ARRAY_SIZE(prdt), NULL);
            g_assert_cmphex(ret, ==, abort_req_status);
            assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), DF | ERR);
        }

        free_pci_device(dev);
        test_bmdma_teardown(qts);
    }
}

static void test_bmdma_no_busmaster(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint8_t status;

    qts = test_bmdma_setup();

    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    /* No PRDT_EOT, each entry addr 0/size 64k, and in theory qemu shouldn't be
     * able to access it anyway because the Bus Master bit in the PCI command
     * register isn't set. This is complete nonsense, but it used to be pretty
     * good at confusing and occasionally crashing qemu. */
    PrdtEntry prdt[4096] = { };

    status = send_dma_request(qts, CMD_READ_DMA | CMDF_NO_BM, 0, 512,
                              prdt, ARRAY_SIZE(prdt), NULL);

    /* A disabled PCI bus master must fail the PRD fetch instead of
     * interpreting a failed DMA read as a valid descriptor. */
    g_assert_cmphex(status, ==, BM_STS_ERROR | BM_STS_INTR);
    assert_bit_set(qpci_io_readb(dev, ide_bar, reg_status), ERR);
    free_pci_device(dev);
    test_bmdma_teardown(qts);
}

static void string_cpu_to_be16(uint16_t *s, size_t bytes)
{
    g_assert((bytes & 1) == 0);
    bytes /= 2;

    while (bytes--) {
        *s = cpu_to_be16(*s);
        s++;
    }
}

static void test_specify(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint16_t cyls;
    uint8_t heads, spt;

    qts = ide_test_start(
        "-blockdev driver=file,node-name=hda,filename=%s "
        "-device ide-hd,drive=hda,bus=ide.0,unit=0 ",
        tmp_path[0]);

    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    /* Initialize drive with zero sectors per track and one head.  */
    qpci_io_writeb(dev, ide_bar, reg_nsectors, 0);
    qpci_io_writeb(dev, ide_bar, reg_device, 0);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_INIT_DP);

    /* READ NATIVE MAX ADDRESS (CHS mode).  */
    qpci_io_writeb(dev, ide_bar, reg_device, 0xa0);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_READ_NATIVE);

    heads = qpci_io_readb(dev, ide_bar, reg_device) & 0xf;
    ++heads;
    g_assert_cmpint(heads, ==, 16);

    cyls = qpci_io_readb(dev, ide_bar, reg_lba_high) << 8;
    cyls |= qpci_io_readb(dev, ide_bar, reg_lba_middle);
    ++cyls;
    g_assert_cmpint(cyls, ==, 130);

    spt = qpci_io_readb(dev, ide_bar, reg_lba_low);
    g_assert_cmpint(spt, ==, 63);

    ide_test_quit(qts);
    free_pci_device(dev);
}

/* Read both native capacity commands without allocating a disk image. */
static void test_native_max_large(void)
{
    static const uint64_t capacities[] = {
        (1ULL << 28) - 1,
        1ULL << 28,
        (1ULL << 28) + 1,
        3906250000ULL,
        (1ULL << 32) + 1,
    };

    for (unsigned i = 0; i < ARRAY_SIZE(capacities); i++) {
        uint64_t sectors = capacities[i];
        uint64_t expected = sectors - 1;
        uint64_t legacy = expected > 0x0fffffffULL ?
                          0x0ffffffeULL : expected;
        QTestState *qts = ide_test_start(
            "-nodefaults -drive if=ide,index=0,format=raw,"
            "file.driver=null-co,file.size=%" PRIu64 ",file.read-zeroes=on",
            sectors * 512);
        uint64_t lba;

        qtest_outb(qts, IDE_BASE + reg_device, 0xe0);
        qtest_outb(qts, IDE_BASE + reg_command, CMD_READ_NATIVE);
        assert_bit_clear(qtest_inb(qts, IDE_BASE + reg_status),
                         BSY | DRQ | ERR);
        lba = qtest_inb(qts, IDE_BASE + reg_lba_low);
        lba |= (uint64_t)qtest_inb(qts, IDE_BASE + reg_lba_middle) << 8;
        lba |= (uint64_t)qtest_inb(qts, IDE_BASE + reg_lba_high) << 16;
        lba |= (uint64_t)(qtest_inb(qts, IDE_BASE + reg_device) & 15) << 24;
        g_assert_cmpuint(lba, ==, legacy);

        qtest_outb(qts, IDE_BASE + reg_device, 0xe0);
        qtest_outb(qts, IDE_BASE + reg_command, CMD_READ_NATIVE_EXT);
        assert_bit_clear(qtest_inb(qts, IDE_BASE + reg_status),
                         BSY | DRQ | ERR);
        lba = qtest_inb(qts, IDE_BASE + reg_lba_low);
        lba |= (uint64_t)qtest_inb(qts, IDE_BASE + reg_lba_middle) << 8;
        lba |= (uint64_t)qtest_inb(qts, IDE_BASE + reg_lba_high) << 16;
        qtest_outb(qts, IDE_BASE2, 0x80); /* HOB */
        lba |= (uint64_t)qtest_inb(qts, IDE_BASE + reg_lba_low) << 24;
        lba |= (uint64_t)qtest_inb(qts, IDE_BASE + reg_lba_middle) << 32;
        lba |= (uint64_t)qtest_inb(qts, IDE_BASE + reg_lba_high) << 40;
        qtest_outb(qts, IDE_BASE2, 0);
        g_assert_cmpuint(lba, ==, expected);
        ide_test_quit(qts);
    }
}

/* PIIX bus-master registers accept byte, word and dword I/O accesses. */
/*
 * BIOS acknowledges BMISTA with (old & 0x60) | 0x06.  Verify that
 * software capability bits survive and that ATA INTRQ remains independent.
 */
static void test_piix_bmdma_bios_ack(void)
{
    QTestState *qts = ide_test_start(
        "-nodefaults -drive if=none,id=hd,format=raw,"
        "file.driver=null-co,file.size=16777216 "
        "-device ide-hd,drive=hd,bus=ide.0 "
        "-device ide-cd,bus=ide.1");
    QPCIBar bm, ide;
    QPCIDevice *dev = get_pci_device(qts, &bm, &ide);
    static const unsigned ports[] = { 0x1f0, 0x170 };
    static const unsigned ctrl[] = { 0x3f6, 0x376 };
    static const unsigned caps[] = { 0x60, 0x20 };

    qtest_irq_intercept_in(qts, "ioapic");
    for (unsigned i = 0; i < 2; i++) {
        unsigned reg = i * 8 + bmreg_status;
        uint8_t status;

        qpci_io_writeb(dev, bm, reg, caps[i]);
        qtest_outb(qts, ctrl[i], 0);
        qtest_outb(qts, ports[i] + reg_device, 0);
        qtest_outb(qts, ports[i] + reg_command,
                   i == 0 ? CMD_IDENTIFY : CMD_PACKET_IDENTIFY);
        ide_wait_intr(qts, IDE_PRIMARY_IRQ + i);

        status = qpci_io_readb(dev, bm, reg);
        g_assert_cmphex(status, ==, caps[i] | BM_STS_INTR);
        qpci_io_writeb(dev, bm, reg, (status & 0x60) | 0x06);
        g_assert_cmphex(qpci_io_readb(dev, bm, reg), ==, caps[i]);
        g_assert_true(qtest_get_irq(qts, IDE_PRIMARY_IRQ + i));

        qtest_inb(qts, ports[i] + reg_status);
        g_assert_false(qtest_get_irq(qts, IDE_PRIMARY_IRQ + i));
        for (unsigned word = 0; word < 256; word++) {
            qtest_inw(qts, ports[i] + reg_data);
        }
        g_assert_cmphex(qpci_io_readb(dev, bm, reg), ==, caps[i]);
    }
    g_assert_cmphex(qpci_io_readb(dev, bm, bmreg_status), ==, caps[0]);

    free_pci_device(dev);
    ide_test_quit(qts);
}

static void test_piix_bmdma_access_width(void)
{
    QTestState *qts = ide_test_start("-nodefaults");
    QPCIBar bmdma_bar, ide_bar;
    QPCIDevice *dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    for (unsigned channel = 0; channel < 2; channel++) {
        unsigned base = channel * 8;

        /* Avoid starting DMA: change only direction and capability bits. */
        qpci_io_writew(dev, bmdma_bar, base + bmreg_cmd, BM_CMD_WRITE);
        g_assert_cmphex(qpci_io_readb(dev, bmdma_bar, base + bmreg_cmd),
                        ==, BM_CMD_WRITE);
        g_assert_cmphex(qpci_io_readw(dev, bmdma_bar, base + bmreg_cmd)
                        & 0xff, ==, BM_CMD_WRITE);

        qpci_io_writew(dev, bmdma_bar, base + bmreg_status, 0x20);
        g_assert_cmphex(qpci_io_readb(dev, bmdma_bar, base + bmreg_status),
                        ==, 0x20);
        g_assert_cmphex(qpci_io_readw(dev, bmdma_bar, base + bmreg_status)
                        & 0xff, ==, 0x20);

        /* Ignore reserved bytes but verify both meaningful registers. */
        qpci_io_writel(dev, bmdma_bar, base, 0x00400000);
        g_assert_cmphex(qpci_io_readb(dev, bmdma_bar, base + bmreg_cmd),
                        ==, 0);
        g_assert_cmphex(qpci_io_readb(dev, bmdma_bar, base + bmreg_status),
                        ==, 0x40);
        g_assert_cmphex(qpci_io_readl(dev, bmdma_bar, base) & 0x00ff00ff,
                        ==, 0x00400000);
    }

    free_pci_device(dev);
    ide_test_quit(qts);
}

/* READ VERIFY is non-data and must respect the virtual disk capacity. */
static void test_verify_range(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    const uint32_t last = TEST_IMAGE_SIZE / 512 - 1;

    qts = ide_test_start("-snapshot -drive file=%s,if=ide,format=raw",
                         tmp_path[0]);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    for (unsigned count = 1; count <= 2; count++) {
        uint8_t status;

        qpci_io_writeb(dev, ide_bar, reg_device, LBA | (last >> 24));
        qpci_io_writeb(dev, ide_bar, reg_nsectors, count);
        qpci_io_writeb(dev, ide_bar, reg_lba_low, last & 0xff);
        qpci_io_writeb(dev, ide_bar, reg_lba_middle, (last >> 8) & 0xff);
        qpci_io_writeb(dev, ide_bar, reg_lba_high, last >> 16);
        qpci_io_writeb(dev, ide_bar, reg_command, 0x40);
        status = qpci_io_readb(dev, ide_bar, reg_status);
        assert_bit_clear(status, BSY | DRQ | DF);
        if (count == 1) {
            assert_bit_clear(status, ERR);
        } else {
            assert_bit_set(status, ERR);
        }
    }

    free_pci_device(dev);
    ide_test_quit(qts);
}

static void check_ata_power_mode(QTestState *qts, uint8_t device,
                                 uint8_t cmd, uint8_t expected)
{
    qtest_outb(qts, IDE_BASE + reg_device, 0xe0 | device);
    qtest_outb(qts, IDE_BASE + reg_command, cmd);
    assert_bit_clear(qtest_inb(qts, IDE_BASE + reg_status), BSY | DRQ | ERR);
    g_assert_cmphex(qtest_inb(qts, IDE_BASE + reg_nsectors), ==, expected);
}

static void test_ata_power_mode(void)
{
    QTestState *qts = ide_test_start(
        "-nodefaults "
        "-drive if=ide,index=0,format=raw,file.driver=null-co,"
        "file.size=16777216,file.read-zeroes=on "
        "-drive if=ide,index=1,format=raw,file.driver=null-co,"
        "file.size=16777216,file.read-zeroes=on");

    check_ata_power_mode(qts, 0, 0xe5, 0xff);
    qtest_outb(qts, IDE_BASE + reg_command, 0xe0); /* STANDBY IMMEDIATE */
    assert_bit_clear(qtest_inb(qts, IDE_BASE + reg_status), BSY | DRQ | ERR);
    check_ata_power_mode(qts, 0, 0xe5, 0);
    check_ata_power_mode(qts, DEV, 0xe5, 0xff);
    check_ata_power_mode(qts, 0, 0x98, 0); /* Legacy CHECK POWER MODE */

    qtest_outb(qts, IDE_BASE + reg_command, 0xe1); /* IDLE IMMEDIATE */
    assert_bit_clear(qtest_inb(qts, IDE_BASE + reg_status), BSY | DRQ | ERR);
    check_ata_power_mode(qts, 0, 0xe5, 0xff);
    qtest_outb(qts, IDE_BASE + reg_command, 0x94); /* Legacy standby */
    assert_bit_clear(qtest_inb(qts, IDE_BASE + reg_status), BSY | DRQ | ERR);
    check_ata_power_mode(qts, 0, 0xe5, 0);

    /* A media access leaves standby; VERIFY is synchronous. */
    qtest_outb(qts, IDE_BASE + reg_nsectors, 1);
    qtest_outb(qts, IDE_BASE + reg_lba_low, 0);
    qtest_outb(qts, IDE_BASE + reg_lba_middle, 0);
    qtest_outb(qts, IDE_BASE + reg_lba_high, 0);
    qtest_outb(qts, IDE_BASE + reg_command, 0x40);
    assert_bit_clear(qtest_inb(qts, IDE_BASE + reg_status), BSY | DRQ | ERR);
    check_ata_power_mode(qts, 0, 0xe5, 0xff);

    qtest_outb(qts, IDE_BASE + reg_nsectors, 0);
    qtest_outb(qts, IDE_BASE + reg_command, 0xe2); /* STANDBY */
    assert_bit_clear(qtest_inb(qts, IDE_BASE + reg_status), BSY | DRQ | ERR);
    check_ata_power_mode(qts, 0, 0xe5, 0);
    qtest_qmp_assert_success(qts, "{'execute':'system_reset'}");
    qtest_qmp_eventwait(qts, "RESET");
    check_ata_power_mode(qts, 0, 0xe5, 0xff);
    ide_test_quit(qts);
}

static void test_identify(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint8_t data;
    uint16_t buf[256];
    int i;
    int ret;

    qts = ide_test_start(
        "-drive file=%s,if=ide,cache=writeback,format=raw "
        "-global ide-hd.serial=%s -global ide-hd.ver=%s",
        tmp_path[0], "testdisk", "version");

    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    /* IDENTIFY command on device 0*/
    qpci_io_writeb(dev, ide_bar, reg_device, 0);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_IDENTIFY);

    /* Read in the IDENTIFY buffer and check registers */
    data = qpci_io_readb(dev, ide_bar, reg_device);
    g_assert_cmpint(data & DEV, ==, 0);

    for (i = 0; i < 256; i++) {
        data = qpci_io_readb(dev, ide_bar, reg_status);
        assert_bit_set(data, DRDY | DRQ);
        assert_bit_clear(data, BSY | DF | ERR);

        buf[i] = qpci_io_readw(dev, ide_bar, reg_data);
    }

    data = qpci_io_readb(dev, ide_bar, reg_status);
    assert_bit_set(data, DRDY);
    assert_bit_clear(data, BSY | DF | ERR | DRQ);

    /* Check serial number/version in the buffer */
    string_cpu_to_be16(&buf[10], 20);
    ret = memcmp(&buf[10], "testdisk            ", 20);
    g_assert(ret == 0);

    string_cpu_to_be16(&buf[23], 8);
    ret = memcmp(&buf[23], "version ", 8);
    g_assert(ret == 0);

    /* Write cache enabled bit */
    assert_bit_set(buf[85], 0x20);

    ide_test_quit(qts);
    free_pci_device(dev);
}

typedef struct AtaHdIdentity {
    const char *type;
    const char *model;
    uint16_t major;
    uint16_t udma;
    const char *options;
    uint64_t sectors;
} AtaHdIdentity;

static const AtaHdIdentity ata_hd_identities[] = {
    { "ide-hd", "QEMU HARDDISK", 0xf0, 0x3f, "", TEST_IMAGE_SIZE / 512 },
    { "seagate-st31640a", "ST31640A", 0, 0, "", 3175200 },
    { "seagate-st32140a", "ST32140A", 0, 0, "", 4127760 },
    { "ibm-dtta-351010", "IBM-DTTA-351010", 0x1e, 7, "", 19807200 },
    { "ibm-dtta-351010", "Override HDD", 0x1e, 7,
      ",model=Override HDD,rotation_rate=0", 19807200 },
    { "quantum-fireball-tm1700at", "QUANTUM FIREBALL_TM1700A",
      0, 0, "", 3335472 },
    { "quantum-fireball-tm3200at", "QUANTUM FIREBALL_TM3200A",
      0, 0, "", 6281856 },
    { "seagate-st33221a", "ST33221A",
      0x1e, 7, "", 6303024 },
    { "seagate-st34321a", "ST34321A",
      0x1e, 7, "", 8404830 },
    { "seagate-st36531a", "ST36531A",
      0x1e, 7, "", 12706470 },
    { "seagate-st38641a", "ST38641A",
      0x1e, 7, "", 16809660 },
    /* Ambiguous Quantum TM2110AT / Seagate ST32110A capacity. */
    { "ide-hd", "QEMU HARDDISK", 0xf0, 0x3f, "", 4124736 },
};

static void read_ata_identify(QPCIDevice *dev, QPCIBar bar, uint16_t *id)
{
    qpci_io_writeb(dev, bar, reg_command, CMD_IDENTIFY);
    for (unsigned i = 0; i < 256; i++) {
        assert_bit_set(qpci_io_readb(dev, bar, reg_status), DRDY | DRQ);
        id[i] = qpci_io_readw(dev, bar, reg_data);
    }
    assert_bit_clear(qpci_io_readb(dev, bar, reg_status), BSY | DRQ | ERR);
}

static void smart_command(QPCIDevice *dev, QPCIBar bar, uint8_t feature,
                          uint8_t count, uint8_t number)
{
    qpci_io_writeb(dev, bar, reg_feature, feature);
    qpci_io_writeb(dev, bar, reg_nsectors, count);
    qpci_io_writeb(dev, bar, reg_lba_low, number);
    qpci_io_writeb(dev, bar, reg_lba_middle, 0x4f);
    qpci_io_writeb(dev, bar, reg_lba_high, 0xc2);
    qpci_io_writeb(dev, bar, reg_command, 0xb0);
}

static void test_smart_taskfile(void)
{
    QTestState *qts = ide_test_start(
        "-nodefaults -drive if=ide,format=raw,file.driver=null-co,"
        "file.size=1048576,file.read-zeroes=on");
    QPCIBar bm, ide;
    QPCIDevice *dev = get_pci_device(qts, &bm, &ide);
    uint16_t id[256];

    qpci_io_writeb(dev, ide, reg_device, 0);
    read_ata_identify(dev, ide, id);
    assert_bit_set(id[82], 1);
    assert_bit_set(id[85], 1);

    smart_command(dev, ide, 0xd9, 0, 0);
    assert_bit_clear(qpci_io_readb(dev, ide, reg_status), BSY | DRQ | ERR);
    read_ata_identify(dev, ide, id);
    assert_bit_set(id[82], 1);
    assert_bit_clear(id[85], 1);
    smart_command(dev, ide, 0xda, 0, 0);
    assert_bit_set(qpci_io_readb(dev, ide, reg_status), ERR);

    smart_command(dev, ide, 0xd8, 0, 0);
    assert_bit_clear(qpci_io_readb(dev, ide, reg_status), BSY | DRQ | ERR);
    read_ata_identify(dev, ide, id);
    assert_bit_set(id[85], 1);
    smart_command(dev, ide, 0xda, 0, 0);
    assert_bit_clear(qpci_io_readb(dev, ide, reg_status), BSY | DRQ | ERR);
    g_assert_cmphex(qpci_io_readb(dev, ide, reg_lba_middle), ==, 0x4f);
    g_assert_cmphex(qpci_io_readb(dev, ide, reg_lba_high), ==, 0xc2);

    for (unsigned enable = 0; enable < 2; enable++) {
        uint8_t data[512];
        unsigned sum = 0;

        /* Opposite values expose an incorrect Sector Number decode. */
        smart_command(dev, ide, 0xd2, enable ? 0xf1 : 0,
                      enable ? 0 : 0xf1);
        assert_bit_clear(qpci_io_readb(dev, ide, reg_status), BSY | DRQ | ERR);
        smart_command(dev, ide, 0xd0, 1, 0);
        for (unsigned i = 0; i < 256; i++) {
            uint16_t word;

            assert_bit_set(qpci_io_readb(dev, ide, reg_status), DRQ);
            word = qpci_io_readw(dev, ide, reg_data);
            data[i * 2] = word;
            data[i * 2 + 1] = word >> 8;
            sum += data[i * 2] + data[i * 2 + 1];
        }
        g_assert_cmphex(data[362] & 0x80, ==, enable ? 0x80 : 0);
        g_assert_cmphex(sum & 0xff, ==, 0);
        assert_bit_clear(qpci_io_readb(dev, ide, reg_status), BSY | DRQ | ERR);
    }
    smart_command(dev, ide, 0xd2, 0x7e, 0);
    assert_bit_set(qpci_io_readb(dev, ide, reg_status), ERR);
    g_assert_cmphex(qpci_io_readb(dev, ide, reg_error) & 4, ==, 4);

    free_pci_device(dev);
    ide_test_quit(qts);
}

static void test_identify_chs_translation(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint16_t id[256];
    const uint32_t sectors = TEST_IMAGE_SIZE / 512;

    qts = ide_test_start("-snapshot -drive file=%s,if=ide,format=raw",
                         tmp_path[0]);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qpci_io_writeb(dev, ide_bar, reg_device, 0xa0);
    read_ata_identify(dev, ide_bar, id);

    g_assert_cmpuint(id[1], ==, 130);
    g_assert_cmpuint(id[3], ==, 16);
    g_assert_cmpuint(id[6], ==, 63);
    g_assert_cmpuint(id[54], ==, 130);
    g_assert_cmpuint(id[55], ==, 16);
    g_assert_cmpuint(id[56], ==, 63);

    /* Select eight heads and 32 sectors per track after IDENTIFY. */
    qpci_io_writeb(dev, ide_bar, reg_device, 0xa7);
    qpci_io_writeb(dev, ide_bar, reg_nsectors, 32);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_INIT_DP);
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), BSY | ERR);
    read_ata_identify(dev, ide_bar, id);

    assert_bit_set(id[53], 1);
    g_assert_cmpuint(id[1], ==, 130);
    g_assert_cmpuint(id[3], ==, 16);
    g_assert_cmpuint(id[6], ==, 63);
    g_assert_cmpuint(id[54], ==, sectors / 256);
    g_assert_cmpuint(id[55], ==, 8);
    g_assert_cmpuint(id[56], ==, 32);
    g_assert_cmpuint((uint32_t)id[57] | ((uint32_t)id[58] << 16),
                     ==, (sectors / 256) * 256);
    g_assert_cmpuint((uint32_t)id[60] | ((uint32_t)id[61] << 16),
                     ==, sectors);

    /* Restore the default geometry without changing disk capacity. */
    qpci_io_writeb(dev, ide_bar, reg_device, 0xaf);
    qpci_io_writeb(dev, ide_bar, reg_nsectors, 63);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_INIT_DP);
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), BSY | ERR);
    read_ata_identify(dev, ide_bar, id);
    assert_bit_set(id[53], 1);
    g_assert_cmpuint(id[54], ==, 130);
    g_assert_cmpuint(id[55], ==, 16);
    g_assert_cmpuint(id[56], ==, 63);
    g_assert_cmpuint((uint32_t)id[57] | ((uint32_t)id[58] << 16),
                     ==, sectors);

    free_pci_device(dev);
    ide_test_quit(qts);
}

/* Exercise the legacy drive attachment path, not explicit -device. */
static void test_pc_legacy_hd_model(gconstpointer opaque)
{
    const AtaHdIdentity *profile = opaque;
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("qemu-ide-model-XXXXXX", &path, NULL);
    int64_t bytes = profile->sectors * 512;
    unsigned slot = (profile - ata_hd_identities) % 4;
    uint16_t port = slot < 2 ? 0x1f0 : 0x170;
    uint16_t id[256];
    char expected[40];

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, bytes), ==, 0);
    close(fd);
    g_autofree char *quoted = g_shell_quote(path);
    QTestState *qts = qtest_initf(
        "-machine pc -nodefaults -snapshot -hd%c %s", 'a' + slot, quoted);
    unlink(path);
    qtest_outb(qts, port + reg_device, 0xe0 | ((slot & 1) << 4));
    qtest_outb(qts, port + reg_command, CMD_IDENTIFY);
    assert_bit_set(qtest_inb(qts, port + reg_status), DRDY | DRQ);
    for (unsigned i = 0; i < ARRAY_SIZE(id); i++) {
        id[i] = qtest_inw(qts, port + reg_data);
    }
    assert_bit_clear(qtest_inb(qts, port + reg_status), BSY | DRQ | ERR);
    memset(expected, ' ', sizeof(expected));
    memcpy(expected, profile->model, strlen(profile->model));
    string_cpu_to_be16(&id[27], sizeof(expected));
    g_assert_cmpmem(&id[27], sizeof(expected), expected, sizeof(expected));
    g_assert_cmphex(id[80], ==, profile->major);
    g_assert_cmpuint((uint32_t)id[60] | ((uint32_t)id[61] << 16),
                     ==, bytes / 512);
    qtest_quit(qts);
}

static void test_ata_hd_identity(gconstpointer opaque)
{
    const AtaHdIdentity *profile = opaque;
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint16_t buf[256];
    char expected[40];

    qts = ide_test_start("-drive if=none,file=%s,format=raw,id=disk0 "
                         "-device %s,bus=ide.0,unit=0,drive=disk0%s",
                         tmp_path[0], profile->type, profile->options);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qpci_io_writeb(dev, ide_bar, reg_device, 0);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_IDENTIFY);
    for (unsigned i = 0; i < ARRAY_SIZE(buf); i++) {
        assert_bit_set(qpci_io_readb(dev, ide_bar, reg_status), DRDY | DRQ);
        buf[i] = qpci_io_readw(dev, ide_bar, reg_data);
    }
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), DRQ | ERR);

    memset(expected, ' ', sizeof(expected));
    memcpy(expected, profile->model, strlen(profile->model));
    string_cpu_to_be16(&buf[27], sizeof(expected));
    g_assert_cmpmem(&buf[27], sizeof(expected), expected, sizeof(expected));
    g_assert_cmphex(buf[80], ==, profile->major);
    g_assert_cmphex(buf[88] & 0xff, ==, profile->udma);
    g_assert_cmpuint(buf[217], ==, 0);
    g_assert_cmpuint((uint32_t)buf[60] | ((uint32_t)buf[61] << 16),
                     ==, TEST_IMAGE_SIZE / 512);

    /* IDENTIFY must reflect each new multiple-sector count. */
    const uint8_t counts[] = { 1, 8, 0, 16 };

    for (size_t i = 0; i < ARRAY_SIZE(counts); i++) {
        qpci_io_writeb(dev, ide_bar, reg_nsectors, counts[i]);
        qpci_io_writeb(dev, ide_bar, reg_command, 0xc6);
        assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), ERR);
        read_ata_identify(dev, ide_bar, buf);
        g_assert_cmphex(buf[59], ==, 0x100 | counts[i]);
    }

    /* Mode selection must not fabricate supported DMA modes. */
    qpci_io_writeb(dev, ide_bar, reg_feature, 3);
    qpci_io_writeb(dev, ide_bar, reg_nsectors, 0x22);
    qpci_io_writeb(dev, ide_bar, reg_command, 0xef);
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), ERR);
    read_ata_identify(dev, ide_bar, buf);
    g_assert_cmphex(buf[63], ==, 0x407);
    g_assert_cmphex(buf[88], ==, profile->udma);

    qpci_io_writeb(dev, ide_bar, reg_feature, 3);
    qpci_io_writeb(dev, ide_bar, reg_nsectors, 0x47);
    qpci_io_writeb(dev, ide_bar, reg_command, 0xef);
    assert_bit_set(qpci_io_readb(dev, ide_bar, reg_status), ERR);
    read_ata_identify(dev, ide_bar, buf);
    g_assert_cmphex(buf[63], ==, 0x407);
    g_assert_cmphex(buf[88], ==, profile->udma);

    if (profile->major != 0xf0) {
        g_assert_cmphex(buf[83] & 0x0400, ==, 0);
        g_assert_cmphex(buf[100] | buf[101] | buf[102] | buf[103], ==, 0);
        g_assert_cmphex(buf[169], ==, 0);
        /* Reject newer commands before any data phase begins. */
        const uint8_t unsupported[] = { 0x24, 0x34, 0x25, 0x35, 0xea, 0x06 };
        for (unsigned i = 0; i < ARRAY_SIZE(unsupported); i++) {
            qpci_io_writeb(dev, ide_bar, reg_command, unsupported[i]);
            assert_bit_set(qpci_io_readb(dev, ide_bar, reg_status), ERR);
            assert_bit_set(qpci_io_readb(dev, ide_bar, reg_error), ABRT);
        }
        /* SET FEATURES: UDMA mode 5 must be rejected by both profiles. */
        qpci_io_writeb(dev, ide_bar, reg_feature, 3);
        qtest_outb(qts, 0x1f2, 0x45);
        qpci_io_writeb(dev, ide_bar, reg_command, 0xef);
        assert_bit_set(qpci_io_readb(dev, ide_bar, reg_status), ERR);
        assert_bit_set(qpci_io_readb(dev, ide_bar, reg_error), ABRT);
        /* UDMA mode 2 works on ATA-4 profiles, not ATA-2. */
        qpci_io_writeb(dev, ide_bar, reg_feature, 3);
        qtest_outb(qts, 0x1f2, 0x42);
        qpci_io_writeb(dev, ide_bar, reg_command, 0xef);
        g_assert_cmpint(!!(qpci_io_readb(dev, ide_bar, reg_status) & ERR),
                        ==, profile->major == 0);
    }

    free_pci_device(dev);
    ide_test_quit(qts);
}

/* Verify the guest-visible SSD identity and optional TRIM capability. */
static void test_ata_ssd(gconstpointer opaque)
{
    bool trim = GPOINTER_TO_INT(opaque);
    g_autofree char *path = g_shell_quote(tmp_path[0]);
    QTestState *qts = ide_test_start(
        "-nodefaults -snapshot -drive if=none,id=ssd,format=raw,file=%s "
        "-device ide-ssd,drive=ssd,bus=ide.0,unit=0,discard_granularity=%u",
        path, trim ? 512u : 0u);
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint16_t id[256];
    char expected[40];

    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qpci_io_writeb(dev, ide_bar, reg_device, 0xe0);
    read_ata_identify(dev, ide_bar, id);
    memset(expected, ' ', sizeof(expected));
    memcpy(expected, "QEMU SOLID STATE DRIVE",
           strlen("QEMU SOLID STATE DRIVE"));
    string_cpu_to_be16(&id[27], sizeof(expected));
    g_assert_cmpmem(&id[27], sizeof(expected), expected, sizeof(expected));
    g_assert_cmpuint(id[217], ==, 1);
    assert_bit_set(id[83], 1 << 10);
    g_assert_cmpuint(id[169] & 1, ==, trim);

    if (!trim) {
        qpci_io_writeb(dev, ide_bar, reg_feature, 1);
        qpci_io_writeb(dev, ide_bar, reg_nsectors, 1);
        qpci_io_writeb(dev, ide_bar, reg_command, 0x06);
        assert_bit_set(qpci_io_readb(dev, ide_bar, reg_status), ERR);
        assert_bit_set(qpci_io_readb(dev, ide_bar, reg_error), ABRT);
    }

    free_pci_device(dev);
    ide_test_quit(qts);
}

/* The PC model selector must not impose the historical LBA28 limit. */
static void test_pc_legacy_ssd(gconstpointer opaque)
{
    bool large = GPOINTER_TO_INT(opaque);
    g_autofree char *path = g_shell_quote(tmp_path[0]);
    QTestState *qts;
    uint16_t id[256];

    if (large) {
        qts = qtest_init("-M pc,ide-hd-model=ide-ssd -nodefaults "
                         "-drive if=ide,index=0,format=raw,file.driver=null-co,"
                         "file.size=137438954496,file.read-zeroes=on");
    } else {
        qts = qtest_initf("-M pc,ide-hd-model=ide-ssd -nodefaults "
                          "-snapshot -hda %s", path);
    }
    qtest_outb(qts, 0x1f6, 0xe0);
    qtest_outb(qts, 0x1f7, CMD_IDENTIFY);
    assert_bit_set(qtest_inb(qts, 0x1f7), DRDY | DRQ);
    for (unsigned i = 0; i < ARRAY_SIZE(id); i++) {
        id[i] = qtest_inw(qts, 0x1f0);
    }
    assert_bit_clear(qtest_inb(qts, 0x1f7), BSY | DRQ | ERR);
    g_assert_cmpuint(id[217], ==, 1);
    assert_bit_set(id[83], 1 << 10);
    if (large) {
        uint64_t sectors = (uint64_t)id[100] |
                           ((uint64_t)id[101] << 16) |
                           ((uint64_t)id[102] << 32) |
                           ((uint64_t)id[103] << 48);

        g_assert_cmpuint(sectors, ==, (1ULL << 28) + 1);
        g_assert_cmpuint((uint32_t)id[60] | ((uint32_t)id[61] << 16),
                         ==, (1U << 28) - 1);
    }
    qtest_quit(qts);
}

static void test_ata_atapi_command_boundary(gconstpointer opaque)
{
    const char *profile = opaque;
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint8_t status;

    qts = ide_test_start(
        "-blockdev driver=file,node-name=hda,filename=%s "
        "-device ide-hd,drive=hda,bus=ide.0,unit=0 "
        "-device %s,bus=ide.0,unit=1", tmp_path[0], profile);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    /* ATA disks reject packet-only opcodes. */
    qpci_io_writeb(dev, ide_bar, reg_device, 0);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_PACKET_IDENTIFY);
    status = qpci_io_readb(dev, ide_bar, reg_status);
    assert_bit_set(status, ERR);
    assert_bit_clear(status, BSY | DRQ);
    assert_bit_set(qpci_io_readb(dev, ide_bar, reg_error), ABRT);

    qpci_io_writeb(dev, ide_bar, reg_command, CMD_DEVICE_RESET);
    assert_bit_set(qpci_io_readb(dev, ide_bar, reg_status), ERR);
    assert_bit_set(qpci_io_readb(dev, ide_bar, reg_error), ABRT);

    /* A packet device rejects ATA IDENTIFY and reports its signature. */
    qpci_io_writeb(dev, ide_bar, reg_device, DEV);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_IDENTIFY);
    status = qpci_io_readb(dev, ide_bar, reg_status);
    assert_bit_set(status, ERR);
    assert_bit_clear(status, BSY | DRQ);
    assert_bit_set(qpci_io_readb(dev, ide_bar, reg_error), ABRT);
    g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_lba_middle), ==, 0x14);
    g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_lba_high), ==, 0xeb);

    /* DEVICE RESET must interrupt an ATAPI command in its DRQ phase. */
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_PACKET_IDENTIFY);
    status = qpci_io_readb(dev, ide_bar, reg_status);
    assert_bit_set(status, DRQ);
    assert_bit_clear(status, BSY | ERR);

    qpci_io_writeb(dev, ide_bar, reg_command, CMD_DEVICE_RESET);
    g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_status), ==, 0);
    g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_nsectors), ==, 1);
    g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_lba_low), ==, 1);
    g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_lba_middle), ==, 0x14);
    g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_lba_high), ==, 0xeb);
    g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_error), ==, 1);
    g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_device) & (DEV | LBA | 15),
                    ==, DEV);

    /* Without reselecting, the next packet IDENTIFY still addresses the CD. */
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_PACKET_IDENTIFY);
    assert_bit_set(qpci_io_readb(dev, ide_bar, reg_status), DRQ);
    for (int i = 0; i < 256; i++) {
        qpci_io_readw(dev, ide_bar, reg_data);
    }
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), BSY | DRQ | ERR);

    /* The ATA disk on the same channel remains usable. */
    qpci_io_writeb(dev, ide_bar, reg_device, 0);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_IDENTIFY);
    status = qpci_io_readb(dev, ide_bar, reg_status);
    assert_bit_set(status, DRQ);
    assert_bit_clear(status, BSY | ERR);
    for (int i = 0; i < 256; i++) {
        qpci_io_readw(dev, ide_bar, reg_data);
    }
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), BSY | DRQ | ERR);

    qpci_io_writeb(dev, ide_bar, reg_device, DEV);

    /* Channel SRST, in contrast, selects device 0. */
    qtest_outb(qts, 0x3f6, IDE_CTRL_RESET);
    qtest_clock_step(qts, 5000);
    qtest_outb(qts, 0x3f6, 0);
    qtest_clock_step(qts, 2000000);
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), BSY | DRQ | ERR);
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_device), DEV);
    g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_lba_middle), ==, 0);
    g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_lba_high), ==, 0);
    /* ATA IDENTIFY must now succeed without an explicit drive select. */
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_IDENTIFY);
    assert_bit_set(qpci_io_readb(dev, ide_bar, reg_status), DRQ);
    for (int i = 0; i < 256; i++) {
        qpci_io_readw(dev, ide_bar, reg_data);
    }
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), BSY | DRQ | ERR);

    free_pci_device(dev);
    ide_test_quit(qts);
}

static void test_diagnostic(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint8_t data;

    qts = ide_test_start(
        "-blockdev driver=file,node-name=hda,filename=%s "
        "-blockdev driver=file,node-name=hdb,filename=%s "
        "-device ide-hd,drive=hda,bus=ide.0,unit=0 "
        "-device ide-hd,drive=hdb,bus=ide.0,unit=1 ",
        tmp_path[0], tmp_path[1]);

    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    /* DIAGNOSE command on device 1 */
    qpci_io_writeb(dev, ide_bar, reg_device, DEV);
    data = qpci_io_readb(dev, ide_bar, reg_device);
    g_assert_cmphex(data & DEV, ==, DEV);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_DIAGNOSE);

    /* Verify that DEVICE is now 0 */
    data = qpci_io_readb(dev, ide_bar, reg_device);
    g_assert_cmphex(data & DEV, ==, 0);

    ide_test_quit(qts);
    free_pci_device(dev);
}

/*
 * A DOS-era BIOS can diagnose a cable before probing either drive.
 * Deliberately dirty the shared taskfile first, and verify the actual
 * selected drive rather than relying only on the Device register.
 */
static void test_diagnostic_pair(gconstpointer opaque)
{
    unsigned profile = GPOINTER_TO_UINT(opaque);
    bool cd_master = profile == 1;
    bool slave = profile != 2;
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;

    if (slave) {
        qts = ide_test_start(
            "-snapshot -drive file=%s,format=raw,if=ide,index=0,media=%s "
            "-drive file=%s,format=raw,if=ide,index=1,media=%s",
            tmp_path[0], cd_master ? "cdrom" : "disk",
            tmp_path[1], cd_master ? "disk" : "cdrom");
    } else {
        qts = ide_test_start("-snapshot -drive file=%s,if=ide,format=raw",
                             tmp_path[0]);
    }
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");

    for (unsigned selected = 0; selected < 2; selected++) {
        for (unsigned masked = 0; masked < 2; masked++) {
            qtest_outb(qts, IDE_BASE2, masked ? 2 : 0);
            qpci_io_writeb(dev, ide_bar, reg_device, 0xa0 | (selected << 4));
            qpci_io_writeb(dev, ide_bar, reg_nsectors, 0x55);
            qpci_io_writeb(dev, ide_bar, reg_lba_low, 0x66);
            qpci_io_writeb(dev, ide_bar, reg_lba_middle, 0x77);
            qpci_io_writeb(dev, ide_bar, reg_lba_high, 0x88);
            qpci_io_writeb(dev, ide_bar, reg_command, CMD_DIAGNOSE);

            g_assert_cmpint(qtest_get_irq(qts, IDE_PRIMARY_IRQ), ==, !masked);
            /* No explicit selection: device 0 owns the completion. */
            g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_device) & DEV, ==, 0);
            g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_lba_middle),
                            ==, cd_master ? 0x14 : 0);
            g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_lba_high),
                            ==, cd_master ? 0xeb : 0);
            assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status),
                             BSY | DRQ | ERR);
            g_assert_false(qtest_get_irq(qts, IDE_PRIMARY_IRQ));

            for (unsigned unit = 0; unit < (slave ? 2 : 1); unit++) {
                bool cd = unit == 0 ? cd_master : !cd_master;

                qpci_io_writeb(dev, ide_bar, reg_device, 0xa0 | (unit << 4));
                g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_error), ==, 1);
                g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_nsectors), ==, 1);
                g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_lba_low), ==, 1);
                g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_lba_middle),
                                ==, cd ? 0x14 : 0);
                g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_lba_high),
                                ==, cd ? 0xeb : 0);
                qpci_io_writeb(dev, ide_bar, reg_command,
                               cd ? CMD_PACKET_IDENTIFY : CMD_IDENTIFY);
                assert_bit_set(qpci_io_readb(dev, ide_bar, reg_status), DRQ);
                for (int i = 0; i < 256; i++) {
                    qpci_io_readw(dev, ide_bar, reg_data);
                }
                assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status),
                                 BSY | DRQ | ERR);
            }
        }
    }

    free_pci_device(dev);
    ide_test_quit(qts);
}

/* Test actual drive selection and the hardware reset result of each drive. */
static void test_piix3_jumpers(gconstpointer opaque)
{
    bool cable = GPOINTER_TO_UINT(opaque);
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;

    /* Realize the slave first: order must not override its jumper. */
    qts = ide_test_start(
        "-snapshot -drive if=none,id=hd,format=raw,file=%s "
        "-device ide-cd,bus=ide.0,%s "
        "-device ide-hd,bus=ide.0,drive=hd,%s",
        tmp_path[0], cable ? "jumper=cable-select,unit=1" : "jumper=slave",
        cable ? "jumper=cable-select,unit=0" : "jumper=master");
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    for (unsigned unit = 0; unit < 2; unit++) {
        uint16_t reset_word = 0;

        qpci_io_writeb(dev, ide_bar, reg_device, 0xa0 | (unit << 4));
        qpci_io_writeb(dev, ide_bar, reg_command,
                       unit ? CMD_PACKET_IDENTIFY : CMD_IDENTIFY);
        assert_bit_set(qpci_io_readb(dev, ide_bar, reg_status), DRQ);
        for (int i = 0; i < 256; i++) {
            uint16_t word = qpci_io_readw(dev, ide_bar, reg_data);

            if (i == 93) {
                reset_word = word;
            }
        }
        assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status),
                         BSY | DRQ | ERR);
        g_assert_cmphex(reset_word, ==,
                        unit ? (cable ? 0x6d00 : 0x6b00) :
                               (cable ? 0x603d : 0x603b));
    }
    free_pci_device(dev);
    ide_test_quit(qts);
}

/*
 * Write sector 1 with random data to make IDE storage dirty
 * Needed for flush tests so that flushes actually go though the block layer
 */
static void make_dirty(QTestState *qts, uint8_t device)
{
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint8_t status;
    size_t len = 512;
    uintptr_t guest_buf;
    void* buf;

    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    guest_buf = guest_alloc(&guest_malloc, len);
    buf = g_malloc(len);
    memset(buf, rand() % 255 + 1, len);
    g_assert(guest_buf);
    g_assert(buf);

    qtest_memwrite(qts, guest_buf, buf, len);

    PrdtEntry prdt[] = {
        {
            .addr = cpu_to_le32(guest_buf),
            .size = cpu_to_le32(len | PRDT_EOT),
        },
    };

    status = send_dma_request(qts, CMD_WRITE_DMA, 1, 1, prdt,
                              ARRAY_SIZE(prdt), NULL);
    g_assert_cmphex(status, ==, BM_STS_INTR);
    assert_bit_clear(qpci_io_readb(dev, ide_bar, reg_status), DF | ERR);

    g_free(buf);
    free_pci_device(dev);
}

static void test_flush(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint8_t data;

    qts = ide_test_start(
        "-drive file=blkdebug::%s,if=ide,cache=writeback,format=raw",
        tmp_path[0]);

    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    qtest_irq_intercept_in(qts, "ioapic");

    /* Dirty media so that CMD_FLUSH_CACHE will actually go to disk */
    make_dirty(qts, 0);

    /* Delay the completion of the flush request until we explicitly do it */
    g_free(qtest_hmp(qts, "qemu-io ide0-hd0 \"break flush_to_os A\""));

    /* FLUSH CACHE command on device 0*/
    qpci_io_writeb(dev, ide_bar, reg_device, 0);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_FLUSH_CACHE);

    /* Check status while request is in flight*/
    data = qpci_io_readb(dev, ide_bar, reg_status);
    assert_bit_set(data, BSY | DRDY);
    assert_bit_clear(data, DF | ERR | DRQ);

    /* Complete the command */
    g_free(qtest_hmp(qts, "qemu-io ide0-hd0 \"resume A\""));

    /* Check registers */
    data = qpci_io_readb(dev, ide_bar, reg_device);
    g_assert_cmpint(data & DEV, ==, 0);

    do {
        data = qpci_io_readb(dev, ide_bar, reg_status);
    } while (data & BSY);

    assert_bit_set(data, DRDY);
    assert_bit_clear(data, BSY | DF | ERR | DRQ);

    ide_test_quit(qts);
    free_pci_device(dev);
}

static void test_pci_retry_flush(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint8_t data;

    prepare_blkdebug_script(debug_path, "flush_to_disk");

    qts = ide_test_start(
        "-drive file=blkdebug:%s:%s,if=ide,cache=writeback,format=raw,"
        "rerror=stop,werror=stop",
        debug_path, tmp_path[0]);

    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    qtest_irq_intercept_in(qts, "ioapic");

    /* Dirty media so that CMD_FLUSH_CACHE will actually go to disk */
    make_dirty(qts, 0);

    /* FLUSH CACHE command on device 0*/
    qpci_io_writeb(dev, ide_bar, reg_device, 0);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_FLUSH_CACHE);

    /* Check status while request is in flight*/
    data = qpci_io_readb(dev, ide_bar, reg_status);
    assert_bit_set(data, BSY | DRDY);
    assert_bit_clear(data, DF | ERR | DRQ);

    qtest_qmp_eventwait(qts, "STOP");

    /* Complete the command */
    qtest_qmp_assert_success(qts, "{'execute':'cont' }");

    /* Check registers */
    data = qpci_io_readb(dev, ide_bar, reg_device);
    g_assert_cmpint(data & DEV, ==, 0);

    do {
        data = qpci_io_readb(dev, ide_bar, reg_status);
    } while (data & BSY);

    assert_bit_set(data, DRDY);
    assert_bit_clear(data, BSY | DF | ERR | DRQ);

    ide_test_quit(qts);
    free_pci_device(dev);
}

static void test_flush_nodev(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;

    qts = ide_test_start("%s", "");

    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    /* FLUSH CACHE command on device 0*/
    qpci_io_writeb(dev, ide_bar, reg_device, 0);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_FLUSH_CACHE);

    /* Just testing that qemu doesn't crash... */

    free_pci_device(dev);
    ide_test_quit(qts);
}

static void test_flush_empty_drive(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;

    qts = ide_test_start("-device ide-cd,bus=ide.0");
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    /* FLUSH CACHE command on device 0 */
    qpci_io_writeb(dev, ide_bar, reg_device, 0);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_FLUSH_CACHE);

    /* Just testing that qemu doesn't crash... */

    free_pci_device(dev);
    ide_test_quit(qts);
}

typedef struct Read10CDB {
    uint8_t opcode;
    uint8_t flags;
    uint32_t lba;
    uint8_t reserved;
    uint16_t nblocks;
    uint8_t control;
    uint16_t padding;
} __attribute__((__packed__)) Read10CDB;

static void send_scsi_cdb_read10(QPCIDevice *dev, QPCIBar ide_bar,
                                 uint64_t lba, int nblocks)
{
    Read10CDB pkt = { .padding = 0 };
    int i;

    g_assert_cmpint(lba, <=, UINT32_MAX);
    g_assert_cmpint(nblocks, <=, UINT16_MAX);
    g_assert_cmpint(nblocks, >=, 0);

    /* Construct SCSI CDB packet */
    pkt.opcode = 0x28;
    pkt.lba = cpu_to_be32(lba);
    pkt.nblocks = cpu_to_be16(nblocks);

    /* Send Packet */
    for (i = 0; i < sizeof(Read10CDB)/2; i++) {
        qpci_io_writew(dev, ide_bar, reg_data,
                       le16_to_cpu(((uint16_t *)&pkt)[i]));
    }
}

static void send_scsi_cdb_read_cd(QPCIDevice *dev, QPCIBar ide_bar,
                                  uint64_t lba, int nblocks)
{
    uint8_t pkt[12] = { 0xbe, 0x08 };

    g_assert_cmpuint(lba, <=, UINT32_MAX);
    g_assert_cmpint(nblocks, >, 0);
    g_assert_cmpint(nblocks, <=, 0xffffff);
    stl_be_p(pkt + 2, lba);
    pkt[6] = nblocks >> 16;
    pkt[7] = nblocks >> 8;
    pkt[8] = nblocks;
    pkt[9] = 0xf8;
    for (int i = 0; i < sizeof(pkt); i += 2) {
        qpci_io_writew(dev, ide_bar, reg_data, lduw_le_p(pkt + i));
    }
}

static void nsleep(QTestState *qts, int64_t nsecs)
{
    const struct timespec val = { .tv_nsec = nsecs };
    nanosleep(&val, NULL);
    qtest_clock_step(qts, nsecs);
}

static uint8_t ide_wait_clear(QTestState *qts, uint8_t flag)
{
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint8_t data;
    time_t st;

    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    /* Wait with a 5 second timeout */
    time(&st);
    while (true) {
        data = qpci_io_readb(dev, ide_bar, reg_status);
        if (!(data & flag)) {
            free_pci_device(dev);
            return data;
        }
        if (difftime(time(NULL), st) > 5.0) {
            break;
        }
        nsleep(qts, 400);
    }
    g_assert_not_reached();
}

static void ide_wait_intr(QTestState *qts, int irq)
{
    time_t st;
    bool intr;

    time(&st);
    while (true) {
        intr = qtest_get_irq(qts, irq);
        if (intr) {
            return;
        }
        if (difftime(time(NULL), st) > 5.0) {
            break;
        }
        nsleep(qts, 400);
    }

    g_assert_not_reached();
}

static void test_pic_model_names(void)
{
    g_assert_true(qtest_has_device("i8259a"));
    g_assert_true(qtest_has_device("isa-i8259"));
}

static void test_pic_ide_special_mask(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    FILE *fh = fopen(tmp_path[0], "wb");

    g_assert_nonnull(fh);
    g_assert_cmpint(ftruncate(fileno(fh), 16 * ATAPI_BLOCK_SIZE), ==, 0);
    fclose(fh);

    qts = ide_test_start(
        "-drive if=none,file=%s,format=raw,id=hd0 "
        "-device ide-hd,drive=hd0,bus=ide.0 "
        "-device ide-cd,bus=ide.1", tmp_path[0]);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");

    /* Initialize both PICs in edge-triggered, cascaded 8086 mode. */
    qtest_outb(qts, 0x20, 0x11);
    qtest_outb(qts, 0xa0, 0x11);
    qtest_outb(qts, 0x21, 0x08);
    qtest_outb(qts, 0xa1, 0x70);
    qtest_outb(qts, 0x21, 0x04);
    qtest_outb(qts, 0xa1, 0x02);
    qtest_outb(qts, 0x21, 0x01);
    qtest_outb(qts, 0xa1, 0x01);
    qtest_outb(qts, 0x21, 0xfb); /* Enable the cascade only. */
    qtest_outb(qts, 0xa1, 0x3f); /* Enable IRQ14 and IRQ15. */

    /* Acknowledge IRQ14 via PIC polling, leaving it in service. */
    qtest_outb(qts, 0x1f0 + reg_device, 0);
    qtest_outb(qts, 0x1f0 + reg_command, CMD_IDENTIFY);
    ide_wait_intr(qts, IDE_PRIMARY_IRQ);
    qtest_outb(qts, 0x20, 0x0c);
    g_assert_cmphex(qtest_inb(qts, 0x20), ==, 0x82);
    qtest_outb(qts, 0xa0, 0x0c);
    g_assert_cmphex(qtest_inb(qts, 0xa0), ==, 0x86);
    qtest_inb(qts, 0x1f0 + reg_status);

    /* Mask the in-service IRQ14 and queue the lower-priority IRQ15. */
    qtest_outb(qts, 0xa1, 0x7f);
    qtest_outb(qts, 0x170 + reg_device, 0);
    qtest_outb(qts, 0x170 + reg_command, CMD_PACKET_IDENTIFY);
    ide_wait_intr(qts, IDE_PRIMARY_IRQ + 1);

    qtest_outb(qts, 0xa0, 0x0a); /* Read slave IRR. */
    assert_bit_set(qtest_inb(qts, 0xa0), 0x80);
    qtest_outb(qts, 0x20, 0x0a); /* Read master IRR. */
    assert_bit_clear(qtest_inb(qts, 0x20), 0x04);

    /* OCW3 alone must release the pending request onto the cascade. */
    qtest_outb(qts, 0xa0, 0x68);
    assert_bit_set(qtest_inb(qts, 0x20), 0x04);

    /* End the master cascade service and acknowledge IRQ15. */
    qtest_outb(qts, 0x20, 0x62);
    qtest_outb(qts, 0x20, 0x0c);
    g_assert_cmphex(qtest_inb(qts, 0x20), ==, 0x82);
    qtest_outb(qts, 0xa0, 0x0c);
    g_assert_cmphex(qtest_inb(qts, 0xa0), ==, 0x87);
    qtest_inb(qts, 0x170 + reg_status);

    qtest_outb(qts, 0xa0, 0x67);
    qtest_outb(qts, 0xa0, 0x66);
    qtest_outb(qts, 0x20, 0x62);
    free_pci_device(dev);
    ide_test_quit(qts);
}

static void test_piix_channel_irq_reset(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    static const unsigned base[] = { 0x1f0, 0x170 };
    static const unsigned control[] = { 0x3f6, 0x376 };
    FILE *fh = fopen(tmp_path[0], "wb");

    g_assert_nonnull(fh);
    g_assert_cmpint(ftruncate(fileno(fh), 16 * ATAPI_BLOCK_SIZE), ==, 0);
    fclose(fh);
    qts = ide_test_start(
        "-drive if=none,file=%s,format=raw,id=hd0 "
        "-device ide-hd,drive=hd0,bus=ide.0 "
        "-device ide-cd,bus=ide.1", tmp_path[0]);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");

    /* Both channels have an unacknowledged IDENTIFY data-ready IRQ. */
    for (unsigned i = 0; i < ARRAY_SIZE(base); i++) {
        qtest_outb(qts, base[i] + reg_device, 0);
        qtest_outb(qts, base[i] + reg_command,
                   i == 0 ? CMD_IDENTIFY : CMD_PACKET_IDENTIFY);
        ide_wait_intr(qts, IDE_PRIMARY_IRQ + i);
        assert_bit_set(qtest_inb(qts, control[i]), DRQ);
        g_assert_true(qtest_get_irq(qts, IDE_PRIMARY_IRQ + i));
    }

    /* Resetting one channel must not acknowledge the other channel. */
    for (unsigned i = 0; i < ARRAY_SIZE(base); i++) {
        int irq = IDE_PRIMARY_IRQ + i;
        int64_t deadline;

        qtest_outb(qts, control[i], IDE_CTRL_RESET);
        g_assert_false(qtest_get_irq(qts, irq));
        if (i == 0) {
            g_assert_true(qtest_get_irq(qts, IDE_PRIMARY_IRQ + 1));
        }
        qtest_clock_step(qts, 5000);
        qtest_outb(qts, control[i], 0);
        qtest_clock_step(qts, 2000000);
        deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
        while (qtest_inb(qts, control[i]) & BSY) {
            g_assert_cmpint(g_get_monotonic_time(), <, deadline);
        }
        g_assert_false(qtest_get_irq(qts, irq));
    }

    /* A new command can assert each interrupt, and status clears it. */
    for (unsigned i = 0; i < ARRAY_SIZE(base); i++) {
        qtest_outb(qts, base[i] + reg_device, 0);
        qtest_outb(qts, base[i] + reg_command,
                   i == 0 ? CMD_IDENTIFY : CMD_PACKET_IDENTIFY);
        ide_wait_intr(qts, IDE_PRIMARY_IRQ + i);
        assert_bit_set(qtest_inb(qts, base[i] + reg_status), DRQ);
        g_assert_false(qtest_get_irq(qts, IDE_PRIMARY_IRQ + i));
    }

    free_pci_device(dev);
    ide_test_quit(qts);
}

/*
 * Device interrupt masking must preserve an unacknowledged completion.
 * Test the primary and secondary legacy PIIX lines independently.
 */
static void test_piix_irq_mask(void)
{
    static const unsigned base[] = { 0x1f0, 0x170 };
    static const unsigned control[] = { 0x3f6, 0x376 };
    const unsigned nien = 0x02;
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    FILE *fh = fopen(tmp_path[0], "wb");

    g_assert_nonnull(fh);
    g_assert_cmpint(ftruncate(fileno(fh), 16 * ATAPI_BLOCK_SIZE), ==, 0);
    fclose(fh);
    qts = ide_test_start(
        "-drive if=none,file=%s,format=raw,id=hd0 "
        "-device ide-hd,drive=hd0,bus=ide.0 "
        "-device ide-cd,bus=ide.1", tmp_path[0]);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");

    for (unsigned i = 0; i < ARRAY_SIZE(base); i++) {
        int irq = IDE_PRIMARY_IRQ + i;
        unsigned cmd = i ? CMD_PACKET_IDENTIFY : CMD_IDENTIFY;

        qtest_outb(qts, control[i], nien);
        qtest_outb(qts, base[i] + reg_device, 0);
        qtest_outb(qts, base[i] + reg_command, cmd);
        assert_bit_set(qtest_inb(qts, control[i]), DRQ);
        g_assert_false(qtest_get_irq(qts, irq));

        /* Re-enable before acknowledging: alternate status did not clear. */
        qtest_outb(qts, control[i], 0);
        g_assert_true(qtest_get_irq(qts, irq));

        /* Mask an already asserted interrupt, then restore it. */
        qtest_outb(qts, control[i], nien);
        g_assert_false(qtest_get_irq(qts, irq));
        qtest_outb(qts, control[i], 0);
        g_assert_true(qtest_get_irq(qts, irq));

        /* A normal status read acknowledges even when INTRQ is masked. */
        qtest_outb(qts, control[i], nien);
        assert_bit_set(qtest_inb(qts, base[i] + reg_status), DRQ);
        qtest_outb(qts, control[i], 0);
        g_assert_false(qtest_get_irq(qts, irq));
        for (unsigned j = 0; j < 256; j++) {
            qtest_inw(qts, base[i]);
        }

        /* SRST discards pending completion instead of replaying it. */
        qtest_outb(qts, control[i], nien);
        qtest_outb(qts, base[i] + reg_command, cmd);
        assert_bit_set(qtest_inb(qts, control[i]), DRQ);
        qtest_outb(qts, control[i], nien | IDE_CTRL_RESET);
        qtest_clock_step(qts, 5000);
        qtest_outb(qts, control[i], 0);
        qtest_clock_step(qts, 2000000);
        g_assert_false(qtest_get_irq(qts, irq));
        g_assert_false(qtest_get_irq(qts, IDE_PRIMARY_IRQ + (1 - i)));
    }

    free_pci_device(dev);
    ide_test_quit(qts);
}

static void cdrom_pio_impl(int nblocks, uint16_t byte_count_limit)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    FILE *fh;
    int patt_blocks = MAX(16, nblocks);
    size_t patt_len = ATAPI_BLOCK_SIZE * patt_blocks;
    char *pattern = g_malloc(patt_len);
    size_t rxsize = ATAPI_BLOCK_SIZE * nblocks;
    uint16_t *rx = g_malloc0(rxsize);
    int i, j;
    uint8_t data;
    uint16_t limit;
    size_t ret;

    /* Prepopulate the CDROM with an interesting pattern */
    generate_pattern(pattern, patt_len, ATAPI_BLOCK_SIZE);
    fh = fopen(tmp_path[0], "wb+");
    ret = fwrite(pattern, ATAPI_BLOCK_SIZE, patt_blocks, fh);
    g_assert_cmpint(ret, ==, patt_blocks);
    fclose(fh);

    qts = ide_test_start(
            "-drive if=none,file=%s,media=cdrom,format=raw,id=sr0,index=0 "
            "-device ide-cd,drive=sr0,bus=ide.0", tmp_path[0]);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");

    /* PACKET command on device 0 */
    qpci_io_writeb(dev, ide_bar, reg_device, 0);
    qpci_io_writeb(dev, ide_bar, reg_lba_middle, byte_count_limit & 0xFF);
    qpci_io_writeb(dev, ide_bar, reg_lba_high, (byte_count_limit >> 8 & 0xFF));
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_PACKET);
    /* HP0: Check_Status_A State */
    nsleep(qts, 400);
    data = ide_wait_clear(qts, BSY);
    /* HP1: Send_Packet State */
    assert_bit_set(data, DRQ | DRDY);
    assert_bit_clear(data, ERR | DF | BSY);

    /* SCSI CDB (READ10) -- read n*2048 bytes from block 0 */
    send_scsi_cdb_read10(dev, ide_bar, 0, nblocks);

    /* Read data back: occurs in bursts of 'byte_count_limit' bytes.
     * If byte_count_limit is odd, we transfer byte_count_limit - 1 bytes.
     * We allow an odd limit only when the remaining transfer size is
     * less than byte_count_limit. However, SCSI's read10 command can only
     * request n blocks, so our request size is always even.
     * For this reason, we assume there is never a hanging byte to fetch. */
    g_assert(!(rxsize & 1));
    limit = byte_count_limit & ~1;
    for (i = 0; i < DIV_ROUND_UP(rxsize, limit); i++) {
        size_t offset = i * (limit / 2);
        size_t rem = (rxsize / 2) - offset;

        /* HP3: INTRQ_Wait */
        ide_wait_intr(qts, IDE_PRIMARY_IRQ);

        /* HP2: Check_Status_B (and clear IRQ) */
        data = ide_wait_clear(qts, BSY);
        assert_bit_set(data, DRQ | DRDY);
        assert_bit_clear(data, ERR | DF | BSY);

        /* HP4: Transfer_Data */
        for (j = 0; j < MIN((limit / 2), rem); j++) {
            rx[offset + j] = cpu_to_le16(qpci_io_readw(dev, ide_bar,
                                                       reg_data));
        }
    }

    /* Check for final completion IRQ */
    ide_wait_intr(qts, IDE_PRIMARY_IRQ);

    /* Sanity check final state */
    data = ide_wait_clear(qts, DRQ);
    assert_bit_set(data, DRDY);
    assert_bit_clear(data, DRQ | ERR | DF | BSY);

    g_assert_cmpint(memcmp(pattern, rx, rxsize), ==, 0);
    g_free(pattern);
    g_free(rx);
    test_bmdma_teardown(qts);
    free_pci_device(dev);
}

static void test_oak_identify_model(const void *opaque)
{
    const char *profile = opaque;
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint8_t model[40];
    bool early = g_str_equal(profile, "oti-011");
    const char *expected = early ? "NEC CD-ROM DRIVE:260" :
                           g_str_equal(profile, "oti-910") ?
                           "QEMU OTI-910 CD-ROM" : "QEMU DVD-ROM";

    g_assert_true(qtest_has_device(profile));
    qts = ide_test_start("-device %s,bus=ide.0,unit=0", profile);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");

    qpci_io_writeb(dev, ide_bar, reg_device, 0);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_PACKET_IDENTIFY);
    ide_wait_intr(qts, IDE_PRIMARY_IRQ);
    assert_bit_set(ide_wait_clear(qts, BSY), DRQ);
    for (int i = 0; i < 256; i++) {
        uint16_t word = qpci_io_readw(dev, ide_bar, reg_data);

        if (i >= 27 && i < 47) {
            model[2 * (i - 27)] = word;
            model[2 * (i - 27) + 1] = word >> 8;
        }
    }
    assert_bit_clear(ide_wait_clear(qts, BSY), DRQ | ERR);
    for (int i = 0; i < sizeof(model); i++) {
        unsigned index = early ? i : i ^ 1;

        g_assert_cmphex(model[i], ==,
                        index < strlen(expected) ? expected[index] : ' ');
    }
    free_pci_device(dev);
    ide_test_quit(qts);
}

static void test_pc_legacy_cd_model(const void *opaque)
{
    const char *profile = opaque;
    bool early = g_str_equal(profile, "oti-011");
    bool is_default = g_str_equal(profile, "default");
    bool toshiba = is_default || g_str_equal(profile, "toshiba-xm-6202b");
    const char *expected = toshiba ? "TOSHIBA CD-ROM XM-6202B" :
                           early ? "NEC CD-ROM DRIVE:260" :
                           g_str_equal(profile, "oti-910") ?
                           "QEMU OTI-910 CD-ROM" : "QEMU DVD-ROM";
    g_autofree char *machine = is_default ? g_strdup("pc") :
        g_strdup_printf("pc,ide-cd-model=%s", profile);
    QTestState *qts = qtest_initf(
        "-machine %s -nodefaults "
        "-drive if=ide,index=0,media=cdrom", machine);
    uint8_t model[40];

    qtest_outb(qts, 0x1f6, 0xe0);
    qtest_outb(qts, 0x1f7, CMD_PACKET_IDENTIFY);
    assert_bit_set(qtest_inb(qts, 0x1f7), DRQ);
    for (int i = 0; i < 256; i++) {
        uint16_t word = qtest_inw(qts, 0x1f0);

        if (i >= 27 && i < 47) {
            model[2 * (i - 27)] = word;
            model[2 * (i - 27) + 1] = word >> 8;
        }
    }
    assert_bit_clear(qtest_inb(qts, 0x1f7), BSY | DRQ | ERR);
    for (unsigned i = 0; i < sizeof(model); i++) {
        unsigned index = early ? i : i ^ 1;

        g_assert_cmphex(model[i], ==,
                        index < strlen(expected) ? expected[index] : ' ');
    }
    qtest_quit(qts);
}

static void xm6202b_read_packet(QTestState *qts, const uint8_t *packet,
                                 uint8_t *reply, unsigned len)
{
    qtest_outb(qts, 0x1f1, 0);
    qtest_outb(qts, 0x1f4, len);
    qtest_outb(qts, 0x1f5, 0);
    qtest_outb(qts, 0x1f7, CMD_PACKET);
    assert_bit_set(qtest_inb(qts, 0x1f7), DRQ);
    for (unsigned i = 0; i < 12; i += 2) {
        qtest_outw(qts, 0x1f0, packet[i] | (packet[i + 1] << 8));
    }
    assert_bit_set(qtest_inb(qts, 0x1f7), DRQ);
    g_assert_cmpuint(qtest_inb(qts, 0x1f4), ==, len);
    for (unsigned i = 0; i < len; i += 2) {
        uint16_t word = qtest_inw(qts, 0x1f0);
        reply[i] = word;
        reply[i + 1] = word >> 8;
    }
    assert_bit_clear(qtest_inb(qts, 0x1f7), BSY | DRQ | ERR);
}

static void test_xm6202b_capabilities(void)
{
    QTestState *qts = qtest_init(
        "-machine pc -nodefaults -device toshiba-xm-6202b,bus=ide.0,unit=0");
    uint16_t id[256];
    const uint8_t packet[12] = { 0x5a, 0, 0x2a, 0, 0, 0, 0, 0, 30 };
    uint8_t reply[30];
    const uint8_t inquiry[12] = { 0x12, 0, 0, 0, 36 };
    uint8_t ident[36];

    qtest_outb(qts, 0x1f6, 0xa0);
    qtest_outb(qts, 0x1f7, CMD_PACKET_IDENTIFY);
    assert_bit_set(qtest_inb(qts, 0x1f7), DRQ);
    for (unsigned i = 0; i < ARRAY_SIZE(id); i++) {
        id[i] = qtest_inw(qts, 0x1f0);
    }
    g_assert_cmpuint(id[21], ==, 512);
    g_assert_cmphex(id[49] & 0x100, ==, 0);
    g_assert_cmphex(id[62] | id[63] | id[88], ==, 0);
    g_assert_cmphex(id[64], ==, 3);
    g_assert_cmpuint(id[68], ==, 120);
    g_assert_cmphex(id[53], ==, 2);
    g_assert_cmphex(id[71] | id[72], ==, 0);

    qtest_outb(qts, 0x1f1, 3);
    qtest_outb(qts, 0x1f2, 0x0c); /* PIO mode 4 */
    qtest_outb(qts, 0x1f7, 0xef);
    assert_bit_clear(qtest_inb(qts, 0x1f7), ERR);
    qtest_outb(qts, 0x1f1, 3);
    qtest_outb(qts, 0x1f2, 0x22); /* MWDMA mode 2 */
    qtest_outb(qts, 0x1f7, 0xef);
    assert_bit_set(qtest_inb(qts, 0x1f7), ERR);
    /* SFF-8020i does not support HDD SET FEATURES on this CD-ROM.
     * Probe all feature bytes with a valid PIO mode and verify ABRT. */
    for (unsigned f = 0; f < 256; f++) {
        bool supported = f == 3 || f == 0x66 || f == 0xcc;
        qtest_outb(qts, 0x1f1, f);
        qtest_outb(qts, 0x1f2, 0x0c);
        qtest_outb(qts, 0x1f7, 0xef);
        uint8_t status = qtest_inb(qts, 0x1f7);
        assert_bit_clear(status, BSY | DRQ);
        if (supported) {
            assert_bit_clear(status, ERR);
        } else {
            assert_bit_set(status, ERR);
            assert_bit_set(qtest_inb(qts, 0x1f1), 0x04); /* ABRT */
        }
    }

    for (unsigned m = 0; m < 256; m++) {
        bool supported = m <= 1 || (m >= 0x08 && m <= 0x0c);
        qtest_outb(qts, 0x1f1, 3);
        qtest_outb(qts, 0x1f2, m);
        qtest_outb(qts, 0x1f7, 0xef);
        uint8_t status = qtest_inb(qts, 0x1f7);
        assert_bit_clear(status, BSY | DRQ);
        if (supported) {
            assert_bit_clear(status, ERR);
        } else {
            assert_bit_set(status, ERR);
            assert_bit_set(qtest_inb(qts, 0x1f1), 0x04); /* ABRT */
        }
    }

    qtest_outb(qts, 0x1f7, CMD_PACKET_IDENTIFY);
    assert_bit_set(qtest_inb(qts, 0x1f7), DRQ);
    for (unsigned i = 0; i < ARRAY_SIZE(id); i++) {
        g_assert_cmphex(qtest_inw(qts, 0x1f0), ==, id[i]);
    }

    qtest_outb(qts, 0x1f1, 1);
    qtest_outb(qts, 0x1f7, CMD_PACKET);
    assert_bit_set(qtest_inb(qts, 0x1f7), ERR);

    xm6202b_read_packet(qts, inquiry, ident, sizeof(ident));
    g_assert_cmpmem(ident + 8, 8, "TOSHIBA ", 8);
    g_assert_cmpmem(ident + 16, 16, "CD-ROM XM-6202B ", 16);

    xm6202b_read_packet(qts, packet, reply, sizeof(reply));
    g_assert_cmphex(reply[10], ==, 0x03); /* CD-R/RW read; no DVD. */
    g_assert_cmphex(reply[11], ==, 0);    /* No writing. */
    g_assert_cmphex(reply[12] & 1, ==, 0); /* No synthetic CD-DA playback. */
    g_assert_cmpuint((reply[16] << 8) | reply[17], ==, 4800);
    g_assert_cmpuint((reply[20] << 8) | reply[21], ==, 256);
    qtest_quit(qts);
}

static void test_atapi_inquiry_vpd(gconstpointer opaque)
{
    const char *profile = opaque;
    QTestState *qts = qtest_initf(
        "-machine pc -nodefaults -device %s,bus=ide.0,unit=0", profile);
    uint8_t packet[12] = { 0x12, 1, 0x83, 0, 100 };
    uint8_t full[100], reply[100];
    const unsigned lengths[] = { 4, 6, 26, 28, 30, 98, 100 };

    qtest_outb(qts, 0x1f6, 0xa0);
    xm6202b_read_packet(qts, packet, full, sizeof(full));
    g_assert_cmphex(full[0], ==, 5);
    g_assert_cmphex(full[1], ==, 0x83);
    g_assert_cmpuint(full[3], ==, 96);
    for (unsigned i = 0; i < ARRAY_SIZE(lengths); i++) {
        packet[4] = lengths[i];
        xm6202b_read_packet(qts, packet, reply, lengths[i]);
        g_assert_cmpmem(reply, lengths[i], full, lengths[i]);
    }
    qtest_quit(qts);
}

/* Legacy PC secondary-master ATAPI path used by BIOS and ide-cd. */
static void xm6202b_secondary_packet(QTestState *qts, const uint8_t *packet,
                                     uint16_t limit, uint8_t *reply,
                                     size_t len, bool fail)
{
    const unsigned base = 0x170;
    size_t done = 0;
    uint8_t status;

    qtest_outb(qts, base + reg_device, 0xa0);
    qtest_outb(qts, base + reg_feature, 0);
    qtest_outb(qts, base + reg_lba_middle, limit & 0xff);
    qtest_outb(qts, base + reg_lba_high, limit >> 8);
    qtest_outb(qts, base + reg_command, CMD_PACKET);
    status = qtest_inb(qts, base + reg_status);
    assert_bit_set(status, DRQ);
    assert_bit_clear(status, BSY | ERR);
    g_assert_cmphex(qtest_inb(qts, base + reg_nsectors) & 7, ==, 1);

    for (unsigned i = 0; i < 12; i += 2) {
        qtest_outw(qts, base + reg_data, packet[i] | (packet[i + 1] << 8));
    }

    while (done < len) {
        unsigned count;

        ide_wait_intr(qts, 15);
        /* Alternate status exposes DRQ without acknowledging INTRQ. */
        status = qtest_inb(qts, 0x376);
        assert_bit_set(status, DRQ);
        assert_bit_clear(status, BSY | ERR);
        g_assert_true(qtest_get_irq(qts, 15));
        status = qtest_inb(qts, base + reg_status);
        g_assert_false(qtest_get_irq(qts, 15));
        assert_bit_set(status, DRQ);
        assert_bit_clear(status, BSY | ERR);
        g_assert_cmphex(qtest_inb(qts, base + reg_nsectors) & 7, ==, 2);
        count = qtest_inb(qts, base + reg_lba_middle) |
                (qtest_inb(qts, base + reg_lba_high) << 8);
        g_assert_cmpuint(count, ==, MIN(len - done, limit));
        for (unsigned i = 0; i < count; i += 2) {
            uint16_t word = qtest_inw(qts, base + reg_data);

            reply[done + i] = word;
            reply[done + i + 1] = word >> 8;
        }
        done += count;
    }

    ide_wait_intr(qts, 15);
    status = qtest_inb(qts, 0x376);
    assert_bit_clear(status, BSY | DRQ);
    g_assert_true(qtest_get_irq(qts, 15));
    status = qtest_inb(qts, base + reg_status);
    g_assert_false(qtest_get_irq(qts, 15));
    assert_bit_clear(status, BSY | DRQ);
    if (fail) {
        assert_bit_set(status, ERR);
    } else {
        assert_bit_clear(status, ERR);
    }
    g_assert_cmphex(qtest_inb(qts, base + reg_nsectors) & 7, ==, 3);
}

static void xm6202b_power_command(QTestState *qts, uint8_t cmd,
                                  bool query, uint8_t expected)
{
    qtest_outb(qts, 0x176, 0xa0);
    qtest_outb(qts, 0x177, cmd);
    ide_wait_intr(qts, 15);
    assert_bit_clear(qtest_inb(qts, 0x177), BSY | DRQ | ERR);
    g_assert_false(qtest_get_irq(qts, 15));
    if (query) {
        g_assert_cmphex(qtest_inb(qts, 0x172), ==, expected);
    }
}

static void test_xm6202b_power_mode(void)
{
    QTestState *qts;
    QPCIBar bmdma_bar, ide_bar;
    QPCIDevice *dev;
    FILE *fh = fopen(tmp_path[0], "wb");
    uint8_t reply[2048];
    const uint8_t inquiry[12] = { 0x12, 0, 0, 0, 36 };
    const uint8_t read[12] = { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 };
    const uint8_t zero_read[12] = { 0x28 };
    const uint8_t seek[12] = { 0x2b };

    g_assert_nonnull(fh);
    g_assert_cmpint(ftruncate(fileno(fh), 16 * ATAPI_BLOCK_SIZE), ==, 0);
    g_assert_cmpint(fclose(fh), ==, 0);
    qts = ide_test_start("-nodefaults "
                         "-drive if=none,media=cdrom,id=sr0,format=raw,file=%s "
                         "-device toshiba-xm-6202b,drive=sr0,bus=ide.1,unit=0",
                         tmp_path[0]);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");

    xm6202b_power_command(qts, 0xe5, true, 0xff);
    xm6202b_power_command(qts, 0xe0, false, 0);
    xm6202b_power_command(qts, 0xe5, true, 0);
    xm6202b_secondary_packet(qts, inquiry, 36, reply, 36, false);
    xm6202b_power_command(qts, 0xe5, true, 0);
    xm6202b_secondary_packet(qts, zero_read, 2, NULL, 0, false);
    xm6202b_power_command(qts, 0xe5, true, 0);
    xm6202b_secondary_packet(qts, read, 2048, reply, 2048, false);
    xm6202b_power_command(qts, 0xe5, true, 0xff);

    xm6202b_power_command(qts, 0xe0, false, 0);
    xm6202b_secondary_packet(qts, seek, 0, NULL, 0, false);
    xm6202b_power_command(qts, 0xe5, true, 0xff);
    xm6202b_power_command(qts, 0xe0, false, 0);
    xm6202b_power_command(qts, 0xe1, false, 0);
    xm6202b_power_command(qts, 0xe5, true, 0xff);
    xm6202b_power_command(qts, 0xe0, false, 0);
    qtest_system_reset(qts);
    piix3_ide_enable(dev);
    xm6202b_power_command(qts, 0xe5, true, 0xff);
    free_pci_device(dev);
    ide_test_quit(qts);
}

static void test_xm6202b_medium_status(void)
{
    const uint8_t eject[12] = { 0x1b, 0, 0, 0, 2 };
    const uint8_t close[12] = { 0x1b, 0, 0, 0, 3 };
    const uint8_t pages[] = { 1, 0x0e, 0x2a };
    const uint8_t lengths[] = { 16, 24, 30 };
    const uint8_t expected[] = { 0x00, 0x71 };
    uint8_t packet[12] = { 0x5a };
    uint8_t reply[30];
    QPCIBar bmdma_bar, ide_bar;
    QPCIDevice *dev;
    QTestState *qts;
    FILE *fh = fopen(tmp_path[0], "wb");

    g_assert_nonnull(fh);
    g_assert_cmpint(ftruncate(fileno(fh), 16 * ATAPI_BLOCK_SIZE), ==, 0);
    g_assert_cmpint(fclose(fh), ==, 0);
    qts = ide_test_start("-nodefaults "
                         "-drive if=none,media=cdrom,id=sr0,format=raw,file=%s "
                         "-device toshiba-xm-6202b,drive=sr0,bus=ide.1,unit=0",
                         tmp_path[0]);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");
    for (unsigned state = 0; state < ARRAY_SIZE(expected); state++) {
        for (unsigned i = 0; i < ARRAY_SIZE(pages); i++) {
            packet[2] = pages[i];
            packet[8] = lengths[i];
            xm6202b_secondary_packet(qts, packet, lengths[i],
                                     reply, lengths[i], false);
            g_assert_cmphex(reply[2], ==, expected[state]);
            if (pages[i] == 0x2a) {
                g_assert_cmphex(reply[10], ==, 3);
                g_assert_cmphex(reply[11], ==, 0);
            }
        }
        if (state == 0) {
            xm6202b_secondary_packet(qts, eject, 0, NULL, 0, false);
        }
    }
    free_pci_device(dev);
    ide_test_quit(qts);

    /* An empty device is closed initially, then can open and close. */
    qts = ide_test_start("-nodefaults -drive if=none,media=cdrom,id=sr0 "
                         "-device toshiba-xm-6202b,drive=sr0,bus=ide.1,unit=0");
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");
    xm6202b_secondary_packet(qts, packet, 30, reply, 30, false);
    g_assert_cmphex(reply[2], ==, 0x70);
    xm6202b_secondary_packet(qts, eject, 0, NULL, 0, false);
    xm6202b_secondary_packet(qts, packet, 30, reply, 30, false);
    g_assert_cmphex(reply[2], ==, 0x71);
    xm6202b_secondary_packet(qts, close, 0, NULL, 0, false);
    xm6202b_secondary_packet(qts, packet, 30, reply, 30, false);
    g_assert_cmphex(reply[2], ==, 0x70);
    free_pci_device(dev);
    ide_test_quit(qts);
}

/*
 * SPC-4 4.2.5.6: "An allocation length of zero specifies that no data
 * shall be transferred. This condition shall not be considered an error."
 * Each command must complete at once with no data phase: in PIO mode even
 * with a zero byte count limit, in DMA mode without a bus-master start.
 */
static const uint8_t atapi_zero_alloc_cdbs[][12] = {
    { 0x03 },                                       /* REQUEST SENSE */
    { 0x12 },                                       /* INQUIRY */
    { 0x42, 0, 0, 1 },                              /* READ SUB-CHANNEL */
    { 0x43 },                                       /* READ TOC */
    { 0x46 },                                       /* GET CONFIGURATION */
    { 0x4a, 1, 0, 0, 1 << 4 },                      /* GESN, media class */
    { 0x51 },                                       /* READ DISC INFORMATION */
    { 0x5a, 0, 0x2a },                              /* MODE SENSE (10) */
    { 0xad, 0, 0, 0, 0, 0, 0, 0xff },               /* READ DVD STRUCTURE */
    { 0xbd },                                       /* MECHANISM STATUS */
};

static void atapi_zero_alloc_dma(QTestState *qts, const uint8_t *cdb)
{
    const unsigned base = 0x170;
    uint8_t status;

    qtest_outb(qts, base + reg_device, 0xa0);
    qtest_outb(qts, base + reg_feature, 1);        /* DMA data transfer */
    qtest_outb(qts, base + reg_command, CMD_PACKET);
    assert_bit_set(qtest_inb(qts, base + reg_status), DRQ);
    for (unsigned i = 0; i < 12; i += 2) {
        qtest_outw(qts, base + reg_data, cdb[i] | (cdb[i + 1] << 8));
    }
    ide_wait_intr(qts, 15);
    status = qtest_inb(qts, base + reg_status);
    assert_bit_clear(status, BSY | DRQ | ERR);
    g_assert_cmphex(qtest_inb(qts, base + reg_nsectors) & 7, ==, 3);
}

static void test_atapi_zero_alloc(gconstpointer opaque)
{
    bool dma = GPOINTER_TO_INT(opaque);
    char image[ATAPI_BLOCK_SIZE * 16] = { 0 };
    QTestState *qts;
    FILE *fh;

    fh = fopen(tmp_path[0], "wb+");
    g_assert_nonnull(fh);
    g_assert_cmpuint(fwrite(image, 1, sizeof(image), fh), ==, sizeof(image));
    fclose(fh);

    qts = ide_test_start(
        "-nodefaults -drive if=none,file=%s,media=cdrom,format=raw,id=sr0 "
        "-device ide-cd,drive=sr0,bus=ide.1,unit=0", tmp_path[0]);
    qtest_irq_intercept_in(qts, "ioapic");

    for (size_t i = 0; i < ARRAY_SIZE(atapi_zero_alloc_cdbs); i++) {
        if (g_test_verbose()) {
            g_test_message("opcode %02x", atapi_zero_alloc_cdbs[i][0]);
        }
        if (dma) {
            atapi_zero_alloc_dma(qts, atapi_zero_alloc_cdbs[i]);
        } else {
            xm6202b_secondary_packet(qts, atapi_zero_alloc_cdbs[i],
                                     0, NULL, 0, false);
        }
    }
    ide_test_quit(qts);
}

static void test_atapi_selected_speed(void)
{
    QTestState *qts = ide_test_start(
        "-nodefaults -drive if=none,media=cdrom,id=sr0 "
        "-device toshiba-xm-6202b,drive=sr0,bus=ide.1,unit=0");
    const uint8_t sense[12] = { 0x5a, 0, 0x2a, 0, 0, 0, 0, 0, 30 };
    uint8_t set[12] = { 0xbb };
    uint8_t reply[30];
    static const struct {
        uint16_t requested;
        uint16_t selected;
        bool fail;
    } cases[] = {
        { 352, 352, false },
        { 175, 352, true },
        { 0, 352, true },
        { 176, 176, false },
        { 5000, 4800, false },
        { 704, 704, false },
        { 0xffff, 4800, false },
        { 352, 352, false },
    };

    QPCIBar bmdma_bar, ide_bar;
    QPCIDevice *dev = get_pci_device(qts, &bmdma_bar, &ide_bar);

    qtest_irq_intercept_in(qts, "ioapic");
    xm6202b_secondary_packet(qts, sense, 30, reply, 30, false);
    g_assert_cmpuint(lduw_be_p(reply + 22), ==, 4800);
    for (unsigned i = 0; i < ARRAY_SIZE(cases); i++) {
        stw_be_p(set + 2, cases[i].requested);
        xm6202b_secondary_packet(qts, set, 0, NULL, 0, cases[i].fail);
        xm6202b_secondary_packet(qts, sense, 30, reply, 30, false);
        g_assert_cmpuint(lduw_be_p(reply + 16), ==, 4800);
        g_assert_cmpuint(lduw_be_p(reply + 22), ==, cases[i].selected);
    }

    qtest_system_reset(qts);
    piix3_ide_enable(dev);
    xm6202b_secondary_packet(qts, sense, 30, reply, 30, false);
    g_assert_cmpuint(lduw_be_p(reply + 22), ==, 4800);
    free_pci_device(dev);
    ide_test_quit(qts);
}

/*
 * A legacy driver can reset an optical drive after timing out a PIO read.
 * Interrupt the first read while it is still in the block backend, then
 * verify that only the retry's data/interrupt survives each reset type.
 */
static void test_xm6202b_pio_reset(gconstpointer opaque)
{
    unsigned kind = GPOINTER_TO_UINT(opaque);
    const size_t image_size = 32 * ATAPI_BLOCK_SIZE;
    g_autofree uint8_t *image = g_malloc(image_size);
    uint8_t reply[ATAPI_BLOCK_SIZE];
    const uint8_t read[12] = { 0x28, 0, 0, 0, 0, 17, 0, 0, 1 };
    const uint8_t retry[12] = { 0x28, 0, 0, 0, 0, 20, 0, 0, 1 };
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    FILE *fh = fopen(tmp_path[0], "wb");

    generate_pattern((char *)image, image_size, ATAPI_BLOCK_SIZE);
    memset(image + 17 * ATAPI_BLOCK_SIZE, 0x17, ATAPI_BLOCK_SIZE);
    memset(image + 20 * ATAPI_BLOCK_SIZE, 0x20, ATAPI_BLOCK_SIZE);
    g_assert_nonnull(fh);
    g_assert_cmpuint(fwrite(image, 1, image_size, fh), ==, image_size);
    g_assert_cmpint(fclose(fh), ==, 0);

    qts = ide_test_start("-nodefaults "
                         "-blockdev file,filename=%s,node-name=img "
                         "-blockdev blkdebug,image=img,node-name=dbg,"
                         "inject-error.0.event=none,inject-error.0.iotype=read,"
                         "inject-error.0.errno=0,inject-error.0.delay-ns=250000000 "
                         "-device toshiba-xm-6202b,drive=dbg,bus=ide.1,unit=0",
                         tmp_path[0]);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");
    qtest_outb(qts, 0x176, 0xa0);
    qtest_outb(qts, 0x171, 0);
    qtest_outb(qts, 0x174, 0);
    qtest_outb(qts, 0x175, 8);
    qtest_outb(qts, 0x177, CMD_PACKET);
    assert_bit_set(qtest_inb(qts, 0x177), DRQ);
    for (unsigned i = 0; i < sizeof(read); i += 2) {
        qtest_outw(qts, 0x170, lduw_le_p(read + i));
    }

    /* The delayed backend guarantees we are between PACKET and data DRQ. */
    assert_bit_set(qtest_inb(qts, 0x376), BSY);
    g_assert_false(qtest_get_irq(qts, 15));
    if (kind == 0) {
        qtest_outb(qts, 0x177, CMD_DEVICE_RESET);
    } else if (kind == 1) {
        qtest_outb(qts, 0x376, IDE_CTRL_RESET);
        qtest_clock_step(qts, 5000);
        qtest_outb(qts, 0x376, 0);
        qtest_clock_step(qts, 2000000);
    } else {
        qtest_system_reset(qts);
        piix3_ide_enable(dev);
    }
    /* RESET must not publish an abandoned command's completion IRQ. */
    g_assert_false(qtest_get_irq(qts, 15));
    assert_bit_clear(qtest_inb(qts, 0x376), BSY | DRQ | ERR);

    /* Let the orphaned request complete; it must not corrupt reset state. */
    qtest_clock_step(qts, 300000000);
    g_usleep(300000);
    g_assert_false(qtest_get_irq(qts, 15));
    assert_bit_clear(qtest_inb(qts, 0x376), BSY | DRQ | ERR);
    g_assert_cmphex(qtest_inb(qts, 0x174), ==, 0x14);
    g_assert_cmphex(qtest_inb(qts, 0x175), ==, 0xeb);

    xm6202b_secondary_packet(qts, retry, ATAPI_BLOCK_SIZE,
                             reply, sizeof(reply), false);
    g_assert_cmpmem(reply, sizeof(reply),
                    image + 20 * ATAPI_BLOCK_SIZE, ATAPI_BLOCK_SIZE);

    free_pci_device(dev);
    ide_test_quit(qts);
}

/* A valid optical block that fails once must be retryable, not out of range. */
static void test_xm6202b_boot_read_error(void)
{
    const unsigned base = 0x170;
    uint8_t image[32 * ATAPI_BLOCK_SIZE] = { 0 };
    uint8_t reply[ATAPI_BLOCK_SIZE];
    uint8_t sense[18];
    const uint8_t read[12] = { 0x28, 0, 0, 0, 0, 17, 0, 0, 1 };
    const uint8_t invalid[12] = { 0x28, 0, 0, 0, 0, 32, 0, 0, 1 };
    const uint8_t request_sense[12] = { 0x03, 0, 0, 0, 18 };
    FILE *fh = fopen(tmp_path[0], "wb");
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;

    memset(image + 17 * ATAPI_BLOCK_SIZE, 0xa7, ATAPI_BLOCK_SIZE);
    g_assert_nonnull(fh);
    g_assert_cmpuint(fwrite(image, 1, sizeof(image), fh), ==, sizeof(image));
    g_assert_cmpint(fclose(fh), ==, 0);

    qts = ide_test_start("-nodefaults "
                         "-blockdev file,filename=%s,node-name=img "
                         "-blockdev blkdebug,image=img,node-name=dbg,"
                         "inject-error.0.event=none,inject-error.0.iotype=read,"
                         "inject-error.0.errno=%d,inject-error.0.sector=68,"
                         "inject-error.0.once=on "
                         "-device toshiba-xm-6202b,drive=dbg,bus=ide.1,unit=0",
                         tmp_path[0], EIO);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");

    xm6202b_secondary_packet(qts, read, ATAPI_BLOCK_SIZE, NULL, 0, true);
    g_assert_cmphex(qtest_inb(qts, base + reg_error) >> 4, ==, 3);
    xm6202b_secondary_packet(qts, request_sense, sizeof(sense),
                             sense, sizeof(sense), false);
    g_assert_cmphex(sense[2] & 0xf, ==, 3);
    g_assert_cmphex(sense[12], ==, 0x11);
    g_assert_cmphex(sense[13], ==, 0);

    xm6202b_secondary_packet(qts, read, ATAPI_BLOCK_SIZE,
                             reply, sizeof(reply), false);
    g_assert_cmpmem(reply, sizeof(reply),
                    image + 17 * ATAPI_BLOCK_SIZE, ATAPI_BLOCK_SIZE);

    xm6202b_secondary_packet(qts, invalid, ATAPI_BLOCK_SIZE, NULL, 0, true);
    xm6202b_secondary_packet(qts, request_sense, sizeof(sense),
                             sense, sizeof(sense), false);
    g_assert_cmphex(sense[2] & 0xf, ==, 5);
    g_assert_cmphex(sense[12], ==, 0x21);
    free_pci_device(dev);
    ide_test_quit(qts);
}

static void test_xm6202b_legacy_boot_reads(void)
{
    const size_t image_size = 64 * ATAPI_BLOCK_SIZE;
    g_autofree uint8_t *image = g_malloc(image_size);
    g_autofree uint8_t *reply = g_malloc(40 * ATAPI_BLOCK_SIZE);
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    FILE *fh;
    const uint8_t capacity[12] = { 0x25 };
    const uint8_t boot_record[12] = { 0x28, 0, 0, 0, 0, 17, 0, 0, 1 };
    const uint8_t catalog[12] = { 0x28, 0, 0, 0, 0, 20, 0, 0, 1 };
    const uint8_t linux_read[12] = { 0x28, 0, 0, 0, 0, 16, 0, 0, 40 };
    const uint8_t bad_read[12] = {
        0xa8, 0, 0, 0, 0, 17, 0xff, 0xff, 0xff, 0xf0
    };
    const uint8_t sense[12] = { 0x03, 0, 0, 0, 18 };
    uint8_t toc[12] = { 0x43, 0, 0, 0, 0, 0, 0, 0, 12, 0x40 };

    generate_pattern((char *)image, image_size, ATAPI_BLOCK_SIZE);
    /* Synthetic descriptor/catalog sectors, not a bootable filesystem. */
    memset(image + 17 * ATAPI_BLOCK_SIZE, 0, ATAPI_BLOCK_SIZE);
    memcpy(image + 17 * ATAPI_BLOCK_SIZE + 1,
           "CD001\001EL TORITO SPECIFICATION", 29);
    image[17 * ATAPI_BLOCK_SIZE + 0x47] = 20;
    memset(image + 20 * ATAPI_BLOCK_SIZE, 0, ATAPI_BLOCK_SIZE);
    image[20 * ATAPI_BLOCK_SIZE] = 1;
    image[20 * ATAPI_BLOCK_SIZE + 0x1e] = 0x55;
    image[20 * ATAPI_BLOCK_SIZE + 0x1f] = 0xaa;
    image[20 * ATAPI_BLOCK_SIZE + 0x20] = 0x88;
    fh = fopen(tmp_path[0], "wb");
    g_assert_nonnull(fh);
    g_assert_cmpuint(fwrite(image, 1, image_size, fh), ==, image_size);
    g_assert_cmpint(fclose(fh), ==, 0);

    qts = ide_test_start("-nodefaults -drive if=ide,index=2,media=cdrom,"
                         "format=raw,file=%s", tmp_path[0]);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");

    xm6202b_secondary_packet(qts, capacity, 2048, reply, 8, false);
    g_assert_cmphex(ldl_be_p(reply), ==, 63);
    g_assert_cmpuint(ldl_be_p(reply + 4), ==, ATAPI_BLOCK_SIZE);
    xm6202b_secondary_packet(qts, boot_record, 2048, reply,
                             ATAPI_BLOCK_SIZE, false);
    g_assert_cmpmem(reply, ATAPI_BLOCK_SIZE,
                    image + 17 * ATAPI_BLOCK_SIZE, ATAPI_BLOCK_SIZE);
    xm6202b_secondary_packet(qts, catalog, 2048, reply,
                             ATAPI_BLOCK_SIZE, false);
    g_assert_cmpmem(reply, ATAPI_BLOCK_SIZE,
                    image + 20 * ATAPI_BLOCK_SIZE, ATAPI_BLOCK_SIZE);

    /* Linux ide-cd uses the legacy format field in CDB byte 9. */
    xm6202b_secondary_packet(qts, toc, 32768, reply, 12, false);
    g_assert_cmphex(reply[5], ==, 0x14);
    g_assert_cmphex(reply[6], ==, 1);
    g_assert_cmphex(ldl_be_p(reply + 8), ==, 0);
    toc[1] = 2;
    xm6202b_secondary_packet(qts, toc, 32768, reply, 12, false);
    g_assert_cmphex(ldl_be_p(reply + 8), ==, 0x00000200);

    /* MMC format in byte 2 must yield the same complete session reply. */
    toc[2] = 1;
    toc[9] = 0;
    xm6202b_secondary_packet(qts, toc, 32768, reply, 12, false);
    g_assert_cmphex(reply[1], ==, 10);
    g_assert_cmphex(reply[5], ==, 0x14);
    g_assert_cmphex(reply[6], ==, 1);
    g_assert_cmphex(ldl_be_p(reply + 8), ==, 0x00000200);
    toc[1] = 0;
    xm6202b_secondary_packet(qts, toc, 32768, reply, 12, false);
    g_assert_cmphex(ldl_be_p(reply + 8), ==, 0);
    /* Unsupported MMC format must not silently become format zero. */
    toc[2] = 0x0f;
    xm6202b_secondary_packet(qts, toc, 32768, NULL, 0, true);
    xm6202b_secondary_packet(qts, sense, 32768, reply, 18, false);
    g_assert_cmphex(reply[2] & 0xf, ==, 5);
    g_assert_cmphex(reply[12], ==, 0x24);

    /* Reject a wrapped READ(12), then demonstrate recovery with PIO. */
    xm6202b_secondary_packet(qts, bad_read, 32768, NULL, 0, true);
    xm6202b_secondary_packet(qts, sense, 32768, reply, 18, false);
    g_assert_cmphex(reply[2] & 0xf, ==, 5);
    g_assert_cmphex(reply[12], ==, 0x21);
    xm6202b_secondary_packet(qts, linux_read, 32768, reply,
                             40 * ATAPI_BLOCK_SIZE, false);
    g_assert_cmpmem(reply, 40 * ATAPI_BLOCK_SIZE,
                    image + 16 * ATAPI_BLOCK_SIZE, 40 * ATAPI_BLOCK_SIZE);

    free_pci_device(dev);
    ide_test_quit(qts);
}

static void xm6202b_expect_sense(QTestState *qts, uint8_t key, uint8_t asc)
{
    const uint8_t sense[12] = { 0x03, 0, 0, 0, 18 };
    uint8_t reply[18];

    xm6202b_secondary_packet(qts, sense, 2048, reply, sizeof(reply), false);
    g_assert_cmphex(reply[0], ==, 0x70);
    g_assert_cmphex(reply[2], ==, key);
    g_assert_cmphex(reply[7], ==, 10);
    g_assert_cmphex(ldl_be_p(reply + 3), ==, 0);
    g_assert_cmphex(reply[12], ==, asc);
    g_assert_cmphex(reply[13], ==, 0);
}

static void test_xm6202b_sense_lifecycle(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    const uint8_t tur[12] = { 0 };
    const uint8_t inquiry[12] = { 0x12, 0, 0, 0, 36 };
    const uint8_t unsupported[12] = { 0xff };
    const uint8_t sense_zero[12] = { 0x03 };
    const uint8_t sense_full[12] = { 0x03, 0, 0, 0, 18 };
    const uint8_t sense_short[12] = { 0x03, 0, 0, 0, 4 };
    uint8_t reply[36];
    FILE *fh = fopen(tmp_path[0], "wb");

    g_assert_nonnull(fh);
    g_assert_cmpint(ftruncate(fileno(fh), 16 * ATAPI_BLOCK_SIZE), ==, 0);
    g_assert_cmpint(fclose(fh), ==, 0);

    qts = ide_test_start("-nodefaults -drive if=none,media=cdrom,id=sr0 "
                         "-device toshiba-xm-6202b,id=sense-cd,"
                         "drive=sr0,bus=ide.1,unit=0");
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");

    /* No medium: one sense report, then no residual key or ASC. */
    xm6202b_secondary_packet(qts, tur, 0, NULL, 0, true);
    xm6202b_expect_sense(qts, 2, 0x3a);
    xm6202b_expect_sense(qts, 0, 0);

    /* A short allocation returns the requested prefix, consuming sense. */
    xm6202b_secondary_packet(qts, tur, 0, NULL, 0, true);
    xm6202b_secondary_packet(qts, sense_short, 4, reply, 4, false);
    g_assert_cmphex(reply[0], ==, 0x70);
    g_assert_cmphex(reply[2], ==, 2);
    xm6202b_expect_sense(qts, 0, 0);

    /* A later I/O command supersedes ordinary, unconsumed sense. */
    xm6202b_secondary_packet(qts, unsupported, 0, NULL, 0, true);
    xm6202b_secondary_packet(qts, inquiry, 2048, reply, 36, false);
    xm6202b_expect_sense(qts, 0, 0);

    /* No allocation needs no data phase or byte-count limit. */
    xm6202b_secondary_packet(qts, unsupported, 0, NULL, 0, true);
    xm6202b_secondary_packet(qts, sense_zero, 0, NULL, 0, false);
    xm6202b_expect_sense(qts, 0, 0);

    /* Invalid data-phase setup must not consume a pending sense report. */
    xm6202b_secondary_packet(qts, unsupported, 0, NULL, 0, true);
    xm6202b_secondary_packet(qts, sense_full, 0, NULL, 0, true);
    xm6202b_secondary_packet(qts, sense_full, 1, NULL, 0, true);
    xm6202b_expect_sense(qts, 5, 0x20);

    qtest_qmp_assert_success(qts,
        "{'execute':'blockdev-change-medium','arguments':"
        "{'id':'sense-cd','filename':%s,'format':'raw'}}", tmp_path[0]);

    /* Preserve the existing two-stage media-change notification. */
    xm6202b_secondary_packet(qts, tur, 0, NULL, 0, true);
    xm6202b_expect_sense(qts, 2, 0x3a);
    xm6202b_secondary_packet(qts, tur, 0, NULL, 0, true);
    /* INQUIRY is allowed during UA and must not discard it. */
    xm6202b_secondary_packet(qts, inquiry, 2048, reply, 36, false);
    xm6202b_secondary_packet(qts, tur, 0, NULL, 0, true);
    assert_bit_set(qtest_inb(qts, 0x171), 0x20);
    xm6202b_expect_sense(qts, 6, 0x28);
    xm6202b_expect_sense(qts, 0, 0);
    xm6202b_secondary_packet(qts, tur, 0, NULL, 0, false);

    free_pci_device(dev);
    ide_test_quit(qts);
}

/* SFF-8020i rev 2.6: reset UA survives INQUIRY until REQUEST SENSE. */
static void test_oak_reset_ua(gconstpointer opaque)
{
    const char *profile = opaque;
    bool strict = g_str_equal(profile, "oti-910");
    const uint8_t tur[12] = { 0 };
    const uint8_t inquiry[12] = { 0x12, 0, 0, 0, 36 };
    uint8_t reply[36];
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    FILE *fh = fopen(tmp_path[0], "wb");

    g_assert_nonnull(fh);
    g_assert_cmpint(ftruncate(fileno(fh), 16 * ATAPI_BLOCK_SIZE), ==, 0);
    g_assert_cmpint(fclose(fh), ==, 0);
    qts = ide_test_start("-nodefaults "
                         "-drive if=none,media=cdrom,id=sr0,format=raw,file=%s "
                         "-device %s,drive=sr0,bus=ide.1,unit=0",
                         tmp_path[0], profile);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");

    for (unsigned reset = 0; reset < 2; reset++) {
        qtest_outb(qts, 0x176, 0xa0);
        if (strict) {
            g_assert_cmphex(qtest_inb(qts, 0x177), ==, 0);
            g_assert_cmphex(qtest_inb(qts, 0x171), ==, 1);
        }
        g_assert_cmphex(qtest_inb(qts, 0x172), ==, 1);
        g_assert_cmphex(qtest_inb(qts, 0x173), ==, 1);
        g_assert_cmphex(qtest_inb(qts, 0x174), ==, 0x14);
        g_assert_cmphex(qtest_inb(qts, 0x175), ==, 0xeb);

        /* DEVICE RESET does not discard pending reset Unit Attention. */
        qtest_outb(qts, 0x177, CMD_DEVICE_RESET);
        g_assert_cmphex(qtest_inb(qts, 0x177), ==, 0);
        g_assert_cmphex(qtest_inb(qts, 0x171), ==, 1);
        g_assert_cmphex(qtest_inb(qts, 0x176) & (DEV | LBA | 15), ==, 0);
        xm6202b_secondary_packet(qts, inquiry, 2048, reply, 36, false);
        xm6202b_secondary_packet(qts, tur, 0, NULL, 0, strict);
        if (strict) {
            g_assert_cmphex(qtest_inb(qts, 0x171) >> 4, ==, 6);
            /* Until sense is fetched, testing again still reports UA. */
            xm6202b_secondary_packet(qts, tur, 0, NULL, 0, true);
            xm6202b_expect_sense(qts, 6, 0x29);
        } else {
            xm6202b_expect_sense(qts, 0, 0);
        }
        xm6202b_expect_sense(qts, 0, 0);
        xm6202b_secondary_packet(qts, tur, 0, NULL, 0, false);

        /* A subsequent transport reset alone does not create reset UA. */
        qtest_outb(qts, 0x177, CMD_DEVICE_RESET);
        xm6202b_secondary_packet(qts, tur, 0, NULL, 0, false);

        if (reset == 0) {
            qtest_system_reset(qts);
            piix3_ide_enable(dev);
        }
    }
    free_pci_device(dev);
    ide_test_quit(qts);
}

static void test_oti910_profile(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint8_t packet[12] = { 0x46, 0, 0, 0, 0, 0, 0, 0, 32 };
    uint8_t reply[16];
    FILE *fh = fopen(tmp_path[0], "wb");

    g_assert_nonnull(fh);
    g_assert_cmpint(ftruncate(fileno(fh), 16 * ATAPI_BLOCK_SIZE), ==, 0);
    fclose(fh);
    g_assert_true(qtest_has_device("oti-910"));
    qts = ide_test_start(
        "-drive if=none,file=%s,media=cdrom,format=raw,id=sr0 "
        "-device oti-910,drive=sr0,bus=ide.0,unit=0", tmp_path[0]);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");

    qpci_io_writeb(dev, ide_bar, reg_device, 0);
    qpci_io_writeb(dev, ide_bar, reg_feature, 0);
    qpci_io_writeb(dev, ide_bar, reg_lba_middle, 32);
    qpci_io_writeb(dev, ide_bar, reg_lba_high, 0);
    qpci_io_writeb(dev, ide_bar, reg_command, CMD_PACKET);
    assert_bit_set(ide_wait_clear(qts, BSY), DRQ);
    for (int i = 0; i < sizeof(packet); i += 2) {
        qpci_io_writew(dev, ide_bar, reg_data,
                       packet[i] | ((uint16_t)packet[i + 1] << 8));
    }

    ide_wait_intr(qts, IDE_PRIMARY_IRQ);
    assert_bit_set(ide_wait_clear(qts, BSY), DRQ);
    g_assert_cmpuint(qpci_io_readb(dev, ide_bar, reg_lba_middle), ==, 16);
    for (int i = 0; i < sizeof(reply); i += 2) {
        uint16_t word = qpci_io_readw(dev, ide_bar, reg_data);

        reply[i] = word;
        reply[i + 1] = word >> 8;
    }
    ide_wait_intr(qts, IDE_PRIMARY_IRQ);
    assert_bit_clear(ide_wait_clear(qts, BSY), DRQ | ERR);
    g_assert_cmphex(reply[3], ==, 12); /* Response length minus four. */
    g_assert_cmphex(reply[7], ==, 8);  /* Current CD-ROM profile. */
    g_assert_cmphex(reply[11], ==, 4); /* One profile descriptor. */
    g_assert_cmphex(reply[13], ==, 8); /* CD-ROM, no DVD descriptor. */
    g_assert_cmphex(reply[14], ==, 1);

    free_pci_device(dev);
    ide_test_quit(qts);
}

/* CD-DA probes on a cooked data-only track must never return fake audio. */
static void test_cdrom_subchannel(gconstpointer opaque)
{
    const char *profile = opaque;
    uint8_t image[16 * ATAPI_BLOCK_SIZE] = { 0 };
    uint8_t data[2 * ATAPI_BLOCK_SIZE];
    uint8_t reply[24], sense[18];
    uint8_t subq[12] = { 0x42, 0, 0, 1, 0, 0, 0, 0, 4 };
    const uint8_t read[12] = { 0x28, 0, 0, 0, 0, 5, 0, 0, 2 };
    const uint8_t seek[12] = { 0x2b, 0, 0, 0, 0, 9 };
    const uint8_t request_sense[12] = { 0x03, 0, 0, 0, 18 };
    uint8_t raw[12] = { 0xbe, 8, 0, 0, 0, 0, 0, 0, 1, 0x10 };
    FILE *fh = fopen(tmp_path[0], "wb");
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;

    memset(image + 5 * ATAPI_BLOCK_SIZE, 0x5a, 2 * ATAPI_BLOCK_SIZE);
    g_assert_nonnull(fh);
    g_assert_cmpuint(fwrite(image, 1, sizeof(image), fh), ==, sizeof(image));
    g_assert_cmpint(fclose(fh), ==, 0);
    qts = ide_test_start("-nodefaults -drive if=none,file=%s,media=cdrom,"
                         "format=raw,id=sr0 -device %s,drive=sr0,bus=ide.1,unit=0",
                         tmp_path[0], profile);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");

    xm6202b_secondary_packet(qts, subq, 4, reply, 4, false);
    g_assert_cmphex(ldl_be_p(reply), ==, 0);
    subq[8] = 0;
    xm6202b_secondary_packet(qts, subq, 0, NULL, 0, false);

    xm6202b_secondary_packet(qts, read, ATAPI_BLOCK_SIZE,
                             data, sizeof(data), false);
    g_assert_cmpmem(data, sizeof(data),
                    image + 5 * ATAPI_BLOCK_SIZE, sizeof(data));

    subq[2] = 0x40;
    subq[8] = 4;
    xm6202b_secondary_packet(qts, subq, 4, reply, 4, false);
    g_assert_cmphex(ldl_be_p(reply), ==, 12);
    subq[8] = 16;
    xm6202b_secondary_packet(qts, subq, 16, reply, 16, false);
    g_assert_cmphex(reply[4], ==, 1);
    g_assert_cmphex(reply[5], ==, 0x14);
    g_assert_cmphex(reply[6], ==, 1);
    g_assert_cmphex(reply[7], ==, 1);
    g_assert_cmpuint(ldl_be_p(reply + 8), ==, 6);
    g_assert_cmpuint(ldl_be_p(reply + 12), ==, 6);

    xm6202b_secondary_packet(qts, seek, 0, NULL, 0, false);
    subq[1] = 2; /* Binary MSF, with lead-in offset only on absolute address. */
    xm6202b_secondary_packet(qts, subq, 16, reply, 16, false);
    g_assert_cmphex(ldl_be_p(reply + 8), ==, 0x00000209);
    g_assert_cmphex(ldl_be_p(reply + 12), ==, 9);

    subq[3] = 2;
    subq[8] = 24;
    xm6202b_secondary_packet(qts, subq, 24, reply, 24, false);
    g_assert_cmpuint(reply[3], ==, 20);
    g_assert_cmphex(reply[4], ==, 2);
    g_assert_cmphex(reply[8], ==, 0);
    g_assert_cmpmem(reply + 9, 13, "0000000000000", 13);
    subq[3] = 3;
    subq[6] = 1;
    xm6202b_secondary_packet(qts, subq, 24, reply, 24, false);
    g_assert_cmphex(reply[4], ==, 3);
    g_assert_cmphex(reply[8], ==, 0); /* No real ISRC. */
    subq[6] = 2;
    xm6202b_secondary_packet(qts, subq, 24, NULL, 0, true);
    xm6202b_secondary_packet(qts, request_sense, 18, sense, 18, false);
    g_assert_cmphex(sense[12], ==, 0x24);

    /* C2 and Q/P-W requests must fail, including subchannel-only reads. */
    for (unsigned i = 0; i < 4; i++) {
        raw[9] = i < 2 ? 0x10 | (2 << i) : i == 2 ? 0x10 : 0;
        raw[10] = i >= 2 ? 2 : 0;
        xm6202b_secondary_packet(qts, raw, ATAPI_BLOCK_SIZE, NULL, 0, true);
        xm6202b_secondary_packet(qts, request_sense, 18, sense, 18, false);
        g_assert_cmphex(sense[2], ==, 5);
        g_assert_cmphex(sense[12], ==, 0x24);
    }
    raw[1] = 4; /* CD-DA on a data track. */
    raw[9] = 0x10;
    raw[10] = 0;
    xm6202b_secondary_packet(qts, raw, ATAPI_BLOCK_SIZE, NULL, 0, true);
    xm6202b_secondary_packet(qts, request_sense, 18, sense, 18, false);
    g_assert_cmphex(sense[12], ==, 0x64);
    raw[1] = 8; /* Mode 1 remains readable. */
    xm6202b_secondary_packet(qts, raw, ATAPI_BLOCK_SIZE, data,
                             ATAPI_BLOCK_SIZE, false);
    g_assert_cmpmem(data, ATAPI_BLOCK_SIZE, image, ATAPI_BLOCK_SIZE);

    free_pci_device(dev);
    ide_test_quit(qts);
}

/* An odd final ATAPI data-in phase still consumes a complete port word. */
static void test_cdrom_odd_drq(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    static const struct {
        uint8_t length, limit;
    } cases[] = {
        { 1, 1 }, { 5, 5 }, { 35, 36 }, { 13, 6 },
    };
    uint8_t reference[36];
    FILE *fh = fopen(tmp_path[0], "wb");

    g_assert_nonnull(fh);
    g_assert_cmpint(ftruncate(fileno(fh), 16 * ATAPI_BLOCK_SIZE), ==, 0);
    fclose(fh);
    qts = ide_test_start(
        "-drive if=none,file=%s,media=cdrom,format=raw,id=sr0 "
        "-device ide-cd,drive=sr0,bus=ide.0", tmp_path[0]);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");

    /* First obtain the full even-sized INQUIRY reply for comparison. */
    for (unsigned test = 0; test <= ARRAY_SIZE(cases); test++) {
        unsigned len = test ? cases[test - 1].length : sizeof(reference);
        unsigned limit = test ? cases[test - 1].limit : sizeof(reference);
        uint8_t packet[12] = { 0x12, 0, 0, 0, len };
        unsigned done = 0;

        qtest_outb(qts, 0x1f6, 0xa0);
        qtest_outb(qts, 0x1f1, 0);
        qtest_outb(qts, 0x1f4, limit);
        qtest_outb(qts, 0x1f5, 0);
        qtest_outb(qts, 0x1f7, CMD_PACKET);
        assert_bit_set(qtest_inb(qts, 0x1f7), DRQ);
        for (unsigned i = 0; i < sizeof(packet); i += 2) {
            qtest_outw(qts, 0x1f0, packet[i] | (packet[i + 1] << 8));
        }

        while (done < len) {
            unsigned phase;
            uint8_t status;

            ide_wait_intr(qts, IDE_PRIMARY_IRQ);
            status = qtest_inb(qts, 0x3f6);
            assert_bit_set(status, DRQ);
            assert_bit_clear(status, BSY | ERR);
            g_assert_true(qtest_get_irq(qts, IDE_PRIMARY_IRQ));
            qtest_inb(qts, 0x1f7);
            g_assert_false(qtest_get_irq(qts, IDE_PRIMARY_IRQ));
            g_assert_cmphex(qtest_inb(qts, 0x1f2) & 7, ==, 2);
            phase = qtest_inb(qts, 0x1f4) |
                    (qtest_inb(qts, 0x1f5) << 8);
            g_assert_cmpuint(phase, ==, MIN(len - done, limit));

            for (unsigned i = 0; i < phase; i += 2) {
                uint16_t word;

                assert_bit_set(qtest_inb(qts, 0x3f6), DRQ);
                word = qtest_inw(qts, 0x1f0);
                if (!test) {
                    reference[done + i] = word;
                    reference[done + i + 1] = word >> 8;
                } else {
                    g_assert_cmphex(word & 0xff, ==, reference[done + i]);
                    if (i + 1 < phase) {
                        g_assert_cmphex(word >> 8, ==,
                                        reference[done + i + 1]);
                    } else {
                        /* Chosen deterministic pad, not an ATA requirement. */
                        g_assert_cmphex(word >> 8, ==, 0);
                    }
                }
            }
            done += phase;
        }
        /* The last word must end DRQ and assert the completion interrupt. */
        assert_bit_clear(qtest_inb(qts, 0x3f6), BSY | DRQ | ERR);
        ide_wait_intr(qts, IDE_PRIMARY_IRQ);
        g_assert_cmphex(qtest_inb(qts, 0x1f2) & 7, ==, 3);
        assert_bit_clear(qtest_inb(qts, 0x1f7), BSY | DRQ | ERR);
        g_assert_false(qtest_get_irq(qts, IDE_PRIMARY_IRQ));
    }

    free_pci_device(dev);
    ide_test_quit(qts);
}

static void test_cdrom_invalid_bcl(void)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    const uint8_t inquiry[12] = { 0x12, 0, 0, 0, 36 };
    FILE *fh = fopen(tmp_path[0], "wb");

    g_assert_nonnull(fh);
    g_assert_cmpint(ftruncate(fileno(fh), 16 * ATAPI_BLOCK_SIZE), ==, 0);
    fclose(fh);
    qts = ide_test_start(
        "-drive if=none,file=%s,media=cdrom,format=raw,id=sr0,index=0 "
        "-device ide-cd,drive=sr0,bus=ide.0", tmp_path[0]);
    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    qtest_irq_intercept_in(qts, "ioapic");

    /* Exercise both sector data and buffered packet replies. */
    for (int cmd = 0; cmd < 2; cmd++) {
        for (int limit = 0; limit <= 1; limit++) {
            uint8_t status;

            qpci_io_writeb(dev, ide_bar, reg_device, 0);
            qpci_io_writeb(dev, ide_bar, reg_feature, 0);
            qpci_io_writeb(dev, ide_bar, reg_lba_middle, limit);
            qpci_io_writeb(dev, ide_bar, reg_lba_high, 0);
            qpci_io_writeb(dev, ide_bar, reg_command, CMD_PACKET);
            status = ide_wait_clear(qts, BSY);
            assert_bit_set(status, DRQ);
            if (cmd == 0) {
                send_scsi_cdb_read10(dev, ide_bar, 0, 1);
            } else {
                for (int j = 0; j < sizeof(inquiry); j += 2) {
                    qpci_io_writew(dev, ide_bar, reg_data,
                                   inquiry[j] | ((uint16_t)inquiry[j + 1] << 8));
                }
            }
            ide_wait_intr(qts, IDE_PRIMARY_IRQ);
            status = ide_wait_clear(qts, BSY);
            assert_bit_set(status, ERR);
            assert_bit_clear(status, BSY | DRQ);
            assert_bit_set(qpci_io_readb(dev, ide_bar, reg_error), ABRT);
            g_assert_cmphex(qpci_io_readb(dev, ide_bar, reg_nsectors) & 7,
                            ==, 3);
        }
    }

    test_bmdma_teardown(qts);
    free_pci_device(dev);
}

static void test_cdrom_pio(void)
{
    cdrom_pio_impl(1, BYTE_COUNT_LIMIT);
}

static void test_cdrom_pio_large(void)
{
    /* Test a few loops of the PIO DRQ mechanism. */
    cdrom_pio_impl(BYTE_COUNT_LIMIT * 4 / ATAPI_BLOCK_SIZE,
                   BYTE_COUNT_LIMIT);
}


static void test_cdrom_pio_linux_limit(void)
{
    /* Legacy Linux ide-cd uses a 32 KiB packet byte-count limit. */
    cdrom_pio_impl(40, 32768);
}

static void test_cdrom_dma(void)
{
    QTestState *qts;
    static const size_t len = ATAPI_BLOCK_SIZE;
    size_t ret;
    char *pattern = g_malloc(ATAPI_BLOCK_SIZE * 16);
    char *rx = g_malloc0(len);
    uintptr_t guest_buf;
    PrdtEntry prdt[1];
    FILE *fh;

    qts = ide_test_start(
            "-drive if=none,file=%s,media=cdrom,format=raw,id=sr0,index=0 "
            "-device ide-cd,drive=sr0,bus=ide.0", tmp_path[0]);
    qtest_irq_intercept_in(qts, "ioapic");

    guest_buf = guest_alloc(&guest_malloc, len);
    prdt[0].addr = cpu_to_le32(guest_buf);
    prdt[0].size = cpu_to_le32(len | PRDT_EOT);

    generate_pattern(pattern, ATAPI_BLOCK_SIZE * 16, ATAPI_BLOCK_SIZE);
    fh = fopen(tmp_path[0], "wb+");
    ret = fwrite(pattern, ATAPI_BLOCK_SIZE, 16, fh);
    g_assert_cmpint(ret, ==, 16);
    fclose(fh);

    send_dma_request(qts, CMD_PACKET, 0, 1, prdt, 1, send_scsi_cdb_read10);

    /* Read back data from guest memory into local qtest memory */
    qtest_memread(qts, guest_buf, rx, len);
    g_assert_cmpint(memcmp(pattern, rx, len), ==, 0);

    g_free(pattern);
    g_free(rx);
    test_bmdma_teardown(qts);
}

/* Both reads cross the 128 KiB staging-buffer boundary. */
static void test_cdrom_dma_batched(gconstpointer opaque)
{
    bool raw = GPOINTER_TO_INT(opaque);
    const int nblocks = 70;
    const int sector_size = raw ? 2352 : ATAPI_BLOCK_SIZE;
    const size_t len = nblocks * sector_size;
    const size_t payload_len = nblocks * ATAPI_BLOCK_SIZE;
    g_autofree uint8_t *pattern = g_malloc(payload_len);
    g_autofree uint8_t *rx = g_malloc0(len);
    const size_t chunk = 4096;
    const size_t entries = DIV_ROUND_UP(len, chunk);
    g_autofree PrdtEntry *prdt = g_new0(PrdtEntry, entries);
    g_autofree uintptr_t *buffers = g_new(uintptr_t, entries);
    FILE *fh = fopen(tmp_path[0], "wb");
    QTestState *qts;

    g_assert_nonnull(fh);
    generate_pattern((char *)pattern, payload_len, ATAPI_BLOCK_SIZE);
    g_assert_cmpuint(fwrite(pattern, 1, payload_len, fh), ==, payload_len);
    fclose(fh);
    qts = ide_test_start(
        "-drive if=none,file=%s,media=cdrom,format=raw,id=sr0,index=0 "
        "-device ide-cd,drive=sr0,bus=ide.0", tmp_path[0]);
    qtest_irq_intercept_in(qts, "ioapic");

    for (size_t i = 0; i < entries; i++) {
        size_t bytes = MIN(chunk, len - i * chunk);

        buffers[i] = guest_alloc(&guest_malloc, chunk);
        prdt[i].addr = cpu_to_le32(buffers[i]);
        prdt[i].size = cpu_to_le32(bytes |
                                  (i == entries - 1 ? PRDT_EOT : 0));
    }
    g_assert_cmphex(send_dma_request(qts, CMD_PACKET, 0, nblocks, prdt,
                                    entries, raw ? send_scsi_cdb_read_cd :
                                                   send_scsi_cdb_read10),
                    ==, BM_STS_INTR);
    for (size_t i = 0; i < entries; i++) {
        qtest_memread(qts, buffers[i], rx + i * chunk,
                      MIN(chunk, len - i * chunk));
        guest_free(&guest_malloc, buffers[i]);
    }
    for (int i = 0; i < nblocks; i++) {
        const uint8_t *sector = rx + i * sector_size;

        if (raw) {
            g_assert_cmphex(sector[0], ==, 0);
            g_assert_cmphex(sector[1], ==, 0xff);
            g_assert_cmphex(sector[11], ==, 0);
            g_assert_cmphex(sector[15], ==, 1);
            sector += 16;
        }
        g_assert_cmpmem(sector, ATAPI_BLOCK_SIZE,
                        pattern + i * ATAPI_BLOCK_SIZE, ATAPI_BLOCK_SIZE);
    }
    test_bmdma_teardown(qts);
}

static void test_cdrom_dma_fault(bool no_busmaster)
{
    QTestState *qts;
    QPCIDevice *dev;
    QPCIBar bmdma_bar, ide_bar;
    uint8_t status;
    char pattern[ATAPI_BLOCK_SIZE] = { 0 };
    FILE *fh;
    uintptr_t guest_buf;
    PrdtEntry prdt[1];

    fh = fopen(tmp_path[0], "wb+");
    g_assert_nonnull(fh);
    g_assert_cmpuint(fwrite(pattern, 1, sizeof(pattern), fh),
                     ==, sizeof(pattern));
    fclose(fh);

    qts = ide_test_start(
        "-drive if=none,file=%s,media=cdrom,format=raw,id=sr0,index=0 "
        "-device ide-cd,drive=sr0,bus=ide.0", tmp_path[0]);
    qtest_irq_intercept_in(qts, "ioapic");

    if (no_busmaster) {
        guest_buf = guest_alloc(&guest_malloc, ATAPI_BLOCK_SIZE);
        prdt[0].addr = cpu_to_le32(guest_buf);
    } else {
        /* PC guest RAM is below this address; DMA must report a fault
         * instead of pretending the ATAPI data was transferred. */
        prdt[0].addr = cpu_to_le32(0xe0000000);
    }
    prdt[0].size = cpu_to_le32(ATAPI_BLOCK_SIZE | PRDT_EOT);

    dev = get_pci_device(qts, &bmdma_bar, &ide_bar);
    status = send_dma_request_dev(qts, dev, bmdma_bar, ide_bar,
                                  CMD_PACKET | (no_busmaster ? CMDF_NO_BM : 0),
                                  0, 1,
                                  prdt, ARRAY_SIZE(prdt),
                                  send_scsi_cdb_read10);
    g_assert_cmphex(status, ==, BM_STS_ERROR | BM_STS_INTR);
    assert_bit_set(qpci_io_readb(dev, ide_bar, reg_status), ERR);

    /*
     * Intel 290550-001, 2.3.4: a master abort by the bus-master function
     * sets PCISTS.MAS, cleared by writing one. With BME clear no PCI
     * cycle is started, so there is nothing to abort.
     */
    if (no_busmaster) {
        assert_bit_clear(qpci_config_readw(dev, PCI_STATUS),
                         PCI_STATUS_REC_MASTER_ABORT);
    } else {
        assert_bit_set(qpci_config_readw(dev, PCI_STATUS),
                       PCI_STATUS_REC_MASTER_ABORT);
        qpci_config_writew(dev, PCI_STATUS, PCI_STATUS_REC_MASTER_ABORT);
        assert_bit_clear(qpci_config_readw(dev, PCI_STATUS),
                         PCI_STATUS_REC_MASTER_ABORT);
    }

    free_pci_device(dev);
    test_bmdma_teardown(qts);
}

static void test_cdrom_dma_no_busmaster(void)
{
    test_cdrom_dma_fault(true);
}

static void test_cdrom_dma_bad_buffer(void)
{
    test_cdrom_dma_fault(false);
}

/*
 * Intel 290550-002, sections 2.3.1, 2.3.2 and 2.3.6.
 * The PC's legacy disk shortcut must retain the PIIX3 PCI identity.
 */
static void test_pc_hda_controller_identity(void)
{
    g_autofree char *disk = g_shell_quote(tmp_path[0]);
    QTestState *qts = qtest_initf("-M pc -nodefaults -snapshot -hda %s",
                                  disk);
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *bridge = qpci_device_find(bus, QPCI_DEVFN(IDE_PCI_DEV, 0));
    QPCIDevice *ide = qpci_device_find(bus, QPCI_DEVFN(IDE_PCI_DEV,
                                                     IDE_PCI_FUNC));
    uint32_t identity;

    g_assert_nonnull(bridge);
    g_assert_nonnull(ide);
    g_assert_cmphex(qpci_config_readl(bridge, PCI_VENDOR_ID), ==, 0x70008086);
    g_assert_cmphex(qpci_config_readl(ide, PCI_VENDOR_ID), ==, 0x70108086);

    identity = qpci_config_readl(ide, PCI_REVISION_ID);
    g_assert_cmphex(identity >> 8, ==, 0x010180);

    /* PCI identification and the compatibility-mode class are read-only. */
    qpci_config_writel(ide, PCI_VENDOR_ID, UINT32_MAX);
    qpci_config_writel(ide, PCI_REVISION_ID, UINT32_MAX);
    g_assert_cmphex(qpci_config_readl(ide, PCI_VENDOR_ID), ==, 0x70108086);
    g_assert_cmphex(qpci_config_readl(ide, PCI_REVISION_ID), ==, identity);

    qtest_system_reset(qts);
    g_assert_cmphex(qpci_config_readl(ide, PCI_VENDOR_ID), ==, 0x70108086);
    g_assert_cmphex(qpci_config_readl(ide, PCI_REVISION_ID), ==, identity);

    free_pci_device(ide);
    free_pci_device(bridge);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

/* Probe, assign and relocate the PIIX3 16-byte BMIBA I/O window. */
static void test_piix3_bmiba(void)
{
    QTestState *qts = qtest_init("-M pc -nodefaults");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(IDE_PCI_DEV,
                                                     IDE_PCI_FUNC));
    const uint16_t base = 0xc100, relocated = 0xc200;

    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readl(dev, PCI_BASE_ADDRESS_4), ==, 1);
    qpci_config_writew(dev, PCI_COMMAND, 0);
    qpci_config_writel(dev, PCI_BASE_ADDRESS_4, UINT32_MAX);
    g_assert_cmphex(qpci_config_readl(dev, PCI_BASE_ADDRESS_4), ==, 0xfff1);

    /* Reserved high address bits must not affect the decoded base. */
    qpci_config_writel(dev, PCI_BASE_ADDRESS_4, 0xabcdc10f);
    g_assert_cmphex(qpci_config_readl(dev, PCI_BASE_ADDRESS_4), ==, base | 1);
    g_assert_cmphex(qtest_inb(qts, base), ==, 0xff);
    qpci_config_writew(dev, PCI_COMMAND, PCI_COMMAND_IO);
    g_assert_cmphex(qtest_inb(qts, base), ==, 0);

    /* Both channels share the BAR but keep independent register state. */
    qtest_outb(qts, base, BM_CMD_WRITE);
    qtest_outl(qts, base + 4, 0x1234567b);
    qtest_outl(qts, base + 12, 0x87654323);
    g_assert_cmphex(qtest_inb(qts, base), ==, BM_CMD_WRITE);
    g_assert_cmphex(qtest_inb(qts, base + 8), ==, 0);
    g_assert_cmphex(qtest_inl(qts, base + 4), ==, 0x12345678);
    g_assert_cmphex(qtest_inl(qts, base + 12), ==, 0x87654320);

    qpci_config_writel(dev, PCI_BASE_ADDRESS_4, relocated);
    g_assert_cmphex(qtest_inb(qts, base), ==, 0xff);
    g_assert_cmphex(qtest_inb(qts, relocated), ==, BM_CMD_WRITE);
    g_assert_cmphex(qtest_inl(qts, relocated + 12), ==, 0x87654320);
    qpci_config_writew(dev, PCI_COMMAND, PCI_COMMAND_MASTER);
    g_assert_cmphex(qtest_inb(qts, relocated), ==, 0xff);

    qtest_system_reset(qts);
    g_assert_cmphex(qpci_config_readl(dev, PCI_BASE_ADDRESS_4), ==, 1);
    g_assert_cmphex(qpci_config_readw(dev, PCI_COMMAND) &
                    (PCI_COMMAND_IO | PCI_COMMAND_MASTER), ==, 0);
    g_assert_cmphex(qtest_inb(qts, relocated), ==, 0xff);

    free_pci_device(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

/*
 * A device may request DMA before the host arms its bus master.
 * Reset must withdraw that request, not leave a stale callback.
 */
static void test_piix3_dmarq_reset(gconstpointer opaque)
{
    bool system_reset = GPOINTER_TO_INT(opaque);
    QTestState *qts = ide_test_start(
        "-nodefaults -drive if=ide,format=raw,file.driver=null-co,"
        "file.size=1048576,file.read-zeroes=on");
    QPCIBar bm, ide;
    QPCIDevice *dev = get_pci_device(qts, &bm, &ide);
    uint64_t table_alloc = guest_alloc(&guest_malloc, 8192);
    uint64_t table = (table_alloc + 4095) & ~UINT64_C(4095);
    uint64_t data_alloc = guest_alloc(&guest_malloc, 65536 + 512);
    uint64_t data = (data_alloc + 65535) & ~UINT64_C(65535);
    PrdtEntry prdt = {
        .addr = cpu_to_le32(data),
        .size = cpu_to_le32(512 | PRDT_EOT),
    };
    uint8_t initial[512], actual[512], zero[512] = { 0 };
    int64_t deadline;
    uint8_t status;

    memset(initial, 0xa5, sizeof(initial));
    qtest_memwrite(qts, table, &prdt, sizeof(prdt));
    qtest_memwrite(qts, data, initial, sizeof(initial));
    qpci_io_writeb(dev, bm, bmreg_cmd, 0);
    qpci_io_writel(dev, bm, bmreg_prdt, table);
    qpci_io_writeb(dev, ide, reg_device, LBA);
    qpci_io_writeb(dev, ide, reg_nsectors, 1);
    qpci_io_writeb(dev, ide, reg_lba_low, 0);
    qpci_io_writeb(dev, ide, reg_lba_middle, 0);
    qpci_io_writeb(dev, ide, reg_lba_high, 0);
    qpci_io_writeb(dev, ide, reg_command, CMD_READ_DMA);
    assert_bit_set(qtest_inb(qts, 0x3f6), DRQ);
    assert_bit_clear(qpci_io_readb(dev, bm, bmreg_status), BM_STS_ACTIVE);

    if (system_reset) {
        qtest_system_reset(qts);
        free_pci_device(dev);
        dev = get_pci_device(qts, &bm, &ide);
    } else {
        qtest_outb(qts, 0x3f6, IDE_CTRL_RESET);
        qtest_clock_step(qts, 5000);
        qtest_outb(qts, 0x3f6, 0);
        qtest_clock_step(qts, 2000000);
    }

    /* Reinitialize the PRDT, then arm without a new ATA command. */
    qtest_memwrite(qts, table, &prdt, sizeof(prdt));
    qtest_memwrite(qts, data, initial, sizeof(initial));
    qpci_io_writeb(dev, bm, bmreg_status, BM_STS_INTR | BM_STS_ERROR);
    qpci_io_writel(dev, bm, bmreg_prdt, table);
    qpci_io_writeb(dev, bm, bmreg_cmd, BM_CMD_START | BM_CMD_WRITE);
    qtest_clock_step(qts, 2000000);
    g_assert_cmphex(qpci_io_readb(dev, bm, bmreg_status), ==, BM_STS_ACTIVE);
    qtest_memread(qts, data, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), initial, sizeof(initial));

    /* A fresh request must still work with the bus master already armed. */
    qpci_io_writeb(dev, ide, reg_device, LBA);
    qpci_io_writeb(dev, ide, reg_nsectors, 1);
    qpci_io_writeb(dev, ide, reg_lba_low, 0);
    qpci_io_writeb(dev, ide, reg_lba_middle, 0);
    qpci_io_writeb(dev, ide, reg_lba_high, 0);
    qpci_io_writeb(dev, ide, reg_command, CMD_READ_DMA);
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        status = qpci_io_readb(dev, bm, bmreg_status);
        g_assert_cmpint(g_get_monotonic_time(), <, deadline);
    } while ((status & (BM_STS_ACTIVE | BM_STS_INTR)) == BM_STS_ACTIVE);
    g_assert_cmphex(status, ==, BM_STS_INTR);
    qtest_memread(qts, data, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), zero, sizeof(zero));

    qpci_io_writeb(dev, bm, bmreg_cmd, 0);
    guest_free(&guest_malloc, data_alloc);
    guest_free(&guest_malloc, table_alloc);
    free_pci_device(dev);
    ide_test_quit(qts);
}

/*
 * DOS-style CHS sector reads use PIO. A stopped backend read must resume
 * on the original device even if the other drive is now selected.
 */
static void test_piix3_pio_retry_owner(void)
{
    QTestState *qts;
    QPCIBar bm, ide;
    QPCIDevice *dev;
    int64_t deadline;

    /* Do not consume the injected error on the geometry probe at LBA 0. */
    g_assert_true(g_file_set_contents(debug_path,
        "[inject-error]\n"
        "event = \"read_aio\"\n"
        "errno = \"5\"\n"
        "sector = \"1\"\n"
        "once = \"on\"\n", -1, NULL));
    qts = ide_test_start(
        "-nodefaults "
        "-drive if=ide,index=0,format=raw,file.driver=null-co,"
        "file.size=1048576,file.read-zeroes=on "
        "-drive if=ide,index=1,file=blkdebug:%s:%s,format=raw,"
        "rerror=stop", debug_path, tmp_path[1]);
    dev = get_pci_device(qts, &bm, &ide);
    qtest_irq_intercept_in(qts, "ioapic");

    /* Read two sectors at cylinder 0, head 0, sector 2 on device 1. */
    qpci_io_writeb(dev, ide, reg_device, 0xa0 | DEV);
    qpci_io_writeb(dev, ide, reg_nsectors, 2);
    qpci_io_writeb(dev, ide, reg_lba_low, 2);
    qpci_io_writeb(dev, ide, reg_lba_middle, 0);
    qpci_io_writeb(dev, ide, reg_lba_high, 0);
    qpci_io_writeb(dev, ide, reg_command, 0x20);
    qtest_qmp_eventwait(qts, "STOP");

    /* Change only device selection while the failed command is paused. */
    qpci_io_writeb(dev, ide, reg_device, 0xa0);
    g_assert_cmphex(qpci_io_readb(dev, ide, reg_device) & DEV, ==, 0);
    qtest_qmp_assert_success(qts, "{'execute':'cont'}");

    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (!qtest_get_irq(qts, IDE_PRIMARY_IRQ)) {
        qtest_inb(qts, IDE_BASE2);
        g_assert_cmpint(g_get_monotonic_time(), <, deadline);
    }
    assert_bit_clear(qtest_inb(qts, IDE_BASE2), BSY | DRQ | ERR);

    qpci_io_writeb(dev, ide, reg_device, 0xa0 | DEV);
    for (unsigned phase = 0; phase < 2; phase++) {
        uint8_t status;

        deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
        do {
            status = qtest_inb(qts, IDE_BASE2);
            g_assert_cmpint(g_get_monotonic_time(), <, deadline);
        } while (status & BSY);
        assert_bit_set(status, DRDY | DRQ);
        assert_bit_clear(status, DF | ERR);
        assert_bit_set(qpci_io_readb(dev, ide, reg_status), DRQ);
        for (unsigned word = 0; word < 256; word++) {
            qpci_io_readw(dev, ide, reg_data);
        }
    }
    assert_bit_clear(qtest_inb(qts, IDE_BASE2), BSY | DRQ | ERR);
    g_assert_cmphex(qpci_io_readb(dev, ide, reg_nsectors), ==, 0);
    g_assert_cmphex(qpci_io_readb(dev, ide, reg_lba_low), ==, 4);

    free_pci_device(dev);
    ide_test_quit(qts);
}

/* Wait for a PIO data phase or command completion, without acknowledging IRQ. */
static void mixed_pio_wait(QTestState *qts, unsigned alt, bool drq)
{
    int64_t deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;

    for (;;) {
        uint8_t status = qtest_inb(qts, alt);
        if (!(status & BSY)) {
            assert_bit_clear(status, ERR | DF);
            if (!!(status & DRQ) == drq) {
                return;
            }
        }
        g_assert_cmpint(g_get_monotonic_time(), <, deadline);
        nsleep(qts, 400);
    }
}

static void mixed_pio_command(QTestState *qts, unsigned base,
                              unsigned unit, unsigned lba, unsigned cmd)
{
    qtest_outb(qts, base + reg_device, 0xe0 | (unit << 4));
    qtest_outb(qts, base + reg_nsectors, 1);
    qtest_outb(qts, base + reg_lba_low, lba);
    qtest_outb(qts, base + reg_lba_middle, 0);
    qtest_outb(qts, base + reg_lba_high, 0);
    qtest_outb(qts, base + reg_command, cmd);
}

/* Mix word and dword transfers at offset two of the internal PIO buffer. */
static void test_piix_mixed_pio(gconstpointer opaque)
{
    bool piix4 = GPOINTER_TO_INT(opaque);
    g_autoptr(GString) args = g_string_new(piix4 ?
        "-M pc,x-south-bridge=piix4-isa -nodefaults -snapshot" :
        "-M pc -nodefaults -snapshot");
    char *paths[4] = { NULL };
    uint8_t data[512];
    QTestState *qts;

    for (unsigned slot = 0; slot < ARRAY_SIZE(paths); slot++) {
        int fd = g_file_open_tmp("qemu-pata-mixed-XXXXXX", &paths[slot], NULL);
        g_autofree char *quoted = NULL;

        g_assert_cmpint(fd, >=, 0);
        g_assert_cmpint(ftruncate(fd, 16 * 1024 * 1024), ==, 0);
        for (unsigned i = 0; i < 256; i++) {
            stw_le_p(data + 2 * i, 0x1000 * (slot + 1) + i);
        }
        g_assert_cmpint(write(fd, data, sizeof(data)), ==, sizeof(data));
        close(fd);
        quoted = g_shell_quote(paths[slot]);
        g_string_append_printf(args, " -drive if=ide,index=%u,format=raw,file=%s",
                               slot, quoted);
    }
    qts = qtest_init(args->str);
    for (unsigned slot = 0; slot < ARRAY_SIZE(paths); slot++) {
        unsigned base = slot < 2 ? 0x1f0 : 0x170;
        unsigned alt = slot < 2 ? 0x3f6 : 0x376;
        unsigned marker = 0x1000 * (slot + 1);

        mixed_pio_command(qts, base, slot & 1, 0, 0x20);
        mixed_pio_wait(qts, alt, true);
        g_assert_cmphex(qtest_inw(qts, base), ==, marker);
        for (unsigned i = 1; i < 255; i += 2) {
            uint32_t expected = (marker + i) | ((marker + i + 1) << 16);
            assert_bit_set(qtest_inb(qts, alt), DRQ);
            g_assert_cmphex(qtest_inl(qts, base), ==, expected);
        }
        g_assert_cmphex(qtest_inw(qts, base), ==, marker + 255);
        mixed_pio_wait(qts, alt, false);
        qtest_inb(qts, base + reg_status);

        /* Round-trip a distinct pattern in disposable snapshot sector one. */
        marker += 0x800;
        mixed_pio_command(qts, base, slot & 1, 1, 0x30);
        mixed_pio_wait(qts, alt, true);
        qtest_outw(qts, base, marker);
        for (unsigned i = 1; i < 255; i += 2) {
            qtest_outl(qts, base, (marker + i) | ((marker + i + 1) << 16));
        }
        qtest_outw(qts, base, marker + 255);
        mixed_pio_wait(qts, alt, false);
        qtest_inb(qts, base + reg_status);
        mixed_pio_command(qts, base, slot & 1, 1, 0x20);
        mixed_pio_wait(qts, alt, true);
        for (unsigned i = 0; i < 256; i++) {
            g_assert_cmphex(qtest_inw(qts, base), ==, marker + i);
        }
        mixed_pio_wait(qts, alt, false);
        qtest_inb(qts, base + reg_status);
    }
    qtest_quit(qts);
    for (unsigned slot = 0; slot < ARRAY_SIZE(paths); slot++) {
        unlink(paths[slot]);
        g_free(paths[slot]);
    }
}

static void test_piix_channel_decode(gconstpointer opaque)
{
    bool piix4 = GPOINTER_TO_INT(opaque);
    QTestState *qts = qtest_initf("-M pc%s -nodefaults "
                                 "-global %s.strict-decode=on "
                                 "-drive if=ide,index=0,format=raw,"
                                 "file.driver=null-co,file.size=1048576 "
                                 "-drive if=ide,index=2,format=raw,"
                                 "file.driver=null-co,file.size=1048576",
                                 piix4 ? ",x-south-bridge=piix4-isa" : "",
                                 piix4 ? "piix4-ide" : "piix3-ide");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(IDE_PCI_DEV,
                                                     IDE_PCI_FUNC));
    static const uint16_t status[] = { 0x1f7, 0x177 };
    static const uint16_t alt[] = { 0x3f6, 0x376 };

    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readw(dev, PCI_DEVICE_ID), ==,
                    piix4 ? PCI_DEVICE_ID_INTEL_82371AB :
                            PCI_DEVICE_ID_INTEL_82371SB_1);
    for (unsigned io = 0; io < 2; io++) {
        qpci_config_writew(dev, PCI_COMMAND, io ? PCI_COMMAND_IO : 0);
        for (unsigned mask = 0; mask < 4; mask++) {
            /* Byte writes exercise the IDETIM high-byte enable bits. */
            qpci_config_writeb(dev, 0x41, mask & 1 ? 0x80 : 0);
            qpci_config_writeb(dev, 0x43, mask & 2 ? 0x80 : 0);
            for (unsigned ch = 0; ch < 2; ch++) {
                bool enabled = io && (mask & (1U << ch));

                if (enabled) {
                    g_assert_cmphex(qtest_inb(qts, status[ch]), !=, 0xff);
                    g_assert_cmphex(qtest_inb(qts, alt[ch]), !=, 0xff);
                } else {
                    g_assert_cmphex(qtest_inb(qts, status[ch]), ==, 0xff);
                    g_assert_cmphex(qtest_inb(qts, alt[ch]), ==, 0xff);
                }
            }
        }
    }

    /* Reset from enabled state, then ensure a word write restores decode. */
    qtest_system_reset(qts);
    for (unsigned ch = 0; ch < 2; ch++) {
        g_assert_cmphex(qtest_inb(qts, status[ch]), ==, 0xff);
        g_assert_cmphex(qtest_inb(qts, alt[ch]), ==, 0xff);
    }
    qpci_config_writew(dev, PCI_COMMAND, PCI_COMMAND_IO);
    qpci_config_writew(dev, 0x40, 0x8000);
    g_assert_cmphex(qtest_inb(qts, status[0]), !=, 0xff);
    g_assert_cmphex(qtest_inb(qts, status[1]), ==, 0xff);
    qpci_config_writew(dev, 0x42, 0x8000);
    g_assert_cmphex(qtest_inb(qts, status[1]), !=, 0xff);
    free_pci_device(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_piix3_timing_registers(void)
{
    QTestState *qts = qtest_init("-M pc -nodefaults");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(IDE_PCI_DEV,
                                                     IDE_PCI_FUNC));

    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readw(dev, PCI_DEVICE_ID), ==,
                    PCI_DEVICE_ID_INTEL_82371SB_1);

    for (unsigned reg = 0x40; reg < PCI_CFG_SPACE_SIZE; reg += 4) {
        g_assert_cmphex(qpci_config_readl(dev, reg), ==, 0);
        qpci_config_writel(dev, reg, UINT32_MAX);
    }

    g_assert_cmphex(qpci_config_readl(dev, 0x40), ==, 0xf3fff3ff);
    g_assert_cmphex(qpci_config_readl(dev, 0x44), ==, 0x000000ff);
    for (unsigned reg = 0x48; reg < PCI_CFG_SPACE_SIZE; reg += 4) {
        g_assert_cmphex(qpci_config_readl(dev, reg), ==, 0);
    }

    /* Program different master timings and separate slave banks. */
    qpci_config_writew(dev, 0x40, 0xc000);
    qpci_config_writew(dev, 0x42, 0xe303);
    qpci_config_writeb(dev, 0x44, 0xb0);
    g_assert_cmphex(qpci_config_readl(dev, 0x40), ==, 0xe303c000);
    g_assert_cmphex(qpci_config_readb(dev, 0x44), ==, 0xb0);

    /* A byte update to one slave bank must not change either IDETIM. */
    qpci_config_writeb(dev, 0x44, 0xb9);
    g_assert_cmphex(qpci_config_readb(dev, 0x44), ==, 0xb9);
    g_assert_cmphex(qpci_config_readl(dev, 0x40), ==, 0xe303c000);

    qtest_system_reset(qts);
    for (unsigned reg = 0x40; reg < PCI_CFG_SPACE_SIZE; reg += 4) {
        g_assert_cmphex(qpci_config_readl(dev, reg), ==, 0);
    }

    free_pci_device(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_piix3_reserved_compat(void)
{
    QTestState *qts = qtest_init("-M pc -nodefaults "
                                "-global piix3-ide.strict-timing-regs=off "
                                "-global piix3-ide.strict-decode=off");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(IDE_PCI_DEV,
                                                     IDE_PCI_FUNC));

    g_assert_nonnull(dev);
    /* Keep the legacy generic configuration storage policy when requested. */
    qpci_config_writel(dev, 0x4c, 0x12345678);
    g_assert_cmphex(qpci_config_readl(dev, 0x4c), ==, 0x12345678);
    qpci_config_writel(dev, 0xfc, 0x87654321);
    g_assert_cmphex(qpci_config_readl(dev, 0xfc), ==, 0x87654321);

    free_pci_device(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

/*
 * A DWORD-aligned PRDT may start at a nonzero page offset. PIIX3
 * must not fetch a descriptor that crosses the documented boundary.
 */
static void test_piix3_prdt_boundary(void)
{
    static const struct {
        unsigned offset;
        unsigned entries;
        uint8_t expected;
    } cases[] = {
        { 0xff8, 1, BM_STS_INTR },
        { 0xffc, 1, 0 },
        { 0xff0, 2, BM_STS_INTR },
        { 0xff8, 2, 0 },
        { 0xff8, 1, BM_STS_INTR },
    };
    QTestState *qts = ide_test_start(
        "-nodefaults -drive if=ide,format=raw,file.driver=null-co,"
        "file.size=16777216,file.read-zeroes=on");
    QPCIBar bm, ide;
    QPCIDevice *dev = get_pci_device(qts, &bm, &ide);
    uint64_t table_alloc = guest_alloc(&guest_malloc, 3 * 4096);
    uint64_t data_alloc = guest_alloc(&guest_malloc, 65536 + 512);
    uint64_t page = (table_alloc + 4095) & ~UINT64_C(4095);
    uint64_t data = (data_alloc + 65535) & ~UINT64_C(65535);
    uint8_t initial[512], actual[512], zero[512] = { 0 };

    qtest_irq_intercept_in(qts, "ioapic");
    memset(initial, 0xa5, sizeof(initial));
    for (unsigned i = 0; i < G_N_ELEMENTS(cases); i++) {
        uint64_t table = page + cases[i].offset;
        unsigned entries = cases[i].entries;
        PrdtEntry prdt[2] = {
            { cpu_to_le32(data),
              cpu_to_le32(entries == 1 ? 512 | PRDT_EOT : 256) },
            { cpu_to_le32(data + 256), cpu_to_le32(256 | PRDT_EOT) },
        };
        int64_t deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
        uint8_t status;

        qtest_memwrite(qts, table, prdt, entries * sizeof(prdt[0]));
        qtest_memwrite(qts, data, initial, sizeof(initial));
        qpci_io_writeb(dev, bm, bmreg_cmd, 0);
        qpci_io_writeb(dev, bm, bmreg_status, BM_STS_INTR | BM_STS_ERROR);
        qpci_io_writel(dev, bm, bmreg_prdt, table);
        qpci_io_writeb(dev, ide, reg_device, LBA);
        qpci_io_writeb(dev, ide, reg_nsectors, 1);
        qpci_io_writeb(dev, ide, reg_lba_low, 0);
        qpci_io_writeb(dev, ide, reg_lba_middle, 0);
        qpci_io_writeb(dev, ide, reg_lba_high, 0);
        qpci_io_writeb(dev, ide, reg_command, CMD_READ_DMA);
        qpci_io_writeb(dev, bm, bmreg_cmd, BM_CMD_START | BM_CMD_WRITE);
        do {
            status = qpci_io_readb(dev, bm, bmreg_status);
            g_assert_cmpint(g_get_monotonic_time(), <, deadline);
        } while ((status & (BM_STS_ACTIVE | BM_STS_INTR)) == BM_STS_ACTIVE);

        g_assert_cmphex(status, ==, cases[i].expected);
        g_assert_cmpint(qtest_get_irq(qts, IDE_PRIMARY_IRQ), ==,
                        !!(status & BM_STS_INTR));
        qtest_inb(qts, IDE_BASE + reg_status);
        qpci_io_writeb(dev, bm, bmreg_cmd, 0);
        qtest_memread(qts, data, actual, sizeof(actual));
        g_assert_cmpmem(actual, sizeof(actual),
                        cases[i].expected ? zero : initial, sizeof(actual));
    }
    guest_free(&guest_malloc, data_alloc);
    guest_free(&guest_malloc, table_alloc);
    free_pci_device(dev);
    ide_test_quit(qts);
}

/* PIIX3 PRD data regions, independently of the PRDT table boundary. */
static void test_piix3_prd_region(void)
{
    static const struct {
        unsigned offset;
        uint32_t length;
        bool split;
        bool valid;
    } cases[] = {
        { 0xfe00, 512, false, true },
        { 0xff00, 512, false, false },
        { 0xff00, 256, true, true },
        { 0x0001, 512, false, false },
        { 0x0200, 0, false, false },
    };
    QTestState *qts = test_bmdma_setup();
    QPCIBar bm, ide;
    QPCIDevice *dev = get_pci_device(qts, &bm, &ide);
    uint64_t allocation = guest_alloc(&guest_malloc, 2 * 65536 + 512);
    uint64_t base = (allocation + 65535) & ~UINT64_C(65535);
    uint8_t pattern[512], initial[512], actual[512];
    PrdtEntry good = { cpu_to_le32(base), cpu_to_le32(512 | PRDT_EOT) };

    memset(pattern, 0x5a, sizeof(pattern));
    memset(initial, 0xa5, sizeof(initial));
    qtest_memwrite(qts, base, pattern, sizeof(pattern));
    g_assert_cmphex(send_dma_request_dev(qts, dev, bm, ide, CMD_WRITE_DMA,
                       0, 1, &good, 1, NULL), ==, BM_STS_INTR);

    for (unsigned i = 0; i < G_N_ELEMENTS(cases); i++) {
        uint64_t addr = base + cases[i].offset;
        PrdtEntry prdt[2] = {
            { cpu_to_le32(addr),
              cpu_to_le32(cases[i].length | (cases[i].split ? 0 : PRDT_EOT)) },
            { cpu_to_le32(addr + 256), cpu_to_le32(256 | PRDT_EOT) },
        };
        unsigned entries = cases[i].split ? 2 : 1;
        uint8_t status;

        /* Invalid memory regions cannot alter the DMA destination. */
        qpci_io_writeb(dev, bm, bmreg_status, BM_STS_ERROR | BM_STS_INTR);
        qtest_memwrite(qts, addr, initial, sizeof(initial));
        status = send_dma_request_dev(qts, dev, bm, ide, CMD_READ_DMA,
                                     0, 1, prdt, entries, NULL);
        g_assert_cmphex(status, ==, cases[i].valid ? BM_STS_INTR :
                        BM_STS_INTR | BM_STS_ERROR);
        g_assert_cmphex(qpci_io_readb(dev, ide, reg_status) & ERR, ==,
                        cases[i].valid ? 0 : ERR);
        qtest_memread(qts, addr, actual, sizeof(actual));
        g_assert_cmpmem(actual, sizeof(actual),
                        cases[i].valid ? pattern : initial, sizeof(actual));

        if (!cases[i].valid) {
            /* The failed WRITE must not touch the disk either. */
            qpci_io_writeb(dev, bm, bmreg_status, BM_STS_ERROR | BM_STS_INTR);
            status = send_dma_request_dev(qts, dev, bm, ide, CMD_WRITE_DMA,
                                         0, 1, prdt, entries, NULL);
            g_assert_cmphex(status, ==, BM_STS_INTR | BM_STS_ERROR);
            assert_bit_set(qpci_io_readb(dev, ide, reg_status), ERR);
            qpci_io_writeb(dev, bm, bmreg_status, BM_STS_ERROR | BM_STS_INTR);
            g_assert_cmphex(send_dma_request_dev(qts, dev, bm, ide,
                               CMD_READ_DMA, 0, 1, &good, 1, NULL),
                            ==, BM_STS_INTR);
            qtest_memread(qts, base, actual, sizeof(actual));
            g_assert_cmpmem(actual, sizeof(actual), pattern, sizeof(pattern));
        }
        assert_bit_clear(qpci_config_readw(dev, PCI_STATUS),
                         PCI_STATUS_REC_MASTER_ABORT |
                         PCI_STATUS_REC_TARGET_ABORT);
    }
    guest_free(&guest_malloc, allocation);
    free_pci_device(dev);
    test_bmdma_teardown(qts);
}

static void test_piix4_long_prdt(void)
{
    enum { ENTRIES = 513, SECTORS = 129, BYTES = SECTORS * 512 };
    QTestState *qts = qtest_initf("-M pc,x-south-bridge=piix4-isa "
                                 "-nodefaults -snapshot "
                                 "-drive file=%s,if=ide,format=raw",
                                 tmp_path[0]);
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(IDE_PCI_DEV,
                                                     IDE_PCI_FUNC));
    QPCIBar bm, ide;
    g_autofree PrdtEntry *prdt = g_new0(PrdtEntry, ENTRIES);
    g_autofree uint8_t *expected = g_malloc(BYTES);
    g_autofree uint8_t *actual = g_malloc0(BYTES);
    uint64_t table, data, table_alloc, data_alloc;

    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readw(dev, PCI_DEVICE_ID), ==,
                    PCI_DEVICE_ID_INTEL_82371AB);
    bm = qpci_iomap(dev, 4, NULL);
    ide = qpci_legacy_iomap(dev, IDE_BASE);
    qpci_device_enable(dev);
    qtest_irq_intercept_in(qts, "ioapic");
    pc_alloc_init(&guest_malloc, qts, 0);

    /* Align the table and data so neither crosses a forbidden boundary. */
    table_alloc = guest_alloc(&guest_malloc, 65536 + ENTRIES * sizeof(*prdt));
    data_alloc = guest_alloc(&guest_malloc, 65536 + BYTES);
    table = (table_alloc + 65535) & ~UINT64_C(65535);
    data = (data_alloc + 65535) & ~UINT64_C(65535);
    for (unsigned i = 0; i < ENTRIES; i++) {
        prdt[i].addr = cpu_to_le32(data + i * 128);
        prdt[i].size = cpu_to_le32(i == ENTRIES - 1 ? 512 | PRDT_EOT : 128);
    }
    for (unsigned i = 0; i < BYTES; i++) {
        expected[i] = i ^ (i >> 8) ^ (i >> 16);
    }
    qtest_memwrite(qts, table, prdt, ENTRIES * sizeof(*prdt));
    qtest_memwrite(qts, data, expected, BYTES);

    /* Write and read all 129 sectors, including the 513th descriptor. */
    for (unsigned read = 0; read < 2; read++) {
        qpci_io_writeb(dev, bm, bmreg_cmd, 0);
        qpci_io_writeb(dev, bm, bmreg_status, BM_STS_INTR | BM_STS_ERROR);
        qpci_io_writel(dev, bm, bmreg_prdt, table);
        qpci_io_writeb(dev, ide, reg_device, LBA);
        qpci_io_writeb(dev, ide, reg_nsectors, SECTORS);
        qpci_io_writeb(dev, ide, reg_lba_low, 0);
        qpci_io_writeb(dev, ide, reg_lba_middle, 0);
        qpci_io_writeb(dev, ide, reg_lba_high, 0);
        qpci_io_writeb(dev, ide, reg_command,
                       read ? CMD_READ_DMA : CMD_WRITE_DMA);
        qpci_io_writeb(dev, bm, bmreg_cmd,
                       BM_CMD_START | (read ? BM_CMD_WRITE : 0));
        g_assert_cmphex(wait_dma_completion(qts, dev, bm, ide), ==,
                        BM_STS_INTR);
        if (!read) {
            qtest_memwrite(qts, data, actual, BYTES);
        }
    }
    qtest_memread(qts, data, actual, BYTES);
    g_assert_cmpmem(actual, BYTES, expected, BYTES);

    guest_free(&guest_malloc, data_alloc);
    guest_free(&guest_malloc, table_alloc);
    alloc_destroy(&guest_malloc);
    free_pci_device(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void test_piix4_timing_registers(void)
{
    QTestState *qts = qtest_init("-M pc,x-south-bridge=piix4-isa "
                                "-global piix4-ide.strict-timing-regs=on");
    QPCIBus *bus = qpci_new_pc(qts, NULL);
    QPCIDevice *dev = qpci_device_find(bus, QPCI_DEVFN(IDE_PCI_DEV,
                                                     IDE_PCI_FUNC));

    g_assert_nonnull(dev);
    g_assert_cmphex(qpci_config_readw(dev, PCI_VENDOR_ID), ==,
                    PCI_VENDOR_ID_INTEL);
    g_assert_cmphex(qpci_config_readw(dev, PCI_DEVICE_ID), ==,
                    PCI_DEVICE_ID_INTEL_82371AB);

    for (unsigned reg = 0x40; reg < 0x4c; reg += 4) {
        g_assert_cmphex(qpci_config_readl(dev, reg), ==, 0);
        qpci_config_writel(dev, reg, UINT32_MAX);
    }

    g_assert_cmphex(qpci_config_readl(dev, 0x40), ==, 0xf3fff3ff);
    g_assert_cmphex(qpci_config_readl(dev, 0x44), ==, 0x000000ff);
    g_assert_cmphex(qpci_config_readl(dev, 0x48), ==, 0x3333000f);

    /* Per-drive UDMA control and timings are independently writable. */
    qpci_config_writeb(dev, 0x48, 0x05);
    qpci_config_writew(dev, 0x4a, 0x1201);
    g_assert_cmphex(qpci_config_readl(dev, 0x48), ==, 0x12010005);

    qtest_system_reset(qts);
    for (unsigned reg = 0x40; reg < 0x4c; reg += 4) {
        g_assert_cmphex(qpci_config_readl(dev, reg), ==, 0);
    }

    free_pci_device(dev);
    qpci_free_pc(bus);
    qtest_quit(qts);
}

static void assert_single_legacy_drive_pair(const char *tree,
                                            const char *hd_model,
                                            const char *cd_model)
{
    g_autofree char *hd_pattern = g_strdup_printf("dev: %s,", hd_model);
    g_autofree char *cd_pattern = g_strdup_printf("dev: %s,", cd_model);
    g_autoptr(GRegex) hd = g_regex_new(hd_pattern, 0, 0, NULL);
    g_autoptr(GRegex) cd = g_regex_new(cd_pattern, 0, 0, NULL);
    g_auto(GStrv) hd_parts = g_regex_split(hd, tree, 0);
    g_auto(GStrv) cd_parts = g_regex_split(cd, tree, 0);

    g_assert_cmpuint(g_strv_length(hd_parts), ==, 2);
    g_assert_cmpuint(g_strv_length(cd_parts), ==, 2);
}

static void test_piix4_onboard_drive_pair(void)
{
    g_autofree char *disk = g_shell_quote(tmp_path[0]);
    g_autofree char *cd = g_shell_quote(tmp_path[1]);
    QTestState *qts = qtest_initf("-M pc,x-south-bridge=piix4-isa "
                                  "-nodefaults -snapshot -hda %s -cdrom %s",
                                  disk, cd);
    g_autofree char *tree = qtest_hmp(qts, "info qtree");

    assert_single_legacy_drive_pair(tree, "ide-hd", "toshiba-xm-6202b");
    qtest_quit(qts);
}

static void test_legacy_drive_controller(gconstpointer opaque)
{
    const char *model = opaque;
    const bool sata = !strcmp(model, "ich9-ahci");
    g_autofree char *disk = g_shell_quote(tmp_path[0]);
    g_autofree char *cd = g_shell_quote(tmp_path[1]);
    QTestState *qts;
    g_autofree char *tree = NULL;

    /*
     * The machine has no default SATA controller. Shortcuts must survive
     * board initialization and attach only to the explicit controller.
     * Put the selector last to check option-order independence.
     */
    qts = qtest_initf("-M q35,sata=off -nodefaults -snapshot "
                      "-cdrom %s -hda %s -device %s,id=alt "
                      "-legacy-drive-controller alt", cd, disk, model);
    tree = qtest_hmp(qts, "info qtree");
    assert_single_legacy_drive_pair(tree, "ide-hd", "ide-cd");
    g_assert_true(g_regex_match_simple(
        "bus: alt\\.0\\s+type IDE\\s+dev: ide-hd,", tree, 0, 0));
    g_assert_true(g_regex_match_simple(
        sata ? "bus: alt\\.2\\s+type IDE\\s+dev: ide-cd,"
             : "bus: alt\\.1\\s+type IDE\\s+dev: ide-cd,",
        tree, 0, 0));
    qtest_quit(qts);
}

/* Optional AHCI must never claim ordinary legacy PC drive shortcuts. */
static void test_pc_storage_routing(gconstpointer opaque)
{
    bool sata = GPOINTER_TO_INT(opaque);
    g_autofree char *disk = g_shell_quote(tmp_path[0]);
    g_autofree char *cd = g_shell_quote(tmp_path[1]);
    QTestState *qts = qtest_initf(
        "-M pc,ide=on,sata=%s -nodefaults -snapshot -hda %s -cdrom %s",
        sata ? "on" : "off", disk, cd);
    g_autofree char *tree = qtest_hmp(qts, "info qtree");

    assert_single_legacy_drive_pair(tree, "ide-hd", "toshiba-xm-6202b");
    g_assert_nonnull(strstr(tree, "dev: piix3-ide,"));
    g_assert_cmpint(!!strstr(tree, "dev: ich9-ahci,"), ==, sata);
    /* The two-unit PIIX buses, not pc-sata.N, own the legacy pair. */
    g_assert_true(g_regex_match_simple(
        "bus: ide\\.0\\s+type IDE\\s+dev: ide-hd,", tree, 0, 0));
    g_assert_true(g_regex_match_simple(
        "bus: ide\\.1\\s+type IDE\\s+dev: toshiba-xm-6202b,", tree, 0, 0));
    qtest_quit(qts);
}

static void test_pc_storage_explicit_sata(void)
{
    g_autofree char *disk = g_shell_quote(tmp_path[0]);
    g_autofree char *cd = g_shell_quote(tmp_path[1]);
    QTestState *qts = qtest_initf(
        "-M pc,ide=off,sata=on -nodefaults -snapshot -hda %s -cdrom %s "
        "-legacy-drive-controller pc-sata", disk, cd);
    g_autofree char *tree = qtest_hmp(qts, "info qtree");

    assert_single_legacy_drive_pair(tree, "ide-hd", "ide-cd");
    g_assert_null(strstr(tree, "dev: piix3-ide,"));
    g_assert_true(g_regex_match_simple(
        "bus: pc-sata\\.0\\s+type IDE\\s+dev: ide-hd,", tree, 0, 0));
    g_assert_true(g_regex_match_simple(
        "bus: pc-sata\\.2\\s+type IDE\\s+dev: ide-cd,", tree, 0, 0));
    qtest_quit(qts);
}

static void test_pc_storage_disabled(gconstpointer opaque)
{
    bool q35 = GPOINTER_TO_INT(opaque);
    if (g_test_subprocess()) {
        g_autofree char *disk = g_shell_quote(tmp_path[0]);
        QTestState *qts = qtest_initf(
            "-M %s -nodefaults -snapshot -hda %s",
            q35 ? "q35,sata=off" : "pc,ide=off,sata=off", disk);
        qtest_quit(qts);
        return;
    }

    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr(
        q35 ? "*legacy disk shortcuts require* (sata=on)*"
            : "*legacy disk shortcuts require* (ide=on)*");
}

static void test_pc_legacy_controller_models(gconstpointer opaque)
{
    bool explicit_model = GPOINTER_TO_INT(opaque);
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("qemu-ide-route-XXXXXX", &path, NULL);
    g_autofree char *cd = g_shell_quote(tmp_path[1]);
    const char *hd_model = explicit_model ? "seagate-st32140a" :
                                           "seagate-st31640a";
    const char *cd_model = explicit_model ? "oti-910" : "toshiba-xm-6202b";

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, INT64_C(3175200) * 512), ==, 0);
    close(fd);
    g_autofree char *disk = g_shell_quote(path);
    QTestState *qts = qtest_initf(
        "-M pc,ide=off%s -nodefaults -snapshot -hda %s -cdrom %s "
        "-device piix4-ide,id=alt -legacy-drive-controller alt",
        explicit_model ? ",ide-hd-model=seagate-st32140a,ide-cd-model=oti-910"
                       : "",
        disk, cd);
    unlink(path);
    g_autofree char *tree = qtest_hmp(qts, "info qtree");
    g_autofree char *hd_pattern = g_strdup_printf(
        "bus: alt\\.0\\s+type IDE\\s+dev: %s,", hd_model);
    g_autofree char *cd_pattern = g_strdup_printf(
        "bus: alt\\.1\\s+type IDE\\s+dev: %s,", cd_model);

    assert_single_legacy_drive_pair(tree, hd_model, cd_model);
    g_assert_true(g_regex_match_simple(hd_pattern, tree, 0, 0));
    g_assert_true(g_regex_match_simple(cd_pattern, tree, 0, 0));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    const char *base;
    int i;
    int fd;
    int ret;

    /*
     * "base" stores the starting point where we create temporary files.
     *
     * On Windows, this is set to the relative path of current working
     * directory, because the absolute path causes the blkdebug filename
     * parser fail to parse "blkdebug:path/to/config:path/to/image".
     */
#ifndef _WIN32
    base = g_get_tmp_dir();
#else
    base = ".";
#endif

    /* Create temporary blkdebug instructions */
    debug_path = g_strdup_printf("%s/qtest-blkdebug.XXXXXX", base);
    fd = g_mkstemp(debug_path);
    g_assert(fd >= 0);
    close(fd);

    /* Create a temporary raw image */
    for (i = 0; i < 2; ++i) {
        tmp_path[i] = g_strdup_printf("%s/qtest.XXXXXX", base);
        fd = g_mkstemp(tmp_path[i]);
        g_assert(fd >= 0);
        ret = ftruncate(fd, TEST_IMAGE_SIZE);
        g_assert(ret == 0);
        close(fd);
    }

    /* Run the tests */
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/ide/read_native", test_specify);
    qtest_add_func("/ide/read-native-large", test_native_max_large);
    qtest_add_func("/ide/identify-chs-translation", test_identify_chs_translation);

    qtest_add_func("/ide/identify", test_identify);
    qtest_add_func("/ide/smart-taskfile", test_smart_taskfile);
    qtest_add_func("/ide/verify-range", test_verify_range);
    qtest_add_func("/ide/power-mode", test_ata_power_mode);
    if (qtest_has_machine("pc") && qtest_has_device("ide-ssd")) {
        qtest_add_data_func("/ide/ssd/trim", GINT_TO_POINTER(1), test_ata_ssd);
        qtest_add_data_func("/ide/ssd/no-trim", GINT_TO_POINTER(0), test_ata_ssd);
        qtest_add_data_func("/ide/ssd/legacy-hda", GINT_TO_POINTER(0),
                            test_pc_legacy_ssd);
        qtest_add_data_func("/ide/ssd/lba48", GINT_TO_POINTER(1),
                            test_pc_legacy_ssd);
    }
    for (unsigned profile_idx = 0;
         profile_idx < ARRAY_SIZE(ata_hd_identities); profile_idx++) {
        const AtaHdIdentity *profile = &ata_hd_identities[profile_idx];
        g_autofree char *name = g_strdup_printf("/ide/hdd-identity/%s/%u",
                                                profile->type, profile_idx);

        qtest_add_data_func(name, profile, test_ata_hd_identity);
        if (!profile->options[0] && qtest_has_machine("pc")) {
            g_autofree char *legacy = g_strdup_printf(
                "/ide/legacy-model/%s%s", profile->type,
                profile->sectors == 4124736 ? "/ambiguous-capacity" : "");
            qtest_add_data_func(legacy, profile, test_pc_legacy_hd_model);
        }
    }
    if (qtest_has_machine("q35")) {
        if (qtest_has_device("piix4-ide")) {
            qtest_add_data_func("/ide/legacy-controller/piix4",
                                "piix4-ide", test_legacy_drive_controller);
        }
        if (qtest_has_device("ich9-ahci")) {
            qtest_add_data_func("/ide/legacy-controller/ahci",
                                "ich9-ahci", test_legacy_drive_controller);
        }
    }
    if (qtest_has_machine("pc") && qtest_has_device("piix4-ide")) {
        qtest_add_data_func("/ide/legacy-controller/pc-auto",
                            GINT_TO_POINTER(0), test_pc_legacy_controller_models);
        qtest_add_data_func("/ide/legacy-controller/pc-explicit",
                            GINT_TO_POINTER(1), test_pc_legacy_controller_models);
    }
    if (qtest_has_machine("pc") && qtest_has_device("piix3-ide")) {
        qtest_add_data_func("/ide/storage/pc-pata", GINT_TO_POINTER(0),
                            test_pc_storage_routing);
        qtest_add_data_func("/ide/storage/pc-disabled", GINT_TO_POINTER(0),
                            test_pc_storage_disabled);
        if (qtest_has_device("ich9-ahci")) {
            qtest_add_data_func("/ide/storage/pc-coexist", GINT_TO_POINTER(1),
                                test_pc_storage_routing);
            qtest_add_func("/ide/storage/pc-explicit-sata",
                           test_pc_storage_explicit_sata);
        }
        qtest_add_func("/ide/piix3/hda-controller-identity",
                       test_pc_hda_controller_identity);
        qtest_add_func("/ide/piix3/bmiba", test_piix3_bmiba);
        qtest_add_func("/ide/piix3/prdt-boundary", test_piix3_prdt_boundary);
        qtest_add_func("/ide/piix3/prd-region", test_piix3_prd_region);
        qtest_add_data_func("/ide/piix3/jumpers/manual", GUINT_TO_POINTER(0),
                            test_piix3_jumpers);
        qtest_add_data_func("/ide/piix3/jumpers/cable-select",
                            GUINT_TO_POINTER(1), test_piix3_jumpers);
        qtest_add_func("/ide/piix3/timing-registers",
                       test_piix3_timing_registers);
        qtest_add_func("/ide/piix3/reserved-compat",
                       test_piix3_reserved_compat);
        qtest_add_data_func("/ide/piix3/mixed-pio", GINT_TO_POINTER(0),
                            test_piix_mixed_pio);
        qtest_add_data_func("/ide/piix3/channel-decode", GINT_TO_POINTER(0),
                            test_piix_channel_decode);
        qtest_add_func("/ide/piix3/pio-retry-owner",
                       test_piix3_pio_retry_owner);
        qtest_add_data_func("/ide/piix3/dmarq-system-reset",
                            GINT_TO_POINTER(1), test_piix3_dmarq_reset);
        qtest_add_data_func("/ide/piix3/dmarq-software-reset",
                            GINT_TO_POINTER(0), test_piix3_dmarq_reset);
    }
    if (qtest_has_machine("q35")) {
        qtest_add_data_func("/ide/storage/q35-disabled", GINT_TO_POINTER(1),
                            test_pc_storage_disabled);
    }
    qtest_add_func("/ide/piix/bmdma-bios-ack", test_piix_bmdma_bios_ack);
    qtest_add_func("/ide/piix/bmdma-access-width",
                   test_piix_bmdma_access_width);
    qtest_add_func("/ide/piix/channel-irq-reset", test_piix_channel_irq_reset);
    qtest_add_func("/ide/piix/irq-mask", test_piix_irq_mask);
    if (qtest_has_machine("pc") && qtest_has_device("piix4-ide") &&
        qtest_has_device("piix4-isa")) {
        qtest_add_data_func("/ide/piix4/mixed-pio", GINT_TO_POINTER(1),
                            test_piix_mixed_pio);
        qtest_add_data_func("/ide/piix4/channel-decode", GINT_TO_POINTER(1),
                            test_piix_channel_decode);
        qtest_add_func("/ide/piix4/long-prdt", test_piix4_long_prdt);
        qtest_add_func("/ide/piix4/timing-registers",
                       test_piix4_timing_registers);
        qtest_add_func("/ide/piix4/onboard-drive-pair",
                       test_piix4_onboard_drive_pair);
    }
    qtest_add_func("/ide/pic/model-names", test_pic_model_names);
    qtest_add_func("/ide/pic/special-mask", test_pic_ide_special_mask);
    qtest_add_data_func("/ide/ata-atapi-command-boundary", "ide-cd",
                        test_ata_atapi_command_boundary);
    qtest_add_data_func("/ide/atapi-reset/oti-910", "oti-910",
                        test_ata_atapi_command_boundary);
    qtest_add_data_func("/ide/atapi-reset/oti-011", "oti-011",
                        test_ata_atapi_command_boundary);
    qtest_add_data_func("/ide/atapi-reset/toshiba-xm-6202b", "toshiba-xm-6202b",
                        test_ata_atapi_command_boundary);

    qtest_add_func("/ide/diagnostic", test_diagnostic);
    qtest_add_data_func("/ide/diagnostic-pair/hd-cd", GINT_TO_POINTER(0),
                        test_diagnostic_pair);
    qtest_add_data_func("/ide/diagnostic-pair/cd-hd", GINT_TO_POINTER(1),
                        test_diagnostic_pair);
    qtest_add_data_func("/ide/diagnostic-pair/master-only", GINT_TO_POINTER(2),
                        test_diagnostic_pair);

    qtest_add_func("/ide/bmdma/simple_rw", test_bmdma_simple_rw);
    qtest_add_func("/ide/bmdma/irq-completion", test_bmdma_irq_completion);
    qtest_add_func("/ide/bmdma/stop-owner", test_bmdma_stop_owner);
    qtest_add_func("/ide/bmdma/trim", test_bmdma_trim);
    qtest_add_func("/ide/bmdma/trim_split_descriptor",
                   test_bmdma_trim_split_descriptor);
    qtest_add_func("/ide/bmdma/trim_reset", test_bmdma_trim_reset);
    qtest_add_func("/ide/bmdma/various_prdts", test_bmdma_various_prdts);
    qtest_add_func("/ide/bmdma/no_busmaster", test_bmdma_no_busmaster);

    qtest_add_func("/ide/flush", test_flush);
    qtest_add_func("/ide/flush/nodev", test_flush_nodev);
    qtest_add_func("/ide/flush/empty_drive", test_flush_empty_drive);
    qtest_add_func("/ide/flush/retry_pci", test_pci_retry_flush);

    if (qtest_has_machine("pc")) {
        qtest_add_data_func("/ide/legacy-model/default-cd", "default",
                            test_pc_legacy_cd_model);
        qtest_add_data_func("/ide/legacy-model/toshiba-xm-6202b",
                            "toshiba-xm-6202b", test_pc_legacy_cd_model);
        qtest_add_data_func("/ide/cdrom/inquiry-vpd", "ide-cd",
                            test_atapi_inquiry_vpd);
        qtest_add_data_func("/ide/toshiba-xm-6202b/inquiry-vpd",
                            "toshiba-xm-6202b", test_atapi_inquiry_vpd);
        qtest_add_func("/ide/toshiba-xm-6202b/power-mode",
                       test_xm6202b_power_mode);
        qtest_add_func("/ide/toshiba-xm-6202b/medium-status",
                       test_xm6202b_medium_status);
        qtest_add_func("/ide/toshiba-xm-6202b/selected-speed",
                       test_atapi_selected_speed);
    qtest_add_data_func("/ide/atapi/zero-alloc/pio", GINT_TO_POINTER(0),
                        test_atapi_zero_alloc);
    qtest_add_data_func("/ide/atapi/zero-alloc/dma", GINT_TO_POINTER(1),
                        test_atapi_zero_alloc);
        qtest_add_func("/ide/toshiba-xm-6202b/capabilities",
                       test_xm6202b_capabilities);
        qtest_add_func("/ide/toshiba-xm-6202b/boot-read-error",
                       test_xm6202b_boot_read_error);
        qtest_add_func("/ide/toshiba-xm-6202b/legacy-boot-reads",
                       test_xm6202b_legacy_boot_reads);
        qtest_add_data_func("/ide/toshiba-xm-6202b/pio-device-reset",
                            GUINT_TO_POINTER(0), test_xm6202b_pio_reset);
        qtest_add_data_func("/ide/toshiba-xm-6202b/pio-srst",
                            GUINT_TO_POINTER(1), test_xm6202b_pio_reset);
        qtest_add_data_func("/ide/toshiba-xm-6202b/pio-hard-reset",
                            GUINT_TO_POINTER(2), test_xm6202b_pio_reset);
        qtest_add_func("/ide/toshiba-xm-6202b/sense-lifecycle",
                       test_xm6202b_sense_lifecycle);
        qtest_add_data_func("/ide/legacy-model/ide-cd", "ide-cd",
                            test_pc_legacy_cd_model);
        qtest_add_data_func("/ide/legacy-model/oti-910", "oti-910",
                            test_pc_legacy_cd_model);
        qtest_add_data_func("/ide/legacy-model/oti-011", "oti-011",
                            test_pc_legacy_cd_model);
    }
    qtest_add_func("/ide/oti-910/profile", test_oti910_profile);
    qtest_add_data_func("/ide/oti-910/reset-ua", "oti-910",
                        test_oak_reset_ua);
    qtest_add_data_func("/ide/oti-011/reset-compat", "oti-011",
                        test_oak_reset_ua);
    qtest_add_data_func("/ide/ide-cd/reset-compat", "ide-cd",
                        test_oak_reset_ua);
    qtest_add_data_func("/ide/oti-011/identify", "oti-011",
                        test_oak_identify_model);
    qtest_add_data_func("/ide/oti-910/identify", "oti-910",
                        test_oak_identify_model);
    qtest_add_data_func("/ide/cdrom/identify-model", "ide-cd",
                        test_oak_identify_model);
    qtest_add_data_func("/ide/cdrom/subchannel-header", "ide-cd",
                        test_cdrom_subchannel);
    qtest_add_data_func("/ide/toshiba-xm-6202b/subchannel", "toshiba-xm-6202b",
                        test_cdrom_subchannel);
    qtest_add_func("/ide/cdrom/invalid-bcl", test_cdrom_invalid_bcl);
    qtest_add_func("/ide/cdrom/odd-drq", test_cdrom_odd_drq);
    qtest_add_func("/ide/cdrom/pio", test_cdrom_pio);
    qtest_add_func("/ide/cdrom/pio_large", test_cdrom_pio_large);
    qtest_add_func("/ide/cdrom/pio-linux-limit", test_cdrom_pio_linux_limit);
    qtest_add_func("/ide/cdrom/dma", test_cdrom_dma);
    qtest_add_data_func("/ide/cdrom/dma-batched-cooked", GINT_TO_POINTER(0),
                        test_cdrom_dma_batched);
    qtest_add_data_func("/ide/cdrom/dma-batched-raw", GINT_TO_POINTER(1),
                        test_cdrom_dma_batched);
    qtest_add_func("/ide/cdrom/dma_no_busmaster",
                   test_cdrom_dma_no_busmaster);
    qtest_add_func("/ide/cdrom/dma_bad_buffer",
                   test_cdrom_dma_bad_buffer);

    ret = g_test_run();

    /* Cleanup */
    for (i = 0; i < 2; ++i) {
        unlink(tmp_path[i]);
        g_free(tmp_path[i]);
    }
    unlink(debug_path);
    g_free(debug_path);

    return ret;
}
