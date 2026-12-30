/* SPDX-License-Identifier: GPL-2.0-or-later */
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "hw/display/cirrus_vga_copy.h"

int main(void)
{
    uint8_t actual[64], expected[64], initial[64];
    unsigned accepted = 0, rejected = 0;

    for (unsigned i = 0; i < sizeof(initial); i++) {
        initial[i] = i * 37 + 11;
    }
    for (int backwards = 0; backwards < 2; backwards++) {
        int step = backwards ? -1 : 1;

        for (int pitch = 1; pitch <= 9; pitch++) {
            for (int width = 1; width <= 9; width++) {
                for (int height = 1; height <= 5; height++) {
                    for (int dst = 0; dst < 64; dst++) {
                        for (int src = 0; src < 64; src++) {
                            memcpy(actual, initial, sizeof(actual));
                            memcpy(expected, initial, sizeof(expected));
                            bool ok = cirrus_copy_rect(actual, sizeof(actual),
                                dst, src, step * pitch, step * pitch,
                                width, height, backwards);

                            if (!ok) {
                                rejected++;
                                assert(!memcmp(actual, initial, sizeof(actual)));
                                continue;
                            }
                            accepted++;
                            for (int y = 0; y < height; y++) {
                                for (int x = 0; x < width; x++) {
                                    int d = dst + step * (y * pitch + x);
                                    int s = src + step * (y * pitch + x);

                                    assert(d >= 0 && d < 64);
                                    assert(s >= 0 && s < 64);
                                    expected[d] = expected[s];
                                }
                            }
                            assert(!memcmp(actual, expected, sizeof(actual)));
                        }
                    }
                }
            }
        }
    }
    assert(accepted && rejected);
    assert(!cirrus_copy_rect(actual, 64, 0, 8, 8, 9, 4, 2, false));
    assert(!cirrus_copy_rect(actual, 64, 63, 62, 4, 4, 4, 2, false));
    assert(!cirrus_copy_rect(actual, 64, 1, 0, 4, 4, 4, 1, false));
    assert(!cirrus_copy_rect(actual, 64, 8, 9, -4, -4, 4, 1, true));
    printf("%u accepted; %u fallback cases\n", accepted, rejected);
    return 0;
}
