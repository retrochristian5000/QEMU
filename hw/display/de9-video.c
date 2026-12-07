/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "hw/display/de9-video.h"

/*
 * IBM MDA/CGA/EGA direct-drive pin assignments and sync polarities:
 * https://www.minuszerodegrees.net/mda_cga_ega/mda_cga_ega.htm
 */
bool de9_video_drive(DE9VideoProfile profile, uint8_t pixel,
                     bool hsync, bool vsync, DE9VideoPins *pins)
{
    static const uint8_t pixel_pins[][6] = {
        [DE9_VIDEO_MDA] = { 7, 6 },
        [DE9_VIDEO_CGA] = { 5, 4, 3, 6 },
        [DE9_VIDEO_EGA_HIGH] = { 5, 4, 3, 7, 6, 2 },
    };
    const uint8_t *map;
    DE9VideoPins out = {
        .driven = DE9_VIDEO_PIN(8) | DE9_VIDEO_PIN(9),
        .ground = DE9_VIDEO_PIN(1),
    };

    if (!pins || (unsigned)profile >= DE9_VIDEO__MAX) {
        return false;
    }
    if (profile != DE9_VIDEO_EGA_HIGH) {
        out.ground |= DE9_VIDEO_PIN(2);
        vsync = profile == DE9_VIDEO_MDA ? !vsync : vsync;
    } else {
        vsync = !vsync;
    }

    if (hsync) {
        out.high |= DE9_VIDEO_PIN(8);
    }
    if (vsync) {
        out.high |= DE9_VIDEO_PIN(9);
    }

    map = pixel_pins[profile];
    for (unsigned i = 0; i < ARRAY_SIZE(pixel_pins[0]) && map[i]; i++) {
        uint16_t pin = DE9_VIDEO_PIN(map[i]);

        out.driven |= pin;
        if (pixel & (1U << i)) {
            out.high |= pin;
        }
    }
    *pins = out;
    return true;
}
