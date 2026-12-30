/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_I2C_SB600_SMBUS_H
#define HW_I2C_SB600_SMBUS_H

#include <stdbool.h>
#include <stdint.h>

/* ATI SB600; AMD publication 46157, sections 5.1 and 5.2. */
#define SB600_SMBUS_BAR 0x10
#define SB600_SMBUS_BAR_ALIAS 0x90
#define SB600_SMBUS_HOST_CFG 0xd2
#define SB600_SMBUS_HOST_ENABLE 0x01
#define SB600_SMBUS_IO_SIZE 16U
#define SB600_SMBUS_CLOCK_REG 0x0e
#define SB600_SMBUS_CLOCK_RESET 0xa0

/* Both PCI config addresses refer to the same I/O BAR value. */
static inline uint32_t sb600_smbus_bar_value(uint32_t value)
{
    return (value & 0xfffffff0U) | 1U;
}

/* Decode a programmed base; the PCI layer still owns mapping and conflicts. */
static inline bool sb600_smbus_io_base(uint32_t bar, uint8_t host_cfg,
                                       uint16_t *base)
{
    uint32_t addr = bar & 0xfffffff0U;

    if (!(host_cfg & SB600_SMBUS_HOST_ENABLE) || !addr ||
        addr > 0xffffU - (SB600_SMBUS_IO_SIZE - 1)) {
        return false;
    }

    *base = addr;
    return true;
}

/* Zero divider is unspecified; reject it rather than invent a frequency. */
static inline bool sb600_smbus_clock_hz(uint32_t alink_hz, uint8_t divider,
                                        uint32_t *hz)
{
    if (!divider || !alink_hz) {
        return false;
    }

    *hz = alink_hz / (4U * divider);
    return true;
}

#endif /* HW_I2C_SB600_SMBUS_H */
