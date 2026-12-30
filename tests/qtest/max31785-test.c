/*
 * QTests for the MAX31785 fan controller
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/i2c/pmbus_device.h"
#include "libqos/qgraph.h"
#include "libqos/i2c.h"

#define TEST_ADDR 0x52
#define MFR_READ_FAN_PWM 0xf3

static uint16_t read_word(QI2CDevice *dev, uint8_t reg)
{
    uint8_t data[2];

    i2c_read_block(dev, reg, data, sizeof(data));
    return data[0] | (data[1] << 8);
}

static void write_word(QI2CDevice *dev, uint8_t reg, uint16_t value)
{
    uint8_t data[] = { value & 0xff, value >> 8 };

    i2c_write_block(dev, reg, data, sizeof(data));
}

static void check_fan(QI2CDevice *dev, uint16_t command,
                      uint16_t rpm, uint16_t pwm)
{
    write_word(dev, PMBUS_FAN_COMMAND_1, command);
    g_assert_cmphex(read_word(dev, PMBUS_FAN_COMMAND_1), ==, command);
    g_assert_cmpuint(read_word(dev, PMBUS_READ_FAN_SPEED_1), ==, rpm);
    g_assert_cmpuint(read_word(dev, MFR_READ_FAN_PWM), ==, pwm);
}

static void test_fan_commands(void *obj, void *data, QGuestAllocator *alloc)
{
    QI2CDevice *dev = obj;

    for (unsigned page = 0; page < 6; page++) {
        i2c_set8(dev, PMBUS_PAGE, page);
        g_assert_cmpuint(read_word(dev, PMBUS_READ_FAN_SPEED_1), ==, 32767);
        g_assert_cmpuint(read_word(dev, MFR_READ_FAN_PWM), ==, 10000);

        i2c_set8(dev, PMBUS_FAN_CONFIG_1_2, 0x80);
        check_fan(dev, 0, 0, 0);
        check_fan(dev, 5000, 16383, 5000);
        check_fan(dev, 10000, 32767, 10000);
        check_fan(dev, 0x7fff, 32767, 10000);
        check_fan(dev, 0x8000, 32767, 10000);
        check_fan(dev, 0xffff, 32767, 10000);

        i2c_set8(dev, PMBUS_FAN_CONFIG_1_2, 0xc0);
        check_fan(dev, 12000, 12000, 3662);
        i2c_set8(dev, PMBUS_FAN_CONFIG_1_2, 0x40);
        g_assert_cmpuint(read_word(dev, PMBUS_READ_FAN_SPEED_1), ==, 0);
        g_assert_cmpuint(read_word(dev, MFR_READ_FAN_PWM), ==, 0);
        i2c_set8(dev, PMBUS_FAN_CONFIG_1_2, 0xc0);
        g_assert_cmpuint(read_word(dev, PMBUS_READ_FAN_SPEED_1), ==, 12000);
    }

    i2c_set8(dev, PMBUS_PAGE, 0);
    check_fan(dev, 6000, 6000, 1831);
    i2c_set8(dev, PMBUS_PAGE, 1);
    g_assert_cmpuint(read_word(dev, PMBUS_READ_FAN_SPEED_1), ==, 12000);
    i2c_set8(dev, PMBUS_PAGE, PB_ALL_PAGES);
    g_assert_cmpuint(read_word(dev, PMBUS_READ_FAN_SPEED_1), ==, 6000);
    g_assert_cmpuint(read_word(dev, MFR_READ_FAN_PWM), ==, 1831);
    write_word(dev, PMBUS_FAN_COMMAND_1, 3000);
    for (unsigned page = 0; page < 6; page++) {
        i2c_set8(dev, PMBUS_PAGE, page);
        g_assert_cmpuint(read_word(dev, PMBUS_READ_FAN_SPEED_1), ==, 3000);
    }
}

static void max31785_register_nodes(void)
{
    QOSGraphEdgeOptions opts = {
        .extra_device_opts = "id=max31785-test,address=0x52",
    };

    add_qi2c_address(&opts, &(QI2CAddress) { TEST_ADDR });
    qos_node_create_driver("max31785", i2c_device_create);
    qos_node_consumes("max31785", "i2c-bus", &opts);
    qos_add_test("fan_commands", "max31785", test_fan_commands, NULL);
}
libqos_init(max31785_register_nodes);
