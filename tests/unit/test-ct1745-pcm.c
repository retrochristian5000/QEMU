/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "hw/audio/ct1745-mixer.h"

static int16_t sample(const uint8_t *p)
{
    return (int16_t)lduw_le_p(p);
}

static void test_formats(void)
{
    uint8_t regs[256] = { 0 };
    CT1745ToneState tone = { 0 };
    uint8_t out[16];
    const uint8_t u8[] = { 0, 128, 255 };
    const uint8_t s8[] = { 0x80, 0x7f };
    const uint8_t s16[] = { 0, 0x80, 0xff, 0x7f };
    const uint8_t u16[] = { 0, 0, 0xff, 0xff };

    ct1745_reset(regs);
    memset(regs + 0x30, 0xf8, 4);
    g_assert_cmpuint(ct1745_pcm_render(regs, &tone, 44100, u8, 3, false, false, false,
                                      out), ==, 12);
    g_assert_cmpint(sample(out), ==, -32768);
    g_assert_cmpint(sample(out + 2), ==, -32768);
    g_assert_cmpint(sample(out + 4), ==, 0);
    g_assert_cmpint(sample(out + 6), ==, 0);
    g_assert_cmpint(sample(out + 8), ==, 32512);
    g_assert_cmpint(sample(out + 10), ==, 32512);
    ct1745_pcm_render(regs, &tone, 44100, s8, 1, false, true, true, out);
    g_assert_cmpint(sample(out), ==, -32768);
    g_assert_cmpint(sample(out + 2), ==, 32512);
    ct1745_pcm_render(regs, &tone, 44100, s16, 1, true, true, true, out);
    g_assert_cmpint(sample(out), ==, -32768);
    g_assert_cmpint(sample(out + 2), ==, 32767);
    ct1745_pcm_render(regs, &tone, 44100, u16, 1, true, false, true, out);
    g_assert_cmpint(sample(out), ==, -32768);
    g_assert_cmpint(sample(out + 2), ==, 32767);
}

static void test_gain(void)
{
    uint8_t regs[256] = { 0 };
    CT1745ToneState tone = { 0 };
    uint8_t out[4];
    const uint8_t src[] = { 0x00, 0x40 };

    ct1745_reset(regs);
    ct1745_pcm_render(regs, &tone, 44100, src, 1, true, true, false, out);
    /* Reset voice and master each attenuate by 14 dB. */
    g_assert_cmpint(sample(out), ==, 652);
    g_assert_cmpint(sample(out + 2), ==, 652);
    g_assert_true(ct1745_write(regs, 0x30, 0xf8));
    g_assert_true(ct1745_write(regs, 0x32, 0xf8));
    ct1745_pcm_render(regs, &tone, 44100, src, 1, true, true, false, out);
    g_assert_cmpint(sample(out), ==, 16384);
    g_assert_cmpint(sample(out + 2), ==, 652);
    g_assert_true(ct1745_write(regs, 0x41, 0xc0));
    ct1745_pcm_render(regs, &tone, 44100, src, 1, true, true, false, out);
    g_assert_cmpint(sample(out), ==, 32767);
    g_assert_cmpint(sample(out + 2), ==, 652);
}

static void test_tone(void)
{
    uint8_t regs[256] = { 0 };
    CT1745ToneState tone = { 0 }, split = { 0 };
    uint8_t src[512 * 2], out[512 * 4], other[512 * 4];

    ct1745_reset(regs);
    memset(regs + 0x30, 0xf8, 4);
    for (size_t i = 0; i < 512; i++) {
        stw_le_p(src + i * 2, 2048);
    }
    /* Both neutral codes preserve the old exact PCM path. */
    ct1745_write(regs, 0x44, 0x70);
    ct1745_write(regs, 0x46, 0x70);
    ct1745_pcm_render(regs, &tone, 44100, src, 512, true, true, false, out);
    g_assert_cmpint(sample(out + 511 * 4), ==, 2048);
    g_assert_cmpint(sample(out + 511 * 4 + 2), ==, 2048);

    /* DC approaches the bass shelf, only on the adjusted channel. */
    ct1745_write(regs, 0x46, 0xf0);
    ct1745_write(regs, 0x47, 0x00);
    tone = (CT1745ToneState) { 0 };
    ct1745_pcm_render(regs, &tone, 44100, src, 512, true, true, false, out);
    g_assert_cmpint(sample(out + 511 * 4), >, 10000);
    g_assert_cmpint(sample(out + 511 * 4 + 2), <, 420);
    g_assert_cmpint(sample(out + 511 * 4 + 2), >, 390);
    ct1745_pcm_render(regs, &split, 44100, src, 127, true, true, false, other);
    ct1745_pcm_render(regs, &split, 44100, src + 254, 385, true, true, false,
                      other + 508);
    g_assert_cmpmem(out, sizeof(out), other, sizeof(other));

    /* Alternating samples exercise treble independently of bass. */
    ct1745_write(regs, 0x46, 0x80);
    ct1745_write(regs, 0x47, 0x80);
    ct1745_write(regs, 0x44, 0xf0);
    ct1745_write(regs, 0x45, 0x00);
    for (size_t i = 0; i < 512; i++) {
        stw_le_p(src + i * 2, i & 1 ? 2048 : (uint16_t)-2048);
    }
    tone = (CT1745ToneState) { 0 };
    ct1745_pcm_render(regs, &tone, 44100, src, 512, true, true, false, out);
    g_assert_cmpint(sample(out + 511 * 4), >, 8000);
    g_assert_cmpint(sample(out + 511 * 4 + 2), <, 1000);
    g_assert_cmpint(sample(out + 511 * 4 + 2), >, 0);

    /* A sample-rate change discards stale filter history. */
    split = (CT1745ToneState) { 0 };
    ct1745_pcm_render(regs, &tone, 22050, src, 512, true, true, false, out);
    ct1745_pcm_render(regs, &split, 22050, src, 512, true, true, false, other);
    g_assert_cmpmem(out, sizeof(out), other, sizeof(other));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/ct1745/pcm/formats", test_formats);
    g_test_add_func("/ct1745/pcm/gain", test_gain);
    g_test_add_func("/ct1745/pcm/tone", test_tone);
    return g_test_run();
}
