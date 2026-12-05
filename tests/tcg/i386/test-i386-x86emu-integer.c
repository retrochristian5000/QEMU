/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The same fixed instruction bytes and expected results as the host reference. */
typedef unsigned int u32;

__attribute__((noreturn)) void _start(void)
{
    unsigned failures = 0;
    u32 a, c, flags;

#define CASE(n, ai, ci, fi, wa, wc, m, wf, ...) do { \
        a = (ai); c = (ci); \
        __asm__ volatile ("pushl %[initial]; popfl; .byte " #__VA_ARGS__ \
                          "; pushfl; popl %%edx" \
                          : "+a"(a), "+c"(c), "=&d"(flags) \
                          : [initial] "i"((fi) | 2) : "cc", "memory"); \
        failures += a != (u32)(wa) || c != (u32)(wc) || \
                    (flags & (m)) != (wf); \
    } while (0);
#define SEQ(n, count, ...) CASE(n, __VA_ARGS__)
#include "x86emu-vectors.h"
#undef SEQ
#undef CASE
    __asm__ volatile ("int $0x80" : : "a"(1), "b"(failures) : "memory");
    __builtin_unreachable();
}
