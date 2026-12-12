/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_SENSOR_W83627HF_FAN_H
#define HW_SENSOR_W83627HF_FAN_H

/*
 * W83627HF/F preliminary datasheet, July 1999, rev. 0.53,
 * sections 11.4.1 and 11.7.12.
 * Divisor codes 0..7 represent 1..128.
 * The counter is inverse to speed; 0xff denotes no measurable speed.
 */
#define W83627HF_FAN_CLOCK 1350000U
#define W83627HF_FAN_TIMEOUT 0xff

static inline uint8_t w83627hf_fan_count(uint32_t rpm, unsigned div_code)
{
    uint64_t denominator;
    uint64_t count;

    if (!rpm || div_code > 7) {
        return W83627HF_FAN_TIMEOUT;
    }

    denominator = (uint64_t)rpm << div_code;
    /* Round to the nearest count; saturate at the counter timeout. */
    count = (W83627HF_FAN_CLOCK + denominator / 2) / denominator;
    if (count >= W83627HF_FAN_TIMEOUT) {
        return W83627HF_FAN_TIMEOUT;
    }
    return count ? count : 1;
}

/* A zero count is invalid; a timeout reports zero measurable RPM. */
static inline bool w83627hf_fan_rpm(uint8_t count, unsigned div_code,
                                   uint32_t *rpm)
{
    if (!count || div_code > 7) {
        return false;
    }
    *rpm = count == W83627HF_FAN_TIMEOUT ? 0 :
           W83627HF_FAN_CLOCK / ((uint32_t)count << div_code);
    return true;
}

/* A limit of all ones disables the fan-count alarm. */
static inline bool w83627hf_fan_below_limit(uint8_t count, uint8_t limit)
{
    return count > limit;
}

#endif
