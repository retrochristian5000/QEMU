/* SPDX-License-Identifier: GPL-2.0-or-later */
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include "hw/cpu/dsp16a-arith.h"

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
    return 0;
}
