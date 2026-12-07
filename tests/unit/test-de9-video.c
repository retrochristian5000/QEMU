/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "hw/display/de9-video.h"

static void test_de9_profiles(void)
{
    static const struct {
        DE9VideoProfile profile;
        uint8_t map[6];
        uint8_t bits;
        uint16_t ground;
        bool negative_vsync;
    } cases[] = {
        { DE9_VIDEO_MDA, { 7, 6 }, 2, 0x003, true },
        { DE9_VIDEO_CGA, { 5, 4, 3, 6 }, 4, 0x003, false },
        { DE9_VIDEO_EGA_HIGH, { 5, 4, 3, 7, 6, 2 }, 6, 0x001, true },
    };

    for (unsigned i = 0; i < ARRAY_SIZE(cases); i++) {
        uint16_t driven = DE9_VIDEO_PIN(8) | DE9_VIDEO_PIN(9);

        for (unsigned bit = 0; bit < cases[i].bits; bit++) {
            driven |= DE9_VIDEO_PIN(cases[i].map[bit]);
        }
        for (unsigned pixel = 0; pixel < 256; pixel++) {
            for (unsigned sync = 0; sync < 4; sync++) {
                DE9VideoPins pins;
                uint16_t high = (sync & 1) ? DE9_VIDEO_PIN(8) : 0;
                bool vsync = !!(sync & 2) != cases[i].negative_vsync;

                if (vsync) {
                    high |= DE9_VIDEO_PIN(9);
                }
                for (unsigned bit = 0; bit < cases[i].bits; bit++) {
                    if (pixel & (1U << bit)) {
                        high |= DE9_VIDEO_PIN(cases[i].map[bit]);
                    }
                }
                g_assert_true(de9_video_drive(cases[i].profile, pixel,
                                             sync & 1, sync & 2, &pins));
                g_assert_cmphex(pins.driven, ==, driven);
                g_assert_cmphex(pins.high, ==, high);
                g_assert_cmphex(pins.ground, ==, cases[i].ground);
                g_assert_cmphex(pins.high & ~pins.driven, ==, 0);
                g_assert_cmphex(pins.driven & pins.ground, ==, 0);
            }
        }
    }
}

static void test_de9_invalid(void)
{
    DE9VideoPins pins = { .driven = 1, .high = 2, .ground = 3 };

    g_assert_false(de9_video_drive(DE9_VIDEO__MAX, 0, false, false, &pins));
    g_assert_false(de9_video_drive((DE9VideoProfile)-1, 0, false, false,
                                  &pins));
    g_assert_false(de9_video_drive(DE9_VIDEO_CGA, 0, false, false, NULL));
    g_assert_cmphex(pins.driven, ==, 1);
    g_assert_cmphex(pins.high, ==, 2);
    g_assert_cmphex(pins.ground, ==, 3);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/de9-video/profiles", test_de9_profiles);
    g_test_add_func("/de9-video/invalid", test_de9_invalid);
    return g_test_run();
}
