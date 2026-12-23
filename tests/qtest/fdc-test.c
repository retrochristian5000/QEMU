/*
 * Floppy test cases.
 *
 * Copyright (c) 2012 Kevin Wolf <kwolf@redhat.com>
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


#include "libqtest-single.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"

#define DRIVE_FLOPPY_BLANK \
    "-drive if=floppy,file=null-co://,file.read-zeroes=on,format=raw,size=1440k"

#define TEST_IMAGE_SIZE 1440 * 1024

#define FLOPPY_BASE 0x3f0
#define FLOPPY_IRQ 6

enum {
    reg_sra         = 0x0,
    reg_srb         = 0x1,
    reg_dor         = 0x2,
    reg_msr         = 0x4,
    reg_dsr         = 0x4,
    reg_fifo        = 0x5,
    reg_dir         = 0x7,
};

enum {
    CMD_SENSE_INT           = 0x08,
    CMD_READ_ID             = 0x0a,
    CMD_SEEK                = 0x0f,
    CMD_VERIFY              = 0x16,
    CMD_READ                = 0xe6,
    CMD_RELATIVE_SEEK_OUT   = 0x8f,
    CMD_RELATIVE_SEEK_IN    = 0xcf,
};

enum {
    BUSY    = 0x10,
    NONDMA  = 0x20,
    RQM     = 0x80,
    DIO     = 0x40,

    DSKCHG  = 0x80,
};

static char *test_image;

#define assert_bit_set(data, mask) g_assert_cmphex((data) & (mask), ==, (mask))
#define assert_bit_clear(data, mask) g_assert_cmphex((data) & (mask), ==, 0)

static uint8_t base = 0x70;

enum {
    CMOS_FLOPPY     = 0x10,
    CMOS_EQUIPMENT  = 0x14,
};

static void floppy_send(uint8_t byte)
{
    uint8_t msr;

    msr = inb(FLOPPY_BASE + reg_msr);
    assert_bit_set(msr, RQM);
    assert_bit_clear(msr, DIO);

    outb(FLOPPY_BASE + reg_fifo, byte);
}

static uint8_t floppy_recv(void)
{
    uint8_t msr;

    msr = inb(FLOPPY_BASE + reg_msr);
    assert_bit_set(msr, RQM | DIO);

    return inb(FLOPPY_BASE + reg_fifo);
}

/* pcn: Present Cylinder Number */
static void ack_irq(uint8_t *pcn)
{
    uint8_t ret;

    g_assert(get_irq(FLOPPY_IRQ));
    floppy_send(CMD_SENSE_INT);
    floppy_recv();

    ret = floppy_recv();
    if (pcn != NULL) {
        *pcn = ret;
    }

    g_assert(!get_irq(FLOPPY_IRQ));
}

static uint8_t send_read_command(uint8_t cmd)
{
    uint8_t drive = 0;
    uint8_t head = 0;
    uint8_t cyl = 0;
    uint8_t sect_addr = 1;
    uint8_t sect_size = 2;
    uint8_t eot = 1;
    uint8_t gap = 0x1b;
    uint8_t gpl = 0xff;

    uint8_t msr = 0;
    uint8_t st0;

    uint8_t ret = 0;

    floppy_send(cmd);
    floppy_send(head << 2 | drive);
    g_assert(!get_irq(FLOPPY_IRQ));
    floppy_send(cyl);
    floppy_send(head);
    floppy_send(sect_addr);
    floppy_send(sect_size);
    floppy_send(eot);
    floppy_send(gap);
    floppy_send(gpl);

    uint8_t i = 0;
    uint8_t n = 2;
    for (; i < n; i++) {
        msr = inb(FLOPPY_BASE + reg_msr);
        if (msr == 0xd0) {
            break;
        }
        sleep(1);
    }

    if (i >= n) {
        return 1;
    }

    st0 = floppy_recv();
    if (st0 != 0x40) {
        ret = 1;
    }

    floppy_recv();
    floppy_recv();
    floppy_recv();
    floppy_recv();
    floppy_recv();
    floppy_recv();

    return ret;
}

static uint8_t send_read_no_dma_command(int nb_sect, uint8_t expected_st0)
{
    uint8_t drive = 0;
    uint8_t head = 0;
    uint8_t cyl = 0;
    uint8_t sect_addr = 1;
    uint8_t sect_size = 2;
    uint8_t eot = nb_sect;
    uint8_t gap = 0x1b;
    uint8_t gpl = 0xff;

    uint8_t msr = 0;
    uint8_t st0;

    uint8_t ret = 0;

    floppy_send(CMD_READ);
    floppy_send(head << 2 | drive);
    g_assert(!get_irq(FLOPPY_IRQ));
    floppy_send(cyl);
    floppy_send(head);
    floppy_send(sect_addr);
    floppy_send(sect_size);
    floppy_send(eot);
    floppy_send(gap);
    floppy_send(gpl);

    uint16_t i = 0;
    uint8_t n = 2;
    for (; i < n; i++) {
        msr = inb(FLOPPY_BASE + reg_msr);
        if (msr == (BUSY | NONDMA | DIO | RQM)) {
            break;
        }
        sleep(1);
    }

    if (i >= n) {
        return 1;
    }

    /* Non-DMA mode */
    for (i = 0; i < 512 * 2 * nb_sect; i++) {
        msr = inb(FLOPPY_BASE + reg_msr);
        assert_bit_set(msr, BUSY | RQM | DIO);
        inb(FLOPPY_BASE + reg_fifo);
    }

    msr = inb(FLOPPY_BASE + reg_msr);
    assert_bit_set(msr, BUSY | RQM | DIO);
    g_assert(get_irq(FLOPPY_IRQ));

    st0 = floppy_recv();
    if (st0 != expected_st0) {
        ret = 1;
    }

    floppy_recv();
    floppy_recv();
    floppy_recv();
    floppy_recv();
    floppy_recv();
    g_assert(get_irq(FLOPPY_IRQ));
    floppy_recv();

    /* Check that we're back in command phase */
    msr = inb(FLOPPY_BASE + reg_msr);
    assert_bit_clear(msr, BUSY | DIO);
    assert_bit_set(msr, RQM);
    g_assert(!get_irq(FLOPPY_IRQ));

    return ret;
}

static void send_seek(int cyl)
{
    int drive = 0;
    int head = 0;

    floppy_send(CMD_SEEK);
    floppy_send(head << 2 | drive);
    g_assert(!get_irq(FLOPPY_IRQ));
    floppy_send(cyl);
    ack_irq(NULL);
}

static uint8_t cmos_read(uint8_t reg)
{
    outb(base + 0, reg);
    return inb(base + 1);
}

static void test_cmos(void)
{
    uint8_t cmos;

    cmos = cmos_read(CMOS_FLOPPY);
    g_assert(cmos == 0x40 || cmos == 0x50);
    /* One installed drive: presence set and drive-count field zero. */
    g_assert_cmphex(cmos_read(CMOS_EQUIPMENT) & 0xc1, ==, 0x01);
}

static void test_no_media_on_start(void)
{
    uint8_t dir;

    /* Media changed bit must be set all time after start if there is
     * no media in drive. */
    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_set(dir, DSKCHG);
    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_set(dir, DSKCHG);
    send_seek(1);
    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_set(dir, DSKCHG);
    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_set(dir, DSKCHG);
}

static void test_read_without_media(void)
{
    uint8_t ret;

    ret = send_read_command(CMD_READ);
    g_assert(ret == 0);
}

static void test_media_insert(void)
{
    uint8_t dir;

    /* Insert media in drive. DSKCHK should not be reset until a step pulse
     * is sent. */
    qtest_qmp_assert_success(global_qtest,
                             "{'execute':'blockdev-change-medium', 'arguments':{"
                             " 'id':'floppy0', 'filename': %s, 'format': 'raw' }}",
                             test_image);

    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_set(dir, DSKCHG);
    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_set(dir, DSKCHG);

    send_seek(0);
    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_set(dir, DSKCHG);
    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_set(dir, DSKCHG);

    /* Step to next track should clear DSKCHG bit. */
    send_seek(1);
    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_clear(dir, DSKCHG);
    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_clear(dir, DSKCHG);
}

static void test_media_change(void)
{
    uint8_t dir;

    test_media_insert();

    /* Eject the floppy and check that DSKCHG is set. Reading it out doesn't
     * reset the bit. */
    qtest_qmp_assert_success(global_qtest,
                             "{'execute':'eject', 'arguments':{"
                             " 'id':'floppy0' }}");

    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_set(dir, DSKCHG);
    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_set(dir, DSKCHG);

    send_seek(0);
    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_set(dir, DSKCHG);
    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_set(dir, DSKCHG);

    send_seek(1);
    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_set(dir, DSKCHG);
    dir = inb(FLOPPY_BASE + reg_dir);
    assert_bit_set(dir, DSKCHG);

    /* Empty media must not return an ID at the previous disk's rate. */
    outb(FLOPPY_BASE + reg_dir, 0); /* 500 kbit/s for the 1.44 MB disk */
    floppy_send(CMD_READ_ID);
    floppy_send(0);
    clock_step(1000000000LL / 50);
    g_assert_true(get_irq(FLOPPY_IRQ));
    assert_bit_set(floppy_recv(), 0x40); /* ST0 abnormal termination */
    assert_bit_set(floppy_recv(), 0x01); /* ST1 missing address mark */
    for (int i = 0; i < 5; i++) {
        floppy_recv();
    }
    g_assert_false(get_irq(FLOPPY_IRQ));
    assert_bit_set(inb(FLOPPY_BASE + reg_dir), DSKCHG);

}

/* Read one track in PIO mode; keep command results separate from data. */
static void swap_test_read(QTestState *s)
{
    const uint8_t cmd[] = { 0x46, 0, 0, 0, 1, 2, 1, 0x1b, 0xff };

    for (unsigned i = 0; i < ARRAY_SIZE(cmd); i++) {
        uint8_t msr = qtest_inb(s, FLOPPY_BASE + reg_msr);
        assert_bit_set(msr, RQM);
        assert_bit_clear(msr, DIO);
        qtest_outb(s, FLOPPY_BASE + reg_fifo, cmd[i]);
    }
}

static void swap_test_result(QTestState *s, bool failed)
{
    uint8_t msr = qtest_inb(s, FLOPPY_BASE + reg_msr);

    assert_bit_set(msr, BUSY | RQM | DIO);
    assert_bit_clear(msr, NONDMA);
    g_assert_true(qtest_get_irq(s, FLOPPY_IRQ));
    uint8_t st0 = qtest_inb(s, FLOPPY_BASE + reg_fifo);
    uint8_t st1 = qtest_inb(s, FLOPPY_BASE + reg_fifo);

    if (failed) {
        assert_bit_set(st0, 0x40);
        assert_bit_set(st1, 0x01);
    } else {
        assert_bit_clear(st0, 0xc0);
        g_assert_cmphex(st1, ==, 0);
    }
    for (int i = 0; i < 5; i++) {
        qtest_inb(s, FLOPPY_BASE + reg_fifo);
    }
    g_assert_false(qtest_get_irq(s, FLOPPY_IRQ));
}

static void swap_test_seek(QTestState *s, uint8_t cyl)
{
    qtest_outb(s, FLOPPY_BASE + reg_fifo, CMD_SEEK);
    qtest_outb(s, FLOPPY_BASE + reg_fifo, 0);
    qtest_outb(s, FLOPPY_BASE + reg_fifo, cyl);
    g_assert_true(qtest_get_irq(s, FLOPPY_IRQ));
    qtest_outb(s, FLOPPY_BASE + reg_fifo, CMD_SENSE_INT);
    qtest_inb(s, FLOPPY_BASE + reg_fifo);
    g_assert_cmpuint(qtest_inb(s, FLOPPY_BASE + reg_fifo), ==, cyl);
    g_assert_false(qtest_get_irq(s, FLOPPY_IRQ));
}

static void swap_test_insert(QTestState *s, const char *image)
{
    qtest_qmp_assert_success(s,
        "{'execute':'blockdev-change-medium','arguments':{"
        "'id':'floppy0','filename':%s,'format':'raw'}}", image);
}

/* Installers repeatedly replace media in a single physical drive. */
static void test_installer_media_swap(void)
{
    char *second = NULL;
    uint8_t marker[512];
    int fd = g_file_open_tmp("qtest-floppy-swap.XXXXXX", &second, NULL);
    QTestState *s;

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, TEST_IMAGE_SIZE), ==, 0);
    memset(marker, 0x5a, sizeof(marker));
    g_assert_cmpint(write(fd, marker, sizeof(marker)), ==, sizeof(marker));
    close(fd);

    s = qtest_init("-machine pc -nodefaults -device floppy,id=floppy0");
    qtest_irq_intercept_in(s, "ioapic");
    swap_test_insert(s, test_image);
    qtest_outb(s, FLOPPY_BASE + reg_dor, 0x14); /* PIO, motor A */
    qtest_outb(s, FLOPPY_BASE + reg_dir, 0);
    swap_test_seek(s, 1);
    swap_test_seek(s, 0);

    /* Leave the first disk's data in the controller FIFO. */
    swap_test_read(s);
    for (int i = 0; i < 16; i++) {
        assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_msr), NONDMA | DIO);
        g_assert_cmphex(qtest_inb(s, FLOPPY_BASE + reg_fifo), ==, 0);
    }
    swap_test_insert(s, second);
    swap_test_result(s, true);
    assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_dir), DSKCHG);
    swap_test_seek(s, 1);
    swap_test_seek(s, 0);
    assert_bit_clear(qtest_inb(s, FLOPPY_BASE + reg_dir), DSKCHG);

    /* A new command must read only the replacement medium. */
    swap_test_read(s);
    for (unsigned i = 0; i < sizeof(marker); i++) {
        assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_msr), NONDMA | DIO);
        g_assert_cmphex(qtest_inb(s, FLOPPY_BASE + reg_fifo), ==, marker[i]);
    }
    swap_test_result(s, false);

    /* Swap again while a delayed READ ID command is outstanding. */
    qtest_outb(s, FLOPPY_BASE + reg_fifo, CMD_READ_ID);
    qtest_outb(s, FLOPPY_BASE + reg_fifo, 0);
    g_assert_false(qtest_get_irq(s, FLOPPY_IRQ));
    swap_test_insert(s, test_image);
    swap_test_result(s, true);
    qtest_clock_step(s, 100000000);
    g_assert_false(qtest_get_irq(s, FLOPPY_IRQ));
    assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_dir), DSKCHG);

    /* New READ ID works normally after stepping on the new medium. */
    swap_test_seek(s, 1);
    swap_test_seek(s, 0);
    qtest_outb(s, FLOPPY_BASE + reg_fifo, CMD_READ_ID);
    qtest_outb(s, FLOPPY_BASE + reg_fifo, 0);
    qtest_clock_step(s, 20000000);
    swap_test_result(s, false);
    qtest_quit(s);
    unlink(second);
    g_free(second);
}

/* Standard 1.44 MB FAT12 layout: boot, two FATs, root, data. */
static void make_swap_fat12(uint8_t image[35][512], unsigned disk)
{
    static const uint8_t bpb[] = {
        0xeb, 0x3c, 0x90, 'M', 'S', 'D', 'O', 'S', '5', '.', '0',
        0x00, 0x02, 1, 1, 0, 2, 0xe0, 0, 0x40, 0x0b,
        0xf0, 9, 0, 18, 0, 2, 0
    };
    unsigned cluster = disk + 1;

    memset(image, 0, 35 * 512);
    memcpy(image[0], bpb, sizeof(bpb));
    image[0][38] = 0x29;
    image[0][39] = disk;
    image[0][42] = 0x12;
    memcpy(image[0] + 43, "INSTALL    ", 11);
    memcpy(image[0] + 54, "FAT12   ", 8);
    image[0][510] = 0x55;
    image[0][511] = 0xaa;
    image[1][0] = 0xf0;
    image[1][1] = image[1][2] = 0xff;
    if (cluster == 2) {
        image[1][3] = 0xff;
        image[1][4] = 0x0f;
    } else {
        image[1][4] = 0xf0;
        image[1][5] = 0xff;
    }
    memcpy(image[10], image[1], 512);
    memcpy(image[19], "INSTALL    ", 11);
    image[19][11] = 0x08;
    memcpy(image[19] + 32, "SETUP   INF", 11);
    image[19][43] = 0x20;
    image[19][58] = cluster;
    image[19][61] = 2; /* 512-byte file */
    memset(image[33 + cluster - 2], '0' + disk, 512);
}

static void swap_test_read_sector(QTestState *s, unsigned lba,
                                  unsigned spt,
                                  const uint8_t expected[512])
{
    unsigned c = lba / (2 * spt), h = (lba / spt) % 2;
    unsigned r = lba % spt + 1;
    const uint8_t cmd[] = { 0x46, h << 2, c, h, r, 2, r, 0x1b, 0xff };

    for (unsigned i = 0; i < ARRAY_SIZE(cmd); i++) {
        uint8_t msr = qtest_inb(s, FLOPPY_BASE + reg_msr);
        assert_bit_set(msr, RQM);
        assert_bit_clear(msr, DIO);
        qtest_outb(s, FLOPPY_BASE + reg_fifo, cmd[i]);
    }
    for (int i = 0; i < 512; i++) {
        assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_msr), NONDMA | DIO);
        g_assert_cmphex(qtest_inb(s, FLOPPY_BASE + reg_fifo), ==, expected[i]);
    }
    swap_test_result(s, false);
}

/* Keep the volume label and filename identical; change serial and allocation. */
static void test_fat12_media_swap(void)
{
    char *paths[2] = { NULL, NULL };
    uint8_t images[2][35][512];
    const unsigned metadata[] = { 0, 1, 10, 19, 33, 34 };
    QTestState *s;

    for (unsigned i = 0; i < 2; i++) {
        int fd = g_file_open_tmp("qtest-fat12.XXXXXX", &paths[i], NULL);

        g_assert_cmpint(fd, >=, 0);
        make_swap_fat12(images[i], i + 1);
        g_assert_cmpint(write(fd, images[i], sizeof(images[i])), ==,
                        sizeof(images[i]));
        g_assert_cmpint(ftruncate(fd, TEST_IMAGE_SIZE), ==, 0);
        close(fd);
    }

    s = qtest_init("-machine pc -nodefaults -device floppy,id=floppy0");
    qtest_irq_intercept_in(s, "ioapic");
    qtest_outb(s, FLOPPY_BASE + reg_dor, 0x14);
    qtest_outb(s, FLOPPY_BASE + reg_dir, 0);

    /* Read disk 1, disk 2, then disk 1 again without resetting the VM. */
    for (unsigned pass = 0; pass < 3; pass++) {
        unsigned disk = pass % 2;

        swap_test_insert(s, paths[disk]);
        assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_dir), DSKCHG);
        swap_test_seek(s, 1);
        swap_test_seek(s, 0);
        assert_bit_clear(qtest_inb(s, FLOPPY_BASE + reg_dir), DSKCHG);
        for (unsigned i = 0; i < ARRAY_SIZE(metadata); i++) {
            unsigned lba = metadata[i];

            swap_test_read_sector(s, lba, 18, images[disk][lba]);
        }
    }
    qtest_quit(s);
    for (unsigned i = 0; i < 2; i++) {
        unlink(paths[i]);
        g_free(paths[i]);
    }
}

/* Issue an invalid READ DATA and consume the seven result bytes. */
static void dmf_reject_chs(QTestState *s, uint8_t c, uint8_t h,
                           uint8_t r, uint8_t eot)
{
    const uint8_t cmd[] = { 0x46, h << 2, c, h, r, 2, eot, 0x1b, 0xff };

    for (unsigned i = 0; i < ARRAY_SIZE(cmd); i++) {
        assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_msr), RQM);
        qtest_outb(s, FLOPPY_BASE + reg_fifo, cmd[i]);
    }
    swap_test_result(s, true);
}

/* A standard disk followed by DMF and another standard disk. */
static void test_dmf_media_swap(void)
{
    char *paths[2] = { NULL, NULL };
    const unsigned spt[2] = { 18, 21 };
    uint8_t marker[512];
    QTestState *s;

    for (unsigned disk = 0; disk < 2; disk++) {
        int fd = g_file_open_tmp("qtest-dmf.XXXXXX", &paths[disk], NULL);
        unsigned sectors = 160 * spt[disk];

        g_assert_cmpint(fd, >=, 0);
        g_assert_cmpint(ftruncate(fd, (off_t)sectors * 512), ==, 0);
        /* Distinct data at the end of track 0 and start of head 1. */
        for (unsigned lba = 17; lba <= spt[disk]; lba++) {
            memset(marker, 0x40 + disk * 0x20 + lba, sizeof(marker));
            g_assert_cmpint(lseek(fd, (off_t)lba * 512, SEEK_SET), ==,
                            (off_t)lba * 512);
            g_assert_cmpint(write(fd, marker, sizeof(marker)), ==,
                            sizeof(marker));
        }
        memset(marker, 0x90 + disk, sizeof(marker));
        g_assert_cmpint(lseek(fd, (off_t)(sectors - 1) * 512, SEEK_SET), ==,
                        (off_t)(sectors - 1) * 512);
        g_assert_cmpint(write(fd, marker, sizeof(marker)), ==, sizeof(marker));
        close(fd);
    }

    s = qtest_init("-machine pc -nodefaults -device floppy,id=floppy0");
    qtest_irq_intercept_in(s, "ioapic");
    qtest_outb(s, FLOPPY_BASE + reg_dor, 0x14);
    qtest_outb(s, FLOPPY_BASE + reg_dir, 0);

    for (unsigned pass = 0; pass < 3; pass++) {
        unsigned disk = pass % 2;

        swap_test_insert(s, paths[disk]);
        assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_dir), DSKCHG);
        swap_test_seek(s, 1);
        swap_test_seek(s, 0);
        assert_bit_clear(qtest_inb(s, FLOPPY_BASE + reg_dir), DSKCHG);

        for (unsigned lba = 17; lba <= spt[disk]; lba++) {
            memset(marker, 0x40 + disk * 0x20 + lba, sizeof(marker));
            swap_test_read_sector(s, lba, spt[disk], marker);
        }
        if (disk) {
            /* Read sectors 18 through 21 in a single command. */
            const uint8_t cmd[] = { 0x46, 0, 0, 0, 18, 2, 21, 0x1b, 0xff };
            for (unsigned i = 0; i < ARRAY_SIZE(cmd); i++) {
                qtest_outb(s, FLOPPY_BASE + reg_fifo, cmd[i]);
            }
            for (unsigned i = 0; i < 4 * 512; i++) {
                assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_msr),
                               NONDMA | DIO);
                g_assert_cmphex(qtest_inb(s, FLOPPY_BASE + reg_fifo), ==,
                                0x60 + 17 + i / 512);
            }
            swap_test_result(s, false);
        } else {
            dmf_reject_chs(s, 0, 0, 21, 21);
        }
        memset(marker, 0x90 + disk, sizeof(marker));
        swap_test_read_sector(s, 160 * spt[disk] - 1, spt[disk], marker);
        dmf_reject_chs(s, 80, 0, 1, 1);
        dmf_reject_chs(s, 0, 2, 1, 1);
        dmf_reject_chs(s, 0, 0, 0, 1);
        dmf_reject_chs(s, 0, 0, 2, 1);
    }

    qtest_quit(s);
    for (unsigned disk = 0; disk < 2; disk++) {
        unlink(paths[disk]);
        g_free(paths[disk]);
    }
}

static void test_sense_interrupt(void)
{
    int drive = 0;
    int head = 0;
    int cyl = 0;
    int ret = 0;

    floppy_send(CMD_SENSE_INT);
    ret = floppy_recv();
    g_assert(ret == 0x80);

    floppy_send(CMD_SEEK);
    floppy_send(head << 2 | drive);
    g_assert(!get_irq(FLOPPY_IRQ));
    floppy_send(cyl);

    floppy_send(CMD_SENSE_INT);
    ret = floppy_recv();
    g_assert(ret == 0x20);
    floppy_recv();
}

static void test_relative_seek(void)
{
    uint8_t drive = 0;
    uint8_t head = 0;
    uint8_t cyl = 1;
    uint8_t pcn;

    /* Send seek to track 0 */
    send_seek(0);

    /* Send relative seek to increase track by 1 */
    floppy_send(CMD_RELATIVE_SEEK_IN);
    floppy_send(head << 2 | drive);
    g_assert(!get_irq(FLOPPY_IRQ));
    floppy_send(cyl);

    ack_irq(&pcn);
    g_assert(pcn == 1);

    /* Send relative seek to decrease track by 1 */
    floppy_send(CMD_RELATIVE_SEEK_OUT);
    floppy_send(head << 2 | drive);
    g_assert(!get_irq(FLOPPY_IRQ));
    floppy_send(cyl);

    ack_irq(&pcn);
    g_assert(pcn == 0);
}

static void test_read_id(void)
{
    uint8_t drive = 0;
    uint8_t head = 0;
    uint8_t cyl;
    uint8_t st0;
    uint8_t msr;

    /* This test must own its media; the preceding eject test leaves
     * the shared controller empty. Also run correctly in isolation. */
    qtest_qmp_assert_success(global_qtest,
                             "{'execute':'blockdev-change-medium', 'arguments':{"
                             " 'id':'floppy0', 'filename': %s, 'format': 'raw' }}",
                             test_image);
    outb(FLOPPY_BASE + reg_dir, 0); /* 1.44 MiB: 500 kbit/s */

    /* Seek to track 0 and check with READ ID */
    send_seek(0);

    floppy_send(CMD_READ_ID);
    g_assert(!get_irq(FLOPPY_IRQ));
    floppy_send(head << 2 | drive);

    msr = inb(FLOPPY_BASE + reg_msr);
    if (!get_irq(FLOPPY_IRQ)) {
        assert_bit_set(msr, BUSY);
        assert_bit_clear(msr, RQM);
    }

    for (int i = 0; i < 10 && !get_irq(FLOPPY_IRQ); i++) {
        /* qemu involves a timer with READ ID... */
        clock_step(1000000000LL / 50);
    }

    g_assert_true(get_irq(FLOPPY_IRQ));
    msr = inb(FLOPPY_BASE + reg_msr);
    assert_bit_set(msr, BUSY | RQM | DIO);

    st0 = floppy_recv();
    floppy_recv();
    floppy_recv();
    cyl = floppy_recv();
    head = floppy_recv();
    floppy_recv();
    g_assert(get_irq(FLOPPY_IRQ));
    floppy_recv();
    g_assert(!get_irq(FLOPPY_IRQ));

    g_assert_cmpint(cyl, ==, 0);
    g_assert_cmpint(head, ==, 0);
    g_assert_cmpint(st0, ==, head << 2);

    /* Seek to track 8 on head 1 and check with READ ID */
    head = 1;
    cyl = 8;

    floppy_send(CMD_SEEK);
    floppy_send(head << 2 | drive);
    g_assert(!get_irq(FLOPPY_IRQ));
    floppy_send(cyl);
    g_assert(get_irq(FLOPPY_IRQ));
    ack_irq(NULL);

    floppy_send(CMD_READ_ID);
    g_assert(!get_irq(FLOPPY_IRQ));
    floppy_send(head << 2 | drive);

    msr = inb(FLOPPY_BASE + reg_msr);
    if (!get_irq(FLOPPY_IRQ)) {
        assert_bit_set(msr, BUSY);
        assert_bit_clear(msr, RQM);
    }

    for (int i = 0; i < 10 && !get_irq(FLOPPY_IRQ); i++) {
        /* qemu involves a timer with READ ID... */
        clock_step(1000000000LL / 50);
    }

    g_assert_true(get_irq(FLOPPY_IRQ));
    msr = inb(FLOPPY_BASE + reg_msr);
    assert_bit_set(msr, BUSY | RQM | DIO);

    st0 = floppy_recv();
    floppy_recv();
    floppy_recv();
    cyl = floppy_recv();
    head = floppy_recv();
    floppy_recv();
    g_assert(get_irq(FLOPPY_IRQ));
    floppy_recv();
    g_assert(!get_irq(FLOPPY_IRQ));

    g_assert_cmpint(cyl, ==, 8);
    g_assert_cmpint(head, ==, 1);
    g_assert_cmpint(st0, ==, head << 2);

    qtest_qmp_assert_success(global_qtest,
                             "{'execute':'eject', 'arguments':{"
                             " 'id':'floppy0' }}");
}


/* I/O activity indicators use the same per-backend counts as blockstats. */
static uint64_t floppy_read_operations(void)
{
    QDict *reply = qtest_qmp(global_qtest,
                            "{ 'execute': 'query-blockstats' }");
    QList *items = qdict_get_qlist(reply, "return");
    const QListEntry *entry;
    uint64_t operations = 0;

    g_assert_nonnull(items);
    QLIST_FOREACH_ENTRY(items, entry) {
        QDict *info = qobject_to(QDict, qlist_entry_obj(entry));
        QDict *stats = qdict_get_qdict(info, "stats");

        if (stats) {
            operations += qdict_get_uint(stats, "rd_operations");
        }
    }
    qobject_unref(reply);
    return operations;
}

static void test_read_no_dma_1(void)
{
    uint8_t ret;
    uint64_t before = floppy_read_operations();

    outb(FLOPPY_BASE + reg_dor, inb(FLOPPY_BASE + reg_dor) & ~0x08);
    send_seek(0);
    ret = send_read_no_dma_command(1, 0x04);
    g_assert(ret == 0);
    g_assert_cmpuint(floppy_read_operations(), >, before);
}

static void test_read_no_dma_18(void)
{
    uint8_t ret;

    outb(FLOPPY_BASE + reg_dor, inb(FLOPPY_BASE + reg_dor) & ~0x08);
    send_seek(0);
    ret = send_read_no_dma_command(18, 0x04);
    g_assert(ret == 0);
}

static void test_read_no_dma_19(void)
{
    uint8_t ret;

    outb(FLOPPY_BASE + reg_dor, inb(FLOPPY_BASE + reg_dor) & ~0x08);
    send_seek(0);
    ret = send_read_no_dma_command(19, 0x20);
    g_assert(ret == 0);
}

/* A backend read failure must not modify guest DMA memory. */
static void test_read_dma_error(void)
{
    QTestState *s = qtest_init("-machine pc -nodefaults "
        "-blockdev driver=null-co,node-name=fd-base,size=1474560,read-zeroes=on "
        "-blockdev driver=blkdebug,node-name=fd-error,image=fd-base,"
        "inject-error.0.event=read_aio,inject-error.0.errno=5 "
        "-device floppy,drive=fd-error");
    uint8_t original[512], actual[512];
    const uint8_t cmd[] = { CMD_READ, 0, 0, 0, 1, 2, 1, 0x1b, 0xff };

    qtest_irq_intercept_in(s, "ioapic");
    memset(original, 0xa5, sizeof(original));
    qtest_memwrite(s, 0x8000, original, sizeof(original));

    /* Program ISA DMA channel 2 for one diskette sector. */
    qtest_outb(s, 0x0a, 0x06);
    qtest_outb(s, 0x0c, 0);
    qtest_outb(s, 0x04, 0x00);
    qtest_outb(s, 0x04, 0x80);
    qtest_outb(s, 0x0c, 0);
    qtest_outb(s, 0x05, 0xff);
    qtest_outb(s, 0x05, 0x01);
    qtest_outb(s, 0x81, 0);
    qtest_outb(s, 0x0b, 0x46);
    qtest_outb(s, 0x0a, 0x02);
    qtest_outb(s, FLOPPY_BASE + reg_dor, 0x1c);
    qtest_outb(s, FLOPPY_BASE + reg_dir, 0);

    for (unsigned i = 0; i < ARRAY_SIZE(cmd); i++) {
        assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_msr), RQM);
        qtest_outb(s, FLOPPY_BASE + reg_fifo, cmd[i]);
    }
    for (int i = 0; i < 10 && !qtest_get_irq(s, FLOPPY_IRQ); i++) {
        qtest_clock_step(s, 1000000);
    }
    g_assert_true(qtest_get_irq(s, FLOPPY_IRQ));
    assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_msr), RQM | DIO);
    assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_fifo), 0x40);
    assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_fifo), 0x01);
    for (int i = 0; i < 5; i++) {
        qtest_inb(s, FLOPPY_BASE + reg_fifo);
    }
    g_assert_false(qtest_get_irq(s, FLOPPY_IRQ));
    qtest_memread(s, 0x8000, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), original, sizeof(original));
    qtest_quit(s);
}

/* PIIX terminal count and direction errors must agree with FDC results. */
static void test_piix_dma_completion(void)
{
    QTestState *s = qtest_init("-M pc,chipset-controllers=on -nodefaults "
                              "-device floppy,id=floppy0");
    const uint8_t cmd[] = { 0x46, 0, 0, 0, 1, 2, 1, 0x1b, 0xff };
    const uint8_t modes[] = { 0x4a, 0x46, 0x56 };
    uint8_t original[512], actual[512];

    qtest_irq_intercept_in(s, "ioapic");
    swap_test_insert(s, test_image);
    qtest_outb(s, FLOPPY_BASE + reg_dor, 0x1c);
    qtest_outb(s, FLOPPY_BASE + reg_dir, 0);
    swap_test_seek(s, 1);
    swap_test_seek(s, 0);
    qtest_outb(s, 0xd4, 0); /* Unmask cascade channel 4. */
    for (unsigned pass = 0; pass < ARRAY_SIZE(modes); pass++) {
        bool wrong = pass == 0;
        bool autoinit = pass == 2;

        memset(original, 0xa5, sizeof(original));
        qtest_memwrite(s, 0x8000, original, sizeof(original));
        qtest_outb(s, 0x0a, 6);
        qtest_inb(s, 0x08); /* Clear previous TC bits. */
        qtest_outb(s, 0x0c, 0);
        qtest_outb(s, 0x04, 0);
        qtest_outb(s, 0x04, 0x80);
        qtest_outb(s, 0x0c, 0);
        qtest_outb(s, 0x05, 0xff);
        qtest_outb(s, 0x05, 1);
        qtest_outb(s, 0x81, 0);
        qtest_outb(s, 0x0b, modes[pass]);
        qtest_outb(s, 0x0a, 2);
        for (unsigned i = 0; i < ARRAY_SIZE(cmd); i++) {
            assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_msr), RQM);
            qtest_outb(s, FLOPPY_BASE + reg_fifo, cmd[i]);
        }
        for (int i = 0; i < 10 && !qtest_get_irq(s, FLOPPY_IRQ); i++) {
            qtest_clock_step(s, 1000000);
        }
        g_assert_true(qtest_get_irq(s, FLOPPY_IRQ));
        uint8_t st0 = qtest_inb(s, FLOPPY_BASE + reg_fifo);
        uint8_t st1 = qtest_inb(s, FLOPPY_BASE + reg_fifo);
        g_assert_cmphex(st0 & 0xc0, ==, wrong ? 0x40 : 0);
        g_assert_cmphex(st1, ==, wrong ? 0x10 : 0);
        for (int i = 0; i < 5; i++) {
            qtest_inb(s, FLOPPY_BASE + reg_fifo);
        }
        g_assert_false(qtest_get_irq(s, FLOPPY_IRQ));
        g_assert_cmphex(qtest_inb(s, 0x08) & 4, ==, wrong ? 0 : 4);
        g_assert_cmphex(qtest_inb(s, 0x08) & 4, ==, 0);
        g_assert_cmphex(qtest_inb(s, 0x0f) & 4, ==,
                        !wrong && !autoinit ? 4 : 0);
        qtest_outb(s, 0x0c, 0);
        g_assert_cmphex(qtest_inb(s, 0x05), ==, 0xff);
        g_assert_cmphex(qtest_inb(s, 0x05), ==, wrong || autoinit ? 1 : 0xff);
        qtest_memread(s, 0x8000, actual, sizeof(actual));
        if (!wrong) {
            memset(original, 0, sizeof(original));
        }
        g_assert_cmpmem(actual, sizeof(actual), original, sizeof(original));
        swap_test_seek(s, 0);
    }
    qtest_quit(s);
}

/*
 * Format a normal 1.44 MB track using the four-byte sector IDs followed by
 * actual data verification. Invalid IDs or transfer length must not write.
 */
static void test_format_1440(void)
{
    for (unsigned pass = 0; pass < 5; pass++) {
        bool dma = pass != 0;
        bool invalid = pass == 2;
        bool short_dma = pass == 3;
        bool bad_count = pass == 4;
        bool ok = !invalid && !short_dma && !bad_count;
        char *image = NULL;
        uint8_t ids[18 * 4], data[512];
        unsigned offset = (2 * 18 + 18) * 512; /* C=1, H=1 */
        int fd = g_file_open_tmp("qtest-format-1440.XXXXXX", &image, NULL);
        QTestState *s;

        g_assert_cmpint(fd, >=, 0);
        g_assert_cmpint(ftruncate(fd, TEST_IMAGE_SIZE), ==, 0);
        close(fd);
        /* QMP medium changes retain the empty backend's read-only mode
         * unless explicitly overridden. This fixture requires writable media. */
        s = qtest_initf("-M pc,chipset-controllers=on -nodefaults "
                        "-drive if=floppy,format=raw,readonly=off,file=%s",
                        image);
        qtest_irq_intercept_in(s, "ioapic");
        qtest_outb(s, FLOPPY_BASE + reg_dor, dma ? 0x1c : 0x14);
        qtest_outb(s, FLOPPY_BASE + reg_dir, 0);
        swap_test_seek(s, 1);
        /* Confirm this is a writable, 18-sector medium before formatting. */
        qtest_outb(s, FLOPPY_BASE + reg_fifo, 0x04); /* SENSE DRIVE STATUS */
        qtest_outb(s, FLOPPY_BASE + reg_fifo, 4);
        assert_bit_clear(qtest_inb(s, FLOPPY_BASE + reg_fifo), 0x40);
        qtest_outb(s, FLOPPY_BASE + reg_fifo, 0x0e); /* DUMPREG */
        for (unsigned i = 0; i < 10; i++) {
            uint8_t reg = qtest_inb(s, FLOPPY_BASE + reg_fifo);
            if (i == 6) {
                g_assert_cmpuint(reg, ==, 18);
            }
        }
        /* Permuted IDs still address the same 18 logical sectors. */
        for (unsigned i = 0; i < 18; i++) {
            ids[4 * i] = 1;
            ids[4 * i + 1] = 1;
            ids[4 * i + 2] = 18 - i;
            ids[4 * i + 3] = 2;
        }
        if (invalid) {
            ids[sizeof(ids) - 2] = 18; /* duplicate R, missing sector 1 */
        }
        if (dma && !bad_count) {
            uint8_t count = sizeof(ids) - 1 - short_dma;

            qtest_memwrite(s, 0x8000, ids, sizeof(ids));
            qtest_outb(s, 0xd4, 0);
            qtest_outb(s, 0x0a, 6);
            qtest_inb(s, 0x08);
            qtest_outb(s, 0x0c, 0);
            qtest_outb(s, 0x04, 0);
            qtest_outb(s, 0x04, 0x80);
            qtest_outb(s, 0x0c, 0);
            qtest_outb(s, 0x05, count);
            qtest_outb(s, 0x05, 0);
            qtest_outb(s, 0x81, 0);
            qtest_outb(s, 0x0b, 0x4a); /* memory to device, channel 2 */
            qtest_outb(s, 0x0a, 2);
        }

        const uint8_t cmd[] = { 0x4d, 4, 2, bad_count ? 17 : 18, 0x54, 0xf6 };
        for (unsigned i = 0; i < ARRAY_SIZE(cmd); i++) {
            assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_msr), RQM);
            assert_bit_clear(qtest_inb(s, FLOPPY_BASE + reg_msr), DIO);
            qtest_outb(s, FLOPPY_BASE + reg_fifo, cmd[i]);
        }
        if (!dma) {
            uint8_t msr = qtest_inb(s, FLOPPY_BASE + reg_msr);
            if (msr & DIO) {
                uint8_t status0 = qtest_inb(s, FLOPPY_BASE + reg_fifo);
                uint8_t status1 = qtest_inb(s, FLOPPY_BASE + reg_fifo);
                uint8_t status2 = qtest_inb(s, FLOPPY_BASE + reg_fifo);

                g_error("FORMAT TRACK terminated before ID transfer: "
                        "MSR=%02x ST0=%02x ST1=%02x ST2=%02x",
                        msr, status0, status1, status2);
            }
            for (unsigned i = 0; i < sizeof(ids); i++) {
                assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_msr), NONDMA | RQM);
                assert_bit_clear(qtest_inb(s, FLOPPY_BASE + reg_msr), DIO);
                qtest_outb(s, FLOPPY_BASE + reg_fifo, ids[i]);
            }
        }
        for (int i = 0; i < 10 && !qtest_get_irq(s, FLOPPY_IRQ); i++) {
            qtest_clock_step(s, 1000000);
        }
        g_assert_true(qtest_get_irq(s, FLOPPY_IRQ));
        uint8_t st0 = qtest_inb(s, FLOPPY_BASE + reg_fifo);
        uint8_t st1 = qtest_inb(s, FLOPPY_BASE + reg_fifo);
        g_assert_cmphex(st0 & 0xc0, ==, ok ? 0 : 0x40);
        g_assert_cmphex(st1, ==, ok ? 0 : short_dma ? 0x10 : 1);
        for (int i = 0; i < 5; i++) {
            qtest_inb(s, FLOPPY_BASE + reg_fifo);
        }
        g_assert_false(qtest_get_irq(s, FLOPPY_IRQ));
        if (dma && ok) {
            assert_bit_set(qtest_inb(s, 0x08), 4);
        }
        qtest_quit(s);

        fd = open(image, O_RDONLY | O_BINARY);
        g_assert_cmpint(fd, >=, 0);
        for (unsigned sector = 0; sector < TEST_IMAGE_SIZE / 512; sector++) {
            bool formatted = sector * 512 >= offset &&
                             sector * 512 < offset + 18 * 512;
            g_assert_cmpint(read(fd, data, sizeof(data)), ==, sizeof(data));
            for (unsigned i = 0; i < sizeof(data); i++) {
                g_assert_cmphex(data[i], ==, ok && formatted ? 0xf6 : 0);
            }
        }
        close(fd);
        unlink(image);
        g_free(image);
    }
}

static void test_verify(void)
{
    uint8_t ret;

    ret = send_read_command(CMD_VERIFY);
    g_assert(ret == 0);
}

/* success if no crash or abort */
static void fuzz_registers(void)
{
    unsigned int i;

    for (i = 0; i < 1000; i++) {
        uint8_t reg, val;

        reg = (uint8_t)g_test_rand_int_range(0, 8);
        val = (uint8_t)g_test_rand_int_range(0, 256);

        outb(FLOPPY_BASE + reg, val);
        inb(FLOPPY_BASE + reg);
    }
}

static bool qtest_check_clang_sanitizer(void)
{
#ifdef QEMU_SANITIZE_ADDRESS
    return true;
#else
    g_test_skip("QEMU not configured using --enable-asan");
    return false;
#endif
}
static void test_cve_2021_20196(void)
{
    QTestState *s;

    if (!qtest_check_clang_sanitizer()) {
        return;
    }

    s = qtest_initf("-nographic -m 32M -nodefaults " DRIVE_FLOPPY_BLANK);

    qtest_outw(s, 0x3f4, 0x0500);
    qtest_outb(s, 0x3f5, 0x00);
    qtest_outb(s, 0x3f5, 0x00);
    qtest_outw(s, 0x3f4, 0x0000);
    qtest_outb(s, 0x3f5, 0x00);
    qtest_outw(s, 0x3f1, 0x0400);
    qtest_outw(s, 0x3f4, 0x0000);
    qtest_outw(s, 0x3f4, 0x0000);
    qtest_outb(s, 0x3f5, 0x00);
    qtest_outb(s, 0x3f5, 0x01);
    qtest_outw(s, 0x3f1, 0x0500);
    qtest_outb(s, 0x3f5, 0x00);
    qtest_quit(s);
}

static void test_cve_2021_3507(void)
{
    QTestState *s;

    s = qtest_initf("-nographic -m 32M -nodefaults "
                    "-drive file=%s,format=raw,if=floppy,snapshot=on",
                    test_image);
    qtest_outl(s, 0x9, 0x0a0206);
    qtest_outw(s, 0x3f4, 0x1600);
    qtest_outw(s, 0x3f4, 0x0000);
    qtest_outw(s, 0x3f4, 0x0000);
    qtest_outw(s, 0x3f4, 0x0000);
    qtest_outw(s, 0x3f4, 0x0200);
    qtest_outw(s, 0x3f4, 0x0200);
    qtest_outw(s, 0x3f4, 0x0000);
    qtest_outw(s, 0x3f4, 0x0000);
    qtest_outw(s, 0x3f4, 0x0000);
    qtest_quit(s);
}

static void fdc_config_cmd(QTestState *s, uint8_t cmd)
{
    g_assert_cmphex(qtest_inb(s, FLOPPY_BASE + reg_msr) & (RQM | DIO),
                    ==, RQM);
    qtest_outb(s, FLOPPY_BASE + reg_fifo, cmd);
}

static uint8_t fdc_config_result(QTestState *s)
{
    g_assert_cmphex(qtest_inb(s, FLOPPY_BASE + reg_msr) & (RQM | DIO),
                    ==, RQM | DIO);
    return qtest_inb(s, FLOPPY_BASE + reg_fifo);
}

static void fdc_check_config(QTestState *s, bool locked,
                             uint8_t config, uint8_t pretrack)
{
    uint8_t result[10];

    fdc_config_cmd(s, 0x0e); /* DUMPREG */
    for (int i = 0; i < ARRAY_SIZE(result); i++) {
        result[i] = fdc_config_result(s);
    }
    g_assert_cmphex(result[7] & 0x80, ==, locked ? 0x80 : 0);
    g_assert_cmphex(result[8], ==, config);
    g_assert_cmphex(result[9], ==, pretrack);
}

static void fdc_program_config(QTestState *s)
{
    fdc_config_cmd(s, 0x13);
    fdc_config_cmd(s, 0);
    fdc_config_cmd(s, 0x47);
    fdc_config_cmd(s, 0x12);
}

static void fdc_config_reset(QTestState *s, bool dsr)
{
    if (dsr) {
        qtest_outb(s, FLOPPY_BASE + reg_dsr, 0x80);
    } else {
        qtest_outb(s, FLOPPY_BASE + reg_dor, 0x08);
        qtest_outb(s, FLOPPY_BASE + reg_dor, 0x0c);
    }
    for (int i = 0; i < 4; i++) {
        fdc_config_cmd(s, CMD_SENSE_INT);
        g_assert_cmphex(fdc_config_result(s), ==, 0xc0 + i);
        fdc_config_result(s);
    }
}

static void test_i82078_config_reset(void)
{
    QTestState *s = qtest_init("-M pc -device floppy,id=fdreset");

    fdc_config_cmd(s, 0x10); /* VERSION */
    g_assert_cmphex(fdc_config_result(s), ==, 0x90);
    fdc_check_config(s, false, 0x20, 0);
    for (int dsr = 0; dsr < 2; dsr++) {
        fdc_program_config(s);
        fdc_config_reset(s, dsr);
        fdc_check_config(s, false, 0x20, 0);

        fdc_program_config(s);
        fdc_config_cmd(s, 0x94); /* LOCK */
        g_assert_cmphex(fdc_config_result(s), ==, 0x10);
        fdc_config_reset(s, dsr);
        fdc_check_config(s, true, 0x47, 0x12);

        fdc_config_cmd(s, 0x14); /* UNLOCK */
        g_assert_cmphex(fdc_config_result(s), ==, 0);
        fdc_config_reset(s, dsr);
        fdc_check_config(s, false, 0x20, 0);
    }

    fdc_program_config(s);
    fdc_config_cmd(s, 0x94);
    g_assert_cmphex(fdc_config_result(s), ==, 0x10);
    qtest_system_reset(s);
    fdc_check_config(s, false, 0x20, 0);
    qtest_quit(s);
}

/* Exercise the reset sequence used by a protected-mode floppy driver. */
static void test_i82078_reset_pending_io(void)
{
    QTestState *s = qtest_init("-machine pc -nodefaults "
                              "-device floppy,id=floppy0");
    const uint8_t cmd[] = { CMD_READ, 0, 0, 0, 1, 2, 1, 0x1b, 0xff };
    uint8_t original[512], actual[512];

    qtest_irq_intercept_in(s, "ioapic");
    swap_test_insert(s, test_image);
    qtest_outb(s, FLOPPY_BASE + reg_dor, 0x1c);
    swap_test_seek(s, 1);

    /* A newly inserted disk must remain changed across software reset. */
    swap_test_insert(s, test_image);
    assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_dir), DSKCHG);
    fdc_config_cmd(s, CMD_READ_ID);
    fdc_config_cmd(s, 0);

    /* Hold reset while polling status and waiting past READ ID completion. */
    qtest_outb(s, FLOPPY_BASE + reg_dor, 0x18);
    for (int i = 0; i < 4; i++) {
        assert_bit_clear(qtest_inb(s, FLOPPY_BASE + reg_msr), RQM);
        assert_bit_clear(qtest_inb(s, FLOPPY_BASE + reg_dor), 4);
        qtest_clock_step(s, 20000000);
        g_assert_false(qtest_get_irq(s, FLOPPY_IRQ));
    }
    qtest_outb(s, FLOPPY_BASE + reg_dor, 0x1c);
    g_assert_true(qtest_get_irq(s, FLOPPY_IRQ));
    for (int i = 0; i < 4; i++) {
        fdc_config_cmd(s, CMD_SENSE_INT);
        g_assert_cmphex(fdc_config_result(s), ==, 0xc0 + i);
        fdc_config_result(s);
    }
    g_assert_false(qtest_get_irq(s, FLOPPY_IRQ));
    assert_bit_set(qtest_inb(s, FLOPPY_BASE + reg_dir), DSKCHG);
    swap_test_seek(s, 1);
    swap_test_seek(s, 0);

    /* Keep channel 2 masked so the read remains pending at the FDC. */
    memset(original, 0xa5, sizeof(original));
    qtest_memwrite(s, 0x8000, original, sizeof(original));
    qtest_outb(s, 0x0a, 0x06);
    qtest_outb(s, 0x0c, 0);
    qtest_outb(s, 0x04, 0x00);
    qtest_outb(s, 0x04, 0x80);
    qtest_outb(s, 0x0c, 0);
    qtest_outb(s, 0x05, 0xff);
    qtest_outb(s, 0x05, 0x01);
    qtest_outb(s, 0x81, 0);
    qtest_outb(s, 0x0b, 0x46);
    qtest_outb(s, FLOPPY_BASE + reg_dir, 0);
    for (unsigned i = 0; i < ARRAY_SIZE(cmd); i++) {
        fdc_config_cmd(s, cmd[i]);
    }
    assert_bit_set(qtest_inb(s, 0x08), 0x40); /* DMA2 request */
    qtest_outb(s, FLOPPY_BASE + reg_dor, 0x18);
    assert_bit_clear(qtest_inb(s, 0x08), 0x40);
    qtest_outb(s, 0x0a, 0x02);
    qtest_clock_step(s, 100000000);
    qtest_memread(s, 0x8000, actual, sizeof(actual));
    g_assert_cmpmem(actual, sizeof(actual), original, sizeof(original));
    g_assert_false(qtest_get_irq(s, FLOPPY_IRQ));
    qtest_outb(s, FLOPPY_BASE + reg_dor, 0x1c);
    g_assert_true(qtest_get_irq(s, FLOPPY_IRQ));
    qtest_quit(s);
}

/* Software resets leave motor outputs under DOR control. */
static void test_i82078_motor_reset(void)
{
    QTestState *s = qtest_init("-machine pc -nodefaults "
                              "-device floppy,id=floppy0 "
                              "-device floppy,id=floppy1,unit=1");
    const uint8_t values[] = { 0x0c, 0x1c, 0x2d, 0x3c, 0x3d, 0xfc };

    for (unsigned i = 0; i < ARRAY_SIZE(values); i++) {
        uint8_t dor = values[i];
        uint8_t srb;

        qtest_outb(s, FLOPPY_BASE + reg_dor, dor);
        g_assert_cmphex(qtest_inb(s, FLOPPY_BASE + reg_dor), ==, dor);
        srb = qtest_inb(s, FLOPPY_BASE + 1) & 0x23;
        qtest_outb(s, FLOPPY_BASE + reg_dsr, 0x80);
        g_assert_cmphex(qtest_inb(s, FLOPPY_BASE + reg_dor), ==, dor);
        g_assert_cmphex(qtest_inb(s, FLOPPY_BASE + 1) & 0x23, ==, srb);
        for (int j = 0; j < 4; j++) {
            fdc_config_cmd(s, CMD_SENSE_INT);
            g_assert_cmphex(fdc_config_result(s), ==, 0xc0 + j);
            fdc_config_result(s);
        }
        qtest_outb(s, FLOPPY_BASE + reg_dor, dor & ~4);
        qtest_outb(s, FLOPPY_BASE + reg_dor, dor);
        g_assert_cmphex(qtest_inb(s, FLOPPY_BASE + reg_dor), ==, dor);
        g_assert_cmphex(qtest_inb(s, FLOPPY_BASE + 1) & 0x23, ==, srb);
        for (int j = 0; j < 4; j++) {
            fdc_config_cmd(s, CMD_SENSE_INT);
            fdc_config_result(s);
            fdc_config_result(s);
        }
    }
    qtest_system_reset(s);
    assert_bit_clear(qtest_inb(s, FLOPPY_BASE + reg_dor), 0xf0);
    qtest_quit(s);
}

int main(int argc, char **argv)
{
    int fd;
    int ret;

    /* Create a temporary raw image */
    fd = g_file_open_tmp("qtest.XXXXXX", &test_image, NULL);
    g_assert(fd >= 0);
    ret = ftruncate(fd, TEST_IMAGE_SIZE);
    g_assert(ret == 0);
    close(fd);

    /* Run the tests */
    g_test_init(&argc, &argv, NULL);

    qtest_start("-machine pc -device floppy,id=floppy0");
    qtest_irq_intercept_in(global_qtest, "ioapic");
    qtest_add_func("/fdc/cmos", test_cmos);
    qtest_add_func("/fdc/i82078/config-reset", test_i82078_config_reset);
    qtest_add_func("/fdc/i82078/reset-pending-io", test_i82078_reset_pending_io);
    qtest_add_func("/fdc/i82078/motor-reset", test_i82078_motor_reset);
    qtest_add_func("/fdc/no_media_on_start", test_no_media_on_start);
    qtest_add_func("/fdc/read_without_media", test_read_without_media);
    qtest_add_func("/fdc/media_change", test_media_change);
    qtest_add_func("/fdc/installer-media-swap", test_installer_media_swap);
    qtest_add_func("/fdc/fat12-media-swap", test_fat12_media_swap);
    qtest_add_func("/fdc/dmf-media-swap", test_dmf_media_swap);
    qtest_add_func("/fdc/sense_interrupt", test_sense_interrupt);
    qtest_add_func("/fdc/relative_seek", test_relative_seek);
    qtest_add_func("/fdc/read_id", test_read_id);
    qtest_add_func("/fdc/verify", test_verify);
    qtest_add_func("/fdc/format-1440", test_format_1440);
    qtest_add_func("/fdc/read-dma-error", test_read_dma_error);
    qtest_add_func("/fdc/piix-dma-completion", test_piix_dma_completion);
    qtest_add_func("/fdc/media_insert", test_media_insert);
    qtest_add_func("/fdc/read_no_dma_1", test_read_no_dma_1);
    qtest_add_func("/fdc/read_no_dma_18", test_read_no_dma_18);
    qtest_add_func("/fdc/read_no_dma_19", test_read_no_dma_19);
    qtest_add_func("/fdc/fuzz-registers", fuzz_registers);
    qtest_add_func("/fdc/fuzz/cve_2021_20196", test_cve_2021_20196);
    qtest_add_func("/fdc/fuzz/cve_2021_3507", test_cve_2021_3507);

    ret = g_test_run();

    /* Cleanup */
    qtest_end();
    unlink(test_image);
    g_free(test_image);

    return ret;
}
