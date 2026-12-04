/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_DISPLAY_CIRRUS_VGA_COPY_H
#define HW_DISPLAY_CIRRUS_VGA_COPY_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* GR30[0], GD5446 TRM 5.9: preserve the programmed byte direction. */
static inline bool cirrus_copy_rect(uint8_t *vram, uint32_t size,
                                    uint32_t dst, uint32_t src,
                                    int dp, int sp, int width, int height,
                                    bool backwards)
{
    int64_t pitch = backwards ? -(int64_t)dp : dp;
    int64_t span, d = dst, s = src;

    if (dp != sp || width <= 0 || height <= 0 || pitch < width) {
        return false;
    }
    span = (height - 1) * pitch + width;
    if (backwards) {
        d -= span - 1;
        s -= span - 1;
    }
    if (d < 0 || s < 0 || d + span > size || s + span > size) {
        return false;
    }
    /* A wrong-direction overlap must retain the scalar engine's behavior. */
    if (d < s + span && s < d + span &&
        (backwards ? d < s : d > s)) {
        return false;
    }
    if (pitch == width) {
        memmove(vram + d, vram + s, span);
    } else {
        d = (int64_t)dst - (backwards ? width - 1 : 0);
        s = (int64_t)src - (backwards ? width - 1 : 0);
        for (int y = 0; y < height; y++) {
            memmove(vram + d, vram + s, width);
            d += dp;
            s += sp;
        }
    }
    return true;
}

#endif
