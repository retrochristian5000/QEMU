/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_DISPLAY_DE9_VIDEO_H
#define HW_DISPLAY_DE9_VIDEO_H

#include <stdbool.h>
#include <stdint.h>

/* IBM TTL direct-drive video profiles, not RS-232 or analog RGB. */
typedef enum DE9VideoProfile {
    DE9_VIDEO_MDA,
    DE9_VIDEO_CGA,
    DE9_VIDEO_EGA_HIGH,
    DE9_VIDEO__MAX,
} DE9VideoProfile;

#define DE9_VIDEO_PIN(n) (1U << ((n) - 1))

typedef struct DE9VideoPins {
    uint16_t driven;
    uint16_t high;
    uint16_t ground;
} DE9VideoPins;

/*
 * Input pixel bits: MDA video/intensity (0/1); CGA BGRI (0..3);
 * EGA primary BGR (0..2), secondary BGR (3..5).
 * Sync arguments are logical assertion, not electrical level.
 */
bool de9_video_drive(DE9VideoProfile profile, uint8_t pixel,
                     bool hsync, bool vsync, DE9VideoPins *pins);

#endif /* HW_DISPLAY_DE9_VIDEO_H */
