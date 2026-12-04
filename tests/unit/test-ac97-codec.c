/*
 * AC'97/MC'97 shared codec register bounds regression.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/audio/ac97-codec.h"

static void test_le_register_bounds(void)
{
    uint8_t data[128] = { 0 };
    uint8_t expected[sizeof(data)] = { 0 };
    AC97Codec codec;
    const unsigned invalid[] = { 1, 127, 128, UINT_MAX - 1, UINT_MAX };

    ac97_codec_init_le_bytes(&codec, data, sizeof(data),
                             &ac97_codec_profile_mc97_modem, 0);
    ac97_codec_write_raw(&codec, 126, 0x1234);
    expected[126] = 0x34;
    expected[127] = 0x12;
    g_assert_cmphex(ac97_codec_read(&codec, 126), ==, 0x1234);

    for (unsigned i = 0; i < ARRAY_SIZE(invalid); i++) {
        unsigned reg = invalid[i];

        g_assert_cmphex(ac97_codec_read(&codec, reg), ==, 0xffff);
        ac97_codec_write_raw(&codec, reg, 0xffff);
        g_assert_cmpuint(ac97_codec_write(&codec, reg, 0xffff), ==, 0);
        g_assert_cmpmem(data, sizeof(data), expected, sizeof(expected));
    }

    for (size_t size = 0; size < 2; size++) {
        ac97_codec_init_le_bytes(&codec, data, size, NULL, 0);
        g_assert_cmphex(ac97_codec_read(&codec, 0), ==, 0xffff);
        ac97_codec_write_raw(&codec, 0, 0xffff);
        g_assert_cmpmem(data, sizeof(data), expected, sizeof(expected));
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/ac97/codec/le-register-bounds", test_le_register_bounds);
    return g_test_run();
}
