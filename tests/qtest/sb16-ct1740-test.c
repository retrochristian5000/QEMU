/*
 * Creative CT1740 fixed-jumper PCM profile tests.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

static uint8_t mixer_read(QTestState *s, unsigned int base, uint8_t reg)
{
    qtest_outb(s, base + 4, reg);
    return qtest_inb(s, base + 5);
}

static void mixer_write(QTestState *s, unsigned int base, uint8_t reg,
                        uint8_t value)
{
    qtest_outb(s, base + 4, reg);
    qtest_outb(s, base + 5, value);
}

static void probe_dsp_write(QTestState *s, unsigned int base,
                            bool firmware, uint8_t byte)
{
    g_assert_cmphex(qtest_inb(s, base + 0xc) & 0x80, ==, 0);
    qtest_outb(s, base + 0xc, byte);
    if (firmware) {
        qtest_clock_step(s, 1000000);
    }
}

static void probe_dsp_expect(QTestState *s, unsigned int base,
                             bool firmware, uint8_t byte)
{
    g_assert_cmphex(qtest_inb(s, base + 0xe) & 0x80, ==, 0x80);
    g_assert_cmphex(qtest_inb(s, base + 0xa), ==, byte);
    if (firmware) {
        qtest_clock_step(s, 1000000);
    }
}

static void probe_windows_identification(QTestState *s, unsigned int base,
                                         bool firmware)
{
    static const uint8_t identity[] =
        "COPYRIGHT (C) CREATIVE TECHNOLOGY LTD, 1992.";
    static const uint8_t probes[] = { 0x0e, 0x0f, 0x37, 0xe1 };
    static const uint8_t replies[] = { 0xff, 0x07, 0x38, 0x00 };

    probe_dsp_write(s, base, firmware, 0xe3);
    for (size_t i = 0; i < sizeof(identity); i++) {
        probe_dsp_expect(s, base, firmware, identity[i]);
    }
    g_assert_cmphex(qtest_inb(s, base + 0xe) & 0x80, ==, 0);
    for (size_t i = 0; i < ARRAY_SIZE(probes); i++) {
        probe_dsp_write(s, base, firmware, 0xf9);
        g_assert_cmphex(qtest_inb(s, base + 0xe) & 0x80, ==, 0);
        probe_dsp_write(s, base, firmware, probes[i]);
        probe_dsp_expect(s, base, firmware, replies[i]);
        g_assert_cmphex(qtest_inb(s, base + 0xe) & 0x80, ==, 0);
    }

    /* No stale probe bytes may contaminate the next version query. */
    probe_dsp_write(s, base, firmware, 0xe1);
    probe_dsp_expect(s, base, firmware, 4);
    probe_dsp_expect(s, base, firmware, 5);
}

static void test_ct1740_probe(gconstpointer data)
{
    bool alternate = GPOINTER_TO_UINT(data);
    unsigned int base = alternate ? 0x240 : 0x220;
    unsigned int irq = alternate ? 10 : 5;
    unsigned int dma = alternate ? 3 : 1;
    unsigned int hdma = alternate ? 7 : 5;
    unsigned int irq_mask = alternate ? 8 : 2;
    unsigned int dma_mask = (1U << dma) | (1U << hdma);
    QTestState *s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                               "-device sb16-ct1740,audiodev=snd,iobase=0x%x,"
                               "irq=%u,dma=%u,dma16=%u,isa-slot-width=16", base, irq, dma, hdma);

    qtest_outb(s, base + 6, 1);
    qtest_outb(s, base + 6, 0);
    g_assert_cmphex(qtest_inb(s, base + 0xe) & 0x80, ==, 0x80);
    g_assert_cmphex(qtest_inb(s, base + 0xa), ==, 0xaa);
    qtest_outb(s, base + 0xc, 0xe1);
    g_assert_cmphex(qtest_inb(s, base + 0xa), ==, 4);
    g_assert_cmphex(qtest_inb(s, base + 0xa), ==, 5);
    g_assert_cmphex(mixer_read(s, base, 0x80), ==, irq_mask);
    g_assert_cmphex(mixer_read(s, base, 0x81), ==, dma_mask);

    mixer_write(s, base, 0x80, 1);
    mixer_write(s, base, 0x81, 0x41);
    mixer_write(s, base, 0, 0);
    g_assert_cmphex(mixer_read(s, base, 0x80), ==, irq_mask);
    g_assert_cmphex(mixer_read(s, base, 0x81), ==, dma_mask);

    probe_windows_identification(s, base, false);

    qtest_outb(s, base + 0xc, 0xf2);
    qtest_outb(s, base + 0xc, 0xf3);
    g_assert_cmphex(mixer_read(s, base, 0x82) & 3, ==, 3);
    qtest_inb(s, base + 0xe);
    g_assert_cmphex(mixer_read(s, base, 0x82) & 3, ==, 2);
    qtest_inb(s, base + 0xf);
    g_assert_cmphex(mixer_read(s, base, 0x82) & 3, ==, 0);
    qtest_quit(s);
}

static uint8_t ct1740_csp_read(QTestState *s, uint8_t reg)
{
    qtest_outb(s, 0x22c, 0x0f);
    qtest_outb(s, 0x22c, reg);
    g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0x80);
    return qtest_inb(s, 0x22a);
}

static void test_ct1740_no_csp(void)
{
    QTestState *s = qtest_init("-M pc -nodefaults -audiodev none,id=snd "
                               "-device sb16-ct1740,audiodev=snd");
    uint8_t before;

    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);

    /* Probe the optional coprocessor without confusing its state with PCM. */
    qtest_outb(s, 0x22c, 0x05);
    qtest_outb(s, 0x22c, 0);
    qtest_outb(s, 0x22c, 0);
    qtest_outb(s, 0x22c, 0x04);
    qtest_outb(s, 0x22c, 0xfc);
    before = ct1740_csp_read(s, 0x83);
    g_assert_cmphex(before, ==, 0xff);
    qtest_outb(s, 0x22c, 0x0e);
    qtest_outb(s, 0x22c, 0x83);
    qtest_outb(s, 0x22c, before ^ 0xff);
    g_assert_cmphex(ct1740_csp_read(s, 0x83), ==, before);
    qtest_outb(s, 0x22c, 0x08);
    qtest_outb(s, 0x22c, 0x03);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xff);

    /* Probe arguments must not be reinterpreted as ordinary DSP commands. */
    qtest_outb(s, 0x22c, 0x0e);
    qtest_outb(s, 0x22c, 0xe1);
    qtest_outb(s, 0x22c, 0xe0);
    g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0);
    qtest_outb(s, 0x22c, 0xe1);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 4);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 5);
    qtest_quit(s);
}

static void test_sb16_no_emu8000(gconstpointer data)
{
    const char *model = data;
    QTestState *s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                               "-device %s,audiodev=snd", model);

    /* Default EMU8000 data and index windows are not SB16 DSP aliases. */
    for (unsigned int port = 0x620; port <= 0xe20; port += 0x400) {
        for (unsigned int offset = 0; offset < 4; offset += 2) {
            g_assert_cmphex(qtest_inw(s, port + offset), ==, 0xffff);
            qtest_outw(s, port + offset, 0x55aa);
            g_assert_cmphex(qtest_inw(s, port + offset), ==, 0xffff);
        }
    }

    /* The writes to absent synthesizer ports must not disturb the DSP. */
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_outb(s, 0x22c, 0xe1);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 4);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 5);
    qtest_quit(s);
}

typedef struct SB16BoardProbe {
    const char *type;
    const char *options;
    uint8_t minor;
} SB16BoardProbe;

static const SB16BoardProbe board_probes[] = {
    { "sb16-ct1740", "", 5 },
    { "sb16-ct1740", ",version=0x0404", 4 },
    { "sb16-ct1740", ",version=0x040b", 11 },
    { "sb16-ct1730", "", 5 },
    { "sb16-ct1730", ",version=0x0404", 4 },
    { "sb16-ct1750", "", 5 },
    { "sb16-ct1750", ",version=0x040b", 11 },
    { "sb16-ct1770", "", 5 },
    { "sb16-ct1770", ",version=0x040c", 12 },
    { "sb16-ct1790", "", 11 },
};

typedef struct SB16ChipsetProbe {
    const char *type;
    const char *chipset;
} SB16ChipsetProbe;

static const SB16ChipsetProbe chipset_probes[] = {
    { "sb16-ct1740",
      "CT1746B; CT1741; CT1745/CT1745A; CT1701; YMF262" },
    { "sb16-ct1730",
      "CT1746 family; CT1741; CT1745 family; CT1701; YMF262" },
    { "sb16-ct1750",
      "CT1746B; CT1741; CT1745A; CT1701; YMF262" },
    { "sb16-ct1770",
      "CT1746B; CT1741; CT1745A; CT1701; YMF262; AIC-6360L" },
    { "sb16-ct1790",
      "CT1746B; CT1741; CT1745A; CT1701/CT1703; YMF262" },
    { "sb16-ct2230",
      "CT1747 (integrated YMF262); CT1741; CT1745 family; CT1703" },
};

static void test_sb16_chipset(gconstpointer data)
{
    const SB16ChipsetProbe *probe = data;
    QTestState *s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                               "-device %s,id=card,audiodev=snd", probe->type);
    QDict *reply = qtest_qmp(s,
        "{'execute':'qom-get','arguments':"
        "{'path':'/machine/peripheral/card','property':'board-chipset'}}");

    g_assert_false(qdict_haskey(reply, "error"));
    g_assert_cmpstr(qdict_get_str(reply, "return"), ==, probe->chipset);
    qobject_unref(reply);

    reply = qtest_qmp(s,
        "{'execute':'qom-set','arguments':"
        "{'path':'/machine/peripheral/card','property':'board-chipset',"
        "'value':'other'}}");
    g_assert_true(qdict_haskey(reply, "error"));
    qobject_unref(reply);
    qtest_quit(s);
}

static void test_sb16_legacy_board(gconstpointer data)
{
    const SB16BoardProbe *probe = data;
    QTestState *s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                               "-device %s,audiodev=snd%s",
                               probe->type, probe->options);

    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_outb(s, 0x22c, 0xe1);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 4);
    g_assert_cmpuint(qtest_inb(s, 0x22a), ==, probe->minor);
    g_assert_cmphex(mixer_read(s, 0x220, 0x80), ==, 2);
    g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x22);
    g_assert_cmphex(ct1740_csp_read(s, 0x83), ==, 0xff);
    for (unsigned int port = 0x620; port <= 0xe20; port += 0x400) {
        g_assert_cmphex(qtest_inw(s, port), ==, 0xffff);
        g_assert_cmphex(qtest_inw(s, port + 2), ==, 0xffff);
    }
    qtest_quit(s);
}

static void test_ct1745_mixer(gconstpointer data)
{
    const char *type = data;
    static const uint8_t aliases[] = { 0x22, 0x04, 0x26, 0x28, 0x2e };
    QTestState *s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                               "-device %s,audiodev=snd", type);

    for (size_t i = 0; i < G_N_ELEMENTS(aliases); i++) {
        uint8_t left = 0x30 + i * 2;
        uint8_t initial = i < 3 ? 0xc0 : 0;

        g_assert_cmphex(mixer_read(s, 0x220, left), ==, initial);
        g_assert_cmphex(mixer_read(s, 0x220, left + 1), ==, initial);
        g_assert_cmphex(mixer_read(s, 0x220, aliases[i]), ==,
                        initial | (initial >> 4));
        mixer_write(s, 0x220, aliases[i], 0xa5);
        g_assert_cmphex(mixer_read(s, 0x220, left), ==, 0xa0);
        g_assert_cmphex(mixer_read(s, 0x220, left + 1), ==, 0x50);
        mixer_write(s, 0x220, left, 0xf9);
        mixer_write(s, 0x220, left + 1, 0x3f);
        g_assert_cmphex(mixer_read(s, 0x220, left), ==, 0xf8);
        g_assert_cmphex(mixer_read(s, 0x220, left + 1), ==, 0x38);
        g_assert_cmphex(mixer_read(s, 0x220, aliases[i]), ==, 0xf3);
    }
    mixer_write(s, 0x220, 0x0a, 5);
    g_assert_cmphex(mixer_read(s, 0x220, 0x3a), ==, 0xa0);
    mixer_write(s, 0x220, 0x3a, 0x78);
    g_assert_cmphex(mixer_read(s, 0x220, 0x0a), ==, 3);
    g_assert_cmphex(mixer_read(s, 0x220, 0x3c), ==, 0x1f);
    g_assert_cmphex(mixer_read(s, 0x220, 0x3d), ==, 0x15);
    g_assert_cmphex(mixer_read(s, 0x220, 0x3e), ==, 0x0b);
    /* Exercise every non-volume control's implemented bits. */
    static const struct {
        uint8_t reg, mask, initial;
    } controls[] = {
        { 0x0c, 0x2e, 0 }, { 0x0e, 0x22, 0 },
        { 0x3b, 0xc0, 0 }, { 0x3c, 0x1f, 0x1f },
        { 0x3d, 0x7f, 0x15 }, { 0x3e, 0x7f, 0x0b },
        { 0x3f, 0xc0, 0 }, { 0x40, 0xc0, 0 },
        { 0x41, 0xc0, 0 }, { 0x42, 0xc0, 0 },
        { 0x43, 0x01, 0 },
        { 0x44, 0xf0, 0x80 }, { 0x45, 0xf0, 0x80 },
        { 0x46, 0xf0, 0x80 }, { 0x47, 0xf0, 0x80 },
    };
    static const uint8_t absent[] = { 0x02, 0x06, 0x08, 0x29, 0x48,
                                      0x7f, 0x83, 0xff };

    for (size_t i = 0; i < ARRAY_SIZE(controls); i++) {
        uint8_t reg = controls[i].reg;

        g_assert_cmphex(mixer_read(s, 0x220, reg), ==, controls[i].initial);
        mixer_write(s, 0x220, reg, 0xff);
        g_assert_cmphex(mixer_read(s, 0x220, reg), ==, controls[i].mask);
        mixer_write(s, 0x220, reg, 0);
        g_assert_cmphex(mixer_read(s, 0x220, reg), ==, 0);
    }
    for (size_t i = 0; i < ARRAY_SIZE(absent); i++) {
        g_assert_cmphex(mixer_read(s, 0x220, absent[i]), ==, 0xff);
        mixer_write(s, 0x220, absent[i], 0x55);
        g_assert_cmphex(mixer_read(s, 0x220, absent[i]), ==, 0xff);
    }

    /* DSP-only reset must leave mixer controls alone. */
    mixer_write(s, 0x220, 0x30, 0xa8);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    g_assert_cmphex(mixer_read(s, 0x220, 0x30), ==, 0xa8);

    /* A mixer reset accepts any byte and does not acknowledge DSP IRQs. */
    qtest_outb(s, 0x22c, 0xf2);
    qtest_outb(s, 0x22c, 0xf3);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 3);
    mixer_write(s, 0x220, 0x82, 0);
    mixer_write(s, 0x220, 0, 0xa5);
    g_assert_cmphex(mixer_read(s, 0x220, 0), ==, 0);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 3);
    for (size_t i = 0; i < ARRAY_SIZE(controls); i++) {
        g_assert_cmphex(mixer_read(s, 0x220, controls[i].reg), ==,
                        controls[i].initial);
    }
    for (size_t i = 0; i < ARRAY_SIZE(absent); i++) {
        g_assert_cmphex(mixer_read(s, 0x220, absent[i]), ==, 0xff);
    }
    qtest_inb(s, 0x22e);
    qtest_inb(s, 0x22f);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    g_assert_cmphex(mixer_read(s, 0x220, 0x22), ==, 0xcc);
    g_assert_cmphex(mixer_read(s, 0x220, 0x44), ==, 0x80);
    g_assert_cmphex(mixer_read(s, 0x220, 0x80), ==, 2);
    g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x22);
    qtest_quit(s);
}

static uint8_t ct1741_response(QTestState *s, uint8_t cmd)
{
    qtest_outb(s, 0x22c, cmd);
    g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0x80);
    return qtest_inb(s, 0x22a);
}

static void test_ct1741_commands(gconstpointer data)
{
    const char *type = data;
    static const uint8_t two_args[] = { 0x16, 0x17, 0x74,
                                        0x75, 0x76, 0x77 };
    QTestState *s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                               "-device %s,audiodev=snd", type);

    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    g_assert_cmphex(ct1741_response(s, 0xd8), ==, 0);
    qtest_outb(s, 0x22c, 0xd1);
    g_assert_cmphex(ct1741_response(s, 0xd8), ==, 0xff);

    /* Parameter bytes must not become speaker or IRQ commands. */
    for (size_t i = 0; i < G_N_ELEMENTS(two_args); i++) {
        qtest_outb(s, 0x22c, two_args[i]);
        qtest_outb(s, 0x22c, 0xd3);
        qtest_outb(s, 0x22c, 0xf2);
        g_assert_cmphex(ct1741_response(s, 0xd8), ==, 0xff);
        g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    }
    qtest_outb(s, 0x22c, 0x38);
    qtest_outb(s, 0x22c, 0xd3);
    qtest_outb(s, 0x22c, 0xe2);
    qtest_outb(s, 0x22c, 0x55);
    g_assert_cmphex(ct1741_response(s, 0xd8), ==, 0xff);
    qtest_outb(s, 0x22c, 0xe4);
    qtest_outb(s, 0x22c, 0x69);
    g_assert_cmphex(ct1741_response(s, 0xe8), ==, 0x69);

    /* Reset during a partially received command discards its parameters. */
    qtest_outb(s, 0x22c, 0x24);
    qtest_outb(s, 0x22c, 0xf2);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    g_assert_cmphex(ct1741_response(s, 0xd8), ==, 0);
    qtest_quit(s);
}

static void test_ct1741_dma_width(void)
{
    QTestState *s = qtest_init("-M pc -nodefaults -audiodev none,id=snd "
                               "-device sb16-ct1730,audiodev=snd");

    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    /* Resume at idle must not raise DMA request. */
    qtest_outb(s, 0x22c, 0xd4);
    qtest_outb(s, 0x22c, 0xd6);
    g_assert_cmphex(qtest_inb(s, 0x08) & 0x20, ==, 0);
    g_assert_cmphex(qtest_inb(s, 0xd0) & 0x20, ==, 0);

    /* Mask both DMA channels so DREQ can be observed without transfers. */
    qtest_outb(s, 0x0a, 5);
    qtest_outb(s, 0xd4, 5);
    qtest_outb(s, 0x22c, 0xc4);
    qtest_outb(s, 0x22c, 0);
    qtest_outb(s, 0x22c, 0xff);
    qtest_outb(s, 0x22c, 0);
    g_assert_cmphex(qtest_inb(s, 0x08) & 0x20, ==, 0x20);
    qtest_outb(s, 0x22c, 0xd5);
    g_assert_cmphex(qtest_inb(s, 0x08) & 0x20, ==, 0x20);
    qtest_outb(s, 0x22c, 0xd0);
    g_assert_cmphex(qtest_inb(s, 0x08) & 0x20, ==, 0);
    qtest_outb(s, 0x22c, 0xd6);
    g_assert_cmphex(qtest_inb(s, 0x08) & 0x20, ==, 0);
    qtest_outb(s, 0x22c, 0xd4);
    g_assert_cmphex(qtest_inb(s, 0x08) & 0x20, ==, 0x20);

    /* Starting a 16-bit transfer drops the old 8-bit request. */
    qtest_outb(s, 0x22c, 0xb4);
    qtest_outb(s, 0x22c, 0);
    qtest_outb(s, 0x22c, 0xff);
    qtest_outb(s, 0x22c, 0);
    g_assert_cmphex(qtest_inb(s, 0x08) & 0x20, ==, 0);
    g_assert_cmphex(qtest_inb(s, 0xd0) & 0x20, ==, 0x20);
    qtest_outb(s, 0x22c, 0xd0);
    g_assert_cmphex(qtest_inb(s, 0xd0) & 0x20, ==, 0x20);
    qtest_outb(s, 0x22c, 0xd5);
    g_assert_cmphex(qtest_inb(s, 0xd0) & 0x20, ==, 0);
    qtest_outb(s, 0x22c, 0xd6);
    g_assert_cmphex(qtest_inb(s, 0xd0) & 0x20, ==, 0x20);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0xd0) & 0x20, ==, 0);
    qtest_quit(s);
}

/*
 * Exercise actual ISA DMA service, not only the DSP's request bits.
 * The controller and DSP have independent auto-initialization settings.
 */
static void firmware_write(QTestState *s, uint8_t value)
{
    unsigned int i;

    for (i = 0; i < 100; i++) {
        if (!(qtest_inb(s, 0x22c) & 0x80)) {
            break;
        }
        qtest_clock_step(s, 1000000);
    }
    g_assert_cmpuint(i, <, 100);
    qtest_outb(s, 0x22c, value);
    qtest_clock_step(s, 10000000);
}

static void dma_id_program(QTestState *s, unsigned int addr)
{
    qtest_outb(s, 0x0a, 5); /* Mask channel 1. */
    qtest_outb(s, 0x0c, 0);
    qtest_outb(s, 0x02, addr & 0xff);
    qtest_outb(s, 0x02, addr >> 8);
    qtest_outb(s, 0x03, 0); /* One byte, count minus one. */
    qtest_outb(s, 0x03, 0);
    qtest_outb(s, 0x83, 0);
    qtest_outb(s, 0x0b, 0x45); /* Single, device-to-memory, ch1. */
    qtest_inb(s, 0x08);
}

static void dma_id_send(QTestState *s, bool firmware, uint8_t challenge)
{
    if (firmware) {
        firmware_write(s, 0xe2);
        firmware_write(s, challenge);
    } else {
        qtest_outb(s, 0x22c, 0xe2);
        qtest_outb(s, 0x22c, challenge);
    }
}

static void test_ct1740_dma_id(gconstpointer data)
{
    bool firmware = GPOINTER_TO_UINT(data);
    const char *filename = g_getenv("QTEST_CT1741_FIRMWARE");
    const uint8_t challenges[] = { 0x00, 0x55, 0xff, 0x5a, 0x00 };
    const uint8_t expected[] = { 0x40, 0x30, 0xc6, 0xc6, 0x5c };
    QTestState *s;

    if (firmware && (!filename || !*filename)) {
        g_test_skip("QTEST_CT1741_FIRMWARE not set");
        return;
    }
    if (firmware) {
        s = qtest_initf("-M pc,chipset-controllers=on -nodefaults "
                        "-audiodev none,id=snd "
                        "-device sb16,audiodev=snd,dsp-firmware=%s", filename);
    } else {
        s = qtest_init("-M pc,chipset-controllers=on -nodefaults "
                       "-audiodev none,id=snd -device sb16,audiodev=snd");
    }
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    if (firmware) {
        qtest_clock_step(s, 10000000);
    }
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_outb(s, 0xd6, 0xc0);
    qtest_outb(s, 0xd4, 0);
    for (unsigned int i = 0; i < ARRAY_SIZE(challenges); i++) {
        qtest_writeb(s, 0x1000, 0x11);
        qtest_writeb(s, 0x1001, 0x77);
        dma_id_program(s, 0x1000);
        dma_id_send(s, firmware, challenges[i]);
        g_assert_cmphex(qtest_inb(s, 0x08) & 0x20, ==, 0x20);
        g_assert_cmphex(qtest_readb(s, 0x1000), ==, 0x11);
        qtest_outb(s, 0x0a, 1);
        qtest_clock_step(s, 10000000);
        g_assert_cmphex(qtest_readb(s, 0x1000), ==, expected[i]);
        g_assert_cmphex(qtest_readb(s, 0x1001), ==, 0x77);
        g_assert_cmphex(qtest_inb(s, 0x08) & 0x22, ==, 2);
        g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
        g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0);
    }

    /*
     * A device-to-memory DSP request must not write RAM when the
     * controller is programmed for memory-to-device or illegal mode.
     * Reprogramming the channel correctly must service the pending byte.
     */
    for (unsigned int mode = 0x49; mode <= 0x4d; mode += 4) {
        qtest_outb(s, 0x226, 1);
        qtest_outb(s, 0x226, 0);
        if (firmware) {
            qtest_clock_step(s, 10000000);
        }
        g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
        dma_id_program(s, 0x1000);
        qtest_outb(s, 0x0b, mode);
        qtest_writeb(s, 0x1000, 0x11);
        qtest_writeb(s, 0x1001, 0x77);
        dma_id_send(s, firmware, 0);
        qtest_outb(s, 0x0a, 1);
        g_assert_cmphex(qtest_readb(s, 0x1000), ==, 0x11);
        g_assert_cmphex(qtest_readb(s, 0x1001), ==, 0x77);
        g_assert_cmphex(qtest_inb(s, 0x08) & 0x22, ==, 0x20);
        qtest_outb(s, 0x0a, 5);
        qtest_outb(s, 0x0b, 0x45);
        qtest_outb(s, 0x0a, 1);
        g_assert_cmphex(qtest_readb(s, 0x1000), ==, 0x40);
        g_assert_cmphex(qtest_readb(s, 0x1001), ==, 0x77);
        g_assert_cmphex(qtest_inb(s, 0x08) & 0x22, ==, 2);
        g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    }

    /* Reset cancels a masked pending request, and restarts the sequence. */
    dma_id_program(s, 0x1000);
    qtest_writeb(s, 0x1000, 0x11);
    dma_id_send(s, firmware, 0xff);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    if (firmware) {
        qtest_clock_step(s, 10000000);
    }
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    g_assert_cmphex(qtest_inb(s, 0x08) & 0x20, ==, 0);
    qtest_outb(s, 0x0a, 1);
    qtest_clock_step(s, 10000000);
    g_assert_cmphex(qtest_readb(s, 0x1000), ==, 0x11);
    dma_id_send(s, firmware, 0);
    qtest_clock_step(s, 10000000);
    g_assert_cmphex(qtest_readb(s, 0x1000), ==, 0x40);
    qtest_quit(s);
}

static void test_sb16_machine_reset(gconstpointer data)
{
    const char *model = data;
    bool named = strcmp(model, "sb16-generic") != 0;
    QTestState *s = qtest_initf("-M pc,chipset-controllers=on -nodefaults "
                               "-audiodev none,id=snd -device %s,audiodev=snd",
                               model);

    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_outb(s, 0x22c, 0xf2);
    qtest_outb(s, 0x22c, 0xf3);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, !=, 0);

    if (named) {
        mixer_write(s, 0x220, 0x30, 0x78);
        mixer_write(s, 0x220, 0x3c, 0);
        mixer_write(s, 0x220, 0x47, 0xf0);
    }

    /* Leave a DSP command incomplete across a warm reset. */
    qtest_outb(s, 0x22c, 0x41);
    qtest_outb(s, 0x22c, 0x56);
    qtest_system_reset(s);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 7, ==, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_outb(s, 0x22c, 0xe1);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 4);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 5);

    if (named) {
        g_assert_cmphex(mixer_read(s, 0x220, 0x30), ==, 0xc0);
        g_assert_cmphex(mixer_read(s, 0x220, 0x3c), ==, 0x1f);
        g_assert_cmphex(mixer_read(s, 0x220, 0x47), ==, 0x80);
        g_assert_cmphex(mixer_read(s, 0x220, 0x80), ==, 2);
        g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x22);

        /* A masked DMA identification must not survive a system reset. */
        qtest_writeb(s, 0x1000, 0x11);
        dma_id_program(s, 0x1000);
        dma_id_send(s, false, 0xff);
        g_assert_cmphex(qtest_inb(s, 0x08) & 0x20, ==, 0x20);
        qtest_system_reset(s);
        dma_id_program(s, 0x1000);
        qtest_outb(s, 0xd6, 0xc0);
        qtest_outb(s, 0xd4, 0);
        qtest_outb(s, 0x0a, 1);
        qtest_clock_step(s, 10000000);
        g_assert_cmphex(qtest_readb(s, 0x1000), ==, 0x11);
        g_assert_cmphex(qtest_inb(s, 0x08) & 0x20, ==, 0);
    }
    qtest_quit(s);
}

static void test_ct1740_adc_dma(gconstpointer data)
{
    unsigned int flags = GPOINTER_TO_UINT(data);
    bool wide = flags & 1, is_signed = flags & 2;
    bool stereo = flags & 4, continuous = flags & 8;
    bool legacy = flags & 16;
    unsigned int address = wide ? 0x0800 : 0x1000;
    unsigned int addr_port = wide ? 0xc4 : 0x02;
    unsigned int count_port = wide ? 0xc6 : 0x03;
    unsigned int clear_port = wide ? 0xd8 : 0x0c;
    unsigned int status_port = wide ? 0xd0 : 0x08;
    unsigned int mask_port = wide ? 0xd4 : 0x0a;
    unsigned int mode_port = wide ? 0xd6 : 0x0b;
    unsigned int bytes = wide ? 128 : 64;
    uint8_t irq = wide ? 2 : 1;
    uint8_t buffer[130], expected[130];
    QTestState *s = qtest_init("-M pc,chipset-controllers=on -nodefaults "
                               "-audiodev none,id=snd -device sb16,audiodev=snd");

    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_outb(s, mask_port, 5);
    qtest_outb(s, clear_port, 0);
    qtest_outb(s, addr_port, address & 0xff);
    qtest_outb(s, addr_port, address >> 8);
    qtest_outb(s, count_port, 63);
    qtest_outb(s, count_port, 0);
    qtest_outb(s, wide ? 0x8b : 0x83, 0);
    /* Device-to-memory transfer; independently enable DMA auto-init. */
    qtest_outb(s, mode_port, continuous ? 0x55 : 0x45);
    if (!wide) {
        qtest_outb(s, 0xd6, 0xc0);
        qtest_outb(s, 0xd4, 0);
    }
    memset(buffer, 0x5a, sizeof(buffer));
    memset(expected, 0x5a, sizeof(expected));
    for (unsigned int i = 0; i < bytes; i++) {
        expected[i + 1] = !is_signed && (!wide || (i & 1)) ? 0x80 : 0;
    }
    qtest_memwrite(s, 0xfff, buffer, bytes + 2);
    qtest_inb(s, status_port);
    qtest_outb(s, mask_port, 1);
    qtest_outb(s, 0x22c, 0x42);
    qtest_outb(s, 0x22c, 0x2b);
    qtest_outb(s, 0x22c, 0x11);
    if (legacy) {
        if (continuous) {
            qtest_outb(s, 0x22c, 0x48);
            qtest_outb(s, 0x22c, 63);
            qtest_outb(s, 0x22c, 0);
            qtest_outb(s, 0x22c, 0x2c);
        } else {
            qtest_outb(s, 0x22c, 0x24);
            qtest_outb(s, 0x22c, 63);
            qtest_outb(s, 0x22c, 0);
        }
    } else {
        qtest_outb(s, 0x22c, (wide ? 0xb8 : 0xc8) | (continuous ? 4 : 0));
        qtest_outb(s, 0x22c, (is_signed ? 0x10 : 0) | (stereo ? 0x20 : 0));
        qtest_outb(s, 0x22c, 63);
        qtest_outb(s, 0x22c, 0);
    }

    /* Recording is paced, not an instantaneous buffer fill. */
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    qtest_memread(s, 0xfff, buffer, bytes + 2);
    for (unsigned int i = 0; i < bytes + 2; i++) {
        g_assert_cmphex(buffer[i], ==, 0x5a);
    }
    for (unsigned int block = 0; block < (continuous ? 2 : 1); block++) {
        unsigned int elapsed;

        for (elapsed = 0; elapsed < 100; elapsed++) {
            qtest_clock_step(s, 1000000);
            if (mixer_read(s, 0x220, 0x82) & irq) {
                break;
            }
        }
        g_assert_cmpuint(elapsed, <, 100);
        g_assert_cmphex(qtest_inb(s, status_port) & 2, ==, 2);
        qtest_memread(s, 0xfff, buffer, bytes + 2);
        g_assert_cmpmem(buffer, bytes + 2, expected, bytes + 2);
        qtest_inb(s, wide ? 0x22f : 0x22e);
        g_assert_cmphex(mixer_read(s, 0x220, 0x82) & irq, ==, 0);
    }
    if (continuous) {
        qtest_outb(s, 0x22c, wide ? 0xd5 : 0xd0);
        g_assert_cmphex(qtest_inb(s, status_port) & 0x20, ==, 0);
        qtest_clock_step(s, 20000000);
        g_assert_cmphex(mixer_read(s, 0x220, 0x82) & irq, ==, 0);
        qtest_outb(s, 0x22c, wide ? 0xd6 : 0xd4);
    }
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_clock_step(s, 20000000);
    g_assert_cmphex(qtest_inb(s, status_port) & 0x20, ==, 0);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    qtest_quit(s);
}

static void test_ct1740_dma_terminal_count(gconstpointer data)
{
    unsigned int flags = GPOINTER_TO_UINT(data);
    bool wide = flags & 1;
    bool auto_init = flags & 2;
    bool continuous = flags & 4;
    bool firmware = flags & 8;
    const char *filename = g_getenv("QTEST_CT1741_FIRMWARE");
    unsigned int addr_port = wide ? 0xc4 : 0x02;
    unsigned int count_port = wide ? 0xc6 : 0x03;
    unsigned int clear_port = wide ? 0xd8 : 0x0c;
    unsigned int status_port = wide ? 0xd0 : 0x08;
    unsigned int mask_port = wide ? 0xd4 : 0x0a;
    unsigned int mode_port = wide ? 0xd6 : 0x0b;
    unsigned int address = wide ? 0x0800 : 0x1000;
    uint8_t irq_bit = wide ? 2 : 1;
    uint8_t cmd = wide ? 0xb0 : 0xc0;
    uint8_t samples[128] = { 0 };
    QTestState *s;

    if (firmware && (!filename || !*filename)) {
        g_test_skip("QTEST_CT1741_FIRMWARE not set");
        return;
    }
    if (firmware) {
        s = qtest_initf("-M pc,chipset-controllers=on -nodefaults "
                        "-audiodev none,id=snd "
                        "-device sb16,audiodev=snd,dsp-firmware=%s", filename);
    } else {
        s = qtest_init("-M pc,chipset-controllers=on -nodefaults "
                       "-audiodev none,id=snd "
                       "-device sb16,audiodev=snd");
    }

    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    if (firmware) {
        qtest_clock_step(s, 10000000);
    }
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);

    /* Channel 1 or 5, 64 samples, single transfer, memory to device. */
    qtest_outb(s, mask_port, 5);
    qtest_outb(s, clear_port, 0);
    qtest_outb(s, addr_port, address & 0xff);
    qtest_outb(s, addr_port, address >> 8);
    qtest_outb(s, count_port, 63);
    qtest_outb(s, count_port, 0);
    qtest_outb(s, wide ? 0x8b : 0x83, 0);
    qtest_outb(s, mode_port, auto_init ? 0x59 : 0x49);
    qtest_memwrite(s, 0x1000, samples, wide ? 128 : 64);

    /* The lower DMA controller must be enabled through the cascade. */
    if (!wide) {
        qtest_outb(s, 0xd6, 0xc0);
        qtest_outb(s, 0xd4, 0);
    }
    qtest_inb(s, status_port);
    qtest_outb(s, mask_port, 1);

    /* 11025 Hz, mono, unsigned PCM, 64 samples per DSP block. */
    const uint8_t frame[] = { 0x41, 0x2b, 0x11,
                              cmd | (continuous ? 4 : 0), 0, 63, 0 };
    for (unsigned int i = 0; i < ARRAY_SIZE(frame); i++) {
        if (firmware) {
            firmware_write(s, frame[i]);
        } else {
            qtest_outb(s, 0x22c, frame[i]);
        }
    }

    for (unsigned int block = 0; block < (continuous ? 2 : 1); block++) {
        unsigned int elapsed;

        for (elapsed = 0; elapsed < 100; elapsed++) {
            qtest_clock_step(s, 10 * G_GINT64_CONSTANT(1000000));
            if (mixer_read(s, 0x220, 0x82) & irq_bit) {
                break;
            }
        }
        g_assert_cmpuint(elapsed, <, 100);
        /* DSP completion and controller terminal count must both be visible. */
        g_assert_cmphex(qtest_inb(s, status_port) & 2, ==, 2);
        qtest_inb(s, wide ? 0x22f : 0x22e);
        if (!continuous) {
            g_assert_cmphex(mixer_read(s, 0x220, 0x82) & irq_bit, ==, 0);
        }
    }

    if (!continuous) {
        unsigned int count;

        g_assert_cmphex(qtest_inb(s, status_port) & 0x20, ==, 0);
        qtest_outb(s, clear_port, 0);
        count = qtest_inb(s, count_port);
        count |= (unsigned int)qtest_inb(s, count_port) << 8;
        g_assert_cmphex(count, ==, auto_init ? 63 : 0xffff);
    } else {
        if (firmware) {
            firmware_write(s, wide ? 0xd5 : 0xd0);
        } else {
            qtest_outb(s, 0x22c, wide ? 0xd5 : 0xd0);
        }
    }

    qtest_quit(s);
}

/* Optional end-to-end test: inspect audio emitted by the host WAV backend,
 * not merely the controller's terminal count. Requires a built provider ROM
 * and a QEMU build with the WAV backend. */
static void test_ct1740_firmware_wave(gconstpointer data)
{
    bool direct = GPOINTER_TO_UINT(data);
    const char *rom = g_getenv("QTEST_CT1741_FIRMWARE");
    g_autofree char *directory = NULL;
    g_autofree char *path = NULL;
    g_autofree char *contents = NULL;
    g_autofree char *quoted_rom = NULL;
    g_autofree char *quoted_path = NULL;
    GError *error = NULL;
    gsize len;
    uint8_t samples[1024];
    unsigned int left_peak = 0, right_peak = 0;
    bool positive = false, negative = false;
    QTestState *s;
    unsigned int i;
    const uint8_t commands[] = {
        0xd3, 0x41, 0x2b, 0x11, 0xc0, 0, 0xff, 3
    };

    if (!rom || !*rom || !g_getenv("QTEST_CT1741_WAV")) {
        g_test_skip("Requires QTEST_CT1741_FIRMWARE and QTEST_CT1741_WAV");
        return;
    }
    directory = g_dir_make_tmp("ct1741-wave-XXXXXX", &error);
    g_assert_no_error(error);
    g_assert_nonnull(directory);
    path = g_build_filename(directory, "output.wav", NULL);
    quoted_path = g_shell_quote(path);
    quoted_rom = g_shell_quote(rom);
    s = qtest_initf("-M pc,chipset-controllers=on -nodefaults "
                    "-audiodev wav,id=snd,path=%s,out.frequency=11025,"
                    "out.channels=2,out.format=s16 "
                    "-device sb16,audiodev=snd,dsp-firmware=%s",
                    quoted_path, quoted_rom);

    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    qtest_clock_step(s, 10000000);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);

    /* Left channel at unity; right has two 14 dB attenuators.
     * D3h must not physically mute a DSP 4.xx PCM stream. */
    mixer_write(s, 0x220, 0x30, 0xf8);
    mixer_write(s, 0x220, 0x32, 0xf8);
    if (direct) {
        /* No DMA channel is programmed. Hold alternating values at
         * host-controlled virtual time intervals, then return to center. */
        qtest_inb(s, 0x08);
        qtest_inb(s, 0xd0);
        for (i = 0; i < 12; i++) {
            firmware_write(s, 0x10);
            firmware_write(s, i & 1 ? 0xc0 : 0x40);
            qtest_clock_step(s, 20000000);
        }
        firmware_write(s, 0x10);
        firmware_write(s, 0x80);
        g_assert_cmphex(qtest_inb(s, 0x08) & 0x22, ==, 0);
        g_assert_cmphex(qtest_inb(s, 0xd0) & 0x22, ==, 0);
        g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    } else {
        for (i = 0; i < ARRAY_SIZE(samples); i++) {
            samples[i] = (i & 32) ? 0xc0 : 0x40;
        }
        qtest_memwrite(s, 0x1000, samples, sizeof(samples));
        qtest_outb(s, 0x0a, 5);
        qtest_outb(s, 0x0c, 0);
        qtest_outb(s, 0x02, 0);
        qtest_outb(s, 0x02, 0x10);
        qtest_outb(s, 0x03, 0xff);
        qtest_outb(s, 0x03, 3);
        qtest_outb(s, 0x83, 0);
        qtest_outb(s, 0x0b, 0x49);
        qtest_outb(s, 0xd6, 0xc0);
        qtest_outb(s, 0xd4, 0);
        qtest_outb(s, 0x0a, 1);
        for (i = 0; i < ARRAY_SIZE(commands); i++) {
            firmware_write(s, commands[i]);
        }
        for (i = 0; i < 200; i++) {
            qtest_clock_step(s, 10000000);
            if (mixer_read(s, 0x220, 0x82) & 1) {
                break;
            }
        }
        g_assert_cmpuint(i, <, 200);
        g_assert_cmphex(qtest_inb(s, 0x08) & 2, ==, 2);
        qtest_inb(s, 0x22e);
    }
    /* Let the backend drain the final queued samples. */
    for (i = 0; i < 50; i++) {
        qtest_clock_step(s, 10000000);
    }
    qtest_quit(s);

    g_assert_true(g_file_get_contents(path, &contents, &len, &error));
    g_assert_no_error(error);
    g_assert_cmpuint(len, >, 44);
    g_assert_cmpmem(contents, 4, "RIFF", 4);
    g_assert_cmpmem(contents + 36, 4, "data", 4);
    g_assert_cmpuint(lduw_le_p(contents + 22), ==, 2);
    g_assert_cmpuint(lduw_le_p(contents + 34), ==, 16);
    for (gsize offset = 44; offset + 4 <= len; offset += 4) {
        int l = (int16_t)lduw_le_p(contents + offset);
        int r = (int16_t)lduw_le_p(contents + offset + 2);

        positive |= l > 1000;
        negative |= l < -1000;
        left_peak = MAX(left_peak, (unsigned int)abs(l));
        right_peak = MAX(right_peak, (unsigned int)abs(r));
    }
    g_assert_cmpuint(left_peak, >, 1000);
    g_assert_cmpuint(right_peak, >, 0);
    g_assert_cmpuint(left_peak, >, right_peak * 4);
    if (direct) {
        g_assert_true(positive);
        g_assert_true(negative);
    }
    unlink(path);
    rmdir(directory);
}

static void test_ct1740_firmware(gconstpointer data)
{
    const char *cpu = data;
    /* Independently encoded MCU program: reset reply, wait for input,
     * complement input, publish reply, wait for host consumption. */
    static const uint8_t program[] = {
        0x90, 0x00, 0x00,       /* MOV DPTR,#0 */
        0x74, 0xaa,             /* MOV A,#0xaa */
        0xf0,                   /* MOVX @DPTR,A */
        0x20, 0x90, 0xfd,       /* JB P1.0,$ */
        0x30, 0x91, 0xfd,       /* JNB P1.1,$ */
        0xe0, 0xf4, 0xf0,       /* MOVX A,@DPTR; CPL A; MOVX @DPTR,A */
        0x80, 0xf5,             /* SJMP output wait */
    };
    uint8_t rom[8192] = { 0 };
    g_autofree char *filename = NULL;
    GError *error = NULL;
    int fd = g_file_open_tmp("ct1741-XXXXXX", &filename, &error);
    QTestState *s;

    g_assert_no_error(error);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    memcpy(rom, program, sizeof(program));
    g_assert_true(g_file_set_contents(filename, (const char *)rom,
                                      sizeof(rom), &error));
    g_assert_no_error(error);
    s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                    "-device sb16,audiodev=snd,dsp-cpu=%s,dsp-firmware=%s",
                    cpu, filename);
    qtest_outb(s, 0x226, 1);
    g_assert_cmphex(qtest_inb(s, 0x22c), ==, 0x80);
    qtest_outb(s, 0x226, 0);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22e), ==, 0x80);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    g_assert_cmphex(qtest_inb(s, 0x22e), ==, 0);
    qtest_outb(s, 0x22c, 0x31);
    g_assert_cmphex(qtest_inb(s, 0x22c), ==, 0x80);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xce);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_quit(s);
    unlink(filename);
}

static void test_ct1740_external_firmware(void)
{
    const char *filename = g_getenv("QTEST_CT1741_FIRMWARE");
    QTestState *s;

    if (!filename || !*filename) {
        g_test_skip("QTEST_CT1741_FIRMWARE not set");
        return;
    }

    s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                    "-device sb16,audiodev=snd,dsp-firmware=%s", filename);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22e), ==, 0x80);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_outb(s, 0x22c, 0xe1);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 4);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 5);
    qtest_outb(s, 0x22c, 0xe0);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22c), ==, 0);
    qtest_outb(s, 0x22c, 0x55);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_clock_step(s, 1000000);
    probe_windows_identification(s, 0x220, true);
    qtest_quit(s);
}

static void ct1741_timed_write(QTestState *s, uint8_t byte)
{
    g_assert_cmphex(qtest_inb(s, 0x22c) & 0x80, ==, 0);
    qtest_outb(s, 0x22c, byte);
    qtest_clock_step(s, 1000000);
}

static void test_ct1741_dac_pause(gconstpointer data)
{
    const char *type = data;
    QTestState *s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                               "-device %s,audiodev=snd", type);

    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);

    /* A previous 5 kHz time constant must not override the explicit
     * 10 kHz rate. One period is 100 us, not 200 us. */
    qtest_outb(s, 0x22c, 0x40);
    qtest_outb(s, 0x22c, 0x38);
    qtest_outb(s, 0x22c, 0x41);
    qtest_outb(s, 0x22c, 0x27);
    qtest_outb(s, 0x22c, 0x10);
    qtest_outb(s, 0x22c, 0x80);
    qtest_outb(s, 0x22c, 0);
    qtest_outb(s, 0x22c, 0);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    qtest_clock_step(s, 99000);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    qtest_clock_step(s, 1000);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 1);
    qtest_inb(s, 0x22f);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 1);
    qtest_inb(s, 0x22e);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);

    /* A masked, paused 16-bit stereo transfer must not scale the delay. */
    qtest_outb(s, 0xd4, 5);
    qtest_outb(s, 0x22c, 0xb0);
    qtest_outb(s, 0x22c, 0x30);
    qtest_outb(s, 0x22c, 0xff);
    qtest_outb(s, 0x22c, 0);
    qtest_outb(s, 0x22c, 0xd5);
    qtest_outb(s, 0x22c, 0x40);
    qtest_outb(s, 0x22c, 0x9c);
    qtest_outb(s, 0x22c, 0x80);
    qtest_outb(s, 0x22c, 0xe7);
    qtest_outb(s, 0x22c, 0x03);
    qtest_clock_step(s, 99000000);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 1);
    qtest_inb(s, 0x22e);

    /* Reset cancels the pending completion. */
    qtest_outb(s, 0x22c, 0x80);
    qtest_outb(s, 0x22c, 0xe7);
    qtest_outb(s, 0x22c, 0x03);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    qtest_clock_step(s, 110000000);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_quit(s);
}

static void test_ct1740_firmware_dac_pause(void)
{
    const char *filename = g_getenv("QTEST_CT1741_FIRMWARE");
    QTestState *s;

    if (!filename || !*filename) {
        g_test_skip("QTEST_CT1741_FIRMWARE not set");
        return;
    }
    s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                    "-device sb16,audiodev=snd,dsp-firmware=%s", filename);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    qtest_clock_step(s, 1000000);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);

    /* Supersede a 5 kHz time constant; 1000 periods at 10 kHz = 100 ms. */
    ct1741_timed_write(s, 0x40);
    ct1741_timed_write(s, 0x38);
    ct1741_timed_write(s, 0x41);
    ct1741_timed_write(s, 0x27);
    ct1741_timed_write(s, 0x10);
    ct1741_timed_write(s, 0x80);
    ct1741_timed_write(s, 0xe7);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    ct1741_timed_write(s, 0x03);
    qtest_clock_step(s, 90000000);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    qtest_clock_step(s, 20000000);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 1);
    qtest_inb(s, 0x22e);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);

    /* Legacy time constant 0x9c also selects 10 kHz. Reset cancels
     * an outstanding timer and leaves no stale completion interrupt. */
    ct1741_timed_write(s, 0x40);
    ct1741_timed_write(s, 0x9c);
    ct1741_timed_write(s, 0x80);
    ct1741_timed_write(s, 0xe7);
    ct1741_timed_write(s, 0x03);
    qtest_clock_step(s, 90000000);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    qtest_clock_step(s, 110000000);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_quit(s);
}

static void test_ct1740_output_specs(QTestState *s)
{
    static const struct {
        const char *name;
        uint32_t value;
    } specs[] = {
        { "speaker-pmpo-4ohm-mw", 4000 },
        { "speaker-max-8ohm-mw", 2000 },
        { "speaker-4ohm-mvrms", 3000 },
        { "line-10kohm-mvrms", 800 },
    };

    for (size_t i = 0; i < ARRAY_SIZE(specs); i++) {
        QDict *reply = qtest_qmp(s,
            "{'execute':'qom-get','arguments':"
            "{'path':'/machine/peripheral/card','property':%s}}",
            specs[i].name);

        g_assert_false(qdict_haskey(reply, "error"));
        g_assert_cmpuint(qdict_get_int(reply, "return"), ==, specs[i].value);
        qobject_unref(reply);
        reply = qtest_qmp(s,
            "{'execute':'qom-set','arguments':"
            "{'path':'/machine/peripheral/card','property':%s,'value':0}}",
            specs[i].name);
        g_assert_true(qdict_haskey(reply, "error"));
        qobject_unref(reply);
        reply = qtest_qmp(s,
            "{'execute':'qom-get','arguments':"
            "{'path':'/machine/peripheral/card','property':%s}}",
            specs[i].name);
        g_assert_cmpuint(qdict_get_int(reply, "return"), ==, specs[i].value);
        qobject_unref(reply);
    }
}

static void test_ct1740_speaker_softclip(void)
{
    for (unsigned int enabled = 0; enabled < 2; enabled++) {
        QTestState *s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                                   "-device sb16,id=card,audiodev=snd%s",
                                   enabled ? ",speaker-softclip=on" : "");

        g_assert_cmpint(qtest_qom_get_bool(s, "/machine/peripheral/card",
                                         "speaker-softclip"), ==, enabled);
        qtest_system_reset(s);
        g_assert_cmpint(qtest_qom_get_bool(s, "/machine/peripheral/card",
                                         "speaker-softclip"), ==, enabled);
        qtest_quit(s);
    }
}

static void test_ct1747_probe(void)
{
    QTestState *s = qtest_init("-M pc -nodefaults -audiodev none,id=snd "
                               "-device sb16,iobase=0x240,audiodev=snd,"
                               "opl3-probe=on");

    g_assert_cmphex(qtest_inb(s, 0x388), ==, 0);
    qtest_outb(s, 0x240, 2);
    qtest_outb(s, 0x389, 0xff);
    qtest_outb(s, 0x248, 4);
    qtest_outb(s, 0x241, 1);
    qtest_clock_step(s, 79000);
    g_assert_cmphex(qtest_inb(s, 0x388), ==, 0);
    qtest_clock_step(s, 1000);
    g_assert_cmphex(qtest_inb(s, 0x388), ==, 0xc0);
    g_assert_cmphex(qtest_inb(s, 0x248), ==, 0xc0);
    qtest_outb(s, 0x388, 4);
    qtest_outb(s, 0x389, 0x80);
    g_assert_cmphex(qtest_inb(s, 0x240), ==, 0);
    qtest_clock_step(s, 80000);
    g_assert_cmphex(qtest_inb(s, 0x240), ==, 0xc0);
    qtest_outb(s, 0x389, 0x41);
    qtest_clock_step(s, 80000);
    g_assert_cmphex(qtest_inb(s, 0x240), ==, 0);
    qtest_outb(s, 0x389, 0);
    qtest_outb(s, 0x38a, 5);
    qtest_outb(s, 0x38b, 1);
    qtest_outb(s, 0x242, 3);
    qtest_outb(s, 0x243, 0xff);
    qtest_outb(s, 0x388, 4);
    qtest_outb(s, 0x389, 2);
    qtest_clock_step(s, 320000);
    g_assert_cmphex(qtest_inb(s, 0x388), ==, 0);
    qtest_outb(s, 0x389, 0);
    qtest_outb(s, 0x388, 3);
    qtest_outb(s, 0x389, 0xff);
    qtest_outb(s, 0x388, 4);
    qtest_outb(s, 0x389, 2);
    qtest_clock_step(s, 320000);
    g_assert_cmphex(qtest_inb(s, 0x388), ==, 0xa0);
    qtest_outb(s, 0x246, 1);
    qtest_outb(s, 0x246, 0);
    g_assert_cmphex(qtest_inb(s, 0x388), ==, 0xa0);
    qtest_system_reset(s);
    g_assert_cmphex(qtest_inb(s, 0x388), ==, 0);
    qtest_quit(s);
}

static void test_ct1740_direct_adc(void)
{
    QTestState *s = qtest_init("-M pc -nodefaults -audiodev none,id=snd "
                               "-device sb16,id=card,audiodev=snd");

    g_assert_false(qtest_qom_get_bool(s, "/machine/peripheral/card",
                                      "capture-line-in"));
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    for (unsigned int mask = 0; mask < 128; mask++) {
        mixer_write(s, 0x220, 0x3d, mask);
        qtest_outb(s, 0x22c, 0x20);
        g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0x80);
        g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0x80);
        g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 7, ==, 0);
    }
    qtest_system_reset(s);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_outb(s, 0x22c, 0x20);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0x80);
    qtest_quit(s);
}

static void test_ct1740_alias(void)
{
    static const char *const names[] = { "sb16", "sb16-ct1740" };

    for (size_t i = 0; i < G_N_ELEMENTS(names); i++) {
        QTestState *s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                                   "-device %s,id=card,audiodev=snd",
                                   names[i]);
        g_autofree char *tree = qtest_hmp(s, "info qtree");

        g_assert_nonnull(strstr(tree, "dev: sb16-ct1740,"));
        g_assert_true(qtest_qom_get_bool(s, "/machine/peripheral/card",
                                         "realized"));
        test_ct1740_output_specs(s);
        qtest_outb(s, 0x226, 1);
        qtest_outb(s, 0x226, 0);
        g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
        qtest_outb(s, 0x22c, 0xe1);
        g_assert_cmphex(qtest_inb(s, 0x22a), ==, 4);
        g_assert_cmphex(qtest_inb(s, 0x22a), ==, 5);
        qtest_quit(s);
    }
}

static void test_generic_probe_command_stream(void)
{
    QTestState *s = qtest_init("-M pc,chipset-controllers=on -nodefaults "
                               "-audiodev none,id=snd "
                               "-device sb16-generic,audiodev=snd");

    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    probe_dsp_expect(s, 0x220, false, 0xaa);

    /* Unsupported DMA identification must still consume its argument. */
    for (unsigned int i = 0; i < 3; i++) {
        probe_dsp_write(s, 0x220, false, 0xe2);
        probe_dsp_write(s, 0x220, false, 0x96 + i);
        probe_dsp_write(s, 0x220, false, 0xe0);
        probe_dsp_write(s, 0x220, false, 0x55);
        probe_dsp_expect(s, 0x220, false, 0xaa);
        g_assert_cmphex(qtest_inb(s, 0x22e) & 0x80, ==, 0);
        probe_dsp_write(s, 0x220, false, 0xe4);
        probe_dsp_write(s, 0x220, false, 0x30 + i);
        probe_dsp_write(s, 0x220, false, 0xe8);
        probe_dsp_expect(s, 0x220, false, 0x30 + i);
    }
    probe_windows_identification(s, 0x220, false);
    qtest_quit(s);
}

static void test_generic_irq_ack(void)
{
    QTestState *s = qtest_init("-M pc,chipset-controllers=on -nodefaults "
                               "-audiodev none,id=snd "
                               "-device sb16-generic,audiodev=snd");

    qtest_irq_intercept_in(s, "ioapic");
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    probe_dsp_expect(s, 0x220, false, 0xaa);

    for (unsigned int i = 0; i < 2; i++) {
        qtest_outb(s, 0x22c, 0xf2);
        qtest_outb(s, 0x22c, 0xf3);
        g_assert_true(qtest_get_irq(s, 5));
        g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 3);
        qtest_inb(s, i ? 0x22f : 0x22e);
        g_assert_true(qtest_get_irq(s, 5));
        g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, i ? 1 : 2);
        qtest_inb(s, i ? 0x22e : 0x22f);
        g_assert_false(qtest_get_irq(s, 5));
        g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    }

    /* Short and timer-backed DAC pauses both signal the 8-bit IRQ. */
    qtest_outb(s, 0x22c, 0x41);
    qtest_outb(s, 0x22c, 0x27);
    qtest_outb(s, 0x22c, 0x10);
    qtest_outb(s, 0x22c, 0x80);
    qtest_outb(s, 0x22c, 0);
    qtest_outb(s, 0x22c, 0);
    g_assert_true(qtest_get_irq(s, 5));
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 1);
    qtest_inb(s, 0x22e);
    g_assert_false(qtest_get_irq(s, 5));

    qtest_outb(s, 0x22c, 0x80);
    qtest_outb(s, 0x22c, 0xe7);
    qtest_outb(s, 0x22c, 3);
    g_assert_false(qtest_get_irq(s, 5));
    qtest_clock_step(s, 100000000);
    g_assert_true(qtest_get_irq(s, 5));
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 1);
    qtest_inb(s, 0x22e);
    g_assert_false(qtest_get_irq(s, 5));

    qtest_outb(s, 0x22c, 0x80);
    qtest_outb(s, 0x22c, 0xe7);
    qtest_outb(s, 0x22c, 3);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    qtest_clock_step(s, 100000000);
    g_assert_false(qtest_get_irq(s, 5));
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 3, ==, 0);
    qtest_quit(s);
}

static void test_generic_isa_resources(void)
{
    QTestState *s = qtest_init("-M pc -nodefaults -audiodev none,id=snd "
                               "-device sb16-generic,id=card,bus=isa.0,"
                               "audiodev=snd,irq=5,dma=1,dma16=5,"
                               "isa-slot-width=16");
    g_autofree char *tree = qtest_hmp(s, "info qtree");

    g_assert_nonnull(strstr(tree, "bus: isa.0"));
    g_assert_nonnull(strstr(tree, "dev: sb16-generic,"));
    g_assert_true(qtest_qom_get_bool(s, "/machine/peripheral/card",
                                     "realized"));
    g_assert_cmphex(mixer_read(s, 0x220, 0x80), ==, 2);
    g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x22);

    /* Driver probes must not advertise resources that are not wired. */
    mixer_write(s, 0x220, 0x80, 4);
    mixer_write(s, 0x220, 0x81, 0x48);
    g_assert_cmphex(mixer_read(s, 0x220, 0x80), ==, 2);
    g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x22);

    mixer_write(s, 0x220, 0, 0);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    g_assert_cmphex(mixer_read(s, 0x220, 0x80), ==, 2);
    g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x22);
    qtest_quit(s);
}

static void test_ct1740_invalid(gconstpointer data)
{
    const char *properties = data;

    if (g_test_subprocess()) {
        QTestState *s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                                   "-device sb16-ct1740,audiodev=snd,%s", properties);
        qtest_quit(s);
        return;
    }
    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*sb16: CT1740*");
}

static void test_ct1740_dma_conflict(gconstpointer data)
{
    bool high = GPOINTER_TO_INT(data);

    if (g_test_subprocess()) {
        QTestState *s = qtest_initf(
            "-M pc -nodefaults -audiodev none,id=snd "
            "-audiodev none,id=snd2 "
            "-device sb16-ct1740,audiodev=snd,gameport=off,mpu-iobase=0x300 "
            "-device sb16-ct1740,audiodev=snd2,gameport=off,mpu-iobase=0x330,"
            "iobase=0x240,irq=7,dma=%u,dma16=%u",
            high ? 3 : 1, high ? 5 : 7);
        qtest_quit(s);
        return;
    }
    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*sb16: CT1740 ISA DMA channels*unavailable*");
}

static void test_generic_dma_conflict(gconstpointer data)
{
    bool high = GPOINTER_TO_INT(data);

    if (g_test_subprocess()) {
        QTestState *s = qtest_initf(
            "-M pc -nodefaults -audiodev none,id=snd "
            "-audiodev none,id=snd2 "
            "-device sb16-generic,audiodev=snd,gameport=off "
            "-device sb16-generic,audiodev=snd2,gameport=off,"
            "iobase=0x240,irq=7,dma=%u,dma16=%u",
            high ? 3 : 1, high ? 5 : 7);
        qtest_quit(s);
        return;
    }
    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*sb16: generic ISA DMA channels*unavailable*");
}

static void test_generic_io_conflict(gconstpointer data)
{
    unsigned int base = GPOINTER_TO_UINT(data);

    if (g_test_subprocess()) {
        QTestState *s = qtest_initf(
            "-M pc -nodefaults -audiodev none,id=snd "
            "-audiodev none,id=snd2 "
            "-device sb16-generic,audiodev=snd,gameport=off "
            "-device sb16-generic,audiodev=snd2,gameport=off,"
            "iobase=0x%x,irq=7,dma=3,dma16=7", base);
        qtest_quit(s);
        return;
    }
    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*sb16*ISA I/O range*overlaps*");
}

static void test_generic_io_bounds(gconstpointer data)
{
    unsigned int base = GPOINTER_TO_UINT(data);

    if (g_test_subprocess()) {
        QTestState *s = qtest_initf(
            "-M pc -nodefaults -audiodev none,id=snd "
            "-device sb16-generic,audiodev=snd,gameport=off,iobase=0x%x",
            base);
        qtest_quit(s);
        return;
    }
    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*sb16*invalid ISA I/O*");
}

static void test_generic_invalid_slot(void)
{
    if (g_test_subprocess()) {
        QTestState *s = qtest_init("-M pc -nodefaults -audiodev none,id=snd "
                                  "-device sb16-generic,audiodev=snd,"
                                  "isa-slot-width=8");
        qtest_quit(s);
        return;
    }
    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*sb16: generic requires a 16-bit ISA slot*");
}

static void test_generic_invalid_irq(void)
{
    if (g_test_subprocess()) {
        QTestState *s = qtest_init("-M pc -nodefaults -audiodev none,id=snd "
                                  "-device sb16-generic,audiodev=snd,irq=16");
        qtest_quit(s);
        return;
    }
    g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
    g_test_trap_assert_failed();
    g_test_trap_assert_stderr("*sb16: generic has no ISA IRQ 16 route*");
}

static void test_ct2230_resources(void)
{
    QTestState *s = qtest_init(
        "-M pc -nodefaults -audiodev none,id=snd "
        "-audiodev none,id=snd2 "
        "-device sb16-ct2230,id=card,audiodev=snd,gameport=off,mpu-iobase=0x300 "
        "-device sb16-ct2230,audiodev=snd2,gameport=off,mpu-iobase=0x330,"
        "iobase=0x240,irq=7,dma=3,dma16=7");

    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);
    qtest_outb(s, 0x22c, 0xe1);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 4);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 13);

    /* Move both channels, then prove the released pair is reusable. */
    mixer_write(s, 0x220, 0x81, 0x41);
    g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x41);
    mixer_write(s, 0x240, 0x81, 0x22);
    g_assert_cmphex(mixer_read(s, 0x240, 0x81), ==, 0x22);
    /* Low channel free, high channel owned: reject the whole write. */
    mixer_write(s, 0x220, 0x81, 0x28);
    g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x41);
    mixer_write(s, 0x220, 0x81, 0x43);
    mixer_write(s, 0x220, 0x81, 0x01);
    g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x41);

    mixer_write(s, 0x220, 0x80, 4); /* IRQ7 belongs to the second card. */
    g_assert_cmphex(mixer_read(s, 0x220, 0x80), ==, 2);
    mixer_write(s, 0x220, 0x80, 8);
    g_assert_cmphex(mixer_read(s, 0x220, 0x80), ==, 8);
    mixer_write(s, 0x220, 0x80, 3);
    g_assert_cmphex(mixer_read(s, 0x220, 0x80), ==, 8);

    /* Pending completion IRQ blocks resource changes. */
    qtest_outb(s, 0x22c, 0xf2);
    g_assert_cmphex(mixer_read(s, 0x220, 0x82) & 1, ==, 1);
    mixer_write(s, 0x220, 0x80, 2);
    g_assert_cmphex(mixer_read(s, 0x220, 0x80), ==, 8);
    qtest_inb(s, 0x22e);
    mixer_write(s, 0x220, 0, 0);
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(mixer_read(s, 0x220, 0x80), ==, 8);
    g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x41);
    qtest_system_reset(s);
    g_assert_cmphex(mixer_read(s, 0x220, 0x80), ==, 8);
    g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x41);
    qtest_quit(s);
}

static void test_ct2230_reassigned_wiring(void)
{
    QTestState *s = qtest_init("-M pc,chipset-controllers=on -nodefaults "
                               "-audiodev none,id=snd "
                               "-device sb16-ct2230,audiodev=snd");

    qtest_irq_intercept_in(s, "ioapic");
    qtest_outb(s, 0x226, 1);
    qtest_outb(s, 0x226, 0);
    g_assert_cmphex(qtest_inb(s, 0x22a), ==, 0xaa);

    /* An unfinished timed DSP command still owns its IRQ route. */
    qtest_outb(s, 0x22c, 0x41);
    qtest_outb(s, 0x22c, 0x27);
    qtest_outb(s, 0x22c, 0x10); /* 10000 Hz */
    qtest_outb(s, 0x22c, 0x80);
    qtest_outb(s, 0x22c, 0xe7);
    qtest_outb(s, 0x22c, 0x03); /* 1000 sample periods */
    mixer_write(s, 0x220, 0x80, 8);
    mixer_write(s, 0x220, 0x81, 0x48);
    g_assert_cmphex(mixer_read(s, 0x220, 0x80), ==, 2);
    g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x22);
    qtest_clock_step(s, 100000000);
    g_assert_true(qtest_get_irq(s, 5));
    g_assert_false(qtest_get_irq(s, 10));
    mixer_write(s, 0x220, 0x80, 8);
    g_assert_cmphex(mixer_read(s, 0x220, 0x80), ==, 2);
    qtest_inb(s, 0x22e);
    g_assert_false(qtest_get_irq(s, 5));

    /* A masked pending DMA6 request prevents the two-channel move. */
    qtest_outb(s, 0xd4, 6);
    qtest_outb(s, 0xd2, 6);
    mixer_write(s, 0x220, 0x81, 0x48);
    g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x22);
    qtest_outb(s, 0xd2, 2);

    mixer_write(s, 0x220, 0x80, 8);
    mixer_write(s, 0x220, 0x81, 0x48);
    g_assert_cmphex(mixer_read(s, 0x220, 0x80), ==, 8);
    g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x48);
    qtest_outb(s, 0x22c, 0xf2);
    g_assert_false(qtest_get_irq(s, 5));
    g_assert_true(qtest_get_irq(s, 10));
    qtest_inb(s, 0x22e);
    g_assert_false(qtest_get_irq(s, 10));

    /* Exercise the moved low DMA callback, not just its mixer readback. */
    qtest_outb(s, 0xd6, 0xc0);
    qtest_outb(s, 0xd4, 0);
    qtest_outb(s, 0x0a, 7);
    qtest_outb(s, 0x0c, 0);
    qtest_outb(s, 0x06, 0x00);
    qtest_outb(s, 0x06, 0x10);
    qtest_outb(s, 0x07, 0);
    qtest_outb(s, 0x07, 0);
    qtest_outb(s, 0x82, 0);
    qtest_outb(s, 0x0b, 0x47);
    qtest_inb(s, 0x08);
    qtest_writeb(s, 0x1000, 0x11);
    qtest_writeb(s, 0x1001, 0x77);
    dma_id_send(s, false, 0);
    g_assert_cmphex(qtest_inb(s, 0x08) & 0xa0, ==, 0x80);
    mixer_write(s, 0x220, 0x81, 0x22);
    g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x48);
    qtest_outb(s, 0x0a, 3);
    qtest_clock_step(s, 10000000);
    g_assert_cmphex(qtest_readb(s, 0x1000), ==, 0x40);
    g_assert_cmphex(qtest_readb(s, 0x1001), ==, 0x77);
    g_assert_cmphex(qtest_inb(s, 0x08) & 0x88, ==, 8);

    /* The original pair can be reclaimed after the request completes. */
    mixer_write(s, 0x220, 0x81, 0x22);
    g_assert_cmphex(mixer_read(s, 0x220, 0x81), ==, 0x22);
    qtest_quit(s);
}

static void test_sb16_pcspk(gconstpointer opaque)
{
    const char *board = opaque;
    QTestState *s = qtest_initf("-M pc -nodefaults -audiodev none,id=snd "
                               "-device %s,audiodev=snd,pcspk-in=on", board);

    mixer_write(s, 0x220, 0x3b, 0xc0);
    g_assert_cmphex(mixer_read(s, 0x220, 0x3b), ==, 0xc0);
    qtest_outb(s, 0x43, 0xb6); /* Channel 2, mode 3, low/high. */
    qtest_outb(s, 0x42, 0xa9);
    qtest_outb(s, 0x42, 0x04);
    qtest_outb(s, 0x61, 3);
    qtest_clock_step(s, 20000000);
    g_assert_cmphex(qtest_inb(s, 0x61) & 3, ==, 3);
    qtest_outb(s, 0x22c, 0xd3);
    g_assert_cmphex(qtest_inb(s, 0x61) & 3, ==, 3);
    qtest_outb(s, 0x61, 0);
    qtest_system_reset(s);
    g_assert_cmphex(mixer_read(s, 0x220, 0x3b), ==, 0);
    g_assert_cmphex(qtest_inb(s, 0x61) & 2, ==, 0);
    qtest_quit(s);
}

static void test_aic6360_probe(gconstpointer data)
{
    bool alternate = GPOINTER_TO_UINT(data);
    unsigned int base = alternate ? 0x140 : 0x340;
    unsigned int irq = alternate ? 10 : 11;
    QTestState *s = qtest_initf("-M pc,chipset-controllers=on -nodefaults "
                               "-audiodev none,id=snd "
                               "-device sb16-ct1770,audiodev=snd "
                               "-device aic6360-isa,iobase=0x%x,irq=%u",
                               base, irq);

    qtest_irq_intercept_in(s, "ioapic");
    g_assert_cmphex(qtest_inb(s, base + 0x1c), ==, 1);
    qtest_outb(s, base + 0x1c, 0xff);
    g_assert_cmphex(qtest_inb(s, base + 0x1c), ==, 1);

    /* Legacy driver stack test, followed by native 32-byte mode. */
    for (unsigned int mode = 0; mode < 2; mode++) {
        unsigned int ctrl = mode ? 0x40 : 0;
        unsigned int count = mode ? 32 : 16;

        qtest_outb(s, base + 0x13, ctrl);
        for (unsigned int i = 0; i < count; i++) {
            qtest_outb(s, base + 0x1d, 0xa0 + i);
        }
        qtest_outb(s, base + 0x13, ctrl);
        for (unsigned int i = 0; i < count; i++) {
            g_assert_cmphex(qtest_inb(s, base + 0x1d), ==, 0xa0 + i);
        }
        g_assert_cmphex(qtest_inb(s, base + 0x1d), ==, 0xa0);
    }
    qtest_outb(s, base + 0x13, 0x50);
    g_assert_cmphex(qtest_inb(s, base + 0x13), ==, 0x40);
    g_assert_cmphex(qtest_inb(s, base + 0x1d), ==, 0xb0);

    qtest_outb(s, base + 0x12, 1);
    g_assert_false(qtest_get_irq(s, irq));
    g_assert_cmphex(qtest_inb(s, base + 0x14) & 0x20, ==, 0x20);
    qtest_outb(s, base + 0x12, 5);
    g_assert_true(qtest_get_irq(s, irq));
    g_assert_false(qtest_get_irq(s, 5));
    qtest_outb(s, 0x22c, 0xf2);
    g_assert_true(qtest_get_irq(s, 5));
    qtest_outb(s, base + 0x12, 4);
    g_assert_false(qtest_get_irq(s, irq));
    g_assert_true(qtest_get_irq(s, 5));
    qtest_inb(s, 0x22e);
    g_assert_false(qtest_get_irq(s, 5));

    qtest_outb(s, base + 0x12, 7);
    g_assert_cmphex(qtest_inb(s, base + 0x12), ==, 5);
    qtest_system_reset(s);
    g_assert_false(qtest_get_irq(s, irq));
    g_assert_cmphex(qtest_inb(s, base + 0x12), ==, 0);
    g_assert_cmphex(qtest_inb(s, base + 0x13), ==, 0);
    g_assert_cmphex(qtest_inb(s, base + 0x1d), ==, 0);
    qtest_quit(s);
}

static void test_aic6360_selection(void)
{
    QTestState *s = qtest_init("-M pc,chipset-controllers=on -nodefaults "
                               "-device aic6360-isa");

    qtest_irq_intercept_in(s, "ioapic");
    qtest_outb(s, 0x345, 0x72);
    for (unsigned int code = 0; code < 4; code++) {
        int64_t ns = (256LL >> code) * 1000000;

        qtest_outb(s, 0x342, 4 | (code << 3));
        qtest_outb(s, 0x350, 0x10);
        qtest_outb(s, 0x351, 0);
        qtest_outb(s, 0x352, 4);
        qtest_outb(s, 0x340, 0x48);
        g_assert_cmphex(qtest_inb(s, 0x34b), ==, 0x10);
        g_assert_cmphex(qtest_inb(s, 0x343), ==, 0x18);
        g_assert_cmphex(qtest_inb(s, 0x347), ==, 0x84);
        qtest_outb(s, 0x345, 0x73);
        g_assert_cmphex(qtest_inb(s, 0x347), ==, 0x84);
        qtest_outb(s, 0x345, 0x72);
        g_assert_true(qtest_get_irq(s, 11));
        qtest_outb(s, 0x340, 0);
        qtest_outb(s, 0x350, 0);
        g_assert_false(qtest_get_irq(s, 11));
        qtest_clock_step(s, ns - 1000);
        g_assert_cmphex(qtest_inb(s, 0x34c) & 0x80, ==, 0);
        qtest_clock_step(s, 1000);
        g_assert_cmphex(qtest_inb(s, 0x34b), ==, 0);
        g_assert_cmphex(qtest_inb(s, 0x34c), ==, 0x88);
        g_assert_cmphex(qtest_inb(s, 0x343), ==, 0);
        g_assert_false(qtest_get_irq(s, 11));

        /* The latched timeout is visible before it is unmasked. */
        qtest_outb(s, 0x351, 0x88);
        g_assert_true(qtest_get_irq(s, 11));
        qtest_outb(s, 0x352, 0);
        g_assert_false(qtest_get_irq(s, 11));
        g_assert_cmphex(qtest_inb(s, 0x354) & 0x20, ==, 0x20);
        qtest_outb(s, 0x352, 5);
        qtest_outb(s, 0x34c, 0x80);
        g_assert_true(qtest_get_irq(s, 11));
        qtest_outb(s, 0x34c, 8);
        g_assert_true(qtest_get_irq(s, 11));
        qtest_outb(s, 0x352, 4);
        g_assert_false(qtest_get_irq(s, 11));
    }

    qtest_outb(s, 0x348, 0x56);
    qtest_outb(s, 0x349, 0x34);
    qtest_outb(s, 0x34a, 0x12);
    g_assert_cmphex(qtest_inb(s, 0x348), ==, 0x56);
    g_assert_cmphex(qtest_inb(s, 0x349), ==, 0x34);
    g_assert_cmphex(qtest_inb(s, 0x34a), ==, 0x12);
    qtest_outb(s, 0x341, 0x30);
    g_assert_cmphex(qtest_inb(s, 0x341), ==, 0x20);
    g_assert_cmphex(qtest_inb(s, 0x348), ==, 0);
    g_assert_cmphex(qtest_inb(s, 0x349), ==, 0);
    g_assert_cmphex(qtest_inb(s, 0x34a), ==, 0);

    qtest_outb(s, 0x342, 0);
    qtest_outb(s, 0x340, 0x40);
    qtest_clock_step(s, 300000000);
    g_assert_cmphex(qtest_inb(s, 0x34b), ==, 0x10);
    g_assert_cmphex(qtest_inb(s, 0x34c), ==, 0);
    qtest_outb(s, 0x34b, 0x10);
    g_assert_cmphex(qtest_inb(s, 0x34b), ==, 0);
    qtest_outb(s, 0x34c, 8);

    /* Reset must cancel a pending deadline without a stale timeout. */
    qtest_outb(s, 0x342, 4);
    qtest_outb(s, 0x340, 0x40);
    qtest_outb(s, 0x340, 1);
    g_assert_cmphex(qtest_inb(s, 0x34c), ==, 0x20);
    qtest_outb(s, 0x340, 0);
    qtest_outb(s, 0x34c, 0x20);
    qtest_clock_step(s, 300000000);
    g_assert_cmphex(qtest_inb(s, 0x34c), ==, 0);
    qtest_outb(s, 0x340, 0x40);
    qtest_system_reset(s);
    qtest_clock_step(s, 300000000);
    g_assert_cmphex(qtest_inb(s, 0x34b), ==, 0);
    g_assert_cmphex(qtest_inb(s, 0x34c), ==, 0);
    g_assert_false(qtest_get_irq(s, 11));
    qtest_quit(s);
}

static void test_aic6360_connected_target(void)
{
    QTestState *s = qtest_init("-M pc,chipset-controllers=on -nodefaults "
                              "-device aic6360-isa,id=hba "
                              "-drive if=none,id=cd,file=null-co://,"
                              "format=raw,readonly=on "
                              "-device scsi-cd,bus=hba.0,drive=cd,"
                              "scsi-id=2,lun=0");

    qtest_irq_intercept_in(s, "ioapic");
    qtest_outb(s, 0x345, 0x72);
    qtest_outb(s, 0x342, 4);
    qtest_outb(s, 0x350, 0x40);
    qtest_outb(s, 0x352, 4);
    qtest_outb(s, 0x340, 0x48);
    g_assert_cmphex(qtest_inb(s, 0x34b), ==, 0x40);
    g_assert_cmphex(qtest_inb(s, 0x343), ==, 0x14);
    g_assert_true(qtest_get_irq(s, 11));
    qtest_clock_step(s, 300000000);
    g_assert_cmphex(qtest_inb(s, 0x34c), ==, 0);
    qtest_outb(s, 0x34b, 0x40);
    g_assert_false(qtest_get_irq(s, 11));
    g_assert_cmphex(qtest_inb(s, 0x343), ==, 0x14);
    qtest_outb(s, 0x34c, 0x40);
    g_assert_cmphex(qtest_inb(s, 0x343), ==, 4);
    qtest_outb(s, 0x343, 0x90);
    g_assert_cmphex(qtest_inb(s, 0x343), ==, 0x14);
    qtest_outb(s, 0x346, 0x12);
    g_assert_cmphex(qtest_inb(s, 0x346), ==, 0x12);
    g_assert_cmphex(qtest_inb(s, 0x347), ==, 0);
    g_assert_cmphex(qtest_inb(s, 0x348), ==, 0);

    /* Reset releases BSY, cancels selection and resets the child bus. */
    qtest_outb(s, 0x340, 1);
    g_assert_cmphex(qtest_inb(s, 0x343), ==, 0);
    g_assert_cmphex(qtest_inb(s, 0x346), ==, 0);
    g_assert_cmphex(qtest_inb(s, 0x34c), ==, 0x20);
    qtest_outb(s, 0x340, 0);
    qtest_outb(s, 0x34c, 0x20);

    /* Another ID on the same cable is still absent. */
    qtest_outb(s, 0x345, 0x73);
    qtest_outb(s, 0x340, 0x40);
    g_assert_cmphex(qtest_inb(s, 0x34b), ==, 0x10);
    qtest_clock_step(s, 256000000);
    g_assert_cmphex(qtest_inb(s, 0x34c), ==, 0x88);
    qtest_quit(s);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (qtest_has_machine("pc") && qtest_has_device("aic6360-isa")) {
        qtest_add_func("/aic6360/selection", test_aic6360_selection);
        if (qtest_has_device("scsi-cd")) {
            qtest_add_func("/aic6360/connected-target",
                           test_aic6360_connected_target);
        }
    }
    if (qtest_has_machine("pc") && qtest_has_device("aic6360-isa") &&
        qtest_has_device("sb16-ct1770")) {
        qtest_add_data_func("/aic6360/default", GUINT_TO_POINTER(0),
                            test_aic6360_probe);
        qtest_add_data_func("/aic6360/alternate", GUINT_TO_POINTER(1),
                            test_aic6360_probe);
    }
    if (qtest_has_machine("pc")) {
        for (size_t i = 0; i < ARRAY_SIZE(chipset_probes); i++) {
            if (qtest_has_device(chipset_probes[i].type)) {
                g_autofree char *path = g_strdup_printf("/%s/chipset",
                                                       chipset_probes[i].type);
                qtest_add_data_func(path, &chipset_probes[i],
                                    test_sb16_chipset);
            }
        }
    }
    if (qtest_has_machine("pc") && qtest_has_device("sb16-ct2230")) {
        qtest_add_func("/ct2230/resources", test_ct2230_resources);
        qtest_add_func("/ct2230/reassigned-wiring",
                       test_ct2230_reassigned_wiring);
        qtest_add_data_func("/ct2230/pcspk", "sb16-ct2230", test_sb16_pcspk);
    }
    if (qtest_has_machine("pc") && qtest_has_device("sb16-ct1740")) {
        qtest_add_data_func("/ct1740/default", GUINT_TO_POINTER(0),
                            test_ct1740_probe);
        qtest_add_data_func("/ct1740/alternate", GUINT_TO_POINTER(1),
                            test_ct1740_probe);
        qtest_add_func("/ct1740/no-csp", test_ct1740_no_csp);
        qtest_add_data_func("/ct1740/machine-reset", "sb16-ct1740",
                            test_sb16_machine_reset);
        qtest_add_func("/ct1740/alias", test_ct1740_alias);
        qtest_add_func("/ct1740/direct-adc", test_ct1740_direct_adc);
        qtest_add_data_func("/ct1740/pcspk", "sb16-ct1740", test_sb16_pcspk);
        qtest_add_func("/ct1747/port-timers", test_ct1747_probe);
        qtest_add_data_func("/ct1740/adc/pcm8-unsigned", GUINT_TO_POINTER(0),
                            test_ct1740_adc_dma);
        qtest_add_data_func("/ct1740/adc/pcm16-signed-stereo", GUINT_TO_POINTER(7),
                            test_ct1740_adc_dma);
        qtest_add_data_func("/ct1740/adc/pcm8-signed-auto", GUINT_TO_POINTER(10),
                            test_ct1740_adc_dma);
        qtest_add_data_func("/ct1740/adc/pcm16-unsigned-auto", GUINT_TO_POINTER(13),
                            test_ct1740_adc_dma);
        qtest_add_data_func("/ct1740/adc/legacy-single", GUINT_TO_POINTER(16),
                            test_ct1740_adc_dma);
        qtest_add_data_func("/ct1740/adc/legacy-auto", GUINT_TO_POINTER(24),
                            test_ct1740_adc_dma);
        qtest_add_func("/ct1740/speaker-softclip", test_ct1740_speaker_softclip);
        qtest_add_data_func("/ct1740/firmware/8052", "intel-8052",
                            test_ct1740_firmware);
        qtest_add_data_func("/ct1740/firmware/80c52", "intel-80c52",
                            test_ct1740_firmware);
        qtest_add_func("/ct1740/firmware/external",
                       test_ct1740_external_firmware);
        qtest_add_func("/ct1740/firmware/dac-pause",
                       test_ct1740_firmware_dac_pause);
        qtest_add_data_func("/ct1740/firmware/wave-output",
                            GUINT_TO_POINTER(0), test_ct1740_firmware_wave);
        qtest_add_data_func("/ct1740/firmware/direct-dac-wave",
                            GUINT_TO_POINTER(1), test_ct1740_firmware_wave);
        qtest_add_data_func("/ct1740/dma/identification", GUINT_TO_POINTER(0),
                            test_ct1740_dma_id);
        qtest_add_data_func("/ct1740/firmware/dma-identification",
                            GUINT_TO_POINTER(1), test_ct1740_dma_id);
        qtest_add_data_func("/ct1740/firmware/pcm8",
                            GUINT_TO_POINTER(8), test_ct1740_dma_terminal_count);
        qtest_add_data_func("/ct1740/firmware/pcm16",
                            GUINT_TO_POINTER(9), test_ct1740_dma_terminal_count);
        qtest_add_data_func("/ct1740/firmware/pcm8-auto",
                            GUINT_TO_POINTER(14), test_ct1740_dma_terminal_count);
        qtest_add_data_func("/ct1740/firmware/pcm16-auto",
                            GUINT_TO_POINTER(15), test_ct1740_dma_terminal_count);
        qtest_add_data_func("/ct1740/dma/8-bit-terminal-count",
                            GUINT_TO_POINTER(0), test_ct1740_dma_terminal_count);
        qtest_add_data_func("/ct1740/dma/16-bit-terminal-count",
                            GUINT_TO_POINTER(1), test_ct1740_dma_terminal_count);
        qtest_add_data_func("/ct1740/dma/8-bit-auto-reload",
                            GUINT_TO_POINTER(2), test_ct1740_dma_terminal_count);
        qtest_add_data_func("/ct1740/dma/16-bit-auto-reload",
                            GUINT_TO_POINTER(3), test_ct1740_dma_terminal_count);
        qtest_add_data_func("/ct1740/dma/8-bit-continuous",
                            GUINT_TO_POINTER(6), test_ct1740_dma_terminal_count);
        qtest_add_data_func("/ct1740/dma/16-bit-continuous",
                            GUINT_TO_POINTER(7), test_ct1740_dma_terminal_count);
        qtest_add_data_func("/ct1740/no-emu8000", "sb16-ct1740",
                            test_sb16_no_emu8000);
        qtest_add_data_func("/ct1740/invalid-slot-width", "isa-slot-width=8",
                            test_ct1740_invalid);
        qtest_add_data_func("/ct1740/dma-conflict/low", GINT_TO_POINTER(0),
                            test_ct1740_dma_conflict);
        qtest_add_data_func("/ct1740/dma-conflict/high", GINT_TO_POINTER(1),
                            test_ct1740_dma_conflict);
        qtest_add_data_func("/ct1740/invalid-base", "iobase=0x230",
                            test_ct1740_invalid);
        qtest_add_data_func("/ct1740/invalid-irq", "irq=3",
                            test_ct1740_invalid);
        qtest_add_data_func("/ct1740/invalid-dma", "dma=2",
                            test_ct1740_invalid);
        qtest_add_data_func("/ct1740/invalid-hdma", "dma16=1",
                            test_ct1740_invalid);
        qtest_add_data_func("/ct1740/invalid-version", "version=0x040d",
                            test_ct1740_invalid);
        qtest_add_data_func("/ct1740/invalid-midi-base", "mpu-iobase=0x310",
                            test_ct1740_invalid);
    }
    if (qtest_has_machine("pc") && qtest_has_device("sb16-generic")) {
        qtest_add_func("/sb16-generic/isa-resources", test_generic_isa_resources);
        qtest_add_func("/sb16-generic/probe-command-stream",
                       test_generic_probe_command_stream);
        qtest_add_func("/sb16-generic/irq-ack", test_generic_irq_ack);
        qtest_add_data_func("/sb16-generic/dma-conflict/low",
                            GINT_TO_POINTER(0), test_generic_dma_conflict);
        qtest_add_data_func("/sb16-generic/dma-conflict/high",
                            GINT_TO_POINTER(1), test_generic_dma_conflict);
        qtest_add_func("/sb16-generic/invalid-irq", test_generic_invalid_irq);
        qtest_add_func("/sb16-generic/invalid-slot", test_generic_invalid_slot);
        qtest_add_data_func("/sb16-generic/io-conflict/same-base",
                            GUINT_TO_POINTER(0x220), test_generic_io_conflict);
        qtest_add_data_func("/sb16-generic/io-conflict/partial",
                            GUINT_TO_POINTER(0x222), test_generic_io_conflict);
        qtest_add_data_func("/sb16-generic/io-bounds/truncated-base",
                            GUINT_TO_POINTER(0x10220), test_generic_io_bounds);
        qtest_add_data_func("/sb16-generic/io-bounds/end-overflow",
                            GUINT_TO_POINTER(0xfff1), test_generic_io_bounds);
        qtest_add_data_func("/sb16-generic/machine-reset", "sb16-generic",
                            test_sb16_machine_reset);
        qtest_add_data_func("/sb16-generic/no-emu8000", "sb16-generic",
                            test_sb16_no_emu8000);
    }
    if (qtest_has_machine("pc")) {
        if (qtest_has_device("sb16-ct1730")) {
            qtest_add_data_func("/ct1730/ct1745-mixer", "sb16-ct1730",
                                test_ct1745_mixer);
            qtest_add_data_func("/ct1730/ct1741-commands", "sb16-ct1730",
                                test_ct1741_commands);
            qtest_add_data_func("/ct1730/ct1741-dac-pause", "sb16-ct1730",
                                test_ct1741_dac_pause);
            qtest_add_func("/ct1730/ct1741-dma-width",
                           test_ct1741_dma_width);
        }
        if (qtest_has_device("sb16-ct1740")) {
            qtest_add_data_func("/ct1740/ct1745-mixer", "sb16-ct1740",
                                test_ct1745_mixer);
            qtest_add_data_func("/ct1740/ct1741-commands", "sb16-ct1740",
                                test_ct1741_commands);
            qtest_add_data_func("/ct1740/ct1741-dac-pause", "sb16-ct1740",
                                test_ct1741_dac_pause);
        }
        for (size_t i = 0; i < G_N_ELEMENTS(board_probes); i++) {
            if (qtest_has_device(board_probes[i].type)) {
                g_autofree char *path = g_strdup_printf("/sb16/%s/dsp-%u",
                                                       board_probes[i].type,
                                                       board_probes[i].minor);
                qtest_add_data_func(path, &board_probes[i],
                                    test_sb16_legacy_board);
            }
        }
    }
    return g_test_run();
}
