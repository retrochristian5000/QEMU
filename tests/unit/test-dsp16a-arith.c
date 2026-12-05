/* SPDX-License-Identifier: GPL-2.0-or-later */
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include "hw/cpu/dsp16a-arith.h"

static void test_register_transfers(void)
{
    static const uint64_t acc[] = {
        UINT64_C(0x000000000), UINT64_C(0x07fffffff),
        UINT64_C(0x080000000), UINT64_C(0x7ffffffff),
        UINT64_C(0x800000000), UINT64_C(0xf7fffffff),
        UINT64_C(0xf80000000), UINT64_C(0xfffffffff),
    };
    const uint64_t old = UINT64_C(0x51234abcd);
    const uint32_t y = UINT32_C(0x5678abcd);

    for (unsigned auc = 0; auc < 128; auc++) {
        for (uint32_t word = 0; word <= UINT16_MAX; word++) {
            uint64_t high = (uint64_t)word << 16;

            if (word >= 0x8000) {
                high |= UINT64_C(0xf00000000);
            }
            assert(dsp16a_y_write_high(y, word, auc) ==
                   ((word << 16) | ((auc & 64) ? 0xabcd : 0)));
            assert(dsp16a_y_write_low(y, word) == (0x56780000u | word));
            assert(dsp16a_acc_write_high(old, word, auc, false) ==
                   (high | ((auc & 16) ? 0xabcd : 0)));
            assert(dsp16a_acc_write_high(old, word, auc, true) ==
                   (high | ((auc & 32) ? 0xabcd : 0)));
            assert(dsp16a_acc_write_low(old, word) ==
                   (UINT64_C(0x512340000) | word));
        }
        for (unsigned i = 0; i < sizeof(acc) / sizeof(acc[0]); i++) {
            uint32_t raw = (uint32_t)acc[i];
            uint32_t clipped = raw;

            if (i == 2 || i == 3) {
                clipped = UINT32_C(0x7fffffff);
            } else if (i == 4 || i == 5) {
                clipped = UINT32_C(0x80000000);
            }
            for (unsigned a = 0; a < 2; a++) {
                uint32_t expected = (auc & (4u << a)) ? raw : clipped;

                assert(dsp16a_acc_read_word(acc[i], auc, a, false) ==
                       (expected >> 16));
                assert(dsp16a_acc_read_word(acc[i], auc, a, true) ==
                       (expected & UINT16_MAX));
            }
        }
    }
}

int main(void)
{
    static const int32_t factors[] = {
        -32768, -32767, -1, 0, 1, 32767,
    };
    static const int64_t values[] = {
        -INT64_C(34359738368), -INT64_C(2147483649),
        INT32_MIN, -1, 0, 1, INT32_MAX,
        INT64_C(2147483648), INT64_C(34359738367),
    };
    int64_t operand;

    for (uint32_t raw = 0; raw <= UINT16_MAX; raw++) {
        int32_t x = raw < 32768 ? (int32_t)raw : (int32_t)raw - 65536;

        for (unsigned i = 0; i < sizeof(factors) / sizeof(factors[0]); i++) {
            uint32_t y = (uint32_t)(uint16_t)factors[i] << 16;
            int32_t p = x * factors[i];

            assert(dsp16a_product(raw, y) == p);
            assert(dsp16a_product(raw, y | 0xffff) == p);
            assert(dsp16a_align_product(p, 0, &operand) && operand == p);
            assert(dsp16a_align_product(p, 1, &operand));
            assert(operand * 4 <= p && p < operand * 4 + 4);
            assert(dsp16a_align_product(p, 2, &operand));
            assert(operand == (int64_t)p * 4);
        }
    }
    operand = 123;
    assert(!dsp16a_align_product(42, 3, &operand) && operand == 123);
    assert(!dsp16a_align_product(42, 4, &operand) && operand == 123);

    for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        int64_t v = values[i];
        uint64_t a = (uint64_t)v & DSP16A_ACC_MASK;
        int64_t clipped = v < INT32_MIN ? INT32_MIN :
                          v > INT32_MAX ? INT32_MAX : v;

        assert(dsp16a_acc_signed(a) == v);
        assert(dsp16a_acc_transfer(a, false) == (uint32_t)v);
        assert(dsp16a_acc_transfer(a, true) == (uint32_t)clipped);
        for (unsigned j = 0; j < sizeof(values) / sizeof(values[0]); j++) {
            int64_t sum = v + values[j];
            uint64_t expected = (uint64_t)sum & DSP16A_ACC_MASK;

            assert(dsp16a_acc_add(a, values[j]) == expected);
        }
    }
    assert(dsp16a_acc_add(DSP16A_ACC_SIGN - 1, 1) == DSP16A_ACC_SIGN);
    assert(dsp16a_acc_add(DSP16A_ACC_SIGN, -1) == DSP16A_ACC_SIGN - 1);
    test_register_transfers();
    return 0;
}
