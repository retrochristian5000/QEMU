/*
 * QTest testcase for vga cards
 *
 * Copyright (c) 2014 Red Hat, Inc
 *
 * This work is licensed under the terms of the GNU GPL, version 2 or later.
 * See the COPYING file in the top-level directory.
 */

#include "qemu/osdep.h"
#include "hw/display/vga_regs.h"
#include "hw/pci/pci_ids.h"
#include "hw/pci/pci_regs.h"
#include "libqtest.h"
#include "libqos/libqos-pc.h"
#include "libqos/virtio-pci.h"
#include "qemu/bswap.h"
#include "standard-headers/linux/virtio_config.h"
#include "standard-headers/linux/virtio_gpu.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"

#define VGA_LEGACY_MEM_BASE 0xa0000

static QDict *find_pci_device(QList *buses, const char *qdev_id);
static void cirrus_pci_command(QTestState *qts, uint32_t address,
                               uint16_t command);

static void pci_multihead(void)
{
    QTestState *qts;
    QDict *resp;
    QList *buses;

    qts = qtest_init("-vga none -device VGA,id=video0"
                     " -device secondary-vga,id=video1");

    /* A second host window is not enough: the guest must enumerate
     * two distinct PCI display adapters. */
    resp = qtest_qmp(qts, "{'execute': 'query-pci'}");
    g_assert(qdict_haskey(resp, "return"));
    buses = qdict_get_qlist(resp, "return");
    g_assert_nonnull(find_pci_device(buses, "video0"));
    g_assert_nonnull(find_pci_device(buses, "video1"));
    qobject_unref(resp);
    qtest_quit(qts);
}

static void test_vga(gconstpointer data)
{
    QTestState *qts;

    qts = qtest_initf("-vga none -device %s", (const char *)data);
    qtest_quit(qts);
}

static void test_virtio_gpu_edid_refresh(gconstpointer opaque)
{
    unsigned refresh_mhz = GPOINTER_TO_UINT(opaque);
    unsigned expected_hz = refresh_mhz ? refresh_mhz / 1000 : 75;
    QOSState *qs = qtest_pc_boot("-machine pc -nodefaults -vga none "
                                "-device virtio-gpu-pci,addr=08.0,"
                                "max_outputs=2,disable-legacy=on,refresh_rate=%u",
                                refresh_mhz);
    QPCIAddress addr = { .devfn = QPCI_DEVFN(8, 0) };
    QVirtioPCIDevice *pci = virtio_pci_new(qs->pcibus, &addr);
    QVirtioDevice *dev;
    QVirtQueue *vq;
    struct virtio_gpu_cmd_get_edid req = {
        .hdr.type = cpu_to_le32(VIRTIO_GPU_CMD_GET_EDID),
    };
    struct virtio_gpu_resp_edid resp;
    uint64_t request = guest_alloc(&qs->alloc, sizeof(req));
    uint64_t response = guest_alloc(&qs->alloc, sizeof(resp));

    g_assert_nonnull(pci);
    dev = &pci->vdev;
    qvirtio_pci_start_hw(&pci->obj);
    qvirtio_set_features(dev, (1ULL << VIRTIO_F_VERSION_1) |
                             (1ULL << VIRTIO_GPU_F_EDID));
    vq = qvirtqueue_setup(dev, &qs->alloc, 0);
    qvirtio_set_driver_ok(dev);

    for (unsigned i = 0; i < 2; i++) {
        uint32_t head;
        const uint8_t *dtd;
        uint32_t htotal, vtotal, pixel_clock;

        req.scanout = cpu_to_le32(i);
        qtest_memwrite(qs->qts, request, &req, sizeof(req));
        head = qvirtqueue_add(qs->qts, vq, request, sizeof(req), false, true);
        qvirtqueue_add(qs->qts, vq, response, sizeof(resp), true, false);
        qvirtqueue_kick(qs->qts, dev, vq, head);
        qvirtio_wait_used_elem(qs->qts, dev, vq, head, NULL,
                               5 * G_USEC_PER_SEC);
        qtest_memread(qs->qts, response, &resp, sizeof(resp));

        g_assert_cmphex(le32_to_cpu(resp.hdr.type), ==,
                        VIRTIO_GPU_RESP_OK_EDID);
        g_assert_cmpuint(le32_to_cpu(resp.size), >=, 128);

        /* First detailed timing descriptor: dot clock / total pixels. */
        dtd = &resp.edid[54];
        pixel_clock = lduw_le_p(dtd) * 10000;
        htotal = dtd[2] + ((dtd[4] & 0xf0) << 4) +
                 dtd[3] + ((dtd[4] & 0x0f) << 8);
        vtotal = dtd[5] + ((dtd[7] & 0xf0) << 4) +
                 dtd[6] + ((dtd[7] & 0x0f) << 8);
        g_assert_cmpuint(htotal * vtotal, >, 0);
        g_assert_cmpuint((pixel_clock + htotal * vtotal / 2) /
                         (htotal * vtotal), ==,
                         expected_hz);
    }

    qvirtqueue_cleanup(dev->bus, vq, &qs->alloc);
    guest_free(&qs->alloc, response);
    guest_free(&qs->alloc, request);
    qos_object_destroy(&pci->obj);
    qtest_pc_shutdown(qs);
}

static void vga_seq_write(QTestState *qts, uint8_t index, uint8_t value)
{
    qtest_outb(qts, VGA_SEQ_I, index);
    qtest_outb(qts, VGA_SEQ_D, value);
}

static uint8_t vga_seq_read(QTestState *qts, uint8_t index)
{
    qtest_outb(qts, VGA_SEQ_I, index);
    return qtest_inb(qts, VGA_SEQ_D);
}

static uint8_t vga_crtc_read(QTestState *qts, uint8_t index)
{
    qtest_outb(qts, VGA_CRT_IC, index);
    return qtest_inb(qts, VGA_CRT_DC);
}

static void vga_gfx_write(QTestState *qts, uint8_t index, uint8_t value)
{
    qtest_outb(qts, VGA_GFX_I, index);
    qtest_outb(qts, VGA_GFX_D, value);
}

static uint8_t vga_gfx_read(QTestState *qts, uint8_t index)
{
    qtest_outb(qts, VGA_GFX_I, index);
    return qtest_inb(qts, VGA_GFX_D);
}

static void test_isa_cirrus_profile_for(const char *model, uint8_t chip_id)
{
    QTestState *qts = qtest_initf("-vga none -device %s", model);

    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);

    g_assert_cmphex(vga_crtc_read(qts, 0x27), ==, chip_id);
    g_assert_cmphex(vga_seq_read(qts, 0x17), ==, 0x38);
    g_assert_cmphex(vga_seq_read(qts, 0x0f) & 0x18, ==, 0x18);

    vga_gfx_write(qts, 0x2a, 0x3f);
    vga_gfx_write(qts, 0x2e, 0x3f);
    g_assert_cmphex(vga_gfx_read(qts, 0x2a), ==, 0x1f);
    g_assert_cmphex(vga_gfx_read(qts, 0x2e), ==, 0x1f);

    /* Later GR33 mode extensions are not implemented by GD5426/5428. */
    vga_gfx_write(qts, 0x33, 0x07);
    g_assert_cmphex(vga_gfx_read(qts, 0x33), ==, 0xff);

    /*
     * SR17[2] enables BitBLT MMIO on later Cirrus chips, but the
     * CL-GD5426/5428 predate that capability.  Keep the B8000 aperture
     * unmapped even if software sets the otherwise writable bit.
     */
    vga_gfx_write(qts, 0x00, 0x5a);
    vga_seq_write(qts, 0x07, 0x01);
    vga_seq_write(qts, 0x17, 0x04);
    g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE + 0x18000),
                    ==, 0xff);

    qtest_quit(qts);
}

static void test_isa_cirrus_profile(void)
{
    test_isa_cirrus_profile_for("cirrus-vga-generic-isa", 0x98);
}

static void test_isa_cirrus_gd5428_profile(void)
{
    test_isa_cirrus_profile_for("gd5428", 0x98);
}

static void test_isa_cirrus_gd5426_profile(void)
{
    test_isa_cirrus_profile_for("gd5426", 0x90);
}

static void test_isa_cirrus_installed_memory(gconstpointer opaque)
{
    const char *model = opaque;

    for (unsigned mb = 1; mb <= 2; mb++) {
        QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                    "-device %s,vgamem_mb=%u", model, mb);

        qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
        vga_seq_write(qts, 0x06, 0x12);
        g_assert_cmphex(vga_crtc_read(qts, 0x27), ==,
                        !strcmp(model, "gd5426") ? 0x90 : 0x98);
        g_assert_cmphex(vga_seq_read(qts, 0x0f) & 0x18, ==,
                        mb == 1 ? 0x10 : 0x18);

        /* Packed pixels, separate banks, 16 KiB bank granularity. */
        vga_seq_write(qts, 0x07, 0x01);
        vga_gfx_write(qts, 0x0b, 0x21);
        vga_gfx_write(qts, 0x09, 0);
        qtest_writeb(qts, VGA_LEGACY_MEM_BASE, 0x5a);
        g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE), ==, 0x5a);

        /* Bank 0x40 starts at 1 MiB: outside the smaller allocation. */
        vga_gfx_write(qts, 0x09, 0x40);
        qtest_writeb(qts, VGA_LEGACY_MEM_BASE, 0xa5);
        g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE), ==,
                        mb == 1 ? 0xff : 0xa5);
        vga_gfx_write(qts, 0x09, 0);
        g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE), ==, 0x5a);

        /* Exercise bank 1 independently of bank 0. */
        vga_gfx_write(qts, 0x0a, 0x40);
        qtest_writeb(qts, VGA_LEGACY_MEM_BASE + 0x8000, 0x69);
        g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE + 0x8000),
                        ==, mb == 1 ? 0xff : 0x69);
        g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE), ==, 0x5a);
        qtest_quit(qts);
    }
}

static void test_isa_cirrus_gd5422_profile(void)
{
    QTestState *qts = qtest_init("-vga none -device gd5422");

    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);

    g_assert_cmphex(vga_crtc_read(qts, 0x27), ==, 0x8c);
    g_assert_cmphex(vga_seq_read(qts, 0x17), ==, 0x38);
    g_assert_cmphex(vga_seq_read(qts, 0x0f) & 0x18, ==, 0x10);

    /* GD5422 has no BitBLT engine: a start request cannot leave it busy. */
    vga_gfx_write(qts, 0x31, 0x02);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x03, ==, 0);

    qtest_quit(qts);
}

static void test_isa_cirrus_gd5424_profile(void)
{
    QTestState *qts = qtest_init("-vga none -device gd5424");

    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);

    g_assert_cmphex(vga_crtc_read(qts, 0x27), ==, 0x94);
    g_assert_cmphex(vga_seq_read(qts, 0x17), ==, 0x38);
    g_assert_cmphex(vga_seq_read(qts, 0x0f) & 0x18, ==, 0x10);

    /* No later BitBLT extensions or active accelerator. */
    vga_gfx_write(qts, 0x33, 0x04);
    g_assert_cmphex(vga_gfx_read(qts, 0x33) & 0x04, ==, 0);
    vga_gfx_write(qts, 0x31, 0x02);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x03, ==, 0);

    qtest_quit(qts);
}

static void test_vlb_cirrus_decoder(gconstpointer data)
{
    uint32_t base = GPOINTER_TO_UINT(data);
    QTestState *qts = qtest_initf(
        "-m 128 -vga none -device gd5430-vlb,lfb-base=0x%x", base);

    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);

    g_assert_cmphex(vga_crtc_read(qts, 0x27), ==, 0xa0);
    g_assert_cmphex(vga_seq_read(qts, 0x17) & 0x38, ==, 0x10);

    /* At 64 MiB, disabled decoding must expose the underlying RAM. */
    if (base == 0x04000000U) {
        qtest_writeb(qts, base + 0x1234, 0x39);
    }

    /* SR07[7:4] enables the VLB window even when the low nibble is 0. */
    vga_seq_write(qts, 0x07, 0x10);
    qtest_writeb(qts, base + 0x1234, 0x56);
    g_assert_cmphex(qtest_readb(qts, base + 0x1234), ==, 0x56);
    /* The 4 MiB VLB window wraps around the GD5430's 2 MiB VRAM. */
    g_assert_cmphex(qtest_readb(qts, base + 0x200000 + 0x1234), ==, 0x56);

    vga_seq_write(qts, 0x07, 0x00);
    if (base == 0x04000000U) {
        g_assert_cmphex(qtest_readb(qts, base + 0x1234), ==, 0x39);
    }
    vga_seq_write(qts, 0x07, 0x80);
    g_assert_cmphex(qtest_readb(qts, base + 0x1234), ==, 0x56);

    qtest_quit(qts);
}

static void test_gd5430_vlb_1mb(void)
{
    const uint32_t base = 0x04000000U;
    QTestState *qts = qtest_init("-m 128 -vga none "
                                  "-device gd5430-vlb,vgamem_mb=1");

    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);
    g_assert_cmphex(vga_seq_read(qts, 0x15), ==, 2);
    g_assert_cmphex(vga_seq_read(qts, 0x0f) & 0x18, ==, 0x10);
    vga_seq_write(qts, 0x07, 0x10);
    qtest_writeb(qts, base + 0x1234, 0x56);
    g_assert_cmphex(qtest_readb(qts, base + 0x101234), ==, 0x56);
    g_assert_cmphex(qtest_readb(qts, base + 0x301234), ==, 0x56);
    qtest_quit(qts);
}

static void vga_attr_write(QTestState *qts, uint8_t index, uint8_t value)
{
    qtest_inb(qts, VGA_IS1_RC);
    qtest_outb(qts, VGA_ATT_W, index);
    qtest_outb(qts, VGA_ATT_W, value);
}

static uint8_t vga_attr_read(QTestState *qts, uint8_t index)
{
    qtest_inb(qts, VGA_IS1_RC);
    qtest_outb(qts, VGA_ATT_W, index);
    return qtest_inb(qts, VGA_ATT_R);
}

static void vga_prepare_memory_access(QTestState *qts, bool chain4)
{
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, VGA_SEQ_RESET, 0x03);
    vga_seq_write(qts, VGA_SEQ_PLANE_WRITE, VGA_SR02_ALL_PLANES);
    vga_seq_write(qts, VGA_SEQ_MEMORY_MODE,
                  VGA_SR04_EXT_MEM | VGA_SR04_SEQ_MODE |
                  (chain4 ? VGA_SR04_CHN_4M : 0));
    vga_gfx_write(qts, VGA_GFX_PLANE_READ, 0);
    vga_gfx_write(qts, VGA_GFX_MODE, 0);
    vga_gfx_write(qts, VGA_GFX_MISC, 0);
    vga_gfx_write(qts, VGA_GFX_BIT_MASK, 0xff);
}

/* CR22 reads the last VGA planar memory latch, not a stored CRTC byte. */
static void test_gd5446_latch_readback(gconstpointer opaque)
{
    const char *model = opaque;
    static const uint8_t values[][4] = {
        { 0x12, 0x34, 0x56, 0x78 },
        { 0x87, 0x65, 0x43, 0x21 },
    };
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    cirrus_pci_command(qts, 0x80002000, 3);
    vga_prepare_memory_access(qts, false);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 0);
    vga_gfx_write(qts, 1, 0);
    vga_gfx_write(qts, 3, 0);
    for (unsigned i = 0; i < ARRAY_SIZE(values); i++) {
        for (unsigned plane = 0; plane < 4; plane++) {
            vga_seq_write(qts, VGA_SEQ_PLANE_WRITE, 1 << plane);
            qtest_writeb(qts, VGA_LEGACY_MEM_BASE + i, values[i][plane]);
        }
    }
    vga_seq_write(qts, VGA_SEQ_PLANE_WRITE, 0x0f);

    for (unsigned mode = 0; mode < 2; mode++) {
        vga_gfx_write(qts, VGA_GFX_MODE, mode ? 8 : 0);
        for (unsigned i = 0; i < ARRAY_SIZE(values); i++) {
            vga_gfx_write(qts, VGA_GFX_PLANE_READ, 0);
            qtest_readb(qts, VGA_LEGACY_MEM_BASE + i);
            for (unsigned plane = 0; plane < 4; plane++) {
                vga_gfx_write(qts, VGA_GFX_PLANE_READ, plane);
                g_assert_cmphex(vga_crtc_read(qts, 0x22), ==,
                                values[i][plane]);
                qtest_outb(qts, VGA_CRT_DC, 0xff);
                g_assert_cmphex(vga_crtc_read(qts, 0x22), ==,
                                values[i][plane]);
            }
        }
    }
    qtest_quit(qts);
}

static void test_vga_attribute_palette_ipas(void)
{
    QTestState *qts = qtest_init("-vga none -device VGA");

    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_attr_write(qts, VGA_ATC_PALETTE3, 0x12);

    qtest_inb(qts, VGA_IS1_RC);
    qtest_outb(qts, VGA_ATT_W,
               VGA_AR_ENABLE_DISPLAY | VGA_ATC_PALETTE3);
    qtest_outb(qts, VGA_ATT_W, 0x2a);

    g_assert_cmphex(vga_attr_read(qts, VGA_ATC_PALETTE3), ==, 0x12);
    qtest_quit(qts);
}

static void test_vga_pel_mask(void)
{
    QTestState *qts = qtest_init("-vga none -device VGA");

    qtest_outb(qts, VGA_PEL_MSK, 0x5a);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0x5a);

    qtest_outb(qts, VGA_PEL_MSK, 0xff);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0xff);
    qtest_quit(qts);
}

static void test_cirrus_gray_palette(void)
{
    QTestState *qts = qtest_init("-vga none -device cirrus-vga-generic");

    /* The mask must not alter the DAC RGB values or hidden DAC register. */
    qtest_inb(qts, VGA_PEL_IW);
    qtest_outb(qts, VGA_PEL_MSK, 0x0f);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0x0f);
    }
    qtest_outb(qts, VGA_PEL_MSK, 0x00); /* hidden DAC write */
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0x0f);
    qtest_inb(qts, VGA_PEL_IW);

    qtest_outb(qts, VGA_PEL_IW, 0x37);
    for (int i = 0; i < 3; i++) {
        qtest_outb(qts, VGA_PEL_D, 0x2a);
    }
    qtest_outb(qts, VGA_PEL_IR, 0x37);
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, 0x2a);
    }

    qtest_outb(qts, VGA_PEL_MSK, 0xff);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0xff);
    qtest_quit(qts);
}

static void cirrus_dac_unlock(QTestState *qts, uint8_t mask)
{
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, mask);
    }
}

/* TRM 8.26/B5: MD54's 6.8 kOhm pull-down sets GR17[3] at reset. */
static void test_gd5446_cf6_strap(gconstpointer opaque)
{
    const char *model = opaque;
    bool pull = strstr(model, "md54-pulldown=on") != NULL;
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    for (unsigned boot = 0; boot < 2; boot++) {
        if (boot) {
            qtest_system_reset(qts);
        }
        cirrus_pci_command(qts, 0x80002000, 3);
        qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
        vga_seq_write(qts, 6, 0x12);
        g_assert_cmphex(vga_gfx_read(qts, 0x17) & 0xfc, ==, pull ? 8 : 0);

        /* Read-only counter/interrupt fields cannot be overwritten. */
        for (unsigned val = 0; val < 256; val++) {
            uint8_t line = vga_gfx_read(qts, 0x16);

            vga_gfx_write(qts, 0x16, val);
            vga_gfx_write(qts, 0x17, val);
            g_assert_cmphex(vga_gfx_read(qts, 0x16), ==, line);
            g_assert_cmphex(vga_gfx_read(qts, 0x17) & 0xfc, ==, val & 0x6c);
        }
        /* Complement the strap latch before reset to test resampling. */
        vga_gfx_write(qts, 0x17, pull ? 0 : 8);
    }
    qtest_quit(qts);
}

/* TRM 8.6 and Appendix B5: CF9 is sampled at reset, not writable. */
static void test_gd5446_cf9_strap(gconstpointer opaque)
{
    const char *model = opaque;
    bool standard = strstr(model, "dram-standard-ras=on") != NULL;
    unsigned strap = standard ? 4 : 0;
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    for (unsigned boot = 0; boot < 2; boot++) {
        if (boot) {
            qtest_system_reset(qts);
        }
        cirrus_pci_command(qts, 0x80002000, 3);
        qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
        vga_seq_write(qts, 6, 0x12);
        g_assert_cmphex(vga_seq_read(qts, 0x0f), ==, 0x98 | strap);
        g_assert_cmphex(vga_seq_read(qts, 0x1f), ==,
                        standard ? 0x22 : 0x2d);
        g_assert_cmphex(vga_gfx_read(qts, 0x18) & 4, ==,
                        standard ? 0 : 4);

        /* All possible writes must leave the strap unchanged. */
        for (unsigned val = 0; val < 256; val++) {
            vga_seq_write(qts, 0x0f, val);
            g_assert_cmphex(vga_seq_read(qts, 0x0f), ==,
                            (val & ~4U) | strap);
            /* Numerators/MCLK have seven bits; denominators have eight. */
            for (unsigned i = 0; i < 4; i++) {
                vga_seq_write(qts, 0x0b + i, val);
                g_assert_cmphex(vga_seq_read(qts, 0x0b + i), ==, val & 0x7f);
                vga_seq_write(qts, 0x1b + i, val);
                g_assert_cmphex(vga_seq_read(qts, 0x1b + i), ==, val);
            }
            vga_seq_write(qts, 0x1f, val);
            g_assert_cmphex(vga_seq_read(qts, 0x1f), ==, val & 0x7f);
        }
    }
    qtest_quit(qts);
}

/* GD5446 TRM 8.7-8.8: cursor coordinate bits are split across ports. */
static void test_gd5446_cursor_readback(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t config = 0x80002000U;
    static const unsigned high[] = { 0, 1, 0x7f, 0xff };
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    for (unsigned boot = 0; boot < 2; boot++) {
        if (boot) {
            qtest_system_reset(qts);
        }
        cirrus_pci_command(qts, config, 3);
        vga_seq_write(qts, 6, 0x12);

        /* Selecting an alias must not itself move the cursor. */
        for (unsigned axis = 0; axis < 2; axis++) {
            qtest_outb(qts, 0x3c4, 0xf0 | axis);
            g_assert_cmphex(qtest_inb(qts, 0x3c4), ==, 0x10 | axis);
            g_assert_cmphex(qtest_inb(qts, 0x3c5), ==, 0);
        }

        for (unsigned h = 0; h < ARRAY_SIZE(high); h++) {
            for (unsigned low = 0; low < 8; low++) {
                unsigned x = (high[h] << 3) | low;
                unsigned y = ((0xff - high[h]) << 3) | (7 - low);
                unsigned coordinates[] = { x, y };

                /* A word write is the documented programming sequence. */
                qtest_outw(qts, 0x3c4, (x << 5) | 0x10);
                qtest_outw(qts, 0x3c4, (y << 5) | 0x11);
                for (unsigned axis = 0; axis < 2; axis++) {
                    for (unsigned alias = 0; alias < 8; alias++) {
                        unsigned index = 0x10 | axis;
                        unsigned position = coordinates[axis];

                        qtest_outb(qts, 0x3c4, index | (alias << 5));
                        g_assert_cmphex(qtest_inb(qts, 0x3c4), ==,
                                        index | ((position & 7) << 5));
                        g_assert_cmphex(qtest_inb(qts, 0x3c5), ==,
                                        position >> 3);
                    }
                }

                /* Ordinary index reads are unaffected by cursor state. */
                qtest_outb(qts, 0x3c4, 6);
                g_assert_cmphex(qtest_inb(qts, 0x3c4), ==, 6);
                g_assert_cmphex(qtest_inb(qts, 0x3c5), ==, 0x12);
            }
        }
    }
    qtest_quit(qts);
}

static void test_gd5446_dac_sequence(void)
{
    static const uint16_t ports[] = {
        VGA_PEL_IR, VGA_PEL_IW, VGA_PEL_D,
    };
    QTestState *qts = qtest_init("-M pc -vga none -device gd5446-pci,addr=4");

    cirrus_pci_command(qts, 0x80002000, 3);
    /* The reset state must not require a dummy address-port read. */
    cirrus_dac_unlock(qts, 0xff);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0);
    qtest_outb(qts, VGA_PEL_MSK, 0x5a);
    cirrus_dac_unlock(qts, 0x5a);
    qtest_outb(qts, VGA_PEL_MSK, 0xc1);
    cirrus_dac_unlock(qts, 0x5a);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0xc1);

    /* Both directions of palette I/O must cancel a pending HDR access. */
    for (int i = 0; i < ARRAY_SIZE(ports); i++) {
        for (int write = 0; write < 2; write++) {
            qtest_outb(qts, VGA_PEL_IW, 0);
            cirrus_dac_unlock(qts, 0x5a);
            if (write) {
                qtest_outb(qts, ports[i], 0);
            } else {
                qtest_inb(qts, ports[i]);
            }
            qtest_outb(qts, VGA_PEL_MSK, 0xa5);
            cirrus_dac_unlock(qts, 0xa5);
            g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0xc1);
            qtest_outb(qts, VGA_PEL_MSK, 0x5a);
        }
    }

    /* An ordinary mask write also terminates a partial unlock. */
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0x5a);
    qtest_outb(qts, VGA_PEL_MSK, 0xff);
    cirrus_dac_unlock(qts, 0xff);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0xc1);

    /* The separate cursor DAC palette must not overwrite the normal LUT. */
    vga_seq_write(qts, 0x06, 0x12);
    vga_seq_write(qts, 0x12, 0);
    qtest_outb(qts, VGA_PEL_IW, 0x0f);
    qtest_outb(qts, VGA_PEL_D, 0x11);
    qtest_outb(qts, VGA_PEL_D, 0x22);
    qtest_outb(qts, VGA_PEL_D, 0x33);
    vga_seq_write(qts, 0x12, 2);
    qtest_outb(qts, VGA_PEL_IW, 0xff);
    qtest_outb(qts, VGA_PEL_D, 0x3f);
    qtest_outb(qts, VGA_PEL_D, 0);
    qtest_outb(qts, VGA_PEL_D, 0x15);
    qtest_outb(qts, VGA_PEL_IR, 0x0f);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, 0x3f);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, 0);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, 0x15);
    vga_seq_write(qts, 0x12, 0);
    qtest_outb(qts, VGA_PEL_IR, 0x0f);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, 0x11);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, 0x22);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, 0x33);

    qtest_system_reset(qts);
    cirrus_dac_unlock(qts, 0xff);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0);
    qtest_quit(qts);
}

static void test_vga_eram_memory_decode(void)
{
    static const bool chain4_modes[] = { false, true };

    for (int i = 0; i < ARRAY_SIZE(chain4_modes); i++) {
        QTestState *qts = qtest_init("-vga none -device VGA");
        uint8_t baseline = chain4_modes[i] ? 0x69 : 0x5a;
        uint8_t blocked = chain4_modes[i] ? 0x96 : 0xa5;

        vga_prepare_memory_access(qts, chain4_modes[i]);
        qtest_writeb(qts, VGA_LEGACY_MEM_BASE, baseline);
        g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE), ==, baseline);

        qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR);
        qtest_writeb(qts, VGA_LEGACY_MEM_BASE, blocked);
        qtest_outb(qts, VGA_MIS_W,
                   VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);

        g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE), ==, baseline);
        qtest_quit(qts);
    }
}

static QDict *find_pci_device(QList *buses, const char *qdev_id)
{
    QListEntry *bus_entry;

    QLIST_FOREACH_ENTRY(buses, bus_entry) {
        QDict *bus = qobject_to(QDict, qlist_entry_obj(bus_entry));
        QList *devices = qdict_get_qlist(bus, "devices");
        QListEntry *device_entry;

        QLIST_FOREACH_ENTRY(devices, device_entry) {
            QDict *device = qobject_to(QDict, qlist_entry_obj(device_entry));
            const char *id = qdict_get_try_str(device, "qdev_id");

            if (id && !strcmp(id, qdev_id)) {
                return device;
            }
        }
    }

    return NULL;
}

static void test_gd5430_default_rom(void)
{
    const uint32_t rom_base = 0xe0000000;
    QTestState *qts = qtest_init("-M pc -nodefaults -vga none "
                                "-device gd5430-pci,addr=4");
    uint32_t rom_mask;
    uint16_t pcir;
    unsigned int size;
    uint8_t checksum = 0;
    g_autofree uint8_t *rom = NULL;

    /* A default option ROM must expose a PCI expansion ROM BAR. */
    qtest_outl(qts, 0xcf8, 0x80002030);
    qtest_outl(qts, 0xcfc, 0xfffffffe);
    rom_mask = qtest_inl(qts, 0xcfc) & 0xfffff800;
    g_assert_cmphex(rom_mask, !=, 0);
    g_assert_cmphex(rom_mask, !=, 0xfffff800);
    qtest_outl(qts, 0xcfc, rom_base | 1);
    qtest_outl(qts, 0xcf8, 0x80002004);
    qtest_outw(qts, 0xcfc, 0x0002);

    g_assert_cmphex(qtest_readw(qts, rom_base), ==, 0xaa55);
    size = qtest_readb(qts, rom_base + 2) * 512U;
    pcir = qtest_readw(qts, rom_base + 0x18);
    g_assert_cmpuint(size, >, 0);
    g_assert_cmpuint(size, <=, (uint32_t)(~rom_mask + 1));
    g_assert_cmpuint(pcir + 8U, <=, size);
    rom = g_malloc(size);
    qtest_memread(qts, rom_base, rom, size);
    g_assert_cmpmem(rom + pcir, 4, "PCIR", 4);
    g_assert_cmphex(rom[pcir + 4] | (rom[pcir + 5] << 8), ==, 0x1013);
    g_assert_cmphex(rom[pcir + 6] | (rom[pcir + 7] << 8), ==, 0x00a0);
    for (unsigned int i = 0; i < size; i++) {
        checksum += rom[i];
    }
    g_assert_cmphex(checksum, ==, 0);
    qtest_quit(qts);
}

static void test_gd5434_pci_profile(gconstpointer opaque)
{
    unsigned mb = GPOINTER_TO_UINT(opaque);
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                  "-device gd5434-pci,addr=4,romfile=,"
                                  "vgamem_mb=%u", mb);

    qtest_outl(qts, 0xcf8, 0x80002000);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0x00a81013);
    qtest_outl(qts, 0xcf8, 0x80002010);
    qtest_outl(qts, 0xcfc, UINT32_MAX);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0xff000000);
    qtest_outl(qts, 0xcfc, 0xe0000000);
    qtest_outl(qts, 0xcf8, 0x80002014);
    qtest_outl(qts, 0xcfc, UINT32_MAX);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0);

    cirrus_pci_command(qts, 0x80002000, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);
    g_assert_cmphex(vga_crtc_read(qts, 0x27), ==, 0xa8);
    g_assert_cmphex(vga_seq_read(qts, 0x0f) & 0x98, ==,
                    mb == 1 ? 0x10 : mb == 2 ? 0x18 : 0x98);
    vga_gfx_write(qts, 0x12, 0x5a);
    g_assert_cmphex(vga_gfx_read(qts, 0x12), ==, 0x5a);
    vga_gfx_write(qts, 0x2a, 0xff);
    g_assert_cmphex(vga_gfx_read(qts, 0x2a), ==, 0x3f);

    /* Check the default PCI legacy decode policy. */
    cirrus_pci_command(qts, 0x80002000, 0);
    g_assert_cmphex(qtest_inb(qts, VGA_SEQ_I), ==, 0xff);
    qtest_quit(qts);
}

/*
 * Exercise the common VGA aperture on every registered Cirrus board.
 * Explicit PCI command routing isolates bus wiring from compatibility defaults.
 */
typedef struct CirrusWiringCase {
    const char *model;
    uint16_t chip;
    uint8_t bus;
    bool pci;
} CirrusWiringCase;

static const CirrusWiringCase cirrus_wiring_cases[] = {
    { "cirrus-vga-generic-isa", 0x98, 0x38, false },
    { "gd5422",               0x8c, 0x38, false },
    { "gd5424",               0x94, 0x38, false },
    { "gd5426",               0x90, 0x38, false },
    { "gd5428",               0x98, 0x38, false },
    { "gd5430-vlb",           0xa0, 0x10, false },
    { "gd5430-pci",           0xa0, 0x20, true },
    { "gd5434-pci",           0xa8, 0x20, true },
    { "cirrus-vga-generic",   0xb8, 0x20, true },
    { "cirrus-vga-generic-pci", 0xb8, 0x20, true },
    { "gd5446-pci",           0xb8, 0x20, true },
    { "gd5446a-pci",          0xb8, 0x20, true },
    { "gd5446b-pci",          0xb8, 0x00, true },
};

static void test_cirrus_board_wiring(gconstpointer opaque)
{
    const CirrusWiringCase *board = opaque;
    const uint32_t config = 0x80002000;
    const uint32_t text_base = 0xb8000;
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none -device %s%s",
                                 board->model,
                                 board->pci ? ",addr=4,romfile=,"
                                 "pci-legacy-decode=on" : "");

    if (board->pci) {
        qtest_outl(qts, 0xcf8, config);
        g_assert_cmphex(qtest_inl(qts, 0xcfc), ==,
                        ((uint32_t)board->chip << 16) | 0x1013);
        cirrus_pci_command(qts, config, 3);
    }
    vga_prepare_memory_access(qts, false);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 0);
    g_assert_cmphex(vga_crtc_read(qts, 0x27), ==, board->chip);
    g_assert_cmphex(vga_seq_read(qts, 0x17) & 0x38, ==, board->bus);

    /* Sequential planar byte accesses isolate physical aperture routing. */
    vga_gfx_write(qts, 1, 0);
    vga_gfx_write(qts, 3, 0);
    vga_gfx_write(qts, VGA_GFX_MISC, 0x0c);
    vga_seq_write(qts, VGA_SEQ_PLANE_WRITE, 1);
    qtest_writeb(qts, text_base + 0x100, 0x41);
    g_assert_cmphex(qtest_readb(qts, text_base + 0x100), ==, 0x41);
    g_assert_cmphex(qtest_readb(qts, 0xa0100), ==, 0xff);

    if (board->pci) {
        cirrus_pci_command(qts, config, PCI_COMMAND_IO);
        qtest_writeb(qts, text_base + 0x100, 0x58);
        g_assert_cmphex(vga_crtc_read(qts, 0x27), ==, board->chip);

        cirrus_pci_command(qts, config, PCI_COMMAND_MEMORY);
        g_assert_cmphex(qtest_inb(qts, VGA_SEQ_I), ==, 0xff);
        g_assert_cmphex(qtest_readb(qts, text_base + 0x100), ==, 0x41);
        qtest_writeb(qts, text_base + 0x100, 0x42);

        cirrus_pci_command(qts, config, 3);
        g_assert_cmphex(qtest_readb(qts, text_base + 0x100), ==, 0x42);
    }
    qtest_quit(qts);
}

static void test_cirrus_named_pci_profile(gconstpointer opaque)
{
    unsigned int gd5430_mb = GPOINTER_TO_UINT(opaque);
    bool gd5430 = gd5430_mb != 0;
    const char *model = gd5430 ? "gd5430-pci" : "gd5446-pci";
    unsigned chip = gd5430 ? 0xa0 : 0xb8;
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                  "-device %s,addr=4,romfile=,vgamem_mb=%u",
                                  model, gd5430 ? gd5430_mb : 4);

    qtest_outl(qts, 0xcf8, 0x80002000);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, (chip << 16) | 0x1013);

    /* BAR sizing must distinguish the Alpine and GD5446 layouts. */
    qtest_outl(qts, 0xcf8, 0x80002010);
    qtest_outl(qts, 0xcfc, 0xffffffff);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==,
                    gd5430 ? 0xff000008 : 0xfe000008);
    qtest_outl(qts, 0xcfc, 0);
    qtest_outl(qts, 0xcf8, 0x80002014);
    qtest_outl(qts, 0xcfc, 0xffffffff);
    if (gd5430) {
        g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0);
    }
    qtest_outl(qts, 0xcfc, 0);
    cirrus_pci_command(qts, 0x80002000, 3);

    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);
    g_assert_cmphex(vga_crtc_read(qts, 0x27), ==, chip);
    g_assert_cmphex(vga_seq_read(qts, 0x17) & 0x38, ==, 0x20);
    g_assert_cmphex(vga_seq_read(qts, 0x15), ==,
                    gd5430 ? gd5430_mb + 1 : 4);
    if (gd5430) {
        g_assert_cmphex(vga_seq_read(qts, 0x0f) & 0x18, ==,
                        gd5430_mb == 1 ? 0x10 : 0x18);
    }

    vga_gfx_write(qts, 0x12, 0x5a);
    g_assert_cmphex(vga_gfx_read(qts, 0x12), ==, gd5430 ? 0xff : 0x5a);
    vga_gfx_write(qts, 0x33, 0x04);
    g_assert_cmphex(vga_gfx_read(qts, 0x33) & 0x04, ==, gd5430 ? 0 : 4);
    vga_gfx_write(qts, 0x31, 0x80);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x80, ==, gd5430 ? 0 : 0x80);

    if (gd5430) {
        /* The named Alpine PCI profile defaults to PCI command routing. */
        cirrus_pci_command(qts, 0x80002000, 0);
        g_assert_cmphex(qtest_inb(qts, VGA_SEQ_I), ==, 0xff);
        cirrus_pci_command(qts, 0x80002000, 3);
        g_assert_cmphex(vga_crtc_read(qts, 0x27), ==, chip);
    }

    qtest_quit(qts);
}

static void test_cirrus_pci_identity(gconstpointer opaque)
{
    const char *model = opaque;
    bool rev_b = !strcmp(model, "gd5446b-pci");
    /* The explicit profile must also suppress the default VGA device. */
    QTestState *qts = qtest_initf("-device %s,id=cirrus", model);
    QDict *resp = qtest_qmp(qts, "{'execute': 'query-pci'}");
    QDict *device;
    QDict *id;
    QDict *class_info;
    uint32_t address;

    g_assert(qdict_haskey(resp, "return"));
    device = find_pci_device(qdict_get_qlist(resp, "return"), "cirrus");
    g_assert_nonnull(device);
    id = qdict_get_qdict(device, "id");
    class_info = qdict_get_qdict(device, "class_info");
    g_assert_cmphex(qdict_get_int(id, "vendor"), ==, PCI_VENDOR_ID_CIRRUS);
    g_assert_cmphex(qdict_get_int(id, "device"), ==, 0x00b8);
    g_assert_cmphex(qdict_get_int(class_info, "class"), ==,
                    PCI_CLASS_DISPLAY_VGA);
    g_assert_cmpint(qdict_get_int(device, "bus"), ==, 0);
    address = 0x80000000U | (qdict_get_int(device, "slot") << 11) |
              (qdict_get_int(device, "function") << 8);
    qobject_unref(resp);
    cirrus_pci_command(qts, address, 3);

    /* The VGA probe must agree with PCI enumeration. */
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);
    g_assert_cmphex(vga_crtc_read(qts, 0x27) & 0xfc, ==, 0xb8);
    g_assert_cmphex(vga_seq_read(qts, 0x17) & 0x38, ==, rev_b ? 0 : 0x20);

    /* Chip ID is fixed; revision B repurposes SR17[3]. */
    qtest_outb(qts, VGA_CRT_IC, 0x27);
    qtest_outb(qts, VGA_CRT_DC, 0x98);
    g_assert_cmphex(vga_crtc_read(qts, 0x27) & 0xfc, ==, 0xb8);
    vga_seq_write(qts, 0x17, 0x38);
    g_assert_cmphex(vga_seq_read(qts, 0x17) & 0x38, ==, rev_b ? 8 : 0x20);

    qtest_quit(qts);
}

static void cirrus_pci_command(QTestState *qts, uint32_t address,
                               uint16_t command)
{
    qtest_outl(qts, 0xcf8, address | 0x04);
    qtest_outw(qts, 0xcfc, command);
}

/*
 * A named PC display is one PCI function with gated legacy ranges,
 * not an independent ISA VGA plus a PCI accelerator.
 */
static void test_gd5446_single_identity(gconstpointer opaque)
{
    const char *opts = opaque;
    QTestState *qts = qtest_initf("-M pc %s", opts);
    uint32_t address = 0;
    unsigned displays = 0;

    for (unsigned devfn = 0; devfn < 256; devfn++) {
        uint32_t config = 0x80000000U | (devfn << 8);
        uint32_t id, class;

        qtest_outl(qts, 0xcf8, config);
        id = qtest_inl(qts, 0xcfc);
        if ((id & 0xffff) == 0xffff) {
            continue;
        }
        qtest_outl(qts, 0xcf8, config | 8);
        class = qtest_inl(qts, 0xcfc) >> 16;
        if ((class >> 8) == 3) {
            displays++;
            g_assert_cmphex(id, ==, 0x00b81013);
            address = config;
        }
    }
    g_assert_cmpuint(displays, ==, 1);
    g_assert_cmphex(address, !=, 0);

    cirrus_pci_command(qts, address, 0);
    g_assert_cmphex(qtest_inb(qts, VGA_SEQ_I), ==, 0xff);
    cirrus_pci_command(qts, address, 3);
    vga_prepare_memory_access(qts, true);
    vga_seq_write(qts, 6, 0x12);
    g_assert_cmphex(vga_crtc_read(qts, 0x27) & 0xfc, ==, 0xb8);
    /* The machine-selected hardware profile also uses the real PLL. */
    g_assert_cmphex(vga_seq_read(qts, 0x0b), ==, 0x66);
    g_assert_cmphex(vga_seq_read(qts, 0x1b), ==, 0x3b);
    qtest_writeb(qts, VGA_LEGACY_MEM_BASE, 0x5a);
    g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE), ==, 0x5a);
    cirrus_pci_command(qts, address, 0);
    qtest_writeb(qts, VGA_LEGACY_MEM_BASE, 0xa5);
    g_assert_cmphex(qtest_inb(qts, VGA_SEQ_I), ==, 0xff);
    cirrus_pci_command(qts, address, 3);
    g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE), ==, 0x5a);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_inb(qts, VGA_SEQ_I), ==, 0xff);
    qtest_quit(qts);
}

static void test_cirrus_legacy_eram(void)
{
    QTestState *qts = qtest_init("-M pc -nodefaults -vga none "
                                "-device gd5446-pci,addr=4,romfile=,"
                                "pci-legacy-decode=on,strict-legacy-eram=on");

    cirrus_pci_command(qts, 0x80002000, 3);
    vga_prepare_memory_access(qts, false);
    vga_seq_write(qts, 0x06, 0x12);

    for (unsigned packed = 0; packed < 2; packed++) {
        uint8_t baseline = packed ? 0x69 : 0x5a;

        vga_seq_write(qts, 0x07, packed);
        qtest_writeb(qts, VGA_LEGACY_MEM_BASE, baseline);
        g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE), ==, baseline);
        qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR);
        qtest_writeb(qts, VGA_LEGACY_MEM_BASE, baseline ^ 0xff);
        qtest_outb(qts, VGA_MIS_W,
                   VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
        g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE), ==, baseline);
    }

    /* MISC re-enable must not override the PCI memory command bit. */
    cirrus_pci_command(qts, 0x80002000, PCI_COMMAND_IO);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR);
    qtest_outb(qts, VGA_MIS_W,
               VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    qtest_writeb(qts, VGA_LEGACY_MEM_BASE, 0xa5);
    cirrus_pci_command(qts, 0x80002000, 3);
    g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE), ==, 0x69);
    qtest_quit(qts);
}

/*
 * CL-GD5446 TRM 4.56: GR06[3:2] selects the legacy VGA aperture.
 * Test both ends of each range and rejected writes in adjacent ranges.
 */
static void test_cirrus_legacy_memory_map(gconstpointer opaque)
{
    const char *model = opaque;
    static const struct {
        uint32_t first, length;
    } maps[] = {
        { 0,       0x20000 },
        { 0,       0x10000 },
        { 0x10000, 0x08000 },
        { 0x18000, 0x08000 },
    };
    static const uint32_t offsets[] = {
        0, 0x7fff, 0x8000, 0xffff, 0x10000, 0x17fff, 0x18000, 0x1ffff,
    };
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    cirrus_pci_command(qts, 0x80002000, 3);
    vga_prepare_memory_access(qts, false);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 0);
    vga_seq_write(qts, VGA_SEQ_PLANE_WRITE, 1);
    vga_gfx_write(qts, 1, 0);
    vga_gfx_write(qts, 3, 0);
    for (unsigned i = 0; i < ARRAY_SIZE(offsets); i++) {
        qtest_writeb(qts, VGA_LEGACY_MEM_BASE + offsets[i], 0x20 + i);
    }

    for (unsigned map = 0; map < ARRAY_SIZE(maps); map++) {
        vga_gfx_write(qts, VGA_GFX_MISC, map << 2);
        for (unsigned i = 0; i < ARRAY_SIZE(offsets); i++) {
            uint32_t off = offsets[i];
            uint32_t addr = VGA_LEGACY_MEM_BASE + off;

            if (off >= maps[map].first &&
                off - maps[map].first < maps[map].length) {
                unsigned j = 0;

                while (j < ARRAY_SIZE(offsets) &&
                       offsets[j] != off - maps[map].first) {
                    j++;
                }
                g_assert_cmpuint(j, <, ARRAY_SIZE(offsets));
                g_assert_cmphex(qtest_readb(qts, addr), ==, 0x20 + j);
                qtest_writeb(qts, addr, 0x70 + i);
                g_assert_cmphex(qtest_readb(qts, addr), ==, 0x70 + i);
                qtest_writeb(qts, addr, 0x20 + j);
            } else {
                g_assert_cmphex(qtest_readb(qts, addr), ==, 0xff);
                qtest_writeb(qts, addr, 0x99);
            }
        }

        /* Returning to the full aperture must reveal unchanged VRAM. */
        vga_gfx_write(qts, VGA_GFX_MISC, 0);
        for (unsigned i = 0; i < ARRAY_SIZE(offsets); i++) {
            g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE + offsets[i]),
                            ==, 0x20 + i);
        }
    }

    /* Split a word at the graphics/monochrome aperture boundary. */
    vga_gfx_write(qts, VGA_GFX_MISC, 4);
    qtest_writew(qts, 0xaffff, 0xa55a);
    g_assert_cmphex(qtest_readw(qts, 0xaffff), ==, 0xff5a);
    vga_gfx_write(qts, VGA_GFX_MISC, 0);
    g_assert_cmphex(qtest_readb(qts, 0xb0000), ==, 0x24);
    qtest_quit(qts);
}

static void test_cirrus_pci_legacy_decode(void)
{
    QTestState *qts = qtest_init("-M pc -vga none "
                                "-device cirrus-vga-generic,id=cirrus,pci-legacy-decode=on");
    QDict *resp = qtest_qmp(qts, "{'execute': 'query-pci'}");
    QDict *device;
    uint32_t address;
    uint16_t command;

    g_assert(qdict_haskey(resp, "return"));
    device = find_pci_device(qdict_get_qlist(resp, "return"), "cirrus");
    g_assert_nonnull(device);
    g_assert_cmpint(qdict_get_int(device, "bus"), ==, 0);
    address = 0x80000000U | (qdict_get_int(device, "slot") << 11) |
              (qdict_get_int(device, "function") << 8);
    qobject_unref(resp);

    qtest_outl(qts, 0xcf8, address);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0x00b81013);
    qtest_outl(qts, 0xcf8, address | 0x04);
    command = qtest_inw(qts, 0xcfc) & ~3;

    /* PCI configuration space is visible even with legacy decoding off. */
    cirrus_pci_command(qts, address, command);
    g_assert_cmphex(qtest_inb(qts, VGA_SEQ_I), ==, 0xff);

    cirrus_pci_command(qts, address, command | 3);
    vga_prepare_memory_access(qts, true);
    vga_seq_write(qts, 0x06, 0x12);
    g_assert_cmphex(vga_crtc_read(qts, 0x27) & 0xfc, ==, 0xb8);
    qtest_writeb(qts, VGA_LEGACY_MEM_BASE, 0x5a);
    g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE), ==, 0x5a);

    /* Disable memory only: port reads still work, VRAM is not changed. */
    cirrus_pci_command(qts, address, command | 1);
    g_assert_cmphex(vga_crtc_read(qts, 0x27) & 0xfc, ==, 0xb8);
    qtest_writeb(qts, VGA_LEGACY_MEM_BASE, 0xa5);

    /* Disable ports only: memory still works, register writes are ignored. */
    cirrus_pci_command(qts, address, command | 2);
    g_assert_cmphex(qtest_inb(qts, VGA_SEQ_I), ==, 0xff);
    qtest_outb(qts, VGA_SEQ_I, 0x17);
    g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE), ==, 0x5a);
    qtest_writeb(qts, VGA_LEGACY_MEM_BASE, 0x69);

    cirrus_pci_command(qts, address, command | 3);
    g_assert_cmphex(qtest_inb(qts, VGA_SEQ_I), ==, 0x06);
    g_assert_cmphex(qtest_readb(qts, VGA_LEGACY_MEM_BASE), ==, 0x69);
    g_assert_cmphex(vga_seq_read(qts, 0x17) & 0x38, ==, 0x20);
    qtest_quit(qts);
}

/*
 * Reproduce the firmware BAR transaction sequence with RAM and VGA
 * present at the same time.  Never weaken memory-region assertions:
 * an incorrect remove/reinsert must fail this test.
 */
static void test_cirrus_bar_relocation(void)
{
    const uint32_t config = 0x80002000U;
    const uint32_t first = 0xe0000000U;
    const uint32_t second = 0xe4000000U;
    const uint32_t ram = 0x00f00000U;
    QTestState *qts = qtest_init("-M pc -m 64M -vga none -nic none "
                                "-device cirrus-vga-generic,addr=4,"
                                "pci-legacy-decode=on,romfile=");

    qtest_outl(qts, 0xcf8, config);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0x00b81013);
    qtest_writeb(qts, ram, 0x6d);
    cirrus_pci_command(qts, config, 0);
    qtest_outl(qts, 0xcf8, config | PCI_BASE_ADDRESS_0);
    qtest_outl(qts, 0xcfc, UINT32_MAX);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0xfe000008U);
    qtest_outl(qts, 0xcfc, first);
    cirrus_pci_command(qts, config, 3);

    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);
    vga_seq_write(qts, 0x07, 1);
    vga_gfx_write(qts, 0x0b, 0);
    qtest_writeb(qts, first + 0x100, 0x5a);
    g_assert_cmphex(qtest_readb(qts, first + 0x100), ==, 0x5a);

    for (unsigned i = 0; i < 4; i++) {
        uint32_t next = i & 1 ? first : second;
        uint32_t previous = i & 1 ? second : first;

        cirrus_pci_command(qts, config, 0);
        qtest_outl(qts, 0xcf8, config | PCI_BASE_ADDRESS_0);
        qtest_outl(qts, 0xcfc, UINT32_MAX);
        g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0xfe000008U);
        qtest_outl(qts, 0xcfc, next);
        cirrus_pci_command(qts, config, 3);
        g_assert_cmphex(qtest_readb(qts, next + 0x100), ==, 0x5a);
        /* Unassigned read values are not the device's contract. */
        g_assert_cmphex(qtest_readb(qts, previous + 0x100), !=, 0x5a);
        qtest_writeb(qts, previous + 0x100, 0xa5);
        g_assert_cmphex(qtest_readb(qts, next + 0x100), ==, 0x5a);
        g_assert_cmphex(qtest_readb(qts, ram), ==, 0x6d);

        /* Repeated writes must not reinsert a region that is still mapped. */
        qtest_outl(qts, 0xcf8, config | PCI_BASE_ADDRESS_0);
        qtest_outl(qts, 0xcfc, next);
        cirrus_pci_command(qts, config, 3);
        g_assert_cmphex(qtest_readb(qts, next + 0x100), ==, 0x5a);
    }
    qtest_quit(qts);
}

static void test_gd5446_revision(gconstpointer opaque)
{
    bool rev_a = GPOINTER_TO_INT(opaque);
    const char *model = rev_a ? "gd5446a-pci" : "gd5446b-pci";
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t mmio = 0xe2000000U;
    const uint32_t dst = lfb + 0x100;
    const uint32_t source = rev_a ? 0xbc000 : lfb + 0x1000000;
    QTestState *qts = qtest_initf("-M pc -device %s,addr=4,romfile=", model);

    qtest_outl(qts, 0xcf8, config);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0x00b81013);
    cirrus_pci_command(qts, config, 0);

    /* Both chips share the device ID, but expose different PCI resources. */
    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, 0xffffffff);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==,
                    rev_a ? 0xff000008 : 0xfe000000);
    qtest_outl(qts, 0xcfc, lfb);
    qtest_outl(qts, 0xcf8, config | 0x14);
    qtest_outl(qts, 0xcfc, 0xffffffff);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==,
                    rev_a ? 0 : 0xfffff000);
    qtest_outl(qts, 0xcfc, mmio);
    qtest_outl(qts, 0xcf8, config | 0x18);
    qtest_outl(qts, 0xcfc, 0xffffffff);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0);
    if (rev_a) {
        qtest_outl(qts, 0xcf8, config | 0x2c);
        g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0);
    }

    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);
    g_assert_cmphex(vga_crtc_read(qts, 0x27), ==, 0xb8);
    vga_seq_write(qts, 0x07, 1);
    vga_gfx_write(qts, 0x0b, 0);
    if (rev_a) {
        /* A's optional legacy MMIO window aliases every 256 bytes. */
        vga_seq_write(qts, 0x17, 4);
        qtest_writeb(qts, 0xb8104, 0x77);
        g_assert_cmphex(vga_gfx_read(qts, 1), ==, 0x77);
        vga_seq_write(qts, 0x17, 0);
    } else {
        /* B exposes relocated VGA/DAC ports in BAR1. */
        qtest_writeb(qts, mmio + 6, 0x5a);
        g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0x5a);
        qtest_outb(qts, VGA_PEL_MSK, 0xff);
    }

    /* 32-pixel color expansion, alternate source selected via GR31[6]. */
    vga_gfx_write(qts, 0, 0x11);
    vga_gfx_write(qts, 1, 0x77);
    vga_gfx_write(qts, 0x20, 31);
    vga_gfx_write(qts, 0x22, 0);
    vga_gfx_write(qts, 0x24, 32);
    vga_gfx_write(qts, 0x29, 1);
    vga_gfx_write(qts, 0x30, 0x84);
    vga_gfx_write(qts, 0x32, 0x0d);
    vga_gfx_write(qts, 0x33, 1);
    vga_gfx_write(qts, 0x31, 0x42);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 1, ==, 1);

    /* Framebuffer writes must not be mistaken for the BitBLT source. */
    qtest_writel(qts, lfb + 0x200, 0x5a5a5a5aU);
    g_assert_cmphex(qtest_readb(qts, lfb + 0x200), ==, 0x5a);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 1, ==, 1);
    /* Paused dedicated-source writes must not feed or complete the BLT. */
    vga_gfx_write(qts, 0x31, 0x60);
    qtest_writel(qts, source, 0);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x23, ==, 0x22);
    vga_gfx_write(qts, 0x31, 0x40);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 3);
    qtest_writel(qts, source, 0xffffffffU);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 1, ==, 0);
    for (unsigned i = 0; i < 32; i++) {
        g_assert_cmphex(qtest_readb(qts, dst + i), ==, 0x77);
    }

    qtest_quit(qts);
}

/*
 * A Windows 9x mini-VDD switches between packed pixels and planar VGA.
 * Exercise the hardware contract without loading a guest display driver.
 */
static void test_gd5446b_vdd_context(void)
{
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t planar = VGA_LEGACY_MEM_BASE + 0x100;
    const uint32_t bank0 = 0x20000;
    const uint32_t bank1 = 0x30000;
    QTestState *qts = qtest_init("-M pc -vga none -nic none "
                                "-device gd5446b-pci,addr=4,romfile=,"
                                "pci-legacy-decode=on,vgamem_mb=4");

    cirrus_pci_command(qts, config, 0);
    qtest_outl(qts, 0xcf8, config | PCI_BASE_ADDRESS_0);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    vga_prepare_memory_access(qts, false);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 1);
    vga_gfx_write(qts, 0x0b, 0x21); /* Dual banks, 16 KiB units. */
    vga_gfx_write(qts, 9, bank0 >> 14);
    vga_gfx_write(qts, 0x0a, bank1 >> 14);
    qtest_writel(qts, lfb + 0x400, 0x44332211);
    qtest_writeb(qts, lfb + bank0 + 0x100, 0x51);
    qtest_writeb(qts, lfb + bank1 + 0x100, 0x62);

    for (unsigned pass = 0; pass < 2; pass++) {
        uint8_t value = 0x90 + pass;

        g_assert_cmphex(qtest_readb(qts, planar), ==, 0x51);
        g_assert_cmphex(qtest_readb(qts, planar + 0x8000), ==, 0x62);

        /* Switch to planar VGA without changing the saved bank registers. */
        vga_seq_write(qts, 7, 0);
        vga_seq_write(qts, VGA_SEQ_PLANE_WRITE, 1 << 2);
        vga_gfx_write(qts, VGA_GFX_PLANE_READ, 2);
        g_assert_cmphex(qtest_readb(qts, planar), ==,
                        pass ? 0x90 : 0x33);
        qtest_writeb(qts, planar, value);
        g_assert_cmphex(qtest_readb(qts, planar), ==, value);

        /* Restoring packed mode must reinstall both original bank aliases. */
        vga_seq_write(qts, VGA_SEQ_PLANE_WRITE, VGA_SR02_ALL_PLANES);
        vga_seq_write(qts, 7, 1);
        g_assert_cmphex(vga_gfx_read(qts, 9), ==, bank0 >> 14);
        g_assert_cmphex(vga_gfx_read(qts, 0x0a), ==, bank1 >> 14);
        g_assert_cmphex(qtest_readb(qts, planar), ==, 0x51);
        g_assert_cmphex(qtest_readb(qts, planar + 0x8000), ==, 0x62);
        g_assert_cmphex(qtest_readl(qts, lfb + 0x400), ==,
                        0x44002211U | ((uint32_t)value << 16));
    }
    qtest_quit(qts);
}

static void test_gd5446b_bank_reset(void)
{
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    QTestState *qts = qtest_init("-M pc -m 64M -vga none -nic none "
                                "-device gd5446b-pci,addr=4,romfile=,"
                                "pci-legacy-decode=on,vgamem_mb=8");

    for (unsigned pass = 0; pass < 2; pass++) {
        cirrus_pci_command(qts, config, 0);
        qtest_outl(qts, 0xcf8, config | PCI_BASE_ADDRESS_0);
        qtest_outl(qts, 0xcfc, lfb);
        cirrus_pci_command(qts, config, 3);
        qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
        vga_seq_write(qts, 6, 0x12);
        /* Do not write bank registers before selecting packed-pixel mode. */
        vga_seq_write(qts, 7, 1);
        g_assert_cmphex(vga_gfx_read(qts, 0), ==, 0);
        g_assert_cmphex(vga_gfx_read(qts, 1), ==, 0);
        qtest_writeb(qts, lfb, 0x31);
        qtest_writeb(qts, lfb + 0x8000, 0x42);
        g_assert_cmphex(qtest_readb(qts, 0xa0000), ==, 0x31);
        g_assert_cmphex(qtest_readb(qts, 0xa8000), ==, 0x42);

        /* Only 16 KiB of the final 32 KiB bank is physically installed.
         * The extra compatibility backing allocation must stay hidden. */
        vga_gfx_write(qts, 0x0b, 0x20);
        vga_gfx_write(qts, 9, 0xff);
        qtest_writeb(qts, lfb + 0x3fc000, 0x53);
        g_assert_cmphex(qtest_readb(qts, 0xa0000), ==, 0x53);
        g_assert_cmphex(qtest_readb(qts, 0xa4000), ==, 0xff);
        g_assert_cmphex(qtest_readb(qts, 0xa8000), ==, 0xff);
        qtest_writeb(qts, 0xa8000, 0x99);
        g_assert_cmphex(qtest_readb(qts, lfb), ==, 0x31);

        vga_gfx_write(qts, 0, 0x75);
        vga_gfx_write(qts, 1, 0x86);
        qtest_system_reset(qts);
    }
    qtest_quit(qts);
}

/* TRM 4.5-4.8: status reads and feature writes share an address. */
static void test_gd5446_feature_ports(gconstpointer opaque)
{
    const char *model = opaque;
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    cirrus_pci_command(qts, 0x80002000, 3);
    for (unsigned color = 0; color < 2; color++) {
        unsigned status = color ? 0x3da : 0x3ba;
        unsigned inactive = color ? 0x3ba : 0x3da;
        unsigned crtc = color ? 0x3d4 : 0x3b4;

        qtest_outb(qts, VGA_MIS_W, VGA_MIS_ENB_MEM_ACCESS | color);
        vga_seq_write(qts, 6, 0x12);
        for (unsigned val = 0; val < 256; val++) {
            qtest_outb(qts, status, val);
            qtest_outb(qts, inactive, val ^ 8);
            g_assert_cmphex(qtest_inb(qts, 0x3ca), ==, val & 8);
            g_assert_cmphex(qtest_inb(qts, 0x3ca), ==, val & 8);
            g_assert_cmphex(qtest_inb(qts, inactive), ==, 0xff);
            qtest_inb(qts, status);
            qtest_outb(qts, VGA_ATT_W, 0x14);
            qtest_outb(qts, crtc, 0x24);
            g_assert_cmphex(qtest_inb(qts, crtc + 1), ==, 0x80);
            /* Unselected ports and feature readback do not reset ARX. */
            qtest_inb(qts, inactive);
            qtest_inb(qts, 0x3ca);
            g_assert_cmphex(qtest_inb(qts, crtc + 1), ==, 0x80);
            qtest_inb(qts, status);
            qtest_inb(qts, status);
            g_assert_cmphex(qtest_inb(qts, crtc + 1), ==, 0);
            g_assert_cmphex(qtest_inb(qts, 0x3ca), ==, val & 8);
        }
    }
    qtest_quit(qts);
}

static void test_gd5446b_port_wiring(void)
{
    const uint32_t config = 0x80002000U;
    const uint32_t mmio = 0xe2000000U;
    QTestState *qts = qtest_init("-M pc -nodefaults -vga none "
                                "-device gd5446b-pci,addr=4,romfile=,"
                                "pci-legacy-decode=on");

    qtest_outl(qts, 0xcf8, config | 0x14);
    qtest_outl(qts, 0xcfc, mmio);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    /* A word at the sequencer index is index-low/data-high. */
    qtest_writew(qts, mmio + 4, 0x1206);
    g_assert_cmphex(vga_seq_read(qts, 6), ==, 0x12);
    qtest_writew(qts, mmio + 4, 0x0012);

    /* Four mask reads across both paths unlock exactly one HDR access. */
    qtest_outb(qts, VGA_PEL_MSK, 0x5a);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0x5a);
    g_assert_cmphex(qtest_readb(qts, mmio + 6), ==, 0x5a);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0x5a);
    g_assert_cmphex(qtest_readb(qts, mmio + 6), ==, 0x5a);
    qtest_writeb(qts, mmio + 6, 0xc1);
    for (unsigned i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readb(qts, mmio + 6), ==, 0x5a);
    }
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0xc1);
    /* A word read touches mask and DAC state once each, not mask twice. */
    qtest_outb(qts, VGA_PEL_IW, 0);
    for (unsigned i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readw(qts, mmio + 6), ==, 0x005a);
    }
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0x5a);
    qtest_outb(qts, VGA_PEL_MSK, 0xff);

    /* One RGB transaction may cross the legacy and BAR1 paths. */
    qtest_outb(qts, VGA_PEL_IW, 0xff);
    qtest_writeb(qts, mmio + 9, 0x11);
    qtest_outb(qts, VGA_PEL_D, 0x22);
    qtest_writeb(qts, mmio + 9, 0x33);
    g_assert_cmphex(qtest_readb(qts, mmio + 8), ==, 0);
    qtest_writeb(qts, mmio + 7, 0xff);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, 0x11);
    g_assert_cmphex(qtest_readb(qts, mmio + 9), ==, 0x22);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, 0x33);

    /* Status read through BAR1 resets the same attribute toggle. */
    qtest_inb(qts, 0x3da);
    qtest_outb(qts, 0x3c0, 0x14);
    qtest_readb(qts, mmio + 0x1a);
    qtest_writeb(qts, mmio, 0x14);
    qtest_outb(qts, 0x3c0, 0x0a);
    g_assert_cmphex(qtest_readb(qts, mmio + 1), ==, 0x0a);

    /* Reserved addresses are not mirrors of DAC or BLT registers. */
    qtest_writeb(qts, mmio + 6, 0x7f);
    qtest_writeb(qts, mmio + 0x26, 0x55);
    qtest_writeb(qts, mmio + 0x206, 0x55);
    g_assert_cmphex(qtest_readb(qts, mmio + 0x26), ==, 0xff);
    g_assert_cmphex(qtest_readb(qts, mmio + 0x206), ==, 0xff);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0x7f);

    /* BitBLT supports a full dword: separate from VGA port widths. */
    qtest_writel(qts, mmio + 0x100, 0x44332211);
    g_assert_cmphex(vga_gfx_read(qts, 0), ==, 0x11);
    g_assert_cmphex(vga_gfx_read(qts, 0x10), ==, 0x22);
    g_assert_cmphex(vga_gfx_read(qts, 0x12), ==, 0x33);
    g_assert_cmphex(vga_gfx_read(qts, 0x14), ==, 0x44);

    /* MMIO remains available with PCI I/O decoding disabled. */
    cirrus_pci_command(qts, config, 2);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, 0xff);
    qtest_writeb(qts, mmio + 7, 0xff);
    g_assert_cmphex(qtest_readb(qts, mmio + 9), ==, 0x11);
    g_assert_cmphex(qtest_readb(qts, mmio + 9), ==, 0x22);
    g_assert_cmphex(qtest_readb(qts, mmio + 9), ==, 0x33);
    qtest_quit(qts);
}

static void test_gd5446b_pc97(gconstpointer opaque)
{
    const uint32_t config = 0x80002000U;
    const uint32_t mmio = 0xe2000000U;
    bool explicit_id = GPOINTER_TO_INT(opaque);
    uint32_t original;
    /* Test fixture only: not a historical board ID. */
    QTestState *qts = qtest_initf("-M pc -device gd5446b-pci,addr=4,romfile=,"
                                 "pci-legacy-decode=on%s",
                                 explicit_id ? ",board-subsystem-id=0x00ab1013" : "");

    qtest_outl(qts, 0xcf8, config | 4);
    g_assert_cmphex(qtest_inw(qts, 0xcfe) & 0x600, ==, 0x200);
    qtest_outl(qts, 0xcf8, config | 0x3c);
    g_assert_cmphex(qtest_inb(qts, 0xcfd), ==, 0);
    qtest_outl(qts, 0xcf8, config | 0x14);
    qtest_outl(qts, 0xcfc, mmio);
    cirrus_pci_command(qts, config, 3);

    qtest_outl(qts, 0xcf8, config | 0x2c);
    original = qtest_inl(qts, 0xcfc);
    g_assert_cmphex(original >> 24, ==, 0);
    g_assert_cmphex(original & 0xffff, !=, 0);
    if (explicit_id) {
        g_assert_cmphex(original, ==, 0x00ab1013);
    }
    qtest_outl(qts, 0xcfc, 0x12345678);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, original);

    vga_seq_write(qts, 0x06, 0x12);
    vga_seq_write(qts, 0x17, 0x39);
    g_assert_cmphex(vga_seq_read(qts, 0x17), ==, 8);
    qtest_outl(qts, 0xcfc, 0x12345678);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0x12345678);
    qtest_outw(qts, 0xcfc, 0x1013);
    qtest_outb(qts, 0xcfe, 0xab);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0x12ab1013);

    /* PCI memory enable alone permits the relocated register interface. */
    cirrus_pci_command(qts, config, 2);
    g_assert_cmphex(qtest_inb(qts, VGA_SEQ_I), ==, 0xff);
    qtest_writeb(qts, mmio + 4, 0x17);
    qtest_writeb(qts, mmio + 5, 0);
    g_assert_cmphex(qtest_readb(qts, mmio + 5), ==, 0);
    qtest_outl(qts, 0xcf8, config | 0x2c);
    qtest_outl(qts, 0xcfc, 0);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0x12ab1013);

    qtest_system_reset(qts);
    qtest_outl(qts, 0xcf8, config | 0x2c);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, original);
    cirrus_pci_command(qts, config, 3);
    vga_seq_write(qts, 0x06, 0x12);
    g_assert_cmphex(vga_seq_read(qts, 0x17) & 8, ==, 0);
    qtest_quit(qts);
}

static void test_gd5446b_pattern_row(gconstpointer opaque)
{
    const bool mono = GPOINTER_TO_INT(opaque);
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t src = mono ? 0x118 : 0x140;
    const uint32_t dst = 0x300;
    const unsigned first = 6;
    QTestState *qts = qtest_init("-M pc -device gd5446b-pci,addr=4,romfile=");

    cirrus_pci_command(qts, config, 0);
    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);
    vga_seq_write(qts, 0x07, 1);
    vga_gfx_write(qts, 0x0b, 0);

    /* Distinct rows, including a monochrome base not aligned to 64 bytes. */
    for (unsigned y = 0; y < 8; y++) {
        if (mono) {
            qtest_writeb(qts, lfb + src + y, 0x80 >> y);
        } else {
            for (unsigned x = 0; x < 8; x++) {
                qtest_writeb(qts, lfb + src + y * 8 + x, y * 8 + x);
            }
        }
    }
    for (unsigned i = 0; i < 32; i++) {
        qtest_writeb(qts, lfb + dst + i, 0xa5);
    }
    qtest_writeb(qts, lfb + dst + 32, 0xa5);

    vga_gfx_write(qts, 0x00, 0x19);
    vga_gfx_write(qts, 0x01, 0xe3);
    vga_gfx_write(qts, 0x20, 7);
    vga_gfx_write(qts, 0x21, 0);
    vga_gfx_write(qts, 0x22, 3);
    vga_gfx_write(qts, 0x23, 0);
    vga_gfx_write(qts, 0x24, 8);
    vga_gfx_write(qts, 0x25, 0);
    vga_gfx_write(qts, 0x28, dst & 0xff);
    vga_gfx_write(qts, 0x29, dst >> 8);
    vga_gfx_write(qts, 0x2a, 0);
    vga_gfx_write(qts, 0x2c, (src | first) & 0xff);
    vga_gfx_write(qts, 0x2d, src >> 8);
    vga_gfx_write(qts, 0x2e, 0);
    vga_gfx_write(qts, 0x2f, 0);
    vga_gfx_write(qts, 0x30, mono ? 0xc0 : 0x40);
    vga_gfx_write(qts, 0x32, 0x0d);
    vga_gfx_write(qts, 0x33, 0);
    vga_gfx_write(qts, 0x31, 2);

    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);
    for (unsigned y = 0; y < 4; y++) {
        unsigned row = (first + y) & 7;

        for (unsigned x = 0; x < 8; x++) {
            uint8_t expected = mono ? (x == row ? 0xe3 : 0x19) :
                                     row * 8 + x;

            g_assert_cmphex(qtest_readb(qts, lfb + dst + y * 8 + x),
                            ==, expected);
        }
    }
    g_assert_cmphex(qtest_readb(qts, lfb + dst + 32), ==, 0xa5);
    qtest_quit(qts);
}

/*
 * GD5446 TRM 5.8 and 9.4.8: packed-24 color patterns have 24 data
 * bytes and eight padding bytes per row. Clipping is byte-granular.
 */
static void test_gd5446_pattern24_clip(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t src = 0x400;
    const uint32_t dst = 0x800;
    enum { WIDTH = 48, PITCH = 64, HEIGHT = 4 };
    uint8_t pattern[8 * 32];
    uint8_t pixels[PITCH * HEIGHT];
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=", model);

    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 5);
    vga_gfx_write(qts, 0x0b, 0);

    for (unsigned y = 0; y < 8; y++) {
        for (unsigned x = 0; x < 32; x++) {
            pattern[y * 32 + x] = x < 24 ? y * 24 + x : 0xff;
        }
    }
    qtest_memwrite(qts, lfb + src, pattern, sizeof(pattern));
    vga_gfx_write(qts, 0x20, WIDTH - 1);
    vga_gfx_write(qts, 0x22, HEIGHT - 1);
    vga_gfx_write(qts, 0x24, PITCH);
    vga_gfx_write(qts, 0x28, dst & 0xff);
    vga_gfx_write(qts, 0x29, dst >> 8);
    vga_gfx_write(qts, 0x2c, (src | 6) & 0xff);
    vga_gfx_write(qts, 0x2d, src >> 8);
    vga_gfx_write(qts, 0x30, 0x60);
    vga_gfx_write(qts, 0x33, 0);

    for (unsigned use_xor = 0; use_xor < 2; use_xor++) {
        vga_gfx_write(qts, 0x32, use_xor ? 0x59 : 0x0d);
        for (unsigned clip = 0; clip < 32; clip++) {
            memset(pixels, 0xa5, sizeof(pixels));
            qtest_memwrite(qts, lfb + dst, pixels, sizeof(pixels));
            vga_gfx_write(qts, 0x2f, clip);
            vga_gfx_write(qts, 0x31, 2);
            g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);
            qtest_memread(qts, lfb + dst, pixels, sizeof(pixels));

            for (unsigned y = 0; y < HEIGHT; y++) {
                for (unsigned x = 0; x < PITCH; x++) {
                    uint8_t expected = 0xa5;

                    if (x >= clip && x < WIDTH) {
                        expected = ((6 + y) & 7) * 24 + x % 24;
                        if (use_xor) {
                            expected ^= 0xa5;
                        }
                    }
                    g_assert_cmphex(pixels[y * PITCH + x], ==, expected);
                }
            }
        }
    }
    qtest_quit(qts);
}

static void test_gd5446b_bgclip(gconstpointer opaque)
{
    unsigned mode = GPOINTER_TO_UINT(opaque);
    bool transparent = mode & 8;
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t src = 0x118;
    const uint32_t dst = 0x300;
    const uint8_t bitmap = 0xa5;
    QTestState *qts = qtest_init("-M pc -device gd5446b-pci,addr=4,romfile=");

    cirrus_pci_command(qts, config, 0);
    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);
    vga_seq_write(qts, 0x07, 1);
    vga_gfx_write(qts, 0x0b, 0);
    qtest_writeb(qts, lfb + src, bitmap);

    vga_gfx_write(qts, 0x00, 0x19);
    vga_gfx_write(qts, 0x01, 0xe3);
    vga_gfx_write(qts, 0x20, 7);
    vga_gfx_write(qts, 0x22, 0);
    vga_gfx_write(qts, 0x24, 8);
    vga_gfx_write(qts, 0x28, dst & 0xff);
    vga_gfx_write(qts, 0x29, dst >> 8);
    vga_gfx_write(qts, 0x2c, src & 0xff);
    vga_gfx_write(qts, 0x2d, src >> 8);
    vga_gfx_write(qts, 0x2f, 4);
    vga_gfx_write(qts, 0x30, 0x80 | mode);
    vga_gfx_write(qts, 0x32, 0x0d);

    /* Compare ordinary clipping and GR33[3] background-only clipping. */
    for (unsigned bgclip = 0; bgclip < 2; bgclip++) {
        for (unsigned x = 0; x <= 8; x++) {
            qtest_writeb(qts, lfb + dst + x, 0x77);
        }
        vga_gfx_write(qts, 0x33, bgclip ? 8 : 0);
        vga_gfx_write(qts, 0x31, 2);
        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);
        for (unsigned x = 0; x < 8; x++) {
            bool fg = bitmap & (0x80 >> x);
            uint8_t expected = 0x77;

            if (x >= 4 || (bgclip && fg)) {
                if (fg) {
                    expected = 0xe3;
                } else if (!transparent) {
                    expected = 0x19;
                }
            }
            g_assert_cmphex(qtest_readb(qts, lfb + dst + x), ==, expected);
        }
        g_assert_cmphex(qtest_readb(qts, lfb + dst + 8), ==, 0x77);
    }
    qtest_quit(qts);
}

static void test_gd5446_blt_pause(gconstpointer opaque)
{
    const char *model = opaque;
    bool alternate = !strcmp(model, "alternate");
    bool rev_b = alternate || !strcmp(model, "gd5446b-pci");
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t mmio = 0xe2000000U;
    const uint32_t source = lfb + (alternate ? 0x1000000U : 0);
    const uint8_t control = alternate ? 0x40 : 0;
    static const uint8_t expected[] = {
        0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
    };
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on",
                                 alternate ? "gd5446b-pci" : model);

    cirrus_pci_command(qts, config, 0);
    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    if (rev_b) {
        qtest_outl(qts, 0xcf8, config | 0x14);
        qtest_outl(qts, 0xcfc, mmio);
    }
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);
    vga_seq_write(qts, 0x07, 1);
    vga_gfx_write(qts, 0x0b, 0);
    vga_gfx_write(qts, 9, 0);

    /* One 8-byte row, with only the first source DWORD supplied. */
    vga_gfx_write(qts, 0x20, 7);
    vga_gfx_write(qts, 0x22, 0);
    vga_gfx_write(qts, 0x24, 8);
    vga_gfx_write(qts, 0x29, 1);
    vga_gfx_write(qts, 0x30, 4);
    vga_gfx_write(qts, 0x32, 0x0d);
    qtest_writel(qts, lfb + 0x100, 0xa5a5a5a5U);
    qtest_writel(qts, lfb + 0x104, 0xa5a5a5a5U);
    vga_gfx_write(qts, 0x31, control | 2);
    qtest_writel(qts, source, 0x44332211U);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 3);

    /* Pausing must not discard the first DWORD. */
    if (rev_b) {
        qtest_writeb(qts, mmio + 0x140, control | 0x20);
    } else {
        vga_gfx_write(qts, 0x31, control | 0x20);
    }
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x23, ==, 0x22);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x23, ==, 0x22);
    qtest_writel(qts, lfb + 0x200, 0x5a5a5a5aU);
    g_assert_cmphex(qtest_readl(qts, lfb + 0x200), ==, 0x5a5a5a5aU);
    qtest_writel(qts, VGA_LEGACY_MEM_BASE + 0x300, 0x12345678U);
    g_assert_cmphex(qtest_readl(qts, lfb + 0x300), ==, 0x12345678U);
    if (alternate) {
        qtest_writel(qts, source, 0xeeeeeeeeU);
    }
    g_assert_cmphex(qtest_readl(qts, lfb + 0x100), ==, 0xa5a5a5a5U);
    g_assert_cmphex(qtest_readl(qts, lfb + 0x104), ==, 0xa5a5a5a5U);

    vga_gfx_write(qts, 0x31, control);
    if (rev_b) {
        g_assert_cmphex(qtest_readb(qts, mmio + 0x140) & 0x21, ==, 1);
    }
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 3);
    qtest_writel(qts, source, 0x88776655U);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);
    for (unsigned i = 0; i < sizeof(expected); i++) {
        g_assert_cmphex(qtest_readb(qts, lfb + 0x100 + i), ==, expected[i]);
    }
    g_assert_cmphex(qtest_readl(qts, lfb + 0x200), ==, 0x5a5a5a5aU);
    g_assert_cmphex(qtest_readl(qts, lfb + 0x300), ==, 0x12345678U);
    qtest_quit(qts);
}

/*
 * The native framebuffer must not expose compatibility-only backing RAM.
 * SR17 toggles the register-aware path without changing the VRAM contents.
 */
static void test_gd5446_framebuffer_alias(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t lfb = 0xe0000000;
    const uint32_t config = 0x80002000;
    bool swapped = !strcmp(model, "gd5446a-pci") ||
                   !strcmp(model, "gd5446b-pci");

    for (unsigned mb = 8; mb <= 16; mb *= 2) {
        QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                     "-device %s,addr=4,romfile=,"
                                     "pci-legacy-decode=on,vgamem_mb=%u",
                                     model, mb);

        cirrus_pci_command(qts, config, 0);
        qtest_outl(qts, 0xcf8, config | PCI_BASE_ADDRESS_0);
        qtest_outl(qts, 0xcfc, lfb);
        cirrus_pci_command(qts, config, 3);
        vga_prepare_memory_access(qts, true);
        vga_seq_write(qts, 6, 0x12);
        vga_seq_write(qts, 7, 1);
        vga_gfx_write(qts, 0x0b, 0);
        vga_gfx_write(qts, 9, 0);
        vga_seq_write(qts, 0x17, 0);
        qtest_writel(qts, lfb + 0x100, 0x44332211);

        for (unsigned slow = 0; slow < 2; slow++) {
            uint32_t value = slow ? 0x88776655 : 0x44332211;

            /* MMIO at the top of VRAM disables the direct RAM mapping. */
            vga_seq_write(qts, 0x17, slow ? 0x44 : 0);
            g_assert_cmphex(qtest_readl(qts, lfb + 0x100), ==, value);
            g_assert_cmphex(qtest_readl(qts, VGA_LEGACY_MEM_BASE + 0x100),
                            ==, value);
            if (swapped) {
                g_assert_cmphex(qtest_readl(qts, lfb + 0x400000 + 0x100),
                                ==, slow ? 0x77885566 : 0x33441122);
                qtest_writel(qts, lfb + 0x400000 + 0x100, 0x77885566);
            } else {
                /* Preserve the existing register-aware mirror semantics. */
                g_assert_cmphex(qtest_readl(qts, lfb + 0x400000 + 0x100),
                                ==, value);
                qtest_writel(qts, lfb + 0x400000 + 0x100, 0x88776655);
            }
            g_assert_cmphex(qtest_readl(qts, lfb + 0x100), ==, 0x88776655);
        }
        vga_seq_write(qts, 0x17, 0);
        g_assert_cmphex(qtest_readl(qts, lfb + 0x100), ==, 0x88776655);
        qtest_quit(qts);
    }
}

static void test_gd5446_swapped_apertures(gconstpointer opaque)
{
    const char *model = opaque;
    bool rev_b = !strcmp(model, "gd5446b-pci");
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t word = lfb + 0x400000;
    const uint32_t dword = lfb + 0x800000;
    const uint32_t blt_word = lfb + 0x1400000;
    const uint32_t blt_dword = lfb + 0x1800000;
    QTestState *qts = qtest_initf("-M pc -device %s,addr=4,romfile=",
                                 model);

    cirrus_pci_command(qts, config, 0);
    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);
    vga_seq_write(qts, 0x07, 0x11);
    vga_gfx_write(qts, 0x0b, 0);

    /* Table 9-6: all three views address the same four physical bytes. */
    qtest_writel(qts, lfb, 0x44332211);
    g_assert_cmphex(qtest_readl(qts, word), ==, 0x33441122);
    g_assert_cmphex(qtest_readl(qts, dword), ==, 0x11223344);
    qtest_writel(qts, word, 0x88776655);
    g_assert_cmphex(qtest_readl(qts, lfb), ==, 0x77885566);
    qtest_writel(qts, dword, 0x04030201);
    g_assert_cmphex(qtest_readl(qts, lfb), ==, 0x01020304);
    qtest_writeb(qts, word + 1, 0xaa);
    g_assert_cmphex(qtest_readb(qts, lfb), ==, 0xaa);
    qtest_writew(qts, dword + 2, 0xbbcc);
    g_assert_cmphex(qtest_readw(qts, lfb), ==, 0xccbb);

    /* Last DWORD of each framebuffer aperture must remain in bounds. */
    qtest_writel(qts, dword + 0x3ffffc, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, lfb + 0x3ffffc), ==, 0x78563412);

    /* Revision A uses the first window for host data; B can use the second. */
    vga_gfx_write(qts, 0x20, 7);
    vga_gfx_write(qts, 0x22, 0);
    vga_gfx_write(qts, 0x24, 8);
    vga_gfx_write(qts, 0x29, 1);
    vga_gfx_write(qts, 0x30, 4);
    vga_gfx_write(qts, 0x32, 0x0d);
    vga_gfx_write(qts, 0x31, rev_b ? 0x42 : 0x02);
    qtest_writel(qts, rev_b ? blt_word : word, 0x44332211);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 1, ==, 1);
    if (rev_b) {
        qtest_writel(qts, lfb + 0x200, 0xaabbccdd);
    }
    qtest_writel(qts, rev_b ? blt_dword : dword, 0x88776655);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 1, ==, 0);
    g_assert_cmphex(qtest_readl(qts, lfb + 0x100), ==, 0x33441122);
    g_assert_cmphex(qtest_readl(qts, lfb + 0x104), ==, 0x55667788);
    if (rev_b) {
        g_assert_cmphex(qtest_readl(qts, lfb + 0x200), ==, 0xaabbccdd);
    }
    qtest_quit(qts);
}

static void test_gd5446b_source_padding(gconstpointer opaque)
{
    unsigned path = GPOINTER_TO_UINT(opaque);
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t dst = lfb + 0x100;
    static const uint32_t offsets[] = {
        0x200, 0, 0x400200, 0x800200, 0x1000200,
        0x1400200, 0x1800200,
    };
    static const uint32_t source_data[] = {
        0xdeaa00ffU, 0xdeaa00ffU, 0xaadeff00U, 0xff00aadeU,
        0xdeaa00ffU, 0xaadeff00U, 0xff00aadeU,
    };
    uint32_t source = path == 1 ? 0xa0200 : lfb + offsets[path];
    uint8_t control = path >= 4 ? 0x40 : 0;
    QTestState *qts = qtest_init("-M pc -device gd5446b-pci,addr=4,romfile=");

    cirrus_pci_command(qts, config, 0);
    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);
    vga_seq_write(qts, 0x07, 1);
    vga_gfx_write(qts, 0x09, 0);
    vga_gfx_write(qts, 0x0b, 0);

    /* Three byte-packed, eight-pixel rows in a single source DWORD. */
    vga_gfx_write(qts, 0x00, 0x11);
    vga_gfx_write(qts, 0x01, 0x77);
    vga_gfx_write(qts, 0x20, 7);
    vga_gfx_write(qts, 0x22, 2);
    vga_gfx_write(qts, 0x24, 8);
    vga_gfx_write(qts, 0x29, 1);
    vga_gfx_write(qts, 0x30, 0x84);
    vga_gfx_write(qts, 0x32, 0x0d);
    vga_gfx_write(qts, 0x33, 0);
    vga_gfx_write(qts, 0x2f, 0);
    qtest_writel(qts, lfb + 0x200, 0x5a5a5a5aU);
    vga_gfx_write(qts, 0x31, control | 2);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 1, ==, 1);
    qtest_writel(qts, source, source_data[path]);

    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);
    for (unsigned i = 0; i < 8; i++) {
        g_assert_cmphex(qtest_readb(qts, dst + i), ==, 0x77);
        g_assert_cmphex(qtest_readb(qts, dst + 8 + i), ==, 0x11);
        g_assert_cmphex(qtest_readb(qts, dst + 16 + i), ==,
                        i % 2 ? 0x11 : 0x77);
    }
    /* The fourth byte was bus padding, not a new framebuffer write. */
    g_assert_cmphex(qtest_readl(qts, lfb + 0x200), ==, 0x5a5a5a5aU);
    qtest_writel(qts, lfb + 0x200, 0x12345678U);
    g_assert_cmphex(qtest_readl(qts, lfb + 0x200), ==, 0x12345678U);

    /* Reject a color-expanded row narrower than one complete pixel. */
    vga_gfx_write(qts, 0x20, 0);
    vga_gfx_write(qts, 0x30, 0xb4);
    vga_gfx_write(qts, 0x31, control | 2);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);
    qtest_quit(qts);
}

/* TRM 8.12 and 9.4.5: threshold readback and final bus-cycle padding. */
/* GD5446 TRM 2.5/5.10: one buffered AutoStart command. */
static void test_gd5446_buffered_blt(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=", model);

    cirrus_pci_command(qts, config, 0);
    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 1);
    vga_gfx_write(qts, 0x0b, 0);
    for (unsigned reset = 0; reset < 2; reset++) {
        qtest_writel(qts, lfb + 0x100, 0);
        qtest_writel(qts, lfb + 0x104, 0);
        qtest_writel(qts, lfb + 0x108, 0);
        qtest_writel(qts, lfb + 0x10c, 0);
        qtest_writel(qts, lfb + 0x200, 0);
        qtest_writel(qts, lfb + 0x204, 0);
        qtest_writel(qts, lfb + 0x300, 0);
        vga_gfx_write(qts, 0, 0x11);
        vga_gfx_write(qts, 1, 0x77);
        vga_gfx_write(qts, 0x20, 7);
        vga_gfx_write(qts, 0x22, 1);
        vga_gfx_write(qts, 0x24, 8);
        vga_gfx_write(qts, 0x29, 1);
        vga_gfx_write(qts, 0x2f, 0);
        vga_gfx_write(qts, 0x30, 0x84);
        vga_gfx_write(qts, 0x32, 0x0d);
        vga_gfx_write(qts, 0x33, 1);
        vga_gfx_write(qts, 0x31, 0x80);
        vga_gfx_write(qts, 0x2a, 0);
        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x11, ==, 1);

        /* Prepare a different one-row command before the first receives
         * data. Neither its colors nor the mask may affect the first. */
        vga_gfx_write(qts, 0, 0x22);
        vga_gfx_write(qts, 1, 0x88);
        vga_gfx_write(qts, 0x22, 0);
        vga_gfx_write(qts, 0x29, 2);
        vga_gfx_write(qts, 0x2a, 0);
        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x11, ==, 0x11);

        /* A third submission must not displace the waiting command. */
        vga_gfx_write(qts, 1, 0x99);
        vga_gfx_write(qts, 0x2f, 3);
        vga_gfx_write(qts, 0x29, 3);
        vga_gfx_write(qts, 0x2a, 0);
        vga_gfx_write(qts, 0x31, 0x80);
        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x11, ==, 0x11);

        if (reset) {
            vga_gfx_write(qts, 0x31, 4);
            g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x17, ==, 4);
            vga_gfx_write(qts, 0x31, 0);
            qtest_writel(qts, lfb + 0x1000, 0xffffffffU);
            g_assert_cmphex(qtest_readb(qts, lfb + 0x100), ==, 0);
            g_assert_cmphex(qtest_readb(qts, lfb + 0x200), ==, 0);
            continue;
        }
        qtest_writel(qts, lfb + 0x1000, 0xff);
        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x11, ==, 0x11);
        qtest_writel(qts, lfb + 0x1004, 0);
        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x11, ==, 1);
        qtest_writel(qts, lfb + 0x1008, 0xff);
        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x13, ==, 0);
        for (unsigned j = 0; j < 8; j++) {
            g_assert_cmphex(qtest_readb(qts, lfb + 0x100 + j), ==, 0x77);
            g_assert_cmphex(qtest_readb(qts, lfb + 0x108 + j), ==, 0x11);
            g_assert_cmphex(qtest_readb(qts, lfb + 0x200 + j), ==, 0x88);
        }
        g_assert_cmphex(qtest_readb(qts, lfb + 0x300), ==, 0);
    }
    qtest_quit(qts);
}

static void test_gd5446_fifo(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t dst = lfb + 0x100;
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=", model);

    cirrus_pci_command(qts, config, 0);
    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    g_assert_cmphex(vga_seq_read(qts, 0x16), ==, 0);
    for (unsigned value = 0; value < 256; value++) {
        vga_seq_write(qts, 0x16, value);
        g_assert_cmphex(vga_seq_read(qts, 0x16), ==, value & 15);
    }

    vga_seq_write(qts, 7, 1);
    vga_gfx_write(qts, 9, 0);
    vga_gfx_write(qts, 0x0b, 0);
    for (unsigned banked = 0; banked < 2; banked++) {
        uint32_t source = banked ? 0xa0200 : lfb + 0x200;

        /* Three byte-packed rows consume three bytes of a source DWORD. */
        vga_gfx_write(qts, 0x00, 0x11);
        vga_gfx_write(qts, 0x01, 0x77);
        vga_gfx_write(qts, 0x20, 7);
        vga_gfx_write(qts, 0x22, 2);
        vga_gfx_write(qts, 0x24, 8);
        vga_gfx_write(qts, 0x29, 1);
        vga_gfx_write(qts, 0x2f, 0);
        vga_gfx_write(qts, 0x30, 0x84);
        vga_gfx_write(qts, 0x32, 0x0d);
        vga_gfx_write(qts, 0x33, 0);
        qtest_writel(qts, lfb + 0x200, 0x5a5a5a5aU);
        vga_gfx_write(qts, 0x31, 2);
        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 1, ==, 1);
        qtest_writel(qts, source, 0xdeaa00ffU);
        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);
        for (unsigned i = 0; i < 8; i++) {
            g_assert_cmphex(qtest_readb(qts, dst + i), ==, 0x77);
            g_assert_cmphex(qtest_readb(qts, dst + 8 + i), ==, 0x11);
            g_assert_cmphex(qtest_readb(qts, dst + 16 + i), ==,
                            i % 2 ? 0x11 : 0x77);
        }
        g_assert_cmphex(qtest_readl(qts, lfb + 0x200), ==, 0x5a5a5a5aU);
        qtest_writel(qts, source, 0x12345678U);
        g_assert_cmphex(qtest_readl(qts, lfb + 0x200), ==, 0x12345678U);
    }
    qtest_system_reset(qts);
    cirrus_pci_command(qts, config, 3);
    vga_seq_write(qts, 6, 0x12);
    g_assert_cmphex(vga_seq_read(qts, 0x16), ==, 0);
    qtest_quit(qts);
}

static void test_gd5446_host_alignment(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t dst = lfb + 0x100;
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=", model);

    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 1);
    vga_gfx_write(qts, 0x0b, 0);

    for (unsigned skip = 0; skip < 4; skip++) {
        /* Two rows, seven bytes each, rounded to two DWORD bus writes. */
        static const uint8_t data[2][8] = {
            { 0xff, 0x00, 0x00, 0x00, 0x00, 0xff, 0x37, 0xde },
            { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0xad },
        };

        for (unsigned i = 0; i < 16; i++) {
            qtest_writeb(qts, dst + i, 0x5a);
        }

        vga_gfx_write(qts, 0x20, 6);
        vga_gfx_write(qts, 0x22, 1);
        vga_gfx_write(qts, 0x24, 8);
        vga_gfx_write(qts, 0x29, 1);
        vga_gfx_write(qts, 0x2f, skip << 5);
        vga_gfx_write(qts, 0x30, 0x04);
        vga_gfx_write(qts, 0x32, 0x0d);
        vga_gfx_write(qts, 0x33, 0);
        vga_gfx_write(qts, 0x31, 2);
        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 1, ==, 1);

        for (unsigned row = 0; row < 2; row++) {
            for (unsigned i = 0; i < 8; i += 4) {
                uint32_t word = (uint32_t)data[row][i] |
                    ((uint32_t)data[row][i + 1] << 8) |
                    ((uint32_t)data[row][i + 2] << 16) |
                    ((uint32_t)data[row][i + 3] << 24);
                qtest_writel(qts, lfb + 0x200, word);
            }
            /* The active transfer must retain its initial clipping. */
            vga_gfx_write(qts, 0x2f, 0);
        }
        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);

        for (unsigned row = 0; row < 2; row++) {
            for (unsigned i = 0; i < 8; i++) {
                uint8_t expected = i < skip || i == 7 ? 0x5a : data[row][i];
                g_assert_cmphex(qtest_readb(qts, dst + row * 8 + i),
                                ==, expected);
            }
        }
    }
    qtest_quit(qts);
}

static void test_gd5446_indexed_transparent_alignment(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t dst = lfb + 0x100;
    static const uint8_t data[2][8] = {
        { 0xe3, 0x2a, 0xaa, 0x37, 0x2a, 0x80, 0x19, 0xde },
        { 0xaa, 0x80, 0x2a, 0xe3, 0x19, 0x2a, 0x37, 0xad },
    };
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=", model);

    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 1);
    vga_seq_write(qts, 0x12, 0);
    vga_gfx_write(qts, 0x0b, 0);

    /* The key is an eight-bit index, not a six-bit RGB component. */
    qtest_outb(qts, VGA_PEL_IW, 0x2a);
    qtest_outb(qts, VGA_PEL_D, 0x20);
    qtest_outb(qts, VGA_PEL_D, 0x10);
    qtest_outb(qts, VGA_PEL_D, 0);
    qtest_outb(qts, VGA_PEL_MSK, 0x7f);

    for (unsigned skip = 0; skip < 4; skip++) {
        for (unsigned i = 0; i < 16; i++) {
            qtest_writeb(qts, dst + i, 0x5a);
        }

        vga_gfx_write(qts, 0x20, 6); /* Seven bytes, two DWORDs per row. */
        vga_gfx_write(qts, 0x22, 1);
        vga_gfx_write(qts, 0x24, 8);
        vga_gfx_write(qts, 0x29, 1);
        vga_gfx_write(qts, 0x2f, skip << 5);
        vga_gfx_write(qts, 0x30, 0x0c); /* Host source, transparency, 8 bpp. */
        vga_gfx_write(qts, 0x32, 0x0d); /* Source copy. */
        vga_gfx_write(qts, 0x33, 0);
        vga_gfx_write(qts, 0x34, 0x2a);
        vga_gfx_write(qts, 0x31, 2);
        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 1, ==, 1);

        for (unsigned row = 0; row < 2; row++) {
            for (unsigned i = 0; i < 8; i += 4) {
                uint32_t word = (uint32_t)data[row][i] |
                    ((uint32_t)data[row][i + 1] << 8) |
                    ((uint32_t)data[row][i + 2] << 16) |
                    ((uint32_t)data[row][i + 3] << 24);
                qtest_writel(qts, lfb + 0x200, word);
            }
            /* Prefix is latched for the entire transfer. */
            vga_gfx_write(qts, 0x2f, 0);
        }
        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);

        for (unsigned row = 0; row < 2; row++) {
            for (unsigned i = 0; i < 8; i++) {
                uint8_t pixel = data[row][i];
                uint8_t expected = i < skip || i == 7 || pixel == 0x2a ?
                                   0x5a : pixel;

                g_assert_cmphex(qtest_readb(qts, dst + row * 8 + i), ==,
                                expected);
            }
        }
    }

    /* DAC mask and palette must not affect or be changed by a blit. */
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0x7f);
    qtest_outb(qts, VGA_PEL_IR, 0x2a);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, 0x20);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, 0x10);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, 0);
    qtest_quit(qts);
}

static void test_gd5446_indexed_expand(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t dst = lfb + 0x100;
    const uint8_t rgb[] = { 0, 0, 0x3f, 0x3f, 0, 0x3f };
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=", model);

    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 1);
    vga_seq_write(qts, 0x12, 0);
    vga_gfx_write(qts, 0x0b, 0);

    /* Adjacent palette entries represent blue and magenta, not RGB pixels. */
    qtest_outb(qts, VGA_PEL_IW, 0x2a);
    for (unsigned i = 0; i < sizeof(rgb); i++) {
        qtest_outb(qts, VGA_PEL_D, rgb[i]);
    }

    for (unsigned invert = 0; invert < 2; invert++) {
        qtest_writel(qts, dst, 0x19191919);
        qtest_writel(qts, dst + 4, 0x19191919);

        vga_gfx_write(qts, 0, 0x2b);
        vga_gfx_write(qts, 1, 0x2a);
        vga_gfx_write(qts, 0x20, 7);
        vga_gfx_write(qts, 0x22, 0);
        vga_gfx_write(qts, 0x24, 8);
        vga_gfx_write(qts, 0x29, 1);
        vga_gfx_write(qts, 0x2f, 0);
        vga_gfx_write(qts, 0x30, 0x8c);
        vga_gfx_write(qts, 0x32, 0x0d);
        vga_gfx_write(qts, 0x33, 1 | (invert << 1));
        vga_gfx_write(qts, 0x31, 2);
        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 1, ==, 1);
        qtest_writel(qts, lfb + 0x200, 0xaa);
        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);

        for (unsigned i = 0; i < 8; i++) {
            bool write = ((i & 1) == invert);

            g_assert_cmphex(qtest_readb(qts, dst + i), ==,
                            write ? 0x2a : 0x19);
        }
    }

    /* The transfer must not change either palette entry. */
    qtest_outb(qts, VGA_PEL_IR, 0x2a);
    for (unsigned i = 0; i < sizeof(rgb); i++) {
        g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, rgb[i]);
    }
    qtest_quit(qts);
}

/*
 * Off-screen glyphs are a linear monochrome stream. GR26/27 is ignored
 * for color expansion but must still be validated for ordinary copies.
 */
static void test_gd5446_vram_glyph_pitch(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t dst = 0x100;
    static const uint16_t pitches[] = { 0, 1, 0x1fff };
    static const uint32_t sources[] = { 0x200, 0x3ffffe, 0x3fffff };
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=", model);

    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 1);
    vga_gfx_write(qts, 0x0b, 0);
    qtest_writeb(qts, lfb + 0x200, 0xaa);
    qtest_writeb(qts, lfb + 0x201, 0x55);
    qtest_writeb(qts, lfb + 0x3ffffe, 0xaa);
    qtest_writeb(qts, lfb + 0x3fffff, 0x55);

    vga_gfx_write(qts, 0, 0x11);
    vga_gfx_write(qts, 1, 0x77);
    vga_gfx_write(qts, 0x20, 7);
    vga_gfx_write(qts, 0x22, 1);
    vga_gfx_write(qts, 0x24, 8);
    vga_gfx_write(qts, 0x29, 1);
    vga_gfx_write(qts, 0x2f, 0);
    vga_gfx_write(qts, 0x32, 0x0d);
    vga_gfx_write(qts, 0x33, 0);

    for (unsigned p = 0; p < ARRAY_SIZE(pitches); p++) {
        vga_gfx_write(qts, 0x26, pitches[p] & 0xff);
        vga_gfx_write(qts, 0x27, pitches[p] >> 8);
        for (unsigned a = 0; a < ARRAY_SIZE(sources); a++) {
            uint32_t src = sources[a];

            vga_gfx_write(qts, 0x2c, src & 0xff);
            vga_gfx_write(qts, 0x2d, (src >> 8) & 0xff);
            vga_gfx_write(qts, 0x2e, src >> 16);
            for (unsigned transparent = 0; transparent < 2; transparent++) {
                for (unsigned i = 0; i < 16; i++) {
                    qtest_writeb(qts, lfb + dst + i, 0xa5);
                }
                vga_gfx_write(qts, 0x30, 0x80 | (transparent << 3));
                vga_gfx_write(qts, 0x31, 2);
                g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);

                for (unsigned i = 0; i < 16; i++) {
                    bool foreground = ((i ^ (i / 8)) & 1) == 0;
                    uint8_t expected = 0xa5;

                    if (a != ARRAY_SIZE(sources) - 1) {
                        expected = foreground ? 0x77 :
                                   (transparent ? 0xa5 : 0x11);
                    }
                    g_assert_cmphex(qtest_readb(qts, lfb + dst + i), ==,
                                    expected);
                }
            }
        }
    }

    /* A regular two-row copy with zero source pitch remains rejected. */
    vga_gfx_write(qts, 0x26, 0);
    vga_gfx_write(qts, 0x27, 0);
    vga_gfx_write(qts, 0x2c, 0);
    vga_gfx_write(qts, 0x2d, 2);
    vga_gfx_write(qts, 0x2e, 0);
    vga_gfx_write(qts, 0x30, 0);
    vga_gfx_write(qts, 0x31, 2);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);
    for (unsigned i = 0; i < 16; i++) {
        g_assert_cmphex(qtest_readb(qts, lfb + dst + i), ==, 0xa5);
    }
    qtest_quit(qts);
}

/* GD5446 TRM 5.12: inversion selects zero bits, not the background color. */
static void test_gd5446_inverted_mask(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t dst = 0x100;
    const uint32_t src = 0x200;
    static const uint8_t fg[] = { 0x12, 0x34, 0x56, 0x78 };
    static const uint8_t bg[] = { 0x87, 0x65, 0x43, 0x21 };
    static const uint8_t sr7[] = { 1, 7, 5, 9 };
    static const uint8_t fg_reg[] = { 1, 0x11, 0x13, 0x15 };
    static const uint8_t bg_reg[] = { 0, 0x10, 0x12, 0x14 };
    uint8_t pixels[64];
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=", model);

    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_gfx_write(qts, 0x0b, 0);
    for (unsigned i = 0; i < 8; i++) {
        qtest_writeb(qts, lfb + src + i, 0xa6);
    }

    for (unsigned bytes = 1; bytes <= 4; bytes++) {
        vga_seq_write(qts, 7, sr7[bytes - 1]);
        vga_gfx_write(qts, 0x20, 8 * bytes - 1);
        vga_gfx_write(qts, 0x22, 0);
        vga_gfx_write(qts, 0x24, 8 * bytes);
        vga_gfx_write(qts, 0x28, dst & 0xff);
        vga_gfx_write(qts, 0x29, dst >> 8);
        vga_gfx_write(qts, 0x2c, src & 0xff);
        vga_gfx_write(qts, 0x2d, src >> 8);
        vga_gfx_write(qts, 0x2f, 0);

        /* Host bitmap and video-memory pattern, with both bit senses. */
        for (unsigned pattern = 0; pattern < 2; pattern++) {
            for (unsigned invert = 0; invert < 2; invert++) {
                for (unsigned use_xor = 0; use_xor < 2; use_xor++) {
                    memset(pixels, 0xa5, sizeof(pixels));
                    qtest_memwrite(qts, lfb + dst, pixels, sizeof(pixels));
                    for (unsigned b = 0; b < bytes; b++) {
                        vga_gfx_write(qts, fg_reg[b], fg[b]);
                        vga_gfx_write(qts, bg_reg[b], bg[b]);
                    }
                    vga_gfx_write(qts, 0x30, (pattern ? 0xc8 : 0x8c) |
                                  ((bytes - 1) << 4));
                    vga_gfx_write(qts, 0x32, use_xor ? 0x59 : 0x0d);
                    vga_gfx_write(qts, 0x33, (pattern ? 0 : 1) |
                                  (invert << 1));
                    vga_gfx_write(qts, 0x31, 2);
                    if (!pattern) {
                        g_assert_cmphex(vga_gfx_read(qts, 0x31) & 1, ==, 1);
                        qtest_writel(qts, lfb + 0x300, 0xa6);
                    }
                    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);
                    qtest_memread(qts, lfb + dst, pixels, sizeof(pixels));
                    for (unsigned i = 0; i < sizeof(pixels); i++) {
                        unsigned x = i / bytes;
                        bool draw = x < 8 &&
                            (!!(0xa6 & (0x80 >> x)) != invert);
                        uint8_t expected = 0xa5;

                        if (draw) {
                            expected = fg[i % bytes];
                            if (use_xor) {
                                expected ^= 0xa5;
                            }
                        }
                        g_assert_cmphex(pixels[i], ==, expected);
                    }
                }
            }
        }
    }
    qtest_quit(qts);
}

static void test_cirrus_pci_dword_expand(void)
{
    const uint32_t config = 0x80000000U | (5U << 11);
    const uint32_t lfb = 0xe0000000U;
    const uint32_t mmio = 0xe2000000U;
    const uint32_t dst = lfb + 0x100;
    QTestState *qts = qtest_init("-M pc -vga none -nodefaults "
                                "-device cirrus-vga-generic,addr=05.0");

    /* Program PCI BARs directly; no BIOS or guest driver is required. */
    qtest_outl(qts, 0xcf8, config);
    g_assert_cmphex(qtest_inl(qts, 0xcfc), ==, 0x00b81013);
    cirrus_pci_command(qts, config, 0);
    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    qtest_outl(qts, 0xcf8, config | 0x14);
    qtest_outl(qts, 0xcfc, mmio);
    cirrus_pci_command(qts, config, 3);
    vga_seq_write(qts, 0x06, 0x12);
    vga_seq_write(qts, 0x07, 0x01);
    vga_gfx_write(qts, 0x0b, 0);

    /* Two 32-pixel, 8-bpp rows; each consumes four source bytes. */
    qtest_writeb(qts, mmio + 0x100, 0x11);
    qtest_writeb(qts, mmio + 0x104, 0x77);
    qtest_writew(qts, mmio + 0x108, 31);
    qtest_writew(qts, mmio + 0x10a, 1);
    qtest_writew(qts, mmio + 0x10c, 32);
    qtest_writel(qts, mmio + 0x110, 0x100);
    qtest_writeb(qts, mmio + 0x117, 0); /* No left-side clipping. */
    qtest_writeb(qts, mmio + 0x118, 0x84);
    qtest_writeb(qts, mmio + 0x11a, 0x0d);
    qtest_writeb(qts, mmio + 0x11b, 1);
    g_assert_cmphex(vga_gfx_read(qts, 0x33), ==, 1);

    /* BUSY and buffered-command status are not writable, nor is bit 3. */
    vga_gfx_write(qts, 0x31, 0x19);
    g_assert_cmphex(qtest_readb(qts, mmio + 0x140) & 0x19, ==, 0);
    qtest_writeb(qts, mmio + 0x140, 0x19);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x19, ==, 0);
    qtest_writeb(qts, mmio + 0x140, 2);
    g_assert_cmphex(qtest_readb(qts, mmio + 0x140) & 1, ==, 1);

    /* Source stream through the first PCI linear aperture. */
    qtest_writeb(qts, lfb + 0x1000, 0xff);
    /* A control-register write or repeat START must not discard data. */
    vga_gfx_write(qts, 0x31, 0);
    g_assert_cmphex(qtest_readb(qts, mmio + 0x140) & 0x13, ==, 3);
    qtest_writeb(qts, mmio + 0x140, 2);
    qtest_writeb(qts, lfb + 0x1001, 0x00);
    qtest_writeb(qts, lfb + 0x1002, 0x00);
    g_assert_cmphex(qtest_readb(qts, mmio + 0x140) & 1, ==, 1);
    qtest_writeb(qts, lfb + 0x1003, 0x00);
    g_assert_cmphex(qtest_readb(qts, mmio + 0x140) & 1, ==, 1);
    qtest_writel(qts, lfb + 0x1004, 0xffffff00U);
    g_assert_cmphex(qtest_readb(qts, mmio + 0x140) & 1, ==, 0);

    for (unsigned i = 0; i < 32; i++) {
        g_assert_cmphex(qtest_readb(qts, dst + i), ==,
                        i < 8 ? 0x77 : 0x11);
        g_assert_cmphex(qtest_readb(qts, dst + 32 + i), ==,
                        i < 8 ? 0x11 : 0x77);
    }

    /* Abort a partially supplied scanline on assertion, not release. */
    qtest_writeb(qts, mmio + 0x140, 2);
    qtest_writeb(qts, lfb + 0x1000, 0x00);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 1, ==, 1);
    qtest_writeb(qts, mmio + 0x140, 4);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x17, ==, 4);
    qtest_writeb(qts, mmio + 0x140, 6);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x17, ==, 4);
    qtest_writeb(qts, mmio + 0x140, 0);
    qtest_writeb(qts, lfb + 0x1000, 0x5a);
    g_assert_cmphex(qtest_readb(qts, lfb + 0x1000), ==, 0x5a);
    g_assert_cmphex(qtest_readb(qts, dst), ==, 0x77);

    /* A fresh operation must start with an empty source buffer. */
    qtest_writeb(qts, mmio + 0x140, 2);
    qtest_writel(qts, lfb + 0x1000, 0xffffffffU);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 1, ==, 1);
    qtest_writel(qts, lfb + 0x1004, 0xffffffffU);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 0x13, ==, 0);
    for (unsigned i = 0; i < 64; i++) {
        g_assert_cmphex(qtest_readb(qts, dst + i), ==, 0x77);
    }
    qtest_quit(qts);
}

/* XFree86 3.3.6 uploads glyphs immediately after legacy MMIO autostart. */
static void test_cirrus_legacy_mmio_glyph(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t config = 0x80000000U | (5U << 11);
    const uint32_t lfb = 0xe0000000U;
    const uint32_t mmio = 0xb8000;
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=05.0", model);

    cirrus_pci_command(qts, config, 0);
    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    vga_seq_write(qts, 0x06, 0x12);
    vga_seq_write(qts, 0x07, 0x01);
    vga_gfx_write(qts, 0x0b, 0);
    vga_seq_write(qts, 0x17, 0x04); /* Legacy MMIO. */

    for (unsigned automatic = 0; automatic < 2; automatic++) {
        uint32_t dest = 0x100 + 0x100 * automatic;

        qtest_writeb(qts, mmio + 0x00, 0x11);
        qtest_writeb(qts, mmio + 0x04, 0x77);
        qtest_writew(qts, mmio + 0x08, 31);
        qtest_writew(qts, mmio + 0x0a, 1);
        qtest_writew(qts, mmio + 0x0c, 32);
        qtest_writeb(qts, mmio + 0x17, 0);
        qtest_writeb(qts, mmio + 0x18, 0x84);
        qtest_writeb(qts, mmio + 0x1a, 0x0d);
        qtest_writeb(qts, mmio + 0x1b, 1);
        qtest_writeb(qts, mmio + 0x40, automatic ? 0x80 : 0);
        qtest_writel(qts, mmio + 0x10, dest);
        if (!automatic) {
            qtest_writeb(qts, mmio + 0x40, 2);
        }

        /* No status read between START and the first source DWORD. */
        qtest_writel(qts, lfb + 0x1000, 0x000000ff);
        qtest_writel(qts, lfb + 0x1004, 0xffffff00);
        g_assert_cmphex(qtest_readb(qts, mmio + 0x40) & 1, ==, 0);
        for (unsigned i = 0; i < 32; i++) {
            g_assert_cmphex(qtest_readb(qts, lfb + dest + i), ==,
                            i < 8 ? 0x77 : 0x11);
            g_assert_cmphex(qtest_readb(qts, lfb + dest + 32 + i), ==,
                            i < 8 ? 0x11 : 0x77);
        }
    }
    qtest_quit(qts);
}

static void test_cirrus_pci_blt_dimensions(void)
{
    const uint32_t config = 0x80000000U | (5U << 11);
    const uint32_t mmio = 0xe2000000U;
    QTestState *qts = qtest_init("-M pc -vga none -nodefaults "
                                "-device cirrus-vga-generic,addr=05.0");

    cirrus_pci_command(qts, config, 0);
    qtest_outl(qts, 0xcf8, config | 0x14);
    qtest_outl(qts, 0xcfc, mmio);
    cirrus_pci_command(qts, config, 3);
    vga_seq_write(qts, 0x06, 0x12);

    /* Width and pitch retain 13 bits; height retains only 11. */
    vga_gfx_write(qts, 0x21, 0xff);
    vga_gfx_write(qts, 0x23, 0xff);
    vga_gfx_write(qts, 0x25, 0xff);
    vga_gfx_write(qts, 0x27, 0xff);
    g_assert_cmphex(qtest_readb(qts, mmio + 0x109), ==, 0x1f);
    g_assert_cmphex(qtest_readb(qts, mmio + 0x10b), ==, 0x07);
    g_assert_cmphex(qtest_readb(qts, mmio + 0x10d), ==, 0x1f);
    g_assert_cmphex(qtest_readb(qts, mmio + 0x10f), ==, 0x1f);

    qtest_writew(qts, mmio + 0x10a, 0xf812);
    g_assert_cmphex(vga_gfx_read(qts, 0x22), ==, 0x12);
    g_assert_cmphex(vga_gfx_read(qts, 0x23), ==, 0);
    qtest_system_reset(qts);
    g_assert_cmphex(vga_gfx_read(qts, 0x23), ==, 0);
    qtest_quit(qts);
}

static void test_cirrus_pci_solidfill_completion(void)
{
    const uint32_t config = 0x80000000U | (5U << 11);
    const uint32_t lfb = 0xe0000000U;
    QTestState *qts = qtest_init("-M pc -vga none -nodefaults "
                                "-device cirrus-vga-generic,addr=05.0");

    cirrus_pci_command(qts, config, 0);
    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    vga_seq_write(qts, 0x06, 0x12);
    vga_seq_write(qts, 0x07, 1);
    vga_gfx_write(qts, 0x0b, 0);

    /* Two four-byte rows, solid foreground color. */
    vga_gfx_write(qts, 0x01, 0x5a);
    vga_gfx_write(qts, 0x20, 3);
    vga_gfx_write(qts, 0x22, 1);
    vga_gfx_write(qts, 0x28, 0x40);
    vga_gfx_write(qts, 0x30, 0xc0);
    vga_gfx_write(qts, 0x32, 0x0d);
    vga_gfx_write(qts, 0x33, 4);

    /* An operation rejected by the existing geometry checks must end. */
    vga_gfx_write(qts, 0x31, 2);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);

    /* The driver can issue a fresh, supported operation without reset. */
    vga_gfx_write(qts, 0x24, 4);
    vga_gfx_write(qts, 0x31, 2);
    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);
    for (unsigned i = 0; i < 8; i++) {
        g_assert_cmphex(qtest_readb(qts, lfb + 0x40 + i), ==, 0x5a);
    }
    qtest_quit(qts);
}

/* Test screen-to-screen scrolls and post-ROP transparent key comparison. */
static void test_gd5446_accel_copy(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t base = 0x4000;
    enum { SIZE = 256, WIDTH = 12, ROWS = 3 };
    uint8_t initial[SIZE], expected[SIZE], actual[SIZE];
    static const struct {
        unsigned src, dst, sp, dp;
        bool backwards;
    } moves[] = {
        { 32, 34, 16, 16, true },
        { 34, 32, 16, 16, false },
        { 32, 48, 16, 16, true },
        { 48, 32, 16, 16, false },
        { 32, 44, 12, 12, true },
        { 44, 32, 12, 12, false },
        { 32, 128, 16, 20, false },
        { 32, 34, 16, 16, false }, /* Deliberately wrong direction. */
        { 34, 32, 16, 16, true },
    };
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 1);
    vga_gfx_write(qts, 0x0b, 0);
    vga_gfx_write(qts, 0x20, WIDTH - 1);
    vga_gfx_write(qts, 0x21, 0);
    vga_gfx_write(qts, 0x22, ROWS - 1);
    vga_gfx_write(qts, 0x23, 0);
    vga_gfx_write(qts, 0x25, 0);
    vga_gfx_write(qts, 0x27, 0);
    vga_gfx_write(qts, 0x2f, 0);
    vga_gfx_write(qts, 0x33, 0);

    for (unsigned i = 0; i < SIZE; i++) {
        initial[i] = (i * 37 + 11) & 0xff;
    }
    for (unsigned m = 0; m < ARRAY_SIZE(moves); m++) {
        bool back = moves[m].backwards;
        unsigned src = moves[m].src;
        unsigned dst = moves[m].dst;
        unsigned sp = moves[m].sp;
        unsigned dp = moves[m].dp;

        for (unsigned xor = 0; xor < 2; xor++) {
            unsigned sa = base + src;
            unsigned da = base + dst;

            memcpy(expected, initial, SIZE);
            /* Independent ordered-byte oracle, including overlap. */
            for (unsigned y = 0; y < ROWS; y++) {
                unsigned row = back ? ROWS - 1 - y : y;

                for (unsigned x = 0; x < WIDTH; x++) {
                    unsigned col = back ? WIDTH - 1 - x : x;
                    unsigned d = dst + row * dp + col;
                    unsigned s = src + row * sp + col;

                    expected[d] = xor ? expected[d] ^ expected[s] :
                                        expected[s];
                }
            }
            if (back) {
                sa += (ROWS - 1) * sp + WIDTH - 1;
                da += (ROWS - 1) * dp + WIDTH - 1;
            }
            qtest_memwrite(qts, lfb + base, initial, SIZE);
            vga_gfx_write(qts, 0x24, dp);
            vga_gfx_write(qts, 0x26, sp);
            for (unsigned b = 0; b < 3; b++) {
                vga_gfx_write(qts, 0x28 + b, da >> (8 * b));
                vga_gfx_write(qts, 0x2c + b, sa >> (8 * b));
            }
            vga_gfx_write(qts, 0x30, back ? 1 : 0);
            vga_gfx_write(qts, 0x32, xor ? 0x59 : 0x0d);
            vga_gfx_write(qts, 0x31, 2);
            g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);
            qtest_memread(qts, lfb + base, actual, SIZE);
            g_assert_cmpmem(actual, SIZE, expected, SIZE);
        }
    }

    /* GR34/35 compare the result of the ROP, not the original source. */
    vga_gfx_write(qts, 0x34, 0x12);
    vga_gfx_write(qts, 0x35, 0x34);
    vga_gfx_write(qts, 0x20, 3);
    vga_gfx_write(qts, 0x22, 0);
    vga_gfx_write(qts, 0x24, 4);
    vga_gfx_write(qts, 0x26, 4);
    for (unsigned back = 0; back < 2; back++) {
        for (unsigned xor = 0; xor < 2; xor++) {
            unsigned sa = base + 32 + (back ? 3 : 0);
            unsigned da = base + 128 + (back ? 3 : 0);

            memset(initial, 0xa5, SIZE);
            initial[32] = xor ? 0xb7 : 0x12;
            initial[33] = xor ? 0x91 : 0x34;
            initial[34] = 0x34;
            initial[35] = 0x12;
            memcpy(expected, initial, SIZE);
            expected[130] = xor ? 0xa5 ^ 0x34 : 0x34;
            expected[131] = xor ? 0xa5 ^ 0x12 : 0x12;
            qtest_memwrite(qts, lfb + base, initial, SIZE);
            for (unsigned b = 0; b < 3; b++) {
                vga_gfx_write(qts, 0x28 + b, da >> (8 * b));
                vga_gfx_write(qts, 0x2c + b, sa >> (8 * b));
            }
            vga_gfx_write(qts, 0x30, 0x18 | back);
            vga_gfx_write(qts, 0x32, xor ? 0x59 : 0x0d);
            vga_gfx_write(qts, 0x31, 2);
            g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);
            qtest_memread(qts, lfb + base, actual, SIZE);
            g_assert_cmpmem(actual, SIZE, expected, SIZE);
        }
    }
    qtest_quit(qts);
}

/* GDI PatBlt-like solid fills must respect the destination clipping mask. */
static void test_gd5446_solid_clip(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t base = 0x3000;
    static const uint8_t color[] = { 0x12, 0x34, 0x56, 0x78 };
    static const uint8_t rops[] = { 0x0d, 0x59, 0x05, 0x6d };
    enum { PITCH = 64, HEIGHT = 3 };
    uint8_t pixels[PITCH * HEIGHT];
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 1);
    vga_gfx_write(qts, 0x0b, 0);
    vga_gfx_write(qts, 1, color[0]);
    vga_gfx_write(qts, 0x11, color[1]);
    vga_gfx_write(qts, 0x13, color[2]);
    vga_gfx_write(qts, 0x15, color[3]);
    vga_gfx_write(qts, 0x22, HEIGHT - 2);
    vga_gfx_write(qts, 0x23, 0);
    vga_gfx_write(qts, 0x24, PITCH);
    vga_gfx_write(qts, 0x25, 0);
    vga_gfx_write(qts, 0x28, base & 0xff);
    vga_gfx_write(qts, 0x29, (base >> 8) & 0xff);
    vga_gfx_write(qts, 0x2a, base >> 16);

    for (unsigned bpp = 1; bpp <= 4; bpp++) {
        /* A six-pixel rectangle also exercises fully clipped rows. */
        unsigned width = 6 * bpp;

        vga_gfx_write(qts, 0x20, width - 1);
        vga_gfx_write(qts, 0x21, 0);
        vga_gfx_write(qts, 0x30, 0xc0 | ((bpp - 1) << 4));
        for (unsigned bgclip = 0; bgclip < 2; bgclip++) {
            vga_gfx_write(qts, 0x33, 4 | (bgclip << 3));
            for (unsigned clip = 0; clip < (bpp == 3 ? 32 : 8); clip++) {
                unsigned skip = bgclip ? 0 : clip * (bpp == 3 ? 1 : bpp);

                vga_gfx_write(qts, 0x2f, clip);
                for (unsigned r = 0; r < ARRAY_SIZE(rops); r++) {
                    memset(pixels, 0xa5, sizeof(pixels));
                    qtest_memwrite(qts, lfb + base, pixels, sizeof(pixels));
                    vga_gfx_write(qts, 0x32, rops[r]);
                    vga_gfx_write(qts, 0x31, 2);
                    g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);
                    qtest_memread(qts, lfb + base, pixels, sizeof(pixels));
                    for (unsigned y = 0; y < HEIGHT; y++) {
                        for (unsigned x = 0; x < PITCH; x++) {
                            uint8_t expected = 0xa5;

                            if (y < HEIGHT - 1 && x >= skip && x < width) {
                                uint8_t src = color[x % bpp];

                                switch (r) {
                                case 0: expected = src; break;
                                case 1: expected ^= src; break;
                                case 2: expected &= src; break;
                                case 3: expected |= src; break;
                                }
                            }
                            g_assert_cmphex(pixels[y * PITCH + x], ==,
                                            expected);
                        }
                    }
                }
            }
        }
    }
    qtest_quit(qts);
}

/*
 * GD5446 TRM 9.4.11: the driver decomposes a shape into scanline BLTs.
 * Check a filled circle against an independent integer pixel oracle.
 */
static void test_gd5446_curve_spans(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t config = 0x80000000U | (5U << 11);
    const uint32_t lfb = 0xe0000000U;
    const uint32_t base = 0x3000;
    static const uint8_t halfwidth[] = { 0, 2, 3, 3, 4, 3, 3, 2, 0 };
    static const uint8_t color[] = { 0x56, 0x78, 0x9a, 0xbc };
    enum { WIDTH = 16, HEIGHT = 11 };
    uint8_t pixels[WIDTH * HEIGHT * 4];
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=05.0", model);

    cirrus_pci_command(qts, config, 0);
    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    vga_seq_write(qts, 0x06, 0x12);
    vga_seq_write(qts, 0x07, 1);
    vga_gfx_write(qts, 0x0b, 0);

    for (unsigned bpp = 1; bpp <= 4; bpp++) {
        unsigned pitch = WIDTH * bpp;
        unsigned size = HEIGHT * pitch;

        memset(pixels, 0xa5, size);
        qtest_memwrite(qts, lfb + base, pixels, size);
        vga_gfx_write(qts, 0x01, color[0]);
        vga_gfx_write(qts, 0x11, color[1]);
        vga_gfx_write(qts, 0x13, color[2]);
        vga_gfx_write(qts, 0x15, color[3]);
        vga_gfx_write(qts, 0x22, 0);
        vga_gfx_write(qts, 0x23, 0);
        vga_gfx_write(qts, 0x24, pitch);
        vga_gfx_write(qts, 0x25, 0);
        vga_gfx_write(qts, 0x2f, 0);
        vga_gfx_write(qts, 0x30, 0xc0 | ((bpp - 1) << 4));
        vga_gfx_write(qts, 0x32, 0x0d);
        vga_gfx_write(qts, 0x33, 4);

        for (unsigned row = 0; row < ARRAY_SIZE(halfwidth); row++) {
            unsigned radius = halfwidth[row];
            unsigned addr = base + (row + 1) * pitch + (7 - radius) * bpp;
            unsigned width = (2 * radius + 1) * bpp - 1;

            vga_gfx_write(qts, 0x20, width);
            vga_gfx_write(qts, 0x21, 0);
            vga_gfx_write(qts, 0x28, addr & 0xff);
            vga_gfx_write(qts, 0x29, (addr >> 8) & 0xff);
            vga_gfx_write(qts, 0x2a, addr >> 16);
            vga_gfx_write(qts, 0x31, 2);
            g_assert_cmphex(vga_gfx_read(qts, 0x31) & 3, ==, 0);
        }

        qtest_memread(qts, lfb + base, pixels, size);
        for (int y = 0; y < HEIGHT; y++) {
            for (int x = 0; x < WIDTH; x++) {
                int dx = x - 7;
                int dy = y - 5;
                bool inside = dx * dx + dy * dy <= 16;

                for (unsigned byte = 0; byte < bpp; byte++) {
                    g_assert_cmphex(pixels[y * pitch + x * bpp + byte], ==,
                                    inside ? color[byte] : 0xa5);
                }
            }
        }
    }
    qtest_quit(qts);
}

static void cirrus_crtc_write(QTestState *qts, uint8_t index, uint8_t value)
{
    qtest_outb(qts, VGA_CRT_IC, index);
    qtest_outb(qts, VGA_CRT_DC, value);
}

/*
 * CL-GD5446 TRM 4.19: SR04[3] overrides SR04[2] and GR05[4].
 * Keep the host addressing invariant while restoring VGA registers.
 */
static void test_cirrus_sr04_chain4_priority(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t base = VGA_LEGACY_MEM_BASE;
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    cirrus_pci_command(qts, 0x80002000, 3);
    vga_prepare_memory_access(qts, true);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 0);
    vga_gfx_write(qts, VGA_GFX_MISC, 4);
    vga_gfx_write(qts, 1, 0);
    vga_gfx_write(qts, 3, 0);
    vga_gfx_write(qts, VGA_GFX_PLANE_READ, 3);
    cirrus_crtc_write(qts, 0x11, 0);
    cirrus_crtc_write(qts, 0x14, 0);
    cirrus_crtc_write(qts, 0x17, 0xa3);

    /* Reserved bits must not survive a sequencer register write. */
    vga_seq_write(qts, VGA_SEQ_MEMORY_MODE, 0xff);
    g_assert_cmphex(vga_seq_read(qts, VGA_SEQ_MEMORY_MODE), ==, 0x0e);

    /* Seed distinct groups with the odd/even controls disabled. */
    qtest_writel(qts, base + 4, 0x44332211);
    qtest_writel(qts, base + 8, 0x88776655);
    for (unsigned sr4 = 0; sr4 < 2; sr4++) {
        for (unsigned gr5 = 0; gr5 < 2; gr5++) {
            vga_seq_write(qts, VGA_SEQ_MEMORY_MODE,
                          VGA_SR04_EXT_MEM | VGA_SR04_CHN_4M |
                          (sr4 ? VGA_SR04_SEQ_MODE : 0));
            vga_gfx_write(qts, VGA_GFX_MODE, gr5 ? 0x10 : 0);
            g_assert_cmphex(qtest_readl(qts, base + 4), ==, 0x44332211);
            g_assert_cmphex(qtest_readl(qts, base + 8), ==, 0x88776655);
            qtest_writel(qts, base + 8, 0xaabbccdd);

            /* Check the write with both odd/even controls disabled. */
            vga_seq_write(qts, VGA_SEQ_MEMORY_MODE, 0x0e);
            vga_gfx_write(qts, VGA_GFX_MODE, 0);
            g_assert_cmphex(qtest_readl(qts, base + 4), ==, 0x44332211);
            g_assert_cmphex(qtest_readl(qts, base + 8), ==, 0xaabbccdd);
            qtest_writel(qts, base + 8, 0x88776655);
        }
    }

    /* The chain-4 plane selection must still honor SR02's write mask. */
    vga_seq_write(qts, VGA_SEQ_PLANE_WRITE, 1 << 2);
    qtest_writel(qts, base + 4, 0xdeadbeef);
    g_assert_cmphex(qtest_readl(qts, base + 4), ==, 0x44ad2211);
    qtest_quit(qts);
}

/* SR07 stays set while SR04 switches the host between two access modes. */
static void test_gd5446_sr07_unchained(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t base = VGA_LEGACY_MEM_BASE;
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on,"
                                 "strict-sr07-unchained=on", model);

    cirrus_pci_command(qts, 0x80002000, 3);
    vga_prepare_memory_access(qts, true);
    vga_seq_write(qts, 6, 0x12);
    vga_gfx_write(qts, 0x0b, 0);
    vga_gfx_write(qts, 9, 0);
    vga_gfx_write(qts, VGA_GFX_MISC, 4);
    vga_gfx_write(qts, 1, 0);
    vga_gfx_write(qts, 3, 0);
    vga_seq_write(qts, 7, 1);
    qtest_writel(qts, base + 0x400, 0x44332211);

    for (unsigned pass = 0; pass < 2; pass++) {
        vga_seq_write(qts, VGA_SEQ_MEMORY_MODE,
                      VGA_SR04_EXT_MEM | VGA_SR04_SEQ_MODE);
        vga_gfx_write(qts, VGA_GFX_PLANE_READ, 2);
        vga_seq_write(qts, VGA_SEQ_PLANE_WRITE, 1 << 2);
        g_assert_cmphex(qtest_readb(qts, base + 0x100), ==, 0x33 + pass);
        qtest_writeb(qts, base + 0x100, 0x34 + pass);

        /* Read latches and write mode 1 operate on all four planes. */
        qtest_readb(qts, base + 0x100);
        vga_seq_write(qts, VGA_SEQ_PLANE_WRITE, VGA_SR02_ALL_PLANES);
        vga_gfx_write(qts, VGA_GFX_MODE, 1);
        qtest_writeb(qts, base + 0x101, 0);
        vga_gfx_write(qts, VGA_GFX_MODE, 0);

        vga_seq_write(qts, VGA_SEQ_MEMORY_MODE, 0x0e);
        g_assert_cmphex(qtest_readl(qts, base + 0x400), ==,
                        0x44002211 | ((0x34 + pass) << 16));
        g_assert_cmphex(qtest_readl(qts, base + 0x404), ==,
                        0x44002211 | ((0x34 + pass) << 16));
    }

    /* GR06[1] also changes the decoder without an SR07 write. */
    vga_seq_write(qts, VGA_SEQ_MEMORY_MODE, 0x06);
    vga_gfx_write(qts, VGA_GFX_MISC, 6);
    g_assert_cmphex(qtest_readl(qts, base + 0x400), ==, 0x44352211);
    vga_gfx_write(qts, VGA_GFX_MISC, 4);
    g_assert_cmphex(qtest_readb(qts, base + 0x100), ==, 0x35);
    qtest_quit(qts);
}

static void test_gd5446b_crtc_legacy(void)
{
    QTestState *qts = qtest_init("-M pc -vga none "
                                "-device gd5446b-pci,addr=4,romfile=");

    cirrus_pci_command(qts, 0x80002000, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    cirrus_crtc_write(qts, 0x11, 0);
    cirrus_crtc_write(qts, 0x00, 0x5f);
    cirrus_crtc_write(qts, 0x07, 0x21);
    cirrus_crtc_write(qts, 0x11, 0x80);
    cirrus_crtc_write(qts, 0x00, 0x12);
    cirrus_crtc_write(qts, 0x07, 0xff);
    g_assert_cmphex(vga_crtc_read(qts, 0x00), ==, 0x5f);
    g_assert_cmphex(vga_crtc_read(qts, 0x07), ==, 0x31);

    /* Inactive monochrome ports must not unlock the color CRTC. */
    qtest_outw(qts, 0x3b4, 0x0011);
    g_assert_cmphex(vga_crtc_read(qts, 0x11), ==, 0x80);

    /* Relocate to monochrome, then unlock and change timing. */
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_ENB_MEM_ACCESS);
    qtest_outw(qts, 0x3b4, 0x0011);
    qtest_outw(qts, 0x3b4, 0x2d00);
    qtest_outw(qts, 0x3d4, 0x1200);
    qtest_outb(qts, 0x3b4, 0);
    g_assert_cmphex(qtest_inb(qts, 0x3b5), ==, 0x2d);

    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    g_assert_cmphex(vga_crtc_read(qts, 0x00), ==, 0x2d);
    qtest_quit(qts);
}

static void gd5446_palette_entry(QTestState *qts, uint8_t index,
                                  uint8_t r, uint8_t g, uint8_t b)
{
    qtest_outb(qts, VGA_PEL_IW, index);
    qtest_outb(qts, VGA_PEL_D, r);
    qtest_outb(qts, VGA_PEL_D, g);
    qtest_outb(qts, VGA_PEL_D, b);
}

static void gd5446_palette_expect(QTestState *qts, uint8_t index,
                                   uint8_t r, uint8_t g, uint8_t b)
{
    qtest_outb(qts, VGA_PEL_IR, index);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, r);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, g);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, b);
}

/* GD5446 TRM 8.9: cursor and overscan colors are independent LUT entries. */
static void test_gd5446_extended_palette(gconstpointer opaque)
{
    const char *model = opaque;
    static const uint8_t indices[] = { 0, 2, 15 };
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    cirrus_pci_command(qts, 0x80002000, 3);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 0x12, 0);
    for (unsigned i = 0; i < ARRAY_SIZE(indices); i++) {
        gd5446_palette_entry(qts, indices[i], 1 + i, 4 + i, 7 + i);
    }

    vga_seq_write(qts, 0x12, 2);
    for (unsigned i = 0; i < ARRAY_SIZE(indices); i++) {
        gd5446_palette_entry(qts, indices[i], 0xc0 | (10 + i),
                             0x80 | (20 + i), 0x40 | (30 + i));
    }
    for (unsigned i = 0; i < ARRAY_SIZE(indices); i++) {
        /* The high address nibble does not select another extended entry. */
        for (unsigned alias = 0; alias < 16; alias++) {
            gd5446_palette_expect(qts, (alias << 4) | indices[i],
                                  10 + i, 20 + i, 30 + i);
        }
        /* A partial triplet must not replace the stored RGB color. */
        qtest_outb(qts, VGA_PEL_IW, indices[i]);
        qtest_outb(qts, VGA_PEL_D, 0xff);
        qtest_outb(qts, VGA_PEL_D, 0xff);
        gd5446_palette_expect(qts, indices[i], 10 + i, 20 + i, 30 + i);
    }

    /* Reserved SR12 bits must not change the extended-bank selection. */
    vga_seq_write(qts, 0x12, 0x7a);
    g_assert_cmphex(vga_seq_read(qts, 0x12), ==, 2);

    /* Stream through the unused slots, then the foreground and background
     * aliases. Undefined slots consume RGB cycles but do not retain data. */
    qtest_outb(qts, VGA_PEL_IW, 0xf3);
    for (unsigned index = 0xf3; index <= 0x100; index++) {
        for (unsigned component = 0; component < 3; component++) {
            g_assert_cmphex(qtest_inb(qts, VGA_PEL_IR), ==, 0);
            g_assert_cmphex(qtest_inb(qts, VGA_PEL_IR), ==, 0);
            qtest_outb(qts, VGA_PEL_D, 0x30 + component);
        }
        g_assert_cmphex(qtest_inb(qts, VGA_PEL_IW), ==,
                        (index + 1) & 0xff);
    }
    qtest_outb(qts, VGA_PEL_IR, 0xf3);
    for (unsigned index = 0xf3; index <= 0x100; index++) {
        for (unsigned component = 0; component < 3; component++) {
            unsigned low = index & 15;

            g_assert_cmphex(qtest_inb(qts, VGA_PEL_IR), ==, 3);
            g_assert_cmphex(qtest_inb(qts, VGA_PEL_IR), ==, 3);
            g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==,
                            low == 0 || low == 15 ? 0x30 + component : 0);
        }
    }
    gd5446_palette_expect(qts, 0x02, 11, 21, 31);

    vga_seq_write(qts, 0x12, 0);
    for (unsigned i = 0; i < ARRAY_SIZE(indices); i++) {
        gd5446_palette_expect(qts, indices[i], 1 + i, 4 + i, 7 + i);
    }
    qtest_quit(qts);
}

static void test_gd5446_palette_reload(gconstpointer opaque)
{
    const char *model = opaque;
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    cirrus_pci_command(qts, 0x80002000, 3);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 0x12, 0);
    qtest_outb(qts, VGA_PEL_IW, 0);
    /* Two consecutive full-palette replacements, including index wrap. */
    for (unsigned pass = 0; pass < 2; pass++) {
        qtest_outb(qts, VGA_PEL_IW, 0);
        for (unsigned i = 0; i < 256; i++) {
            qtest_outb(qts, VGA_PEL_D, i ^ (pass ? 0xff : 0));
            qtest_outb(qts, VGA_PEL_D, i + 17);
            qtest_outb(qts, VGA_PEL_D, i + 43);
        }
        g_assert_cmphex(qtest_inb(qts, VGA_PEL_IW), ==, 0);
        qtest_outb(qts, VGA_PEL_IR, 0);
        for (unsigned i = 0; i < 256; i++) {
            g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==,
                            (i ^ (pass ? 0xff : 0)) & 0x3f);
            g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, (i + 17) & 0x3f);
            g_assert_cmphex(qtest_inb(qts, VGA_PEL_D), ==, (i + 43) & 0x3f);
        }
    }

    gd5446_palette_entry(qts, 0x2a, 0, 0, 0x3f);
    gd5446_palette_entry(qts, 0xaa, 0x20, 0x10, 0);

    /* Abandon a partially written RGB entry. The old color survives. */
    qtest_outb(qts, VGA_PEL_IW, 0x2a);
    qtest_outb(qts, VGA_PEL_D, 0x3f);
    qtest_outb(qts, VGA_PEL_D, 0x10);
    gd5446_palette_expect(qts, 0x2a, 0, 0, 0x3f);
    gd5446_palette_expect(qts, 0xaa, 0x20, 0x10, 0);

    /* Mask applies to pixel lookup, not the CPU's palette address. */
    qtest_outb(qts, VGA_PEL_MSK, 0x7f);
    gd5446_palette_expect(qts, 0xaa, 0x20, 0x10, 0);
    gd5446_palette_entry(qts, 0xff, 0xff, 0x80, 0x40);
    g_assert_cmphex(qtest_inb(qts, VGA_PEL_IW), ==, 0);
    gd5446_palette_expect(qts, 0xff, 0x3f, 0, 0);
    gd5446_palette_expect(qts, 0x2a, 0, 0, 0x3f);
    qtest_quit(qts);
}

/* Exercise the actual indexed scanout through QMP screendump. */
static void gd5446_expect_scanout_mask(QTestState *qts,
                                       const uint8_t left[3],
                                       const uint8_t right[3],
                                       uint32_t swap_rows)
{
    g_autofree char *filename = NULL;
    g_autofree char *contents = NULL;
    gsize length;
    unsigned width, height, maxval;
    int header = 0;
    int fd = g_file_open_tmp("cirrus-palette-XXXXXX", &filename, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qtest_qmp_assert_success(qts,
                             "{'execute':'screendump',"
                             "'arguments':{'filename':%s}}", filename);
    g_assert_true(g_file_get_contents(filename, &contents, &length, NULL));
    g_assert_cmpint(unlink(filename), ==, 0);
    g_assert_cmpint(sscanf(contents, "P6 %u %u %u%n",
                          &width, &height, &maxval, &header), ==, 3);
    g_assert_cmpuint(width, ==, 64);
    g_assert_cmpuint(height, ==, 32);
    g_assert_cmpuint(maxval, ==, 255);
    g_assert_cmpint(header, >, 0);
    g_assert_cmpuint(length, ==, header + 1 + width * height * 3);
    g_assert_cmpint(contents[header], ==, '\n');

    for (unsigned y = 0; y < height; y++) {
        for (unsigned x = 0; x < width; x++) {
            const uint8_t *rgb = (uint8_t *)contents + header + 1 +
                                 3 * (y * width + x);

            bool is_left = (x < width / 2) != !!(swap_rows & (1U << y));

            g_assert_cmpmem(rgb, 3, is_left ? left : right, 3);
        }
    }
}

static void gd5446_expect_scanout_rows(QTestState *qts,
                                       const uint8_t left[3],
                                       const uint8_t right[3],
                                       unsigned swap_row)
{
    uint32_t mask = swap_row < 32 ? UINT32_MAX << swap_row : 0;

    gd5446_expect_scanout_mask(qts, left, right, mask);
}

static void gd5446_expect_scanout(QTestState *qts, const uint8_t left[3],
                                  const uint8_t right[3])
{
    gd5446_expect_scanout_rows(qts, left, right, 32);
}

/*
 * DOS text cells and font data share VRAM with the packed-pixel aperture.
 * A mode save/restore can complete between two display refreshes.
 */
static void test_cirrus_text_restore(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t text_base = 0xb8000;
    const uint32_t font_a = 'A' * 32;
    const uint32_t font_b = 'B' * 32;
    static const uint8_t blue[] = { 0, 0, 255 };
    static const uint8_t black[] = { 0, 0, 0 };
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    cirrus_pci_command(qts, 0x80002000, 3);
    vga_prepare_memory_access(qts, false);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 0);
    vga_seq_write(qts, 1, 1);
    vga_seq_write(qts, VGA_SEQ_CHARACTER_MAP, 0);
    vga_seq_write(qts, VGA_SEQ_PLANE_WRITE, 1 << 2);
    vga_gfx_write(qts, VGA_GFX_PLANE_READ, 2);
    vga_gfx_write(qts, VGA_GFX_MISC, 4);
    cirrus_crtc_write(qts, 0x11, 0);
    cirrus_crtc_write(qts, 0x01, 7);
    cirrus_crtc_write(qts, 0x06, 0);
    cirrus_crtc_write(qts, 0x07, 0);
    cirrus_crtc_write(qts, 0x09, 7);
    cirrus_crtc_write(qts, 0x0a, 0x20);
    cirrus_crtc_write(qts, 0x0c, 0);
    cirrus_crtc_write(qts, 0x0d, 0);
    cirrus_crtc_write(qts, 0x12, 31);
    cirrus_crtc_write(qts, 0x13, 4);
    cirrus_crtc_write(qts, 0x14, 0);
    cirrus_crtc_write(qts, 0x17, 0xa3);
    cirrus_crtc_write(qts, 0x1b, 0);
    cirrus_crtc_write(qts, 0x1d, 0);

    for (unsigned i = 0; i < 8; i++) {
        qtest_writeb(qts, VGA_LEGACY_MEM_BASE + font_a + i, 0xff);
        qtest_writeb(qts, VGA_LEGACY_MEM_BASE + font_b + i, 0);
    }

    /* Odd/even addressing: even bytes are characters, odd bytes attributes. */
    vga_seq_write(qts, VGA_SEQ_PLANE_WRITE, 3);
    vga_seq_write(qts, VGA_SEQ_MEMORY_MODE, VGA_SR04_EXT_MEM);
    vga_gfx_write(qts, VGA_GFX_PLANE_READ, 0);
    vga_gfx_write(qts, VGA_GFX_MODE, 0x10);
    vga_gfx_write(qts, VGA_GFX_MISC, 0x0e);
    for (unsigned row = 0; row < 4; row++) {
        uint32_t addr = text_base + row * 16;

        qtest_writel(qts, addr, 0x01410141);
        qtest_writel(qts, addr + 4, 0x01410141);
        qtest_writew(qts, addr + 8, 0x0142);
        qtest_writeb(qts, addr + 10, 'B');
        qtest_writeb(qts, addr + 11, 1);
        qtest_writel(qts, addr + 12, 0x01420142);
    }
    g_assert_cmphex(qtest_readw(qts, text_base), ==, 0x0141);
    g_assert_cmphex(qtest_readl(qts, text_base + 8), ==, 0x01420142);
    g_assert_cmphex(qtest_readb(qts, 0xb0000), ==, 0xff);

    vga_attr_write(qts, 0, 0);
    vga_attr_write(qts, 1, 1);
    vga_attr_write(qts, VGA_ATC_MODE, 0);
    vga_attr_write(qts, 0x12, 0x0f);
    vga_attr_write(qts, 0x14, 0);
    qtest_inb(qts, VGA_IS1_RC);
    qtest_outb(qts, VGA_ATT_W, VGA_AR_ENABLE_DISPLAY);
    qtest_outb(qts, VGA_PEL_MSK, 0xff);
    gd5446_palette_entry(qts, 0, 0, 0, 0);
    gd5446_palette_entry(qts, 1, 0, 0, 0x3f);
    gd5446_expect_scanout(qts, blue, black);

    /* Replace glyphs via packed VRAM without changing any text cells. */
    vga_gfx_write(qts, 0x0b, 0);
    vga_gfx_write(qts, 9, 0);
    vga_seq_write(qts, 7, 1);
    vga_gfx_write(qts, VGA_GFX_MISC, 1);
    for (unsigned i = 0; i < 8; i++) {
        qtest_writeb(qts, VGA_LEGACY_MEM_BASE + 4 * (font_a + i) + 2, 0);
        qtest_writeb(qts, VGA_LEGACY_MEM_BASE + 4 * (font_b + i) + 2, 0xff);
    }
    vga_seq_write(qts, 7, 0);
    vga_gfx_write(qts, VGA_GFX_MISC, 0x0e);

    g_assert_cmphex(qtest_readl(qts, text_base), ==, 0x01410141);
    g_assert_cmphex(qtest_readl(qts, text_base + 8), ==, 0x01420142);
    gd5446_expect_scanout(qts, black, blue);
    qtest_quit(qts);
}

static void test_gd5446_palette_scanout(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t lfb = 0xe0000000;
    const uint32_t config = 0x80002000;
    static const uint8_t blue[] = { 0, 0, 255 };
    static const uint8_t brown[] = { 128, 64, 0 };
    static const uint8_t green[] = { 0, 255, 0 };
    uint8_t pixels[64 * 32];
    uint8_t readback[sizeof(pixels)];
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 1, 1);
    vga_seq_write(qts, 7, 1);
    vga_seq_write(qts, 0x12, 0);
    vga_gfx_write(qts, 5, 0x40);
    vga_gfx_write(qts, 6, 1);
    vga_gfx_write(qts, 0x0b, 0);
    cirrus_crtc_write(qts, 0x11, 0);
    cirrus_crtc_write(qts, 0x01, 7);
    cirrus_crtc_write(qts, 0x07, 0);
    cirrus_crtc_write(qts, 0x09, 0);
    cirrus_crtc_write(qts, 0x0c, 0);
    cirrus_crtc_write(qts, 0x0d, 0);
    cirrus_crtc_write(qts, 0x12, 31);
    cirrus_crtc_write(qts, 0x13, 8);
    cirrus_crtc_write(qts, 0x17, 0xa3);
    cirrus_crtc_write(qts, 0x18, 0xff);
    cirrus_crtc_write(qts, 0x1b, 0);
    qtest_inb(qts, VGA_IS1_RC);
    qtest_outb(qts, 0x3c0, 0x20); /* Enable display. */
    qtest_outb(qts, VGA_PEL_MSK, 0xff);
    gd5446_palette_entry(qts, 0x2a, 0, 0, 0x3f);
    gd5446_palette_entry(qts, 0xaa, 0x20, 0x10, 0);

    for (unsigned i = 0; i < sizeof(pixels); i++) {
        pixels[i] = i % 64 < 32 ? 0x2a : 0xaa;
    }
    qtest_memwrite(qts, lfb, pixels, sizeof(pixels));
    gd5446_expect_scanout(qts, blue, brown);
    /* The palette alone changes: framebuffer contents must not change. */
    gd5446_palette_entry(qts, 0xaa, 0, 0x3f, 0);
    gd5446_expect_scanout(qts, blue, green);
    qtest_outb(qts, VGA_PEL_MSK, 0x7f);
    gd5446_expect_scanout(qts, blue, blue);
    qtest_outb(qts, VGA_PEL_MSK, 0xff);
    gd5446_expect_scanout(qts, blue, green);
    qtest_memread(qts, lfb, readback, sizeof(readback));
    g_assert_cmpmem(readback, sizeof(readback), pixels, sizeof(pixels));

    /*
     * Simulate successive foreground palette realizations and restoration.
     * Do not write VRAM, change the mode, or reset the device between
     * palette changes. Brown must return without a framebuffer repaint.
     */
    for (unsigned cycle = 0; cycle < 3; cycle++) {
        gd5446_palette_entry(qts, 0xaa, 0x20, 0x10, 0);
        gd5446_expect_scanout(qts, blue, brown);
        qtest_memread(qts, lfb, readback, sizeof(readback));
        g_assert_cmpmem(readback, sizeof(readback), pixels, sizeof(pixels));
        if (cycle < 2) {
            gd5446_palette_entry(qts, 0xaa, 0, 0x3f, 0);
            gd5446_expect_scanout(qts, blue, green);
            qtest_memread(qts, lfb, readback, sizeof(readback));
            g_assert_cmpmem(readback, sizeof(readback), pixels,
                            sizeof(pixels));
        }
    }
    {
        static const uint8_t black[] = { 0, 0, 0 };
        static const uint8_t power_down[] = { 0xc6, 0xc7, 0xe6, 0xf7 };
        static const uint8_t static_sync[] = { 2, 4, 6 };

        /* HDR power-down must blank, not discard palette or VRAM. */
        for (unsigned i = 0; i < ARRAY_SIZE(power_down); i++) {
            cirrus_dac_unlock(qts, 0xff);
            qtest_outb(qts, VGA_PEL_MSK, power_down[i]);
            gd5446_expect_scanout(qts, black, black);
            cirrus_dac_unlock(qts, 0xff);
            qtest_outb(qts, VGA_PEL_MSK, 0);
            gd5446_expect_scanout(qts, blue, brown);
        }

        /* Exercise GRE static HSYNC, VSYNC, and both together. */
        for (unsigned i = 0; i < ARRAY_SIZE(static_sync); i++) {
            vga_gfx_write(qts, 0x0e, static_sync[i]);
            qtest_outb(qts, 0x3ce, 0x0e);
            g_assert_cmphex(qtest_inb(qts, 0x3cf), ==, static_sync[i]);
            gd5446_expect_scanout(qts, black, black);
            vga_gfx_write(qts, 0x0e, 0);
            gd5446_expect_scanout(qts, blue, brown);
        }

        /* SR16 is a refill threshold, not a palette or scanout format. */
        for (unsigned threshold = 0; threshold < 16; threshold++) {
            vga_seq_write(qts, 0x16, threshold);
            g_assert_cmphex(vga_seq_read(qts, 0x16), ==, threshold);
            gd5446_expect_scanout(qts, blue, brown);
        }

        /* Full-bandwidth mode stops display fetch, but CPU writes remain
         * visible in VRAM and scanout resumes without a mode reset. */
        vga_seq_write(qts, 1, 0x21);
        gd5446_expect_scanout(qts, black, black);
        qtest_memread(qts, lfb, readback, sizeof(readback));
        g_assert_cmpmem(readback, sizeof(readback), pixels, sizeof(pixels));
        memset(readback, 0xaa, sizeof(readback));
        qtest_memwrite(qts, lfb, readback, sizeof(readback));
        gd5446_expect_scanout(qts, black, black);
        vga_seq_write(qts, 1, 1);
        gd5446_expect_scanout(qts, brown, brown);
        qtest_memwrite(qts, lfb, pixels, sizeof(pixels));
        gd5446_expect_scanout(qts, blue, brown);

        /* Clearing full bandwidth must not override RAMDAC power-down. */
        vga_seq_write(qts, 1, 0x21);
        cirrus_dac_unlock(qts, 0xff);
        qtest_outb(qts, VGA_PEL_MSK, 0xc6);
        vga_seq_write(qts, 1, 1);
        gd5446_expect_scanout(qts, black, black);
        cirrus_dac_unlock(qts, 0xff);
        qtest_outb(qts, VGA_PEL_MSK, 0);
        gd5446_expect_scanout(qts, blue, brown);

        /* System-level power-down disables CPU VRAM access, unlike
         * SR1[5]. Register access must remain available for wake-up. */
        vga_gfx_write(qts, 9, 0);
        vga_gfx_write(qts, 0x0b, 0);
        vga_gfx_write(qts, 0x0e, 0x10);
        g_assert_cmphex(vga_gfx_read(qts, 0x0e), ==, 0x10);
        gd5446_expect_scanout(qts, black, black);
        g_assert_cmphex(qtest_readl(qts, lfb), ==, UINT32_MAX);
        g_assert_cmphex(qtest_readb(qts, 0xa0000), ==, 0xff);
        qtest_writel(qts, lfb, 0xdeadbeef);
        qtest_writeb(qts, 0xa0000, 0x99);
        vga_gfx_write(qts, 0x0e, 0);
        gd5446_expect_scanout(qts, blue, brown);
        qtest_memread(qts, lfb, readback, sizeof(readback));
        g_assert_cmpmem(readback, sizeof(readback), pixels, sizeof(pixels));
        /* Static clock stage also blocks palette I/O. Wake through
         * the documented intermediate GRE[4] state. */
        vga_gfx_write(qts, 0x0e, 0x10);
        vga_gfx_write(qts, 0x0e, 0x18);
        g_assert_cmphex(vga_gfx_read(qts, 0x0e), ==, 0x18);
        g_assert_cmphex(qtest_readl(qts, lfb), ==, UINT32_MAX);
        qtest_writel(qts, lfb, 0xdeadbeef);
        qtest_outb(qts, VGA_PEL_MSK, 0);
        qtest_outb(qts, VGA_PEL_IW, 0x2a);
        qtest_outb(qts, VGA_PEL_D, 0x3f);
        qtest_outb(qts, VGA_PEL_D, 0x3f);
        qtest_outb(qts, VGA_PEL_D, 0x3f);
        g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0xff);
        gd5446_expect_scanout(qts, black, black);
        vga_gfx_write(qts, 0x0e, 0x10);
        gd5446_expect_scanout(qts, black, black);
        vga_gfx_write(qts, 0x0e, 0);
        gd5446_expect_scanout(qts, blue, brown);
        qtest_memread(qts, lfb, readback, sizeof(readback));
        g_assert_cmpmem(readback, sizeof(readback), pixels, sizeof(pixels));

        /* Verify the fast RAM alias is restored on wake. */
        qtest_writeb(qts, lfb, 0xaa);
        g_assert_cmphex(qtest_readb(qts, lfb), ==, 0xaa);
        qtest_writeb(qts, lfb, pixels[0]);
        gd5446_expect_scanout(qts, blue, brown);

        /* Both power-down sources must be cleared before scanout resumes. */
        vga_gfx_write(qts, 0x0e, 2);
        cirrus_dac_unlock(qts, 0xff);
        qtest_outb(qts, VGA_PEL_MSK, 0xc6);
        vga_gfx_write(qts, 0x0e, 0);
        gd5446_expect_scanout(qts, black, black);
        cirrus_dac_unlock(qts, 0xff);
        qtest_outb(qts, VGA_PEL_MSK, 0);
        gd5446_expect_scanout(qts, blue, brown);
        qtest_memread(qts, lfb, readback, sizeof(readback));
        g_assert_cmpmem(readback, sizeof(readback), pixels, sizeof(pixels));
    }
    qtest_quit(qts);
}

/* Legacy 256-color scanout: change row repetition without touching VRAM. */
static void test_gd5446b_boot_scan_repeat(void)
{
    static const uint8_t blue[] = { 0, 0, 255 };
    static const uint8_t green[] = { 0, 255, 0 };
    QTestState *qts = qtest_init("-M pc -nodefaults -vga none "
                                "-device gd5446b-pci,addr=4,romfile=,"
                                "pci-legacy-decode=on");

    cirrus_pci_command(qts, 0x80002000, 3);
    vga_prepare_memory_access(qts, false);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 0);
    vga_seq_write(qts, 1, 1);
    vga_gfx_write(qts, VGA_GFX_MODE, 0x40);
    vga_gfx_write(qts, VGA_GFX_MISC, 5);
    cirrus_crtc_write(qts, 0x11, 0);
    cirrus_crtc_write(qts, 0x01, 7);
    cirrus_crtc_write(qts, 0x07, 0);
    cirrus_crtc_write(qts, 0x09, 0);
    cirrus_crtc_write(qts, 0x0c, 0);
    cirrus_crtc_write(qts, 0x0d, 0);
    cirrus_crtc_write(qts, 0x12, 31);
    cirrus_crtc_write(qts, 0x13, 4);
    cirrus_crtc_write(qts, 0x14, 0);
    cirrus_crtc_write(qts, 0x17, 0xa3);
    cirrus_crtc_write(qts, 0x18, 0xff);
    cirrus_crtc_write(qts, 0x1b, 0);
    vga_attr_write(qts, VGA_ATC_MODE, 0x41);
    vga_attr_write(qts, VGA_ATC_PEL, 0);
    vga_attr_write(qts, VGA_ATC_PLANE_ENABLE, 15);
    qtest_inb(qts, VGA_IS1_RC);
    qtest_outb(qts, VGA_ATT_W, VGA_AR_ENABLE_DISPLAY);
    qtest_outb(qts, VGA_PEL_MSK, 0xff);
    gd5446_palette_entry(qts, 1, 0, 0, 63);
    gd5446_palette_entry(qts, 2, 0, 63, 0);

    /* Four planes per byte address, two output dots per indexed pixel. */
    for (unsigned y = 0; y < 32; y++) {
        for (unsigned x = 0; x < 8; x++) {
            bool left = (x < 4) != (y >= 16);

            qtest_writeb(qts, VGA_LEGACY_MEM_BASE + y * 8 + x,
                         left ? 1 : 2);
        }
    }

    gd5446_expect_scanout_rows(qts, blue, green, 16);
    /* Consume pending dirty bits before changing only CRTC state. */
    gd5446_expect_scanout_rows(qts, blue, green, 16);
    cirrus_crtc_write(qts, 0x09, 1);
    gd5446_expect_scanout(qts, blue, green);
    gd5446_expect_scanout(qts, blue, green);
    cirrus_crtc_write(qts, 0x09, 0);
    gd5446_expect_scanout_rows(qts, blue, green, 16);
    qtest_quit(qts);
}

/* Split mid-repeat: screen B starts with a fresh row-repeat phase. */
static void test_gd5446b_crtc_split_repeat(void)
{
    const uint32_t lfb = 0xe0000000;
    const uint32_t config = 0x80002000;
    static const uint8_t blue[] = { 0, 0, 255 };
    static const uint8_t green[] = { 0, 255, 0 };
    uint8_t pixels[64 * 32];
    QTestState *qts = qtest_init("-M pc -nodefaults -vga none "
                                "-device gd5446b-pci,addr=4,romfile=,"
                                "pci-legacy-decode=on");

    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 1, 1);
    vga_seq_write(qts, 7, 1);
    vga_seq_write(qts, 0x12, 0);
    vga_gfx_write(qts, 5, 0x40);
    vga_gfx_write(qts, 6, 1);
    vga_gfx_write(qts, 0x0b, 0);
    cirrus_crtc_write(qts, 0x11, 0);
    cirrus_crtc_write(qts, 0x01, 7);
    cirrus_crtc_write(qts, 0x07, 0);
    cirrus_crtc_write(qts, 0x09, 1);
    cirrus_crtc_write(qts, 0x0c, 4);
    cirrus_crtc_write(qts, 0x0d, 0);
    cirrus_crtc_write(qts, 0x12, 31);
    cirrus_crtc_write(qts, 0x13, 8);
    cirrus_crtc_write(qts, 0x17, 0xa3);
    cirrus_crtc_write(qts, 0x18, 0xff);
    cirrus_crtc_write(qts, 0x1b, 0);
    cirrus_crtc_write(qts, 0x1d, 0);
    qtest_inb(qts, VGA_IS1_RC);
    qtest_outb(qts, VGA_ATT_W, VGA_AR_ENABLE_DISPLAY);
    qtest_outb(qts, VGA_PEL_MSK, 0xff);
    gd5446_palette_entry(qts, 1, 0, 0, 63);
    gd5446_palette_entry(qts, 2, 0, 63, 0);

    /* Screen A is reversed throughout. Screen B reverses after row zero. */
    for (unsigned i = 0; i < sizeof(pixels); i++) {
        pixels[i] = i % 64 < 32 ? 2 : 1;
    }
    qtest_memwrite(qts, lfb + 0x1000, pixels, sizeof(pixels));
    for (unsigned i = 0; i < 64; i++) {
        pixels[i] = i < 32 ? 1 : 2;
    }
    qtest_memwrite(qts, lfb, pixels, sizeof(pixels));
    gd5446_expect_scanout(qts, green, blue);
    gd5446_expect_scanout(qts, green, blue);

    /* Displayed rows 15 and 16 must both come from screen B row zero. */
    cirrus_crtc_write(qts, 0x18, 14);
    gd5446_expect_scanout_mask(qts, green, blue, (1U << 15) | (1U << 16));
    gd5446_expect_scanout_mask(qts, green, blue, (1U << 15) | (1U << 16));
    cirrus_crtc_write(qts, 0x18, 0xff);
    gd5446_expect_scanout(qts, green, blue);
    qtest_quit(qts);
}

/* Exercise 16-color planar intensity selection without repainting VRAM. */
static void test_cirrus_planar_intensity(gconstpointer opaque)
{
    static const uint8_t dark[] = { 0, 0, 168 };
    static const uint8_t bright[] = { 87, 87, 255 };
    const char *model = opaque;
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    cirrus_pci_command(qts, 0x80002000, 3);
    vga_prepare_memory_access(qts, false);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 7, 0);
    vga_seq_write(qts, 1, 1);
    vga_gfx_write(qts, VGA_GFX_MISC, 5);
    cirrus_crtc_write(qts, 0x11, 0);
    cirrus_crtc_write(qts, 0x01, 7);
    cirrus_crtc_write(qts, 0x07, 0);
    cirrus_crtc_write(qts, 0x09, 0);
    cirrus_crtc_write(qts, 0x0c, 0);
    cirrus_crtc_write(qts, 0x0d, 0);
    cirrus_crtc_write(qts, 0x12, 31);
    cirrus_crtc_write(qts, 0x13, 4);
    cirrus_crtc_write(qts, 0x14, 0);
    cirrus_crtc_write(qts, 0x17, 0xa3);
    cirrus_crtc_write(qts, 0x18, 0xff);
    cirrus_crtc_write(qts, 0x1b, 0);
    vga_attr_write(qts, 1, 1);
    vga_attr_write(qts, 9, 9);
    vga_attr_write(qts, VGA_ATC_MODE, 1);
    vga_attr_write(qts, VGA_ATC_COLOR_PAGE, 0);
    vga_attr_write(qts, VGA_ATC_PEL, 0);
    vga_attr_write(qts, VGA_ATC_PLANE_ENABLE, 15);
    qtest_inb(qts, VGA_IS1_RC);
    qtest_outb(qts, VGA_ATT_W, VGA_AR_ENABLE_DISPLAY);
    gd5446_palette_entry(qts, 1, 0, 0, 42);
    gd5446_palette_entry(qts, 9, 21, 21, 63);

    /* Plane 0 selects blue throughout; plane 3 adds intensity on the right. */
    for (unsigned plane = 0; plane < 4; plane++) {
        vga_seq_write(qts, VGA_SEQ_PLANE_WRITE, 1 << plane);
        for (unsigned i = 0; i < 8 * 32; i++) {
            qtest_writeb(qts, VGA_LEGACY_MEM_BASE + i,
                         plane == 0 || (plane == 3 && i % 8 >= 4) ?
                         0xff : 0);
        }
    }
    gd5446_expect_scanout(qts, dark, bright);
    gd5446_expect_scanout(qts, dark, bright);
    /* Keep IPAS set for non-palette attribute registers. */
    vga_attr_write(qts, VGA_AR_ENABLE_DISPLAY | VGA_ATC_PLANE_ENABLE, 7);
    gd5446_expect_scanout(qts, dark, dark);
    vga_attr_write(qts, VGA_AR_ENABLE_DISPLAY | VGA_ATC_PLANE_ENABLE, 15);
    gd5446_expect_scanout(qts, dark, bright);
    gd5446_palette_expect(qts, 1, 0, 0, 42);
    gd5446_palette_expect(qts, 9, 21, 21, 63);
    qtest_quit(qts);
}

static void test_gd5446b_mixed_rgb555_scanout(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t lfb = 0xe0000000;
    const uint32_t config = 0x80002000;
    static const uint8_t blue[] = { 0, 0, 8 };
    static const uint8_t black[] = { 0, 0, 0 };
    static const uint8_t red[] = { 255, 0, 0 };
    static const uint8_t green[] = { 0, 255, 0 };
    uint8_t pixels[64 * 32 * 2];
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 1, 1);
    vga_seq_write(qts, 7, 7);
    vga_seq_write(qts, 0x12, 0);
    vga_gfx_write(qts, 5, 0x40);
    vga_gfx_write(qts, 6, 1);
    vga_gfx_write(qts, 0x0b, 0);
    cirrus_crtc_write(qts, 0x11, 0);
    cirrus_crtc_write(qts, 0x01, 7);
    cirrus_crtc_write(qts, 0x07, 0);
    cirrus_crtc_write(qts, 0x09, 0);
    cirrus_crtc_write(qts, 0x0c, 0);
    cirrus_crtc_write(qts, 0x0d, 0);
    cirrus_crtc_write(qts, 0x12, 31);
    cirrus_crtc_write(qts, 0x13, 16);
    cirrus_crtc_write(qts, 0x17, 0xa3);
    cirrus_crtc_write(qts, 0x18, 0xff);
    cirrus_crtc_write(qts, 0x1b, 0);
    qtest_inb(qts, VGA_IS1_RC);
    qtest_outb(qts, 0x3c0, 0x20); /* Enable display. */
    qtest_outb(qts, VGA_PEL_MSK, 0xff);
    gd5446_palette_entry(qts, 1, 0, 0x3f, 0);
    gd5446_palette_entry(qts, 0, 0, 0, 0);
    for (unsigned i = 0; i < sizeof(pixels); i += 2) {
        pixels[i] = 1;
        pixels[i + 1] = i % 128 < 64 ? 0 : 0x80;
    }
    qtest_memwrite(qts, lfb, pixels, sizeof(pixels));
    cirrus_dac_unlock(qts, 0xff);
    qtest_outb(qts, VGA_PEL_MSK, 0xf0);
    gd5446_expect_scanout(qts, blue, green);

    /* Palette-only updates must repaint without a VRAM write. */
    gd5446_palette_entry(qts, 1, 0x3f, 0, 0);
    gd5446_expect_scanout(qts, blue, red);
    qtest_outb(qts, VGA_PEL_MSK, 0);
    gd5446_expect_scanout(qts, blue, black);
    qtest_outb(qts, VGA_PEL_MSK, 0xff);
    cirrus_dac_unlock(qts, 0xff);
    qtest_outb(qts, VGA_PEL_MSK, 0xd0);
    gd5446_expect_scanout(qts, blue, red);

    /* Untagged and tagged pixels become identical in ordinary RGB555. */
    cirrus_dac_unlock(qts, 0xff);
    qtest_outb(qts, VGA_PEL_MSK, 0xe0);
    gd5446_expect_scanout(qts, blue, blue);
    cirrus_dac_unlock(qts, 0xff);
    qtest_outb(qts, VGA_PEL_MSK, 0xf0);
    gd5446_expect_scanout(qts, blue, red);

    /* Tagged bits 14:8 have no effect on palette lookup. */
    for (unsigned i = 1; i < sizeof(pixels); i += 2) {
        if (i % 128 >= 64) {
            pixels[i] = 0xff;
        }
    }
    qtest_memwrite(qts, lfb, pixels, sizeof(pixels));
    gd5446_expect_scanout(qts, blue, red);
    qtest_quit(qts);
}

/*
 * GD5446 TRM 8.2, 8.37 and 9.3.2: switch packed pixel formats at the
 * same resolution, including reprogramming after a system reset.
 */
static void test_gd5446_color_mode_reset(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t lfb = 0xe0000000;
    const uint32_t config = 0x80002000;
    static const uint8_t red[] = { 255, 0, 0 };
    static const uint8_t green[] = { 0, 255, 0 };
    static const struct {
        uint8_t sr7, hdr, bytes;
        uint8_t left[4], right[4];
    } modes[] = {
        { 1, 0, 1, { 1 }, { 2 } },
        { 7, 0xc0, 2, { 0, 0x7c }, { 0xe0, 0x03 } },
        { 7, 0xc1, 2, { 0, 0xf8 }, { 0xe0, 0x07 } },
        { 5, 0xc5, 3, { 0, 0, 0xff }, { 0, 0xff, 0 } },
        { 9, 0xc5, 4, { 0, 0, 0xff, 0 }, { 0, 0xff, 0, 0xff } },
        { 1, 0, 1, { 1 }, { 2 } },
    };
    enum { WIDTH = 64, HEIGHT = 32, PITCH = 256 };
    uint8_t pixels[PITCH * HEIGHT];
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    for (unsigned boot = 0; boot < 2; boot++) {
        if (boot) {
            qtest_system_reset(qts);
        }
        qtest_outl(qts, 0xcf8, config | 0x10);
        qtest_outl(qts, 0xcfc, lfb);
        cirrus_pci_command(qts, config, 3);
        cirrus_dac_unlock(qts, 0xff);
        g_assert_cmphex(qtest_inb(qts, VGA_PEL_MSK), ==, 0);
        qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
        vga_seq_write(qts, 6, 0x12);
        vga_seq_write(qts, 1, 1);
        vga_seq_write(qts, 0x12, 0);
        vga_gfx_write(qts, 6, 1);
        vga_gfx_write(qts, 0x0b, 0);
        cirrus_crtc_write(qts, 0x11, 0);
        cirrus_crtc_write(qts, 0x01, 7);
        cirrus_crtc_write(qts, 0x07, 0);
        cirrus_crtc_write(qts, 0x09, 0);
        cirrus_crtc_write(qts, 0x0c, 0);
        cirrus_crtc_write(qts, 0x0d, 0);
        cirrus_crtc_write(qts, 0x12, 31);
        cirrus_crtc_write(qts, 0x13, PITCH / 8);
        cirrus_crtc_write(qts, 0x17, 0xa3);
        cirrus_crtc_write(qts, 0x18, 0xff);
        cirrus_crtc_write(qts, 0x1b, 0);
        qtest_inb(qts, VGA_IS1_RC);
        qtest_outb(qts, VGA_ATT_W, VGA_AR_ENABLE_DISPLAY);
        gd5446_palette_entry(qts, 1, 0x3f, 0, 0);
        gd5446_palette_entry(qts, 2, 0, 0x3f, 0);

        for (unsigned m = 0; m < ARRAY_SIZE(modes); m++) {
            vga_seq_write(qts, 7, modes[m].sr7);
            qtest_outb(qts, VGA_PEL_MSK, 0xff);
            cirrus_dac_unlock(qts, 0xff);
            qtest_outb(qts, VGA_PEL_MSK, modes[m].hdr);
            memset(pixels, 0xa5, sizeof(pixels));
            for (unsigned y = 0; y < HEIGHT; y++) {
                for (unsigned x = 0; x < WIDTH; x++) {
                    memcpy(pixels + y * PITCH + x * modes[m].bytes,
                           x < WIDTH / 2 ? modes[m].left : modes[m].right,
                           modes[m].bytes);
                }
            }
            qtest_memwrite(qts, lfb, pixels, sizeof(pixels));

            /* The legacy shift field must not select a planar renderer. */
            vga_gfx_write(qts, 5, 0x40);
            gd5446_expect_scanout(qts, red, green);
            vga_gfx_write(qts, 5, 0);
            gd5446_expect_scanout(qts, red, green);
            if (modes[m].bytes > 1) {
                qtest_outb(qts, VGA_PEL_MSK, 0);
                gd5446_expect_scanout(qts, red, green);
            }
        }
        /* Leave an extended DAC mode, a mask and a partial HDR unlock. */
        vga_seq_write(qts, 7, 9);
        cirrus_dac_unlock(qts, 0xff);
        qtest_outb(qts, VGA_PEL_MSK, 0xc5);
        qtest_outb(qts, VGA_PEL_MSK, 0x7f);
        cirrus_dac_unlock(qts, 0x7f);
    }
    qtest_quit(qts);
}

static void test_gd5446b_direct8_scanout(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t lfb = 0xe0000000;
    const uint32_t config = 0x80002000;
    static const uint8_t blue[] = { 0, 0, 255 };
    static const uint8_t brown[] = { 128, 64, 0 };
    static const uint8_t gray1[] = { 0xe0, 0xe0, 0xe0 };
    static const uint8_t gray2[] = { 0x03, 0x03, 0x03 };
    static const uint8_t red[] = { 255, 0, 0 };
    static const uint8_t black[] = { 0, 0, 0 };
    uint8_t pixels[64 * 32];
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 1, 1);
    vga_seq_write(qts, 7, 1);
    vga_seq_write(qts, 0x12, 0);
    vga_gfx_write(qts, 5, 0x40);
    vga_gfx_write(qts, 6, 1);
    vga_gfx_write(qts, 0x0b, 0);
    cirrus_crtc_write(qts, 0x11, 0);
    cirrus_crtc_write(qts, 0x01, 7);
    cirrus_crtc_write(qts, 0x07, 0);
    cirrus_crtc_write(qts, 0x09, 0);
    cirrus_crtc_write(qts, 0x0c, 0);
    cirrus_crtc_write(qts, 0x0d, 0);
    cirrus_crtc_write(qts, 0x12, 31);
    cirrus_crtc_write(qts, 0x13, 8);
    cirrus_crtc_write(qts, 0x17, 0xa3);
    cirrus_crtc_write(qts, 0x18, 0xff);
    cirrus_crtc_write(qts, 0x1b, 0);
    qtest_inb(qts, VGA_IS1_RC);
    qtest_outb(qts, 0x3c0, 0x20); /* Enable display. */
    qtest_outb(qts, VGA_PEL_MSK, 0xff);
    gd5446_palette_entry(qts, 0xe0, 0, 0, 0x3f);
    gd5446_palette_entry(qts, 0x03, 0x20, 0x10, 0);
    gd5446_palette_entry(qts, 0, 0, 0, 0);

    for (unsigned i = 0; i < sizeof(pixels); i++) {
        pixels[i] = i % 64 < 32 ? 0xe0 : 0x03;
    }
    qtest_memwrite(qts, lfb, pixels, sizeof(pixels));
    gd5446_expect_scanout(qts, blue, brown);
    /* Switch DAC interpretation without writing another framebuffer byte. */
    cirrus_dac_unlock(qts, 0xff);
    qtest_outb(qts, VGA_PEL_MSK, 0xc8);
    gd5446_expect_scanout(qts, gray1, gray2);
    cirrus_dac_unlock(qts, 0xff);
    qtest_outb(qts, VGA_PEL_MSK, 0xc9);
    gd5446_expect_scanout(qts, red, blue);
    /* The pixel mask applies only to palette lookup. */
    qtest_outb(qts, VGA_PEL_MSK, 0);
    gd5446_expect_scanout(qts, red, blue);
    cirrus_dac_unlock(qts, 0);
    qtest_outb(qts, VGA_PEL_MSK, 0);
    gd5446_expect_scanout(qts, black, black);
    qtest_outb(qts, VGA_PEL_MSK, 0xff);
    gd5446_expect_scanout(qts, blue, brown);
    qtest_quit(qts);
}

static void test_gd5446b_scanout_wrap(gconstpointer opaque)
{
    unsigned mb = GPOINTER_TO_UINT(opaque);
    const uint32_t lfb = 0xe0000000;
    const uint32_t config = 0x80002000;
    static const uint8_t blue[] = { 0, 0, 255 };
    static const uint8_t brown[] = { 128, 64, 0 };
    uint8_t pixels[64 * 32];
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device gd5446b-pci,addr=4,romfile=,"
                                 "pci-legacy-decode=on,vgamem_mb=%u", mb);

    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 1, 1);
    vga_seq_write(qts, 7, 1);
    vga_seq_write(qts, 0x12, 0);
    vga_gfx_write(qts, 5, 0x40);
    vga_gfx_write(qts, 6, 1);
    vga_gfx_write(qts, 0x0b, 0);
    cirrus_crtc_write(qts, 0x11, 0);
    cirrus_crtc_write(qts, 0x01, 7);
    cirrus_crtc_write(qts, 0x07, 0);
    cirrus_crtc_write(qts, 0x09, 0);
    cirrus_crtc_write(qts, 0x0c, 0);
    cirrus_crtc_write(qts, 0x0d, 0);
    cirrus_crtc_write(qts, 0x12, 31);
    cirrus_crtc_write(qts, 0x13, 8);
    cirrus_crtc_write(qts, 0x17, 0xa3);
    cirrus_crtc_write(qts, 0x18, 0xff);
    cirrus_crtc_write(qts, 0x1b, 0);
    qtest_inb(qts, VGA_IS1_RC);
    qtest_outb(qts, 0x3c0, 0x20); /* Enable display. */
    qtest_outb(qts, VGA_PEL_MSK, 0xff);
    gd5446_palette_entry(qts, 0x2a, 0, 0, 0x3f);
    gd5446_palette_entry(qts, 0xaa, 0x20, 0x10, 0);

    for (unsigned i = 0; i < sizeof(pixels); i++) {
        pixels[i] = i % 64 < 32 ? 0x2a : 0xaa;
    }
    qtest_memwrite(qts, lfb, pixels, sizeof(pixels));
    gd5446_expect_scanout(qts, blue, brown);
    /* The screen crosses the physical 4 MiB boundary. */
    qtest_memwrite(qts, lfb + 0x400000 - sizeof(pixels) / 2,
                   pixels, sizeof(pixels) / 2);
    cirrus_crtc_write(qts, 0x0c, 0xff);
    cirrus_crtc_write(qts, 0x0d, 0x00);
    cirrus_crtc_write(qts, 0x1b, 0x0d);
    cirrus_crtc_write(qts, 0x1d, 0x80);
    gd5446_expect_scanout(qts, blue, brown);
    qtest_quit(qts);
}

static void test_gd5446b_crtc_font_address(void)
{
    QTestState *qts = qtest_init("-M pc -vga none "
                                "-device gd5446b-pci,addr=4,romfile=");
    const uint32_t base = VGA_LEGACY_MEM_BASE + 0x820;

    cirrus_pci_command(qts, 0x80002000, 3);
    vga_prepare_memory_access(qts, false);
    vga_seq_write(qts, 0x06, 0x12);
    vga_seq_write(qts, 0x07, 0);
    vga_seq_write(qts, VGA_SEQ_PLANE_WRITE, 4);
    vga_gfx_write(qts, VGA_GFX_PLANE_READ, 2);
    vga_gfx_write(qts, VGA_GFX_MISC, 4);

    /* Font plane bytes must not depend on the CRTC display address size. */
    cirrus_crtc_write(qts, VGA_CRTC_UNDERLINE, 0x1f);
    cirrus_crtc_write(qts, VGA_CRTC_MODE, 0xa3);
    for (unsigned i = 0; i < 16; i++) {
        qtest_writeb(qts, base + i, 0x40 + i);
    }
    unsigned pattern = 0x40;
    for (unsigned dw = 0; dw < 2; dw++) {
        for (unsigned byte = 0; byte < 2; byte++) {
            cirrus_crtc_write(qts, VGA_CRTC_UNDERLINE, 0x1f | (dw << 6));
            cirrus_crtc_write(qts, VGA_CRTC_MODE, 0xa3 | (byte << 6));
            for (unsigned i = 0; i < 16; i++) {
                g_assert_cmphex(qtest_readb(qts, base + i), ==, pattern + i);
                qtest_writeb(qts, base + i, pattern + 16 + i);
            }
            pattern += 16;
            /* Read in the reference mode to verify writes independently. */
            cirrus_crtc_write(qts, VGA_CRTC_UNDERLINE, 0x1f);
            cirrus_crtc_write(qts, VGA_CRTC_MODE, 0xa3);
            for (unsigned i = 0; i < 16; i++) {
                g_assert_cmphex(qtest_readb(qts, base + i), ==, pattern + i);
            }
        }
    }
    qtest_quit(qts);
}

static void test_gd5446b_overlay_registers(void)
{
    const uint32_t config = 0x80002000U;
    const uint32_t mmio = 0xe2000000U;
    static const struct {
        uint8_t index, mask;
    } registers[] = {
        { 0x31, 0xff }, { 0x32, 0xff }, { 0x33, 0xff },
        { 0x34, 0xff }, { 0x35, 0xff }, { 0x36, 0x3f },
        { 0x37, 0xff }, { 0x38, 0xff }, { 0x39, 0x0f },
        { 0x3a, 0xff }, { 0x3b, 0xff }, { 0x3c, 0x2f },
        { 0x3d, 0xff }, { 0x3e, 0xbf }, { 0x3f, 0x33 },
        { 0x58, 0x6f }, { 0x59, 0xff }, { 0x5a, 0xff },
        { 0x5b, 0x1f }, { 0x5d, 0x3f }, { 0x5e, 0x37 },
    };
    QTestState *qts = qtest_init("-M pc -device gd5446b-pci,addr=4,romfile=,"
                                "pci-legacy-decode=on");

    qtest_outl(qts, 0xcf8, config | 0x14);
    qtest_outl(qts, 0xcfc, mmio);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);

    for (unsigned i = 0; i < ARRAY_SIZE(registers); i++) {
        uint8_t index = registers[i].index;

        g_assert_cmphex(vga_crtc_read(qts, index), ==, 0);
        cirrus_crtc_write(qts, index, 0xff);
        g_assert_cmphex(vga_crtc_read(qts, index), ==, registers[i].mask);
    }

    /* Relocated CRTC ports must address the same video-window state. */
    qtest_writeb(qts, mmio + 0x14, 0x3e);
    qtest_writeb(qts, mmio + 0x15, 0x0b);
    g_assert_cmphex(vga_crtc_read(qts, 0x3e), ==, 0x0b);
    cirrus_crtc_write(qts, 0x3e, 0);
    g_assert_cmphex(qtest_readb(qts, mmio + 0x15), ==, 0);

    qtest_system_reset(qts);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);
    for (unsigned i = 0; i < ARRAY_SIZE(registers); i++) {
        g_assert_cmphex(vga_crtc_read(qts, registers[i].index), ==, 0);
    }
    qtest_quit(qts);
}

static void cirrus_ddc_lines(QTestState *qts, uint8_t lines)
{
    vga_seq_write(qts, 8, 0x40 | lines);
}

static uint8_t cirrus_ddc_clock(QTestState *qts, uint8_t data)
{
    uint8_t pins;

    cirrus_ddc_lines(qts, data);
    cirrus_ddc_lines(qts, data | 1);
    pins = vga_seq_read(qts, 8);
    g_assert_cmphex(pins & 4, ==, 4);
    cirrus_ddc_lines(qts, data);
    return pins;
}

static void cirrus_ddc_start(QTestState *qts)
{
    cirrus_ddc_lines(qts, 2);
    cirrus_ddc_lines(qts, 3);
    cirrus_ddc_lines(qts, 1);
    cirrus_ddc_lines(qts, 0);
}

static void cirrus_ddc_stop(QTestState *qts)
{
    cirrus_ddc_lines(qts, 0);
    cirrus_ddc_lines(qts, 1);
    cirrus_ddc_lines(qts, 3);
}

static bool cirrus_ddc_send(QTestState *qts, uint8_t byte)
{
    for (unsigned i = 0; i < 8; i++) {
        cirrus_ddc_clock(qts, byte & 0x80 ? 2 : 0);
        byte <<= 1;
    }
    return !(cirrus_ddc_clock(qts, 2) & 0x80);
}

static uint8_t cirrus_ddc_recv(QTestState *qts, bool last)
{
    uint8_t byte = 0;

    for (unsigned i = 0; i < 8; i++) {
        byte = (byte << 1) | !!(cirrus_ddc_clock(qts, 2) & 0x80);
    }
    cirrus_ddc_clock(qts, last ? 2 : 0);
    return byte;
}

static void test_gd5446_ddc(gconstpointer opaque)
{
    const char *model = opaque;
    static const uint8_t header[] = { 0, 255, 255, 255, 255, 255, 255, 0 };
    uint8_t edid[128], sum = 0;
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    cirrus_pci_command(qts, 0x80002000, 3);
    vga_seq_write(qts, 6, 0x12);
    g_assert_cmphex(vga_seq_read(qts, 8), ==, 0);
    vga_seq_write(qts, 8, 0x7f);
    g_assert_cmphex(vga_seq_read(qts, 8), ==, 0xc7);
    cirrus_ddc_lines(qts, 0);
    g_assert_cmphex(vga_seq_read(qts, 8), ==, 0x40);
    cirrus_ddc_stop(qts);

    /* Unoccupied I2C address must not acknowledge. */
    cirrus_ddc_start(qts);
    g_assert_false(cirrus_ddc_send(qts, 0xa2));
    cirrus_ddc_stop(qts);

    /* EDID random read: pointer write, repeated START, read, final NACK. */
    cirrus_ddc_start(qts);
    g_assert_true(cirrus_ddc_send(qts, 0xa0));
    g_assert_true(cirrus_ddc_send(qts, 0));
    cirrus_ddc_start(qts);
    g_assert_true(cirrus_ddc_send(qts, 0xa1));
    for (unsigned i = 0; i < sizeof(edid); i++) {
        edid[i] = cirrus_ddc_recv(qts, i == sizeof(edid) - 1);
        sum += edid[i];
    }
    cirrus_ddc_stop(qts);
    g_assert_cmpmem(edid, sizeof(header), header, sizeof(header));
    g_assert_cmphex(sum, ==, 0);
    g_assert_cmpuint(edid[18], ==, 1);
    g_assert_cmphex(edid[20] & 0x80, ==, 0); /* Analog VGA input. */
    g_assert_cmpuint(edid[126], ==, 0);

    /* Reset must release any interrupted transaction and clear SR8. */
    cirrus_ddc_start(qts);
    g_assert_true(cirrus_ddc_send(qts, 0xa0));
    qtest_system_reset(qts);
    cirrus_pci_command(qts, 0x80002000, 3);
    vga_seq_write(qts, 6, 0x12);
    g_assert_cmphex(vga_seq_read(qts, 8), ==, 0);
    cirrus_ddc_start(qts);
    g_assert_true(cirrus_ddc_send(qts, 0xa0));
    cirrus_ddc_stop(qts);
    qtest_quit(qts);
}

/* Generic compatibility keeps the legacy SR8 behavior unless opted in. */
static void test_gd5446_ddc_disabled(gconstpointer opaque)
{
    const char *model = opaque;
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    cirrus_pci_command(qts, 0x80002000, 3);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, 8, 0x7f);
    g_assert_cmphex(vga_seq_read(qts, 8), ==, 0x7f);
    qtest_quit(qts);
}

static void test_gd5446b_vport(void)
{
    const uint32_t config = 0x80002000U;
    const uint32_t lfb = 0xe0000000U;
    const uint32_t mmio = 0xe2000000U;
    static const struct {
        uint8_t index, mask;
    } registers[] = {
        { 0x50, 0xff }, { 0x51, 0x0f }, { 0x52, 0x07 },
        { 0x53, 0x07 }, { 0x54, 0x1f }, { 0x56, 0x1f },
        { 0x57, 0xff }, { 0x5c, 0xff },
    };
    QTestState *qts = qtest_init("-M pc -device gd5446b-pci,addr=4,romfile=,"
                                "pci-legacy-decode=on");

    qtest_outl(qts, 0xcf8, config | 0x10);
    qtest_outl(qts, 0xcfc, lfb);
    qtest_outl(qts, 0xcf8, config | 0x14);
    qtest_outl(qts, 0xcfc, mmio);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);
    vga_seq_write(qts, 0x07, 1);
    vga_gfx_write(qts, 0x0b, 0);

    for (unsigned i = 0; i < ARRAY_SIZE(registers); i++) {
        uint8_t index = registers[i].index;

        g_assert_cmphex(vga_crtc_read(qts, index), ==, 0);
        cirrus_crtc_write(qts, index, 0xff);
        g_assert_cmphex(vga_crtc_read(qts, index), ==, registers[i].mask);
        cirrus_crtc_write(qts, index, 0);
    }

    /* Capture-only registers cannot alias playback or the reserved CR55. */
    cirrus_crtc_write(qts, 0x55, 0xa5);
    g_assert_cmphex(vga_crtc_read(qts, 0x55), ==, 0xff);
    cirrus_crtc_write(qts, 0x3e, 0x03);
    cirrus_crtc_write(qts, 0x3d, 1);
    cirrus_crtc_write(qts, 0x3b, 0);
    cirrus_crtc_write(qts, 0x3a, 0x40);
    cirrus_crtc_write(qts, 0x59, 0x80);
    cirrus_crtc_write(qts, 0x5e, 0x20);
    cirrus_crtc_write(qts, 0x50, 0x12);
    cirrus_crtc_write(qts, 0x57, 1);
    cirrus_crtc_write(qts, 0x3f, 0xff);
    g_assert_cmphex(vga_crtc_read(qts, 0x3f), ==, 0x33);
    vga_gfx_write(qts, 0x17, 0xff);
    g_assert_cmphex(vga_gfx_read(qts, 0x17) & 0xfc, ==, 0x6c);

    /* Arm YUV-to-AccuPak capture through relocated CRTC ports. */
    qtest_writeb(qts, mmio + 0x14, 0x51);
    qtest_writeb(qts, mmio + 0x15, 0x0b);
    g_assert_cmphex(vga_crtc_read(qts, 0x51), ==, 0x0b);
    qtest_writel(qts, lfb + 0x100, 0x11223344);
    qtest_writel(qts, lfb + 0x200, 0x55667788);
    qtest_clock_step(qts, 100000000);
    /* A disconnected V-Port cannot supply a field or complete a capture. */
    g_assert_cmphex(vga_crtc_read(qts, 0x3f) & 0xc4, ==, 0);
    g_assert_cmphex(vga_gfx_read(qts, 0x17) & 0x10, ==, 0);
    g_assert_cmphex(vga_crtc_read(qts, 0x3e), ==, 0x03);
    g_assert_cmphex(vga_crtc_read(qts, 0x5e), ==, 0x20);
    g_assert_cmphex(qtest_readl(qts, lfb + 0x100), ==, 0x11223344);
    g_assert_cmphex(qtest_readl(qts, lfb + 0x200), ==, 0x55667788);

    cirrus_crtc_write(qts, 0x51, 0);
    cirrus_crtc_write(qts, 0x3f, 0);
    g_assert_cmphex(vga_gfx_read(qts, 0x17) & 0x10, ==, 0);

    qtest_system_reset(qts);
    cirrus_pci_command(qts, config, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);
    for (unsigned i = 0; i < ARRAY_SIZE(registers); i++) {
        g_assert_cmphex(vga_crtc_read(qts, registers[i].index), ==, 0);
    }
    g_assert_cmphex(vga_gfx_read(qts, 0x17) & 0xfc, ==, 0);
    qtest_quit(qts);
}

/* TRM 8.25-8.26: the two ports expose the live vertical line counter. */
static void test_gd5446b_display_line(void)
{
    QTestState *qts = qtest_init("-M pc -nodefaults -vga none "
                                 "-device gd5446b-pci,addr=4,romfile=,"
                                 "pci-legacy-decode=on");

    cirrus_pci_command(qts, 0x80002000, 3);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, VGA_SEQ_CLOCK_MODE, 1);
    vga_seq_write(qts, 0x0b, 60);
    vga_seq_write(qts, 0x1b, 60);
    cirrus_crtc_write(qts, VGA_CRTC_V_SYNC_END, 0);
    cirrus_crtc_write(qts, VGA_CRTC_H_TOTAL, 95);
    cirrus_crtc_write(qts, VGA_CRTC_V_TOTAL, 142);
    cirrus_crtc_write(qts, VGA_CRTC_OVERFLOW, 1);
    /* 100 characters/line, 400 lines/frame, 3,579,545 characters/s. */
    vga_gfx_write(qts, 0x17, 0xff);
    qtest_clock_set(qts, 7100000);
    g_assert_cmphex(vga_gfx_read(qts, 0x16), ==, 254);
    g_assert_cmphex(vga_gfx_read(qts, 0x17), ==, 0x6c);
    qtest_clock_set(qts, 7200000);
    g_assert_cmphex(vga_gfx_read(qts, 0x16), ==, 1);
    g_assert_cmphex(vga_gfx_read(qts, 0x17), ==, 0x6d);

    /* Neither counter byte can be changed by guest writes. */
    vga_gfx_write(qts, 0x16, 0xaa);
    vga_gfx_write(qts, 0x17, 0x03);
    g_assert_cmphex(vga_gfx_read(qts, 0x16), ==, 1);
    g_assert_cmphex(vga_gfx_read(qts, 0x17), ==, 1);

    qtest_clock_set(qts, 12000000);
    g_assert_cmphex(vga_gfx_read(qts, 0x16), ==, 29);
    g_assert_cmphex(vga_gfx_read(qts, 0x17), ==, 0);
    qtest_quit(qts);
}

/*
 * Exercise VESA-style mode changes with programmed PLL ratios, not a
 * fixed 60 Hz clock. TRM 4.44 applies to all GD5446 revisions.
 */
static void test_gd5446_refresh_rates(gconstpointer opaque)
{
    const char *model = opaque;
    const uint32_t config = 0x80002000U;
    static const struct {
        unsigned htotal, vtotal, vsync_start, vsync_end;
        unsigned n, d, post;
    } modes[] = {
        { 800, 525, 490, 492, 109, 31, 2 }, /* 640x480 ~60 Hz */
        { 832, 520, 489, 492, 66, 30, 1 },  /* 640x480 ~72 Hz */
        { 840, 500, 481, 484, 66, 30, 1 },  /* 640x480 75 Hz */
        { 832, 509, 481, 484, 88, 35, 1 },  /* 640x480 ~85 Hz */
        { 1024, 625, 601, 603, 88, 35, 1 }, /* 800x600 ~56 Hz */
        { 1056, 628, 601, 605, 95, 17, 2 }, /* 800x600 ~60 Hz */
        { 1056, 625, 601, 604, 121, 35, 1 }, /* 800x600 75 Hz */
        { 1344, 806, 771, 777, 59, 13, 1 }, /* 1024x768 ~60 Hz */
    };
    uint64_t now = 0;
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=4,romfile=,"
                                 "pci-legacy-decode=on", model);

    cirrus_pci_command(qts, config, PCI_COMMAND_IO | PCI_COMMAND_MEMORY);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 6, 0x12);
    vga_seq_write(qts, VGA_SEQ_CLOCK_MODE, 1);
    vga_seq_write(qts, 7, 1);
    vga_seq_write(qts, 0x1f, 0x20);
    cirrus_crtc_write(qts, VGA_CRTC_V_SYNC_END, 0);

    for (unsigned m = 0; m < ARRAY_SIZE(modes); m++) {
        unsigned ht = modes[m].htotal / 8;
        unsigned vt = modes[m].vtotal - 2;
        unsigned vs = modes[m].vsync_start;
        uint64_t char_hz = 14318180ULL * modes[m].n /
                           (modes[m].d * modes[m].post * 8);
        unsigned overflow = ((vt >> 8) & 1) | ((vt >> 4) & 0x20) |
                            ((vs >> 6) & 4) | ((vs >> 2) & 0x80);

        vga_seq_write(qts, 0x0b, modes[m].n);
        vga_seq_write(qts, 0x1b,
                      (modes[m].d << 1) | (modes[m].post - 1));
        cirrus_crtc_write(qts, VGA_CRTC_H_TOTAL, ht - 5);
        cirrus_crtc_write(qts, VGA_CRTC_V_TOTAL, vt & 0xff);
        cirrus_crtc_write(qts, VGA_CRTC_OVERFLOW, overflow);
        cirrus_crtc_write(qts, VGA_CRTC_V_SYNC_START, vs & 0xff);
        cirrus_crtc_write(qts, VGA_CRTC_V_SYNC_END, modes[m].vsync_end & 15);

        for (unsigned div = 1; div <= 2; div++) {
            uint64_t frame_chars = (uint64_t)ht * modes[m].vtotal * div;
            uint64_t frame = now * char_hz / 1000000000ULL /
                             frame_chars + 1;
            unsigned lines[] = { vs - 1, vs, modes[m].vsync_end };

            cirrus_crtc_write(qts, VGA_CRTC_MODE, 0x83 | ((div - 1) << 2));
            /* Sample before, during and after VSYNC over separate frames. */
            for (unsigned cycle = 0; cycle < 3; cycle++) {
                for (unsigned i = 0; i < ARRAY_SIZE(lines); i++) {
                    uint64_t character = (frame + cycle) * frame_chars +
                                         (uint64_t)lines[i] * ht * div +
                                         ht / 2;

                    now = character * 1000000000ULL / char_hz;
                    qtest_clock_set(qts, now);
                    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 8, ==,
                                    i == 1 ? 8 : 0);
                }
            }
        }
    }
    qtest_quit(qts);
}

static void test_cirrus_pci_timing(gconstpointer opaque)
{
    static const uint8_t numerator[] = { 0x66, 0x5b, 0x45, 0x7e };
    static const uint8_t denominator[] = { 0x3b, 0x2f, 0x30, 0x33 };
    const uint32_t config = 0x80000000U | (5U << 11);
    const char *model = opaque;
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=05.0", model);

    cirrus_pci_command(qts, config, PCI_COMMAND_IO | PCI_COMMAND_MEMORY);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x06, 0x12);

    for (unsigned i = 0; i < ARRAY_SIZE(numerator); i++) {
        g_assert_cmphex(vga_seq_read(qts, 0x0b + i), ==, numerator[i]);
        g_assert_cmphex(vga_seq_read(qts, 0x1b + i), ==, denominator[i]);
    }
    vga_seq_write(qts, VGA_SEQ_CLOCK_MODE, 1);
    /* 100 characters per line, 100 lines per frame; no overflow bits. */
    cirrus_crtc_write(qts, VGA_CRTC_V_SYNC_END, 4);
    cirrus_crtc_write(qts, VGA_CRTC_H_TOTAL, 95);
    cirrus_crtc_write(qts, VGA_CRTC_V_TOTAL, 98);
    cirrus_crtc_write(qts, VGA_CRTC_OVERFLOW, 0);
    cirrus_crtc_write(qts, VGA_CRTC_MAX_SCAN, 0);
    cirrus_crtc_write(qts, VGA_CRTC_H_BLANK_START, 80);
    cirrus_crtc_write(qts, VGA_CRTC_H_BLANK_END, 3);
    cirrus_crtc_write(qts, VGA_CRTC_H_SYNC_END, 0x80);
    cirrus_crtc_write(qts, VGA_CRTC_V_BLANK_START, 80);
    cirrus_crtc_write(qts, VGA_CRTC_V_BLANK_END, 90);
    cirrus_crtc_write(qts, VGA_CRTC_V_SYNC_START, 80);

    /* VCLK0 = 14.31818 MHz * 60 / 30 = 28.63636 MHz. */
    vga_seq_write(qts, 0x0b, 60);
    vga_seq_write(qts, 0x1b, 60);
    qtest_clock_set(qts, 2300000);
    /* Character 8232: vertical sync and blanking are active. */
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 9);
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 9);

    /*
     * HDR 0x4a and SR7[3:0] = 7 select two indexed pixels per CRTC
     * clock. At this virtual time the divided clock is not blanking.
     * Verify that either register can be the last one programmed.
     */
    qtest_inb(qts, VGA_PEL_IW);
    cirrus_dac_unlock(qts, 0xff);
    qtest_outb(qts, VGA_PEL_MSK, 0x4a);
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 9);
    vga_seq_write(qts, 0x07, 7);
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 0);
    cirrus_dac_unlock(qts, 0xff);
    qtest_outb(qts, VGA_PEL_MSK, 0xc1);
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 9);
    cirrus_dac_unlock(qts, 0xff);
    qtest_outb(qts, VGA_PEL_MSK, 0xca);
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 0);
    vga_seq_write(qts, 0x07, 0);
    cirrus_dac_unlock(qts, 0xff);
    qtest_outb(qts, VGA_PEL_MSK, 0);
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 9);

    /* Doubling the numerator changes the derived phase without a delay. */
    vga_seq_write(qts, 0x0b, 120);
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 0);

    /* The SR1 clock divider returns to the original clock rate. */
    vga_seq_write(qts, VGA_SEQ_CLOCK_MODE, 9);
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 9);

    /* Moving VSYNC start immediately changes bit 3, not blanking bit 0. */
    cirrus_crtc_write(qts, VGA_CRTC_V_SYNC_START, 83);
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 1);

    /* Both upper denominator bits participate in the PLL calculation. */
    vga_seq_write(qts, VGA_SEQ_CLOCK_MODE, 1);
    cirrus_crtc_write(qts, VGA_CRTC_V_SYNC_START, 80);
    vga_seq_write(qts, 0x1b, 120); /* N=120, D=60: 28.63636 MHz */
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 9);
    vga_seq_write(qts, 0x1b, 240); /* N=120, D=120: 14.31818 MHz */
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 0);
    vga_seq_write(qts, 0x1b, 121); /* N=120, D=60, P=1: same half clock */
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 0);
    vga_seq_write(qts, 0x1b, 120);

    /* MCLK=57.27272 MHz; SR1E bit 0 controls its divide-by-two. */
    vga_seq_write(qts, 0x1e, 0x32);
    vga_seq_write(qts, 0x1f, 0x60);
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 0);
    vga_seq_write(qts, 0x1f, 0xe0);
    g_assert_cmphex(vga_seq_read(qts, 0x1f), ==, 0x60);
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 0);
    vga_seq_write(qts, 0x1e, 0x33);
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 9);
    /* MISC selection must not affect the MCLK override. */
    qtest_outb(qts, VGA_MIS_W,
               VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS | 4);
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 9);
    vga_seq_write(qts, 0x1f, 0x50); /* MCLK=28.63636 MHz, divided by 2 */
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 0);
    qtest_outb(qts, VGA_MIS_W, VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
    vga_seq_write(qts, 0x1f, 0x20); /* Return to programmed VCLK0. */
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 9);

    /* Select the unprogrammed VCLK2: documented default 41.165 MHz. */
    vga_seq_write(qts, VGA_SEQ_CLOCK_MODE, 1);
    vga_seq_write(qts, 0x0d, 0);
    vga_seq_write(qts, 0x1d, 0);
    cirrus_crtc_write(qts, VGA_CRTC_V_SYNC_START, 18);
    qtest_outb(qts, VGA_MIS_W,
               VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS | 8);
    g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 8, ==, 8);

    if (!strcmp(model, "gd5446b-pci")) {
        /* At 2.3 ms, line 82 / character 32 with a 28.63636 MHz
         * VCLK and 100 characters per line. Neither legacy blank
         * comparator is active; the extended one can be. */
        qtest_outb(qts, VGA_MIS_W,
                   VGA_MIS_COLOR | VGA_MIS_ENB_MEM_ACCESS);
        vga_seq_write(qts, 0x0b, 60);
        vga_seq_write(qts, 0x1b, 60);
        vga_seq_write(qts, VGA_SEQ_CLOCK_MODE, 1);
        cirrus_crtc_write(qts, VGA_CRTC_V_TOTAL, 142);
        cirrus_crtc_write(qts, VGA_CRTC_OVERFLOW, 1); /* 400 lines */
        cirrus_crtc_write(qts, VGA_CRTC_V_SYNC_START, 90);
        cirrus_crtc_write(qts, VGA_CRTC_V_BLANK_START, 20);
        cirrus_crtc_write(qts, VGA_CRTC_V_BLANK_END, 30);
        cirrus_crtc_write(qts, VGA_CRTC_H_BLANK_START, 10);
        cirrus_crtc_write(qts, VGA_CRTC_H_BLANK_END, 20);
        cirrus_crtc_write(qts, VGA_CRTC_H_SYNC_END, 0);
        cirrus_crtc_write(qts, 0x1b, 0);
        cirrus_crtc_write(qts, 0x1a, 0x10); /* H blank end = 84 */
        g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 0);
        cirrus_crtc_write(qts, 0x1b, 0x80);
        g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 1);
        cirrus_crtc_write(qts, 0x1b, 0x20);
        g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 1);
        cirrus_crtc_write(qts, 0x1a, 0);
        g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 0);
        cirrus_crtc_write(qts, 0x1a, 0x40); /* V blank end = 286 */
        g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 1);
        cirrus_crtc_write(qts, 0x1b, 0);
        g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 0);
        cirrus_crtc_write(qts, 0x1b, 0x80);
        g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 1);
        cirrus_crtc_write(qts, 0x1a, 0);
        g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 0);

        /* CR17[2] halves the vertical counter clock, not HSYNC.
         * At 2.3 ms the horizontal position remains character 32;
         * the vertical counter changes from line 82 to line 41. */
        cirrus_crtc_write(qts, VGA_CRTC_MODE, 0x80);
        cirrus_crtc_write(qts, VGA_CRTC_V_SYNC_START, 40);
        cirrus_crtc_write(qts, VGA_CRTC_V_SYNC_END, 12); /* end = 44 */
        g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 0);
        cirrus_crtc_write(qts, VGA_CRTC_MODE, 0x84);
        g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 8);
        cirrus_crtc_write(qts, VGA_CRTC_H_BLANK_END, 8);
        cirrus_crtc_write(qts, VGA_CRTC_H_SYNC_END, 0x80);
        g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 9);
        cirrus_crtc_write(qts, VGA_CRTC_MODE, 0x80);
        g_assert_cmphex(qtest_inb(qts, VGA_IS1_RC) & 9, ==, 1);
    }

    qtest_system_reset(qts);
    cirrus_pci_command(qts, config, PCI_COMMAND_IO | PCI_COMMAND_MEMORY);
    vga_seq_write(qts, 0x06, 0x12);
    for (unsigned i = 0; i < ARRAY_SIZE(numerator); i++) {
        g_assert_cmphex(vga_seq_read(qts, 0x0b + i), ==, numerator[i]);
        g_assert_cmphex(vga_seq_read(qts, 0x1b + i), ==, denominator[i]);
    }
    qtest_quit(qts);
}

/* Explicit opt-out and the generic aliases retain the old reset state. */
static void test_cirrus_compat_timing(gconstpointer opaque)
{
    const uint32_t config = 0x80000000U | (5U << 11);
    const char *model = opaque;
    QTestState *qts = qtest_initf("-M pc -vga none -nodefaults "
                                 "-device %s,addr=05.0", model);

    cirrus_pci_command(qts, config, PCI_COMMAND_IO | PCI_COMMAND_MEMORY);
    vga_seq_write(qts, 0x06, 0x12);
    for (unsigned i = 0; i < 4; i++) {
        g_assert_cmphex(vga_seq_read(qts, 0x0b + i), ==, 0);
        g_assert_cmphex(vga_seq_read(qts, 0x1b + i), ==, 0);
    }
    qtest_quit(qts);
}

static void test_sierra_falcon64(gconstpointer data)
{
    unsigned int vram_mb = GPOINTER_TO_UINT(data);
    QTestState *qts;
    QDict *resp;
    QDict *device;
    QDict *id;
    QDict *class_info;
    QList *buses;

    qts = qtest_initf("-vga none "
                      "-device sierra-falcon64,id=falcon,vgamem_mb=%u",
                      vram_mb);

    resp = qtest_qmp(qts, "{'execute': 'query-pci'}");
    g_assert(qdict_haskey(resp, "return"));
    buses = qdict_get_qlist(resp, "return");
    device = find_pci_device(buses, "falcon");
    g_assert_nonnull(device);

    id = qdict_get_qdict(device, "id");
    class_info = qdict_get_qdict(device, "class_info");
    g_assert_cmpint(qdict_get_int(id, "vendor"), ==, PCI_VENDOR_ID_SIERRA);
    g_assert_cmpint(qdict_get_int(id, "device"), ==,
                    PCI_DEVICE_ID_SIERRA_SC15064);
    g_assert_cmpint(qdict_get_int(class_info, "class"), ==,
                    PCI_CLASS_DISPLAY_VGA);

    qobject_unref(resp);
    qtest_quit(qts);
}

/* ATI BAR2 interrupt registers are shared by Rage 128 Pro and RV100. */
static void ati_map_irq_registers(QTestState *qts)
{
    const uint32_t config = 0x80000000U | (5U << 11);

    qtest_outl(qts, 0xcf8, config | PCI_BASE_ADDRESS_2);
    qtest_outl(qts, 0xcfc, 0xe0000000);
    qtest_outl(qts, 0xcf8, config | PCI_COMMAND);
    qtest_outw(qts, 0xcfc, PCI_COMMAND_MEMORY);
}

/* GPIO DDC uses open-drain SDA/SCL; release high, drive low. */
static uint32_t ati_ddc_lines(QTestState *qts, uint64_t reg, unsigned shift,
                              bool scl, bool sda)
{
    uint32_t value = ((!sda ? 1U : 0U) | (!scl ? 2U : 0U)) << (16 + shift);

    qtest_writel(qts, reg, value);
    return qtest_readl(qts, reg);
}

static bool ati_ddc_clock(QTestState *qts, uint64_t reg, unsigned shift,
                          bool sda)
{
    uint32_t value;

    /* Exercise simultaneous SDA update and SCL rising in one write. */
    value = ati_ddc_lines(qts, reg, shift, true, sda);
    ati_ddc_lines(qts, reg, shift, false, sda);
    return !!(value & (1U << (8 + shift)));
}

static void ati_ddc_start(QTestState *qts, uint64_t reg, unsigned shift)
{
    ati_ddc_lines(qts, reg, shift, false, true);
    ati_ddc_lines(qts, reg, shift, true, true);
    ati_ddc_lines(qts, reg, shift, true, false);
    ati_ddc_lines(qts, reg, shift, false, false);
}

static bool ati_ddc_send(QTestState *qts, uint64_t reg, unsigned shift,
                         uint8_t byte)
{
    for (unsigned i = 0; i < 8; i++, byte <<= 1) {
        ati_ddc_clock(qts, reg, shift, !!(byte & 0x80));
    }
    return !ati_ddc_clock(qts, reg, shift, true);
}

static void test_ati_vga_ddc(gconstpointer opaque)
{
    const char *model = opaque;
    bool rv100 = !strcmp(model, "ati-rv100");
    uint64_t reg = 0xe0000000 + (rv100 ? 0x60 : 0x68);
    unsigned shift = rv100 ? 0 : 1;
    uint8_t edid[128] = { 0 };
    unsigned sum = 0;
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=05.0,romfile=%s", model,
                                 rv100 ? ",vga-ddc=on" : "");

    ati_map_irq_registers(qts);
    g_assert_cmphex(qtest_readl(qts, reg) & (3U << (8 + shift)),
                    ==, 3U << (8 + shift));

    /* Reset during an addressed transaction must release both lines. */
    ati_ddc_start(qts, reg, shift);
    g_assert_true(ati_ddc_send(qts, reg, shift, 0xa0));
    qtest_system_reset(qts);
    ati_map_irq_registers(qts);
    g_assert_cmphex(qtest_readl(qts, reg) & (3U << (8 + shift)),
                    ==, 3U << (8 + shift));

    ati_ddc_start(qts, reg, shift);
    g_assert_true(ati_ddc_send(qts, reg, shift, 0xa0));
    g_assert_true(ati_ddc_send(qts, reg, shift, 0));
    ati_ddc_start(qts, reg, shift);
    g_assert_true(ati_ddc_send(qts, reg, shift, 0xa1));
    for (unsigned i = 0; i < sizeof(edid); i++) {
        for (unsigned bit = 0; bit < 8; bit++) {
            edid[i] = (edid[i] << 1) | ati_ddc_clock(qts, reg, shift, true);
        }
        ati_ddc_clock(qts, reg, shift, i == sizeof(edid) - 1);
        sum += edid[i];
    }
    ati_ddc_lines(qts, reg, shift, false, false);
    ati_ddc_lines(qts, reg, shift, true, false);
    ati_ddc_lines(qts, reg, shift, true, true);

    g_assert_cmphex(edid[0], ==, 0);
    g_assert_cmphex(edid[1], ==, 0xff);
    g_assert_cmphex(edid[20], ==, 0x08);
    g_assert_cmphex(edid[126], ==, 0);
    g_assert_cmphex(sum & 0xff, ==, 0);
    qtest_quit(qts);
}

static void test_ati_vblank_reset(gconstpointer opaque)
{
    const char *model = opaque;
    const uint64_t cntl = 0xe0000040;
    const uint64_t status = 0xe0000044;
    const uint32_t vblank = 1;
    QTestState *qts = qtest_initf("-M pc -nodefaults -vga none "
                                 "-device %s,addr=05.0,romfile=", model);

    ati_map_irq_registers(qts);
    g_assert_cmphex(qtest_readl(qts, cntl), ==, 0);
    g_assert_cmphex(qtest_readl(qts, status), ==, 0);

    qtest_writel(qts, cntl, vblank);
    qtest_clock_step(qts, 20000000);
    g_assert_cmphex(qtest_readl(qts, status) & vblank, ==, vblank);
    qtest_writel(qts, status, vblank);
    g_assert_cmphex(qtest_readl(qts, status) & vblank, ==, 0);
    qtest_clock_step(qts, 20000000);
    g_assert_cmphex(qtest_readl(qts, status) & vblank, ==, vblank);

    /* Reset with an enabled, pending interrupt and a scheduled timer. */
    qtest_system_reset(qts);
    ati_map_irq_registers(qts);
    g_assert_cmphex(qtest_readl(qts, cntl), ==, 0);
    g_assert_cmphex(qtest_readl(qts, status), ==, 0);
    qtest_clock_step(qts, 100000000);
    g_assert_cmphex(qtest_readl(qts, status), ==, 0);

    /* Reinitialization must be able to arm and acknowledge VBlank. */
    qtest_writel(qts, cntl, vblank);
    qtest_clock_step(qts, 20000000);
    g_assert_cmphex(qtest_readl(qts, status) & vblank, ==, vblank);
    qtest_writel(qts, status, vblank);
    g_assert_cmphex(qtest_readl(qts, status) & vblank, ==, 0);

    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    static const char *devices[] = {
        "cirrus-vga-generic",
        "cirrus-vga-generic-pci",
        "VGA",
        "secondary-vga",
        "virtio-gpu-pci",
        "virtio-vga"
    };
    static const unsigned int sierra_vram_mb[] = { 1, 2, 4 };
    const char *arch = qtest_get_arch();

    g_test_init(&argc, &argv, NULL);

    if ((!strcmp(arch, "i386") || !strcmp(arch, "x86_64")) &&
        qtest_has_machine("pc")) {
        for (unsigned i = 0; i < ARRAY_SIZE(cirrus_wiring_cases); i++) {
            const CirrusWiringCase *board = &cirrus_wiring_cases[i];

            if (qtest_has_device(board->model)) {
                g_autofree char *path = g_strdup_printf(
                    "/display/cirrus/wiring/%s", board->model);

                qtest_add_data_func(path, board, test_cirrus_board_wiring);
            }
        }
    }

    if ((!strcmp(arch, "i386") || !strcmp(arch, "x86_64")) &&
        qtest_has_machine("pc") && qtest_has_device("virtio-gpu-pci")) {
        qtest_add_data_func("/display/virtio-gpu/refresh-default",
                            GUINT_TO_POINTER(0), test_virtio_gpu_edid_refresh);
        qtest_add_data_func("/display/virtio-gpu/refresh-60hz",
                            GUINT_TO_POINTER(60000),
                            test_virtio_gpu_edid_refresh);
        qtest_add_data_func("/display/virtio-gpu/refresh-120hz",
                            GUINT_TO_POINTER(120000),
                            test_virtio_gpu_edid_refresh);
    }

    for (int i = 0; i < ARRAY_SIZE(devices); i++) {
        if (qtest_has_device(devices[i])) {
            char *testpath = g_strdup_printf("/display/pci/%s", devices[i]);
            qtest_add_data_func(testpath, devices[i], test_vga);
            g_free(testpath);
        }
    }

    if (qtest_has_device("VGA") &&
        (!strcmp(arch, "i386") || !strcmp(arch, "x86_64"))) {
        qtest_add_func("/display/vga/attribute-palette-ipas",
                       test_vga_attribute_palette_ipas);
        qtest_add_func("/display/vga/pel-mask", test_vga_pel_mask);
        qtest_add_func("/display/vga/eram-memory-decode",
                       test_vga_eram_memory_decode);
    }

    if (qtest_has_device("cirrus-vga-generic") &&
        (!strcmp(arch, "i386") || !strcmp(arch, "x86_64"))) {
        qtest_add_data_func("/display/pci/cirrus-identity",
                            "cirrus-vga-generic", test_cirrus_pci_identity);
        if (qtest_has_device("cirrus-vga-generic-pci")) {
            qtest_add_data_func("/display/pci/cirrus-explicit-pci-identity",
                                "cirrus-vga-generic-pci",
                                test_cirrus_pci_identity);
        }
        if (qtest_has_machine("pc")) {
            qtest_add_func("/display/pci/cirrus-legacy-decode",
                           test_cirrus_pci_legacy_decode);
            qtest_add_data_func("/display/pci/cirrus-framebuffer-alias",
                                "cirrus-vga-generic",
                                test_gd5446_framebuffer_alias);
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-framebuffer-alias",
                                    "gd5446a-pci",
                                    test_gd5446_framebuffer_alias);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-framebuffer-alias",
                                    "gd5446b-pci",
                                    test_gd5446_framebuffer_alias);
            }
            qtest_add_data_func("/display/pci/cirrus-legacy-memory-map",
                                "cirrus-vga-generic",
                                test_cirrus_legacy_memory_map);
            qtest_add_data_func("/display/pci/cirrus-sr04-chain4-priority",
                                "cirrus-vga-generic",
                                test_cirrus_sr04_chain4_priority);
            qtest_add_data_func("/display/pci/cirrus-sr07-unchained",
                                "cirrus-vga-generic",
                                test_gd5446_sr07_unchained);
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-sr04-chain4-priority",
                                    "gd5446a-pci",
                                    test_cirrus_sr04_chain4_priority);
                qtest_add_data_func("/display/pci/gd5446a-sr07-unchained",
                                    "gd5446a-pci",
                                    test_gd5446_sr07_unchained);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-sr04-chain4-priority",
                                    "gd5446b-pci",
                                    test_cirrus_sr04_chain4_priority);
                qtest_add_data_func("/display/pci/gd5446b-sr07-unchained",
                                    "gd5446b-pci",
                                    test_gd5446_sr07_unchained);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-legacy-memory-map",
                                    "gd5446a-pci",
                                    test_cirrus_legacy_memory_map);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-legacy-memory-map",
                                    "gd5446b-pci",
                                    test_cirrus_legacy_memory_map);
            }
            qtest_add_data_func("/display/pci/cirrus-text-restore",
                                "cirrus-vga-generic",
                                test_cirrus_text_restore);
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-text-restore",
                                    "gd5446a-pci", test_cirrus_text_restore);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-text-restore",
                                    "gd5446b-pci", test_cirrus_text_restore);
            }
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_func("/display/pci/cirrus-legacy-eram",
                               test_cirrus_legacy_eram);
            }
            qtest_add_func("display/pci/cirrus-bar-relocation",
                           test_cirrus_bar_relocation);
        }
        qtest_add_func("/display/pci/cirrus-gray-palette",
                       test_cirrus_gray_palette);
        if (qtest_has_machine("pc")) {
            qtest_add_func("/display/pci/cirrus-dword-expand",
                           test_cirrus_pci_dword_expand);
            qtest_add_data_func("/display/pci/cirrus-palette-scanout",
                                "cirrus-vga-generic",
                                test_gd5446_palette_scanout);
            qtest_add_data_func("/display/pci/cirrus-extended-palette",
                                "cirrus-vga-generic",
                                test_gd5446_extended_palette);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/gd5446-extended-palette",
                                    "gd5446-pci",
                                    test_gd5446_extended_palette);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-extended-palette",
                                    "gd5446a-pci",
                                    test_gd5446_extended_palette);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-extended-palette",
                                    "gd5446b-pci",
                                    test_gd5446_extended_palette);
            }
            qtest_add_data_func("/display/pci/cirrus-cursor-readback",
                                "cirrus-vga-generic",
                                test_gd5446_cursor_readback);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/gd5446-cursor-readback",
                                    "gd5446-pci", test_gd5446_cursor_readback);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-cursor-readback",
                                    "gd5446a-pci", test_gd5446_cursor_readback);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-cursor-readback",
                                    "gd5446b-pci", test_gd5446_cursor_readback);
            }
            qtest_add_data_func("/display/pci/cirrus-inverted-mask",
                                "cirrus-vga-generic",
                                test_gd5446_inverted_mask);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/gd5446-inverted-mask",
                                    "gd5446-pci", test_gd5446_inverted_mask);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-inverted-mask",
                                    "gd5446a-pci", test_gd5446_inverted_mask);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-inverted-mask",
                                    "gd5446b-pci", test_gd5446_inverted_mask);
            }
            qtest_add_data_func("/display/pci/cirrus-pattern24-clip",
                                "cirrus-vga-generic",
                                test_gd5446_pattern24_clip);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/gd5446-pattern24-clip",
                                    "gd5446-pci",
                                    test_gd5446_pattern24_clip);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-pattern24-clip",
                                    "gd5446a-pci",
                                    test_gd5446_pattern24_clip);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-pattern24-clip",
                                    "gd5446b-pci",
                                    test_gd5446_pattern24_clip);
            }
            qtest_add_data_func("/display/pci/cirrus-vram-glyph-pitch",
                                "cirrus-vga-generic",
                                test_gd5446_vram_glyph_pitch);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/gd5446-vram-glyph-pitch",
                                    "gd5446-pci",
                                    test_gd5446_vram_glyph_pitch);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-vram-glyph-pitch",
                                    "gd5446a-pci",
                                    test_gd5446_vram_glyph_pitch);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-vram-glyph-pitch",
                                    "gd5446b-pci",
                                    test_gd5446_vram_glyph_pitch);
            }
            qtest_add_data_func("/display/pci/cirrus-legacy-mmio-glyph",
                                "cirrus-vga-generic",
                                test_cirrus_legacy_mmio_glyph);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/gd5446-legacy-mmio-glyph",
                                    "gd5446-pci",
                                    test_cirrus_legacy_mmio_glyph);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-legacy-mmio-glyph",
                                    "gd5446a-pci",
                                    test_cirrus_legacy_mmio_glyph);
            }
            qtest_add_func("/display/pci/cirrus-blt-dimensions",
                           test_cirrus_pci_blt_dimensions);
            qtest_add_func("/display/pci/cirrus-solidfill-completion",
                           test_cirrus_pci_solidfill_completion);
            qtest_add_data_func("/display/pci/cirrus-color-mode-reset",
                                "cirrus-vga-generic",
                                test_gd5446_color_mode_reset);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/gd5446-color-mode-reset",
                                    "gd5446-pci",
                                    test_gd5446_color_mode_reset);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-color-mode-reset",
                                    "gd5446a-pci",
                                    test_gd5446_color_mode_reset);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-color-mode-reset",
                                    "gd5446b-pci",
                                    test_gd5446_color_mode_reset);
            }
            qtest_add_data_func("/display/pci/cirrus-pause-primary",
                                "cirrus-vga-generic", test_gd5446_blt_pause);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/gd5446-pause-primary",
                                    "gd5446-pci", test_gd5446_blt_pause);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-pause-primary",
                                    "gd5446a-pci", test_gd5446_blt_pause);
            }
            qtest_add_data_func("/display/pci/cirrus-accel-copy",
                                "cirrus-vga-generic", test_gd5446_accel_copy);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/gd5446-accel-copy",
                                    "gd5446-pci", test_gd5446_accel_copy);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-accel-copy",
                                    "gd5446a-pci", test_gd5446_accel_copy);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-accel-copy",
                                    "gd5446b-pci", test_gd5446_accel_copy);
            }
            qtest_add_data_func("/display/pci/cirrus-solid-clip",
                                "cirrus-vga-generic", test_gd5446_solid_clip);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/gd5446-solid-clip",
                                    "gd5446-pci", test_gd5446_solid_clip);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-solid-clip",
                                    "gd5446a-pci", test_gd5446_solid_clip);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-solid-clip",
                                    "gd5446b-pci", test_gd5446_solid_clip);
            }
            qtest_add_data_func("/display/pci/cirrus-curve-spans",
                                "cirrus-vga-generic", test_gd5446_curve_spans);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/gd5446-curve-spans",
                                    "gd5446-pci", test_gd5446_curve_spans);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-curve-spans",
                                    "gd5446a-pci", test_gd5446_curve_spans);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-curve-spans",
                                    "gd5446b-pci", test_gd5446_curve_spans);
            }
            qtest_add_data_func("/display/pci/cirrus-generic-fifo",
                                "cirrus-vga-generic", test_gd5446_fifo);
            qtest_add_data_func("/display/pci/cirrus-precise-timing",
                                "cirrus-vga-generic,precise-timing=on",
                                test_cirrus_pci_timing);
            qtest_add_data_func("/display/pci/cirrus-feature-ports",
                                "cirrus-vga-generic",
                                test_gd5446_feature_ports);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/gd5446-feature-ports",
                                    "gd5446-pci", test_gd5446_feature_ports);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-feature-ports",
                                    "gd5446a-pci", test_gd5446_feature_ports);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-feature-ports",
                                    "gd5446b-pci", test_gd5446_feature_ports);
            }
            qtest_add_data_func("/display/pci/cirrus-latch-readback",
                                "cirrus-vga-generic",
                                test_gd5446_latch_readback);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/gd5446-latch-readback",
                                    "gd5446-pci", test_gd5446_latch_readback);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-latch-readback",
                                    "gd5446a-pci", test_gd5446_latch_readback);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-latch-readback",
                                    "gd5446b-pci", test_gd5446_latch_readback);
            }
            qtest_add_data_func("/display/pci/cirrus-cf9-extended",
                                "cirrus-vga-generic",
                                test_gd5446_cf9_strap);
            qtest_add_data_func("/display/pci/cirrus-cf9-standard",
                                "cirrus-vga-generic,dram-standard-ras=on",
                                test_gd5446_cf9_strap);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/gd5446-cf9-extended",
                                    "gd5446-pci", test_gd5446_cf9_strap);
                qtest_add_data_func("/display/pci/gd5446-cf9-standard",
                                    "gd5446-pci,dram-standard-ras=on",
                                    test_gd5446_cf9_strap);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-cf6-pullup",
                                    "gd5446a-pci", test_gd5446_cf6_strap);
                qtest_add_data_func("/display/pci/gd5446a-cf6-pulldown",
                                    "gd5446a-pci,md54-pulldown=on",
                                    test_gd5446_cf6_strap);
                qtest_add_data_func("/display/pci/gd5446a-cf9-extended",
                                    "gd5446a-pci", test_gd5446_cf9_strap);
                qtest_add_data_func("/display/pci/gd5446a-cf9-standard",
                                    "gd5446a-pci,dram-standard-ras=on",
                                    test_gd5446_cf9_strap);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-cf6-pullup",
                                    "gd5446b-pci", test_gd5446_cf6_strap);
                qtest_add_data_func("/display/pci/gd5446b-cf6-pulldown",
                                    "gd5446b-pci,md54-pulldown=on",
                                    test_gd5446_cf6_strap);
                qtest_add_data_func("/display/pci/gd5446b-cf9-extended",
                                    "gd5446b-pci", test_gd5446_cf9_strap);
                qtest_add_data_func("/display/pci/gd5446b-cf9-standard",
                                    "gd5446b-pci,dram-standard-ras=on",
                                    test_gd5446_cf9_strap);
            }
            qtest_add_data_func("/display/pci/cirrus-ddc-opt-in",
                                "cirrus-vga-generic,vga-ddc=on",
                                test_gd5446_ddc);
            qtest_add_data_func("/display/pci/cirrus-ddc-compat",
                                "cirrus-vga-generic",
                                test_gd5446_ddc_disabled);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/cirrus-gd5446-ddc",
                                    "gd5446-pci", test_gd5446_ddc);
                qtest_add_data_func("/display/pci/cirrus-gd5446-ddc-off",
                                    "gd5446-pci,vga-ddc=off",
                                    test_gd5446_ddc_disabled);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/cirrus-gd5446a-ddc",
                                    "gd5446a-pci", test_gd5446_ddc);
            }
            qtest_add_data_func("/display/pci/cirrus-refresh-rates",
                                "cirrus-vga-generic,precise-timing=on",
                                test_gd5446_refresh_rates);
            if (qtest_has_device("gd5446-pci")) {
                qtest_add_data_func("/display/pci/gd5446-refresh-rates",
                                    "gd5446-pci", test_gd5446_refresh_rates);
            }
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-refresh-rates",
                                    "gd5446a-pci", test_gd5446_refresh_rates);
            }
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-refresh-rates",
                                    "gd5446b-pci", test_gd5446_refresh_rates);
            }
            qtest_add_data_func("/display/pci/cirrus-compat-timing",
                                "cirrus-vga-generic", test_cirrus_compat_timing);
            if (qtest_has_device("cirrus-vga-generic-pci")) {
                qtest_add_data_func("/display/pci/cirrus-explicit-compat-timing",
                                    "cirrus-vga-generic-pci",
                                    test_cirrus_compat_timing);
            }
        }
    }

    if (qtest_has_device("cirrus-vga-generic-isa") &&
        (!strcmp(arch, "i386") || !strcmp(arch, "x86_64"))) {
        qtest_add_func("/display/isa/cirrus-profile",
                       test_isa_cirrus_profile);
    }

    if (qtest_has_machine("pc") &&
        (!strcmp(arch, "i386") || !strcmp(arch, "x86_64"))) {
        if (qtest_has_device("gd5434-pci")) {
            qtest_add_data_func("/display/pci/gd5434-1mb",
                                GUINT_TO_POINTER(1), test_gd5434_pci_profile);
            qtest_add_data_func("/display/pci/gd5434-2mb",
                                GUINT_TO_POINTER(2), test_gd5434_pci_profile);
            qtest_add_data_func("/display/pci/gd5434-4mb",
                                GUINT_TO_POINTER(4), test_gd5434_pci_profile);
        }
        if (qtest_has_device("gd5430-pci")) {
            qtest_add_func("/display/pci/cirrus-gd5430-default-rom",
                           test_gd5430_default_rom);
            qtest_add_data_func("/display/pci/cirrus-gd5430-profile",
                                GUINT_TO_POINTER(2),
                                test_cirrus_named_pci_profile);
            qtest_add_data_func("/display/pci/cirrus-gd5430-1mb",
                                GUINT_TO_POINTER(1),
                                test_cirrus_named_pci_profile);
        }
        if (qtest_has_device("gd5446a-pci")) {
            qtest_add_data_func("/display/pci/gd5446a-planar-intensity",
                                "gd5446a-pci", test_cirrus_planar_intensity);
            qtest_add_data_func("/display/pci/gd5446a-fifo",
                                "gd5446a-pci", test_gd5446_fifo);
            qtest_add_data_func("/display/pci/gd5446a-buffered-blt",
                                "gd5446a-pci", test_gd5446_buffered_blt);
            qtest_add_data_func("/display/pci/cirrus-gd5446a-swapped-apertures",
                                "gd5446a-pci", test_gd5446_swapped_apertures);
            qtest_add_data_func("/display/pci/gd5446a-default-timing",
                                "gd5446a-pci", test_cirrus_pci_timing);
            qtest_add_data_func("/display/pci/cirrus-gd5446a-revision",
                                GINT_TO_POINTER(1), test_gd5446_revision);
            qtest_add_data_func("/display/pci/cirrus-gd5446a-identity",
                                "gd5446a-pci", test_cirrus_pci_identity);
        }
        if (qtest_has_device("gd5446b-pci")) {
            qtest_add_data_func("/display/pci/gd5446b-fifo",
                                "gd5446b-pci", test_gd5446_fifo);
            qtest_add_data_func("/display/pci/gd5446b-buffered-blt",
                                "gd5446b-pci", test_gd5446_buffered_blt);
            qtest_add_data_func("/display/pci/gd5446b-default-timing",
                                "gd5446b-pci", test_cirrus_pci_timing);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-bgclip-linear",
                                GUINT_TO_POINTER(0), test_gd5446b_bgclip);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-bgclip-transparent",
                                GUINT_TO_POINTER(8), test_gd5446b_bgclip);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-bgclip-pattern",
                                GUINT_TO_POINTER(0x40), test_gd5446b_bgclip);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-bgclip-pattern-transparent",
                                GUINT_TO_POINTER(0x48), test_gd5446b_bgclip);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-pattern-color",
                                GINT_TO_POINTER(0), test_gd5446b_pattern_row);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-pattern-mono",
                                GINT_TO_POINTER(1), test_gd5446b_pattern_row);
            qtest_add_func("/display/pci/cirrus-gd5446b-crtc-legacy",
                           test_gd5446b_crtc_legacy);
            qtest_add_func("/display/pci/cirrus-gd5446b-crtc-font-address",
                           test_gd5446b_crtc_font_address);
            qtest_add_func("/display/pci/cirrus-gd5446b-vdd-context",
                           test_gd5446b_vdd_context);
            qtest_add_func("/display/pci/cirrus-gd5446b-bank-reset",
                           test_gd5446b_bank_reset);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-pc97",
                                GINT_TO_POINTER(0), test_gd5446b_pc97);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-pc97-board-id",
                                GINT_TO_POINTER(1), test_gd5446b_pc97);
            qtest_add_func("/display/pci/cirrus-gd5446b-port-wiring",
                           test_gd5446b_port_wiring);
            qtest_add_data_func("/display/pci/gd5446b-palette-reload",
                                "gd5446b-pci", test_gd5446_palette_reload);
            qtest_add_data_func("/display/pci/gd5446b-palette-scanout",
                                "gd5446b-pci", test_gd5446_palette_scanout);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-swapped-apertures",
                                "gd5446b-pci", test_gd5446_swapped_apertures);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-padding-native",
                                GUINT_TO_POINTER(0), test_gd5446b_source_padding);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-padding-banked",
                                GUINT_TO_POINTER(1), test_gd5446b_source_padding);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-padding-word-swap",
                                GUINT_TO_POINTER(2), test_gd5446b_source_padding);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-padding-dword-swap",
                                GUINT_TO_POINTER(3), test_gd5446b_source_padding);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-padding-alternate",
                                GUINT_TO_POINTER(4), test_gd5446b_source_padding);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-padding-alternate-word-swap",
                                GUINT_TO_POINTER(5), test_gd5446b_source_padding);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-padding-alternate-dword-swap",
                                GUINT_TO_POINTER(6), test_gd5446b_source_padding);
            qtest_add_data_func("/display/pci/gd5446b-planar-intensity",
                                "gd5446b-pci", test_cirrus_planar_intensity);
            qtest_add_func("/display/pci/gd5446b-boot-scan-repeat",
                           test_gd5446b_boot_scan_repeat);
            qtest_add_func("/display/pci/gd5446b-crtc-split-repeat",
                           test_gd5446b_crtc_split_repeat);
            qtest_add_func("/display/pci/cirrus-gd5446b-overlay-registers",
                           test_gd5446b_overlay_registers);
            qtest_add_func("/display/pci/cirrus-gd5446b-vport",
                           test_gd5446b_vport);
            qtest_add_func("/display/pci/cirrus-gd5446b-display-line",
                           test_gd5446b_display_line);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-ddc",
                                "gd5446b-pci", test_gd5446_ddc);
            qtest_add_data_func("/display/pci/gd5446b-mixed-rgb555-scanout",
                                "gd5446b-pci",
                                test_gd5446b_mixed_rgb555_scanout);
            qtest_add_data_func("/display/pci/gd5446b-direct8-scanout",
                                "gd5446b-pci", test_gd5446b_direct8_scanout);
            qtest_add_data_func("/display/pci/gd5446b-scanout-wrap-4mb",
                                GUINT_TO_POINTER(4), test_gd5446b_scanout_wrap);
            qtest_add_data_func("/display/pci/gd5446b-scanout-wrap-8mb",
                                GUINT_TO_POINTER(8), test_gd5446b_scanout_wrap);
            qtest_add_data_func("/display/pci/gd5446b-scanout-wrap-16mb",
                                GUINT_TO_POINTER(16), test_gd5446b_scanout_wrap);
            qtest_add_data_func("/display/pci/cirrus-gd5446-host-alignment",
                                "gd5446-pci", test_gd5446_host_alignment);
            qtest_add_data_func("/display/pci/cirrus-gd5446a-host-alignment",
                                "gd5446a-pci", test_gd5446_host_alignment);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-host-alignment",
                                "gd5446b-pci", test_gd5446_host_alignment);
            qtest_add_data_func("/display/pci/gd5446-indexed-transparency",
                                "gd5446-pci",
                                test_gd5446_indexed_transparent_alignment);
            qtest_add_data_func("/display/pci/gd5446a-indexed-transparency",
                                "gd5446a-pci",
                                test_gd5446_indexed_transparent_alignment);
            qtest_add_data_func("/display/pci/gd5446b-indexed-transparency",
                                "gd5446b-pci",
                                test_gd5446_indexed_transparent_alignment);
            qtest_add_data_func("/display/pci/cirrus-gd5446-indexed-expand",
                                "gd5446-pci", test_gd5446_indexed_expand);
            qtest_add_data_func("/display/pci/cirrus-gd5446a-indexed-expand",
                                "gd5446a-pci", test_gd5446_indexed_expand);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-indexed-expand",
                                "gd5446b-pci", test_gd5446_indexed_expand);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-pause-primary",
                                "gd5446b-pci", test_gd5446_blt_pause);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-pause-alternate",
                                "alternate", test_gd5446_blt_pause);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-revision",
                                GINT_TO_POINTER(0), test_gd5446_revision);
            qtest_add_data_func("/display/pci/cirrus-gd5446b-identity",
                                "gd5446b-pci", test_cirrus_pci_identity);
        }
        if (qtest_has_device("gd5446-pci")) {
            qtest_add_data_func("/display/pci/gd5446-fifo",
                                "gd5446-pci", test_gd5446_fifo);
            qtest_add_data_func("/display/pci/gd5446-default-timing",
                                "gd5446-pci", test_cirrus_pci_timing);
            qtest_add_data_func("/display/pci/gd5446-compat-timing",
                                "gd5446-pci,precise-timing=off",
                                test_cirrus_compat_timing);
            qtest_add_data_func("/display/pci/gd5446-single-default", "",
                                test_gd5446_single_identity);
            qtest_add_data_func("/display/pci/gd5446-single-explicit",
                                "-device gd5446-pci,id=cirrus",
                                test_gd5446_single_identity);
            if (qtest_has_device("gd5446b-pci")) {
                qtest_add_data_func("/display/pci/gd5446b-single-explicit",
                                    "-device gd5446b-pci,id=cirrus",
                                    test_gd5446_single_identity);
            }
            qtest_add_func("/display/pci/cirrus-gd5446-dac-sequence",
                           test_gd5446_dac_sequence);
            qtest_add_data_func("/display/pci/gd5446-palette-reload",
                                "gd5446-pci", test_gd5446_palette_reload);
            qtest_add_data_func("/display/pci/gd5446-palette-scanout",
                                "gd5446-pci", test_gd5446_palette_scanout);
            if (qtest_has_device("gd5446a-pci")) {
                qtest_add_data_func("/display/pci/gd5446a-palette-scanout",
                                    "gd5446a-pci",
                                    test_gd5446_palette_scanout);
            }
            qtest_add_data_func("/display/pci/cirrus-gd5446-profile",
                                GINT_TO_POINTER(0),
                                test_cirrus_named_pci_profile);
        }
    }

    if (qtest_has_device("gd5428") &&
        (!strcmp(arch, "i386") || !strcmp(arch, "x86_64"))) {
        qtest_add_func("/display/isa/cirrus-gd5428-profile",
                       test_isa_cirrus_gd5428_profile);
        if (qtest_has_machine("pc")) {
            qtest_add_data_func("/display/isa/gd5428-installed-memory",
                                "gd5428", test_isa_cirrus_installed_memory);
        }
    }

    if (qtest_has_device("gd5426") &&
        (!strcmp(arch, "i386") || !strcmp(arch, "x86_64"))) {
        qtest_add_func("/display/isa/cirrus-gd5426-profile",
                       test_isa_cirrus_gd5426_profile);
        if (qtest_has_machine("pc")) {
            qtest_add_data_func("/display/isa/gd5426-installed-memory",
                                "gd5426", test_isa_cirrus_installed_memory);
        }
    }

    if (qtest_has_device("gd5422") &&
        (!strcmp(arch, "i386") || !strcmp(arch, "x86_64"))) {
        qtest_add_func("/display/isa/cirrus-gd5422-profile",
                       test_isa_cirrus_gd5422_profile);
    }

    if (qtest_has_device("gd5424") &&
        (!strcmp(arch, "i386") || !strcmp(arch, "x86_64"))) {
        qtest_add_func("/display/isa/cirrus-gd5424-profile",
                       test_isa_cirrus_gd5424_profile);
    }

    if (qtest_has_device("gd5430-vlb") &&
        (!strcmp(arch, "i386") || !strcmp(arch, "x86_64"))) {
        qtest_add_data_func("/display/vlb/gd5430/64mb",
                            GUINT_TO_POINTER(0x04000000U),
                            test_vlb_cirrus_decoder);
        qtest_add_data_func("/display/vlb/gd5430/2gb",
                            GUINT_TO_POINTER(0x80000000U),
                            test_vlb_cirrus_decoder);
        qtest_add_func("/display/vlb/gd5430/1mb", test_gd5430_vlb_1mb);
    }

    if (qtest_has_device("sierra-falcon64")) {
        qtest_add_data_func("/display/pci/sierra-falcon64/default",
                            "sierra-falcon64", test_vga);

        for (int i = 0; i < ARRAY_SIZE(sierra_vram_mb); i++) {
            unsigned int vram_mb = sierra_vram_mb[i];
            char *testpath = g_strdup_printf(
                "/display/pci/sierra-falcon64/vram-%u", vram_mb);

            qtest_add_data_func(testpath, GUINT_TO_POINTER(vram_mb),
                                test_sierra_falcon64);
            g_free(testpath);
        }
    }

    if ((!strcmp(arch, "i386") || !strcmp(arch, "x86_64")) &&
        qtest_has_machine("pc")) {
        static const char *const ati_models[] = {
            "ati-rage128p", "ati-rv100", "ati-vga",
        };

        for (unsigned i = 0; i < ARRAY_SIZE(ati_models); i++) {
            if (qtest_has_device(ati_models[i])) {
                g_autofree char *path = g_strdup_printf(
                    "/display/pci/%s/vblank-reset", ati_models[i]);

                qtest_add_data_func(path, ati_models[i], test_ati_vblank_reset);
                g_autofree char *ddc_path = g_strdup_printf(
                    "/display/pci/%s/vga-ddc", ati_models[i]);
                qtest_add_data_func(ddc_path, ati_models[i], test_ati_vga_ddc);
            }
        }
    }

    if (qtest_has_device("secondary-vga")) {
        qtest_add_func("/display/pci/multihead", pci_multihead);
    }

    return g_test_run();
}
