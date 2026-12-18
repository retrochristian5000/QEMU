/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include "hw/display/edid.h"

static void check_edid(const uint8_t *edid, size_t size)
{
    size_t offset, i;

    g_assert_cmpuint(size % 128, ==, 0);
    g_assert_cmpuint(size, ==, (edid[126] + 1) * 128);

    for (offset = 0; offset < size; offset += 128) {
        unsigned sum = 0;

        for (i = 0; i < 128; i++) {
            sum += edid[offset + i];
        }
        g_assert_cmpuint(sum & 0xff, ==, 0);
    }
}

static void test_edid_input(void)
{
    static const struct {
        QemuEdidInput input;
        uint8_t video_input;
        uint8_t features;
    } cases[] = {
        { QEMU_EDID_INPUT_DISPLAYPORT, 0xa5, 0x06 },
        { QEMU_EDID_INPUT_VGA, 0x08, 0x0e },
        { QEMU_EDID_INPUT_HDMI_A, 0xa2, 0x06 },
    };
    static const size_t sizes[] = { 128, 256, 384 };
    size_t i, j, k;

    for (i = 0; i < ARRAY_SIZE(sizes); i++) {
        uint8_t legacy[384] = { 0 };
        qemu_edid_info info = { 0 };
        size_t used;

        qemu_edid_generate(legacy, sizes[i], &info);
        used = qemu_edid_size(legacy);
        g_assert_cmpuint(used, <=, sizes[i]);
        check_edid(legacy, used);

        for (j = 0; j < ARRAY_SIZE(cases); j++) {
            uint8_t edid[384] = { 0 };
            qemu_edid_info profile = { 0 };

            qemu_edid_generate_for_input(edid, sizes[i], &profile,
                                         cases[j].input);
            g_assert_cmpuint(qemu_edid_size(edid), ==, used);
            g_assert_cmphex(edid[20], ==, cases[j].video_input);
            g_assert_cmphex(edid[24], ==, cases[j].features);
            check_edid(edid, used);

            /* Only input parameters, features and base checksum may differ. */
            for (k = 0; k < sizeof(edid); k++) {
                if (k != 20 && k != 24 && k != 127) {
                    g_assert_cmphex(edid[k], ==, legacy[k]);
                }
            }

            if (cases[j].input == QEMU_EDID_INPUT_DISPLAYPORT) {
                g_assert_cmpmem(edid, sizeof(edid), legacy, sizeof(legacy));
            }
        }
    }
}

static const uint8_t *find_established_timings_iii(const uint8_t *edid)
{
    for (size_t i = 54; i < 126; i += 18) {
        if (edid[i] == 0 && edid[i + 1] == 0 && edid[i + 3] == 0xf7) {
            return edid + i;
        }
    }
    return NULL;
}

static bool has_standard_timing(const uint8_t *edid, uint8_t h, uint8_t v)
{
    for (size_t i = 38; i < 54; i += 2) {
        if (edid[i] == h && edid[i + 1] == v) {
            return true;
        }
    }
    return false;
}

static void test_edid_established_timings_iii(void)
{
    uint8_t edid[256] = { 0 };
    qemu_edid_info info = { 0 };
    const uint8_t *timings;

    /* 1920x1200 at 60 Hz belongs to both timing lists. */
    qemu_edid_generate(edid, sizeof(edid), &info);
    g_assert_true(has_standard_timing(edid, 0xd1, 0x00));
    timings = find_established_timings_iii(edid);
    g_assert_nonnull(timings);
    g_assert_cmphex(timings[10] & 0x01, ==, 0x01);
    check_edid(edid, sizeof(edid));

    /* A size cap still filters both lists; keep 1440x900, not 1920x1200. */
    memset(edid, 0, sizeof(edid));
    info = (qemu_edid_info) { .maxx = 1440, .maxy = 900 };
    qemu_edid_generate(edid, sizeof(edid), &info);
    timings = find_established_timings_iii(edid);
    g_assert_nonnull(timings);
    g_assert_cmphex(timings[8] & 0x20, ==, 0x20);
    g_assert_cmphex(timings[10] & 0x01, ==, 0);
    g_assert_true(has_standard_timing(edid, 0x95, 0x00));
    g_assert_false(has_standard_timing(edid, 0xd1, 0x00));
    check_edid(edid, sizeof(edid));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/edid/input-profiles", test_edid_input);
    g_test_add_func("/edid/established-timings-iii",
                    test_edid_established_timings_iii);
    return g_test_run();
}
