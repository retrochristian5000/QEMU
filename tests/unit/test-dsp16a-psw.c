/* SPDX-License-Identifier: GPL-2.0-or-later */
#undef NDEBUG
#include <assert.h>
#include "hw/cpu/dsp16a-psw.h"

static void test_psw_register(void)
{
    for (uint32_t word = 0; word <= UINT16_MAX; word++) {
        uint64_t a0 = UINT64_C(0xf89abcdef);
        uint64_t a1 = UINT64_C(0x712345678);
        uint16_t status = dsp16a_psw_write(word, &a0, &a1);

        assert(status == (word & 0xf210));
        assert((uint32_t)a0 == UINT32_C(0x89abcdef));
        assert((uint32_t)a1 == UINT32_C(0x12345678));
        assert((a0 >> 32) == (word & 15));
        assert((a1 >> 32) == ((word >> 5) & 15));
        assert(dsp16a_psw_read(status, a0, a1) == (word & 0xf3ff));
    }

    /* Data moves change the live guard fields, not the DAU flags. */
    assert(dsp16a_psw_read(0xf210, UINT64_C(0xf00000000), 0) == 0xf21f);
    assert(dsp16a_psw_read(0xffff, 0, UINT64_C(0xa00000000)) == 0xf350);
}

static void test_dau_flags(void)
{
    static const struct {
        int64_t exact;
        uint16_t flags;
    } cases[] = {
        { INT64_MIN, 0x6000 },
        { -INT64_C(68719476736), 0x6000 },
        { -INT64_C(34359738369), 0x3000 },
        { -INT64_C(34359738368), 0x9000 },
        { -INT64_C(2147483649), 0x9000 },
        { INT32_MIN, 0x8000 },
        { -1, 0x8000 },
        { 0, 0x4000 },
        { 1, 0 },
        { INT32_MAX, 0 },
        { INT64_C(2147483648), 0x1000 },
        { INT64_C(34359738367), 0x1000 },
        { INT64_C(34359738368), 0xb000 },
        { INT64_C(68719476736), 0x6000 },
        { INT64_MAX, 0xa000 },
    };

    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        for (unsigned old = 0; old < 16; old++) {
            for (unsigned av = 0; av < 4; av++) {
                uint16_t latches = ((av & 1) ? 0x10 : 0) |
                                   ((av & 2) ? 0x200 : 0);
                uint16_t status = (old << 12) | latches;

                assert(dsp16a_psw_dau_result(status, cases[i].exact) ==
                       (cases[i].flags | latches));
            }
        }
    }
}

static void test_addsub(void)
{
    uint16_t status = 0x210;

    assert(dsp16a_psw_addsub(DSP16A_ACC_SIGN - 1, 1, false, &status) ==
           DSP16A_ACC_SIGN);
    assert(status == 0xb210);
    assert(dsp16a_psw_addsub(DSP16A_ACC_SIGN, 1, true, &status) ==
           DSP16A_ACC_SIGN - 1);
    assert(status == 0x3210);
    assert(dsp16a_psw_addsub(0x7fffffff, 1, false, &status) == 0x80000000);
    assert(status == 0x1210);
    assert(dsp16a_psw_addsub(DSP16A_ACC_MASK, 1, false, &status) == 0);
    assert(status == 0x4210);
    assert(dsp16a_psw_addsub(0, 1, true, &status) == DSP16A_ACC_MASK);
    assert(status == 0x8210);
}

int main(void)
{
    test_psw_register();
    test_dau_flags();
    test_addsub();
    return 0;
}
