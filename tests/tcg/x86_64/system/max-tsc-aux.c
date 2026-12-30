/* SPDX-License-Identifier: GPL-2.0-or-later */
/* -cpu max: fixed-width processor-ID results in 64-bit mode. */
#include <stdint.h>

int main(void)
{
    const uint32_t aux = 0x89abcdef;
    uint32_t a, b, c, d;
    uint64_t id;

    a = 7;
    c = 0;
    asm volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    if (!(c & (1u << 22))) {
        return 1;
    }
    a = 0x80000001;
    c = 0;
    asm volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    if (!(d & (1u << 27))) {
        return 2;
    }

    asm volatile("wrmsr" : : "c"(0xc0000103u), "a"(aux), "d"(0));
    asm volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(0xc0000103u));
    if (a != aux || d) {
        return 3;
    }

    id = UINT64_C(0x123456789abcdef0);
    asm volatile(".byte 0xf3,0x0f,0xc7,0xf8" : "+a"(id));
    if (id != aux) {
        return 4;
    }
    id = UINT64_C(0x123456789abcdef0);
    asm volatile(".byte 0x66,0xf3,0x0f,0xc7,0xf8" : "+a"(id));
    if (id != aux) {
        return 5;
    }
    id = UINT64_C(0x123456789abcdef0);
    asm volatile(".byte 0xf3,0x48,0x0f,0xc7,0xf8" : "+a"(id));
    if (id != aux) {
        return 6;
    }

    id = UINT64_C(0x123456789abcdef0);
    asm volatile("rdtscp" : "=a"(a), "+c"(id), "=d"(d));
    if (id != aux) {
        return 7;
    }
    id = UINT64_C(0x123456789abcdef0);
    asm volatile(".byte 0x66,0x0f,0x01,0xf9"
                 : "=a"(a), "+c"(id), "=d"(d));
    return id != aux ? 8 : 0;
}
