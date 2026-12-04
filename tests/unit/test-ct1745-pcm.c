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
    g_assert_cmpuint(ct1745_pcm_render(regs, &tone, 44100, u8, 3, false, false, false, false, out), ==, 12);
    g_assert_cmpint(sample(out), ==, -32768);
    g_assert_cmpint(sample(out + 2), ==, -32768);
    g_assert_cmpint(sample(out + 4), ==, 0);
    g_assert_cmpint(sample(out + 6), ==, 0);
    g_assert_cmpint(sample(out + 8), ==, 32512);
    g_assert_cmpint(sample(out + 10), ==, 32512);
    ct1745_pcm_render(regs, &tone, 44100, s8, 1, false, true, true, false, out);
    g_assert_cmpint(sample(out), ==, -32768);
    g_assert_cmpint(sample(out + 2), ==, 32512);
    ct1745_pcm_render(regs, &tone, 44100, s16, 1, true, true, true, false, out);
    g_assert_cmpint(sample(out), ==, -32768);
    g_assert_cmpint(sample(out + 2), ==, 32767);
    ct1745_pcm_render(regs, &tone, 44100, u16, 1, true, false, true, false, out);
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
    ct1745_pcm_render(regs, &tone, 44100, src, 1, true, true, false, false, out);
    /* Reset voice and master each attenuate by 14 dB. */
    g_assert_cmpint(sample(out), ==, 652);
    g_assert_cmpint(sample(out + 2), ==, 652);
    g_assert_true(ct1745_write(regs, 0x30, 0xf8));
    g_assert_true(ct1745_write(regs, 0x32, 0xf8));
    ct1745_pcm_render(regs, &tone, 44100, src, 1, true, true, false, false, out);
    g_assert_cmpint(sample(out), ==, 16384);
    g_assert_cmpint(sample(out + 2), ==, 652);
    g_assert_true(ct1745_write(regs, 0x41, 0xc0));
    ct1745_pcm_render(regs, &tone, 44100, src, 1, true, true, false, false, out);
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
    ct1745_pcm_render(regs, &tone, 44100, src, 512, true, true, false, false, out);
    g_assert_cmpint(sample(out + 511 * 4), ==, 2048);
    g_assert_cmpint(sample(out + 511 * 4 + 2), ==, 2048);

    /* DC approaches the bass shelf, only on the adjusted channel. */
    ct1745_write(regs, 0x46, 0xf0);
    ct1745_write(regs, 0x47, 0x00);
    tone = (CT1745ToneState) { 0 };
    ct1745_pcm_render(regs, &tone, 44100, src, 512, true, true, false, false, out);
    g_assert_cmpint(sample(out + 511 * 4), >, 10000);
    g_assert_cmpint(sample(out + 511 * 4 + 2), <, 420);
    g_assert_cmpint(sample(out + 511 * 4 + 2), >, 390);
    ct1745_pcm_render(regs, &split, 44100, src, 127, true, true, false, false, other);
    ct1745_pcm_render(regs, &split, 44100, src + 254, 385, true, true, false, false, other + 508);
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
    ct1745_pcm_render(regs, &tone, 44100, src, 512, true, true, false, false, out);
    g_assert_cmpint(sample(out + 511 * 4), >, 8000);
    g_assert_cmpint(sample(out + 511 * 4 + 2), <, 1000);
    g_assert_cmpint(sample(out + 511 * 4 + 2), >, 0);

    /* A sample-rate change discards stale filter history. */
    split = (CT1745ToneState) { 0 };
    ct1745_pcm_render(regs, &tone, 22050, src, 512, true, true, false, false, out);
    ct1745_pcm_render(regs, &split, 22050, src, 512, true, true, false, false, other);
    g_assert_cmpmem(out, sizeof(out), other, sizeof(other));
}

static void test_speaker_softclip(void)
{
    uint8_t regs[256] = { 0 }, src[4], out[4];
    CT1745ToneState tone = { 0 };
    int previous = 0;

    ct1745_reset(regs);
    memset(regs + 0x30, 0xf8, 4);
    /* Exhaustive positive S16 ramp with opposite-polarity stereo. */
    for (int i = 0; i <= 32767; i++) {
        int y;

        stw_le_p(src, i);
        stw_le_p(src + 2, (uint16_t)-i);
        ct1745_pcm_render(regs, &tone, 44100, src, 1, true, true, true,
                          true, out);
        y = sample(out);
        g_assert_cmpint(y, >=, previous);
        g_assert_cmpint(y, <=, i);
        g_assert_cmpint(sample(out + 2), ==, -y);
        if (i <= 24576) {
            g_assert_cmpint(y, ==, i);
        }
        previous = y;
    }
    g_assert_cmpint(previous, ==, 30720);

    /* Amplifier operates before conversion to S16, not after clipping. */
    ct1745_write(regs, 0x41, 0x40);
    stw_le_p(src, 18000);
    stw_le_p(src + 2, 1234);
    ct1745_pcm_render(regs, &tone, 44100, src, 1, true, true, true,
                      false, out);
    g_assert_cmpint(sample(out), ==, 32767);
    ct1745_pcm_render(regs, &tone, 44100, src, 1, true, true, true,
                      true, out);
    g_assert_cmpint(sample(out), ==, 31991);
    g_assert_cmpint(sample(out + 2), ==, 1234);

    ct1745_write(regs, 0x41, 0xc0);
    ct1745_write(regs, 0x42, 0xc0);
    stw_le_p(src, 32767);
    stw_le_p(src + 2, 0x8000);
    ct1745_pcm_render(regs, &tone, 44100, src, 1, true, true, true,
                      true, out);
    g_assert_cmpint(sample(out), ==, 32767);
    g_assert_cmpint(sample(out + 2), ==, -32767);
    memset(src, 0, sizeof(src));
    ct1745_pcm_render(regs, &tone, 44100, src, 1, true, true, true,
                      true, out);
    g_assert_cmpint(sample(out), ==, 0);
    g_assert_cmpint(sample(out + 2), ==, 0);
}

static void test_midi_return(void)
{
    uint8_t regs[256] = { 0 };
    int16_t pcm[] = { 16384, -16384, 0, 0 };

    ct1745_reset(regs);
    ct1745_midi_gain(regs, pcm, 2);
    g_assert_cmpint(pcm[0], ==, 652);
    g_assert_cmpint(pcm[1], ==, -652);
    g_assert_cmpint(pcm[2], ==, 0);
    g_assert_cmpint(pcm[3], ==, 0);

    /* Voice gain changes must not affect the daughterboard return. */
    ct1745_write(regs, 0x30, 0xf8);
    ct1745_write(regs, 0x34, 0xf8);
    ct1745_write(regs, 0x32, 0);
    ct1745_write(regs, 0x33, 0xf8);
    pcm[0] = 16384;
    pcm[1] = -16384;
    ct1745_midi_gain(regs, pcm, 1);
    g_assert_cmpint(pcm[0], ==, 16384);
    g_assert_cmpint(pcm[1], ==, -652);

    ct1745_write(regs, 0x41, 0xc0);
    ct1745_write(regs, 0x31, 0xf8);
    ct1745_write(regs, 0x35, 0xf8);
    ct1745_write(regs, 0x42, 0xc0);
    pcm[0] = 32767;
    pcm[1] = -32768;
    ct1745_midi_gain(regs, pcm, 1);
    g_assert_cmpint(pcm[0], ==, 32767);
    g_assert_cmpint(pcm[1], ==, -32768);
}

static void test_capture(void)
{
    uint8_t regs[256] = { 0 };
    CT1745Inputs inputs = {
        .mic = 100, .cd = { 200, -300 },
        .line = { 400, -500 }, .midi = { 600, -700 },
    };
    const int16_t sources[] = { 100, -300, 200, -500, 400, -700, 600 };
    int16_t out[2];

    ct1745_reset(regs);
    memset(regs + 0x34, 0xf8, 7);
    for (unsigned int mask = 0; mask < 128; mask++) {
        int sum = 0;

        for (size_t i = 0; i < ARRAY_SIZE(sources); i++) {
            if (mask & (1U << i)) {
                sum += sources[i];
            }
        }
        ct1745_write(regs, 0x3d, mask);
        ct1745_write(regs, 0x3e, 0x7f ^ mask);
        ct1745_capture(regs, &inputs, out);
        g_assert_cmpint(out[0], ==, sum);
        g_assert_cmpint(out[1], ==, -200 - sum);
    }

    /* Reverse stereo; output-stage controls must not affect the ADC. */
    ct1745_write(regs, 0x3d, 0x08);
    ct1745_write(regs, 0x3e, 0x10);
    ct1745_write(regs, 0x30, 0);
    ct1745_write(regs, 0x41, 0xc0);
    ct1745_capture(regs, &inputs, out);
    g_assert_cmpint(out[0], ==, -500);
    g_assert_cmpint(out[1], ==, 400);

    ct1745_write(regs, 0x3f, 0x40);
    ct1745_capture(regs, &inputs, out);
    g_assert_cmpint(out[0], ==, -997);
    g_assert_cmpint(out[1], ==, 400);

    /* Fixed +20 dB mic mode, distinct from unmodeled dynamic AGC. */
    ct1745_write(regs, 0x3f, 0);
    ct1745_write(regs, 0x3d, 1);
    ct1745_write(regs, 0x43, 1);
    ct1745_capture(regs, &inputs, out);
    g_assert_cmpint(out[0], ==, 1000);

    inputs.line[0] = 32767;
    inputs.line[1] = -32768;
    ct1745_write(regs, 0x3d, 0x10);
    ct1745_write(regs, 0x3e, 0x08);
    ct1745_write(regs, 0x3f, 0xc0);
    ct1745_write(regs, 0x40, 0xc0);
    ct1745_capture(regs, &inputs, out);
    g_assert_cmpint(out[0], ==, 32767);
    g_assert_cmpint(out[1], ==, -32768);
}

static void test_midi_capture_isolation(void)
{
    uint8_t regs[256] = { 0 };
    CT1745Inputs in = { .midi = { 8192, -4096 } };
    int16_t out[2];

    ct1745_reset(regs);
    ct1745_write(regs, 0x34, 0xf8);
    ct1745_write(regs, 0x35, 0xf8);
    ct1745_write(regs, 0x3d, 0x40);
    ct1745_write(regs, 0x3e, 0x20);
    ct1745_capture(regs, &in, out);
    g_assert_cmpint(out[0], ==, 8192);
    g_assert_cmpint(out[1], ==, -4096);

    /* Even minimum master/voice gain and maximum output gain
     * must not change the independently routed analog return. */
    ct1745_write(regs, 0x30, 0);
    ct1745_write(regs, 0x31, 0);
    ct1745_write(regs, 0x32, 0);
    ct1745_write(regs, 0x33, 0);
    ct1745_write(regs, 0x41, 0xc0);
    ct1745_write(regs, 0x42, 0xc0);
    ct1745_capture(regs, &in, out);
    g_assert_cmpint(out[0], ==, 8192);
    g_assert_cmpint(out[1], ==, -4096);

    ct1745_write(regs, 0x3d, 0x20);
    ct1745_write(regs, 0x3e, 0x40);
    ct1745_capture(regs, &in, out);
    g_assert_cmpint(out[0], ==, -4096);
    g_assert_cmpint(out[1], ==, 8192);
    ct1745_write(regs, 0x3d, 0);
    ct1745_write(regs, 0x3e, 0);
    ct1745_capture(regs, &in, out);
    g_assert_cmpint(out[0], ==, 0);
    g_assert_cmpint(out[1], ==, 0);
}

static void test_pcspk_gain(void)
{
    uint8_t regs[256] = { 0 };
    const uint8_t samples[] = { 160, 96, 128 };
    static const int expected[] = { 1031, 2057, 4105, 8192 };
    int16_t out[6];

    ct1745_reset(regs);
    ct1745_write(regs, 0x30, 0xf8);
    ct1745_write(regs, 0x31, 0xf8);
    for (unsigned int level = 0; level < 4; level++) {
        ct1745_write(regs, 0x3b, level << 6);
        ct1745_pcspk_render(regs, samples, 3, false, out);
        for (unsigned int ch = 0; ch < 2; ch++) {
            g_assert_cmpint(out[ch], ==, expected[level]);
            g_assert_cmpint(out[2 + ch], ==, -expected[level]);
            g_assert_cmpint(out[4 + ch], ==, 0);
        }
    }

    /* Independent master channels; voice and ADC do not gate PC speaker. */
    ct1745_write(regs, 0x31, 0);
    ct1745_write(regs, 0x32, 0);
    ct1745_write(regs, 0x33, 0);
    ct1745_write(regs, 0x3c, 0);
    ct1745_write(regs, 0x3d, 0x7f);
    ct1745_pcspk_render(regs, samples, 3, false, out);
    g_assert_cmpint(out[0], ==, 8192);
    g_assert_cmpint(out[1], ==, 6);
    ct1745_write(regs, 0x41, 0xc0);
    ct1745_pcspk_render(regs, samples, 3, false, out);
    g_assert_cmpint(out[0], ==, 32767);
    ct1745_pcspk_render(regs, samples, 3, true, out);
    g_assert_cmpint(out[0], ==, 32767);
    g_assert_cmpint(out[2], ==, -32767);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/ct1745/pcm/formats", test_formats);
    g_test_add_func("/ct1745/pcm/gain", test_gain);
    g_test_add_func("/ct1745/pcm/tone", test_tone);
    g_test_add_func("/ct1745/pcm/speaker-softclip", test_speaker_softclip);
    g_test_add_func("/ct1745/midi/return", test_midi_return);
    g_test_add_func("/ct1745/capture/routing", test_capture);
    g_test_add_func("/ct1745/pcspk/gain", test_pcspk_gain);
    g_test_add_func("/ct1745/capture/midi-isolation", test_midi_capture_isolation);
    return g_test_run();
}
