/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_SENSOR_SB600_FAN_H
#define HW_SENSOR_SB600_FAN_H

#include <stdbool.h>
#include <stdint.h>

/* AMD SB600 Register Reference Manual, rev. 3.03, Options_0 (PM 60h). */
#define SB600_PM_FAN_OPTIONS 0x60
#define SB600_TALERT_FAN_EN (1u << 0)
#define SB600_PROCHOT_FAN_EN (1u << 1)
#define SB600_FAN1_EN (1u << 2)
#define SB600_FAN2_EN (1u << 3)
#define SB600_FAN0_EN (1u << 6)

/* Return a mask of outputs selected by the pin multiplexer. */
static inline uint8_t sb600_fan_output_mask(uint8_t options)
{
    return ((options & SB600_FAN0_EN) >> 6) |
           ((options & SB600_FAN1_EN) >> 1) |
           ((options & SB600_FAN2_EN) >> 1);
}

/* Arguments are resolved assertions, not raw active-low pin levels. */
static inline bool sb600_fan_force_full(uint8_t options, bool talert,
                                       bool prochot)
{
    return (talert && (options & SB600_TALERT_FAN_EN)) ||
           (prochot && (options & SB600_PROCHOT_FAN_EN));
}

#endif
