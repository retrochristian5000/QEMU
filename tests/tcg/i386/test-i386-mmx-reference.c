/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Base Intel MMX, without SSE or a hosted guest libc. */
typedef unsigned long long u64;

__attribute__((noreturn)) void _start(void)
{
    unsigned failures = 0;

#define CASE(n, a, b, w, ...) do { \
        u64 x = (a), y = (b), out; \
        __asm__ volatile ("movq %1, %%mm0; movq %2, %%mm1; .byte " \
                          #__VA_ARGS__ "; movq %%mm0, %0; emms" \
                          : "=m"(out) : "m"(x), "m"(y) \
                          : "mm0", "mm1", "memory"); \
        failures += out != (u64)(w); \
    } while (0);
#include "mmx-reference-vectors.h"
#undef CASE
    __asm__ volatile ("int $0x80" : : "a"(1), "b"(failures) : "memory");
    __builtin_unreachable();
}
