/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Scalar SUB: result, partial registers, lazy conditions and EFLAGS. */
typedef unsigned int u32;
typedef unsigned char u8;

#define ARITH_FLAGS 0x8d5u

static u32 expected_flags(u32 a, u32 b, u32 mask)
{
    u32 r = (a - b) & mask;
    u32 sign = (mask >> 1) + 1;
    u32 parity = r & 255;

    parity ^= parity >> 4;
    parity ^= parity >> 2;
    parity ^= parity >> 1;
    return (a < b) | (!(parity & 1) << 2) |
           (((a ^ b ^ r) & 0x10)) | ((r == 0) << 6) |
           (!!(r & sign) << 7) | (!!((a ^ b) & (a ^ r) & sign) << 11);
}

#define SUB_TEST(name, suffix, reg, mask) \
static int name(u32 a, u32 b) \
{ \
    u32 dst = a | (0xa5a55a00u & ~(mask)); \
    u32 before = dst, flags; \
    u8 below, less; \
    u32 expected = expected_flags(a, b, mask); \
    asm volatile("sub" suffix " %" reg "[src], %" reg "[dst]\n\t" \
                 "setb %[below]\n\t" \
                 "setl %[less]\n\t" \
                 "pushfl\n\tpopl %[flags]" \
                 : [dst] "+a" (dst), [flags] "=r" (flags), \
                   [below] "=m" (below), [less] "=m" (less) \
                 : [src] "q" (b) : "cc", "memory"); \
    return dst != ((before & ~(mask)) | ((a - b) & (mask))) || \
           (flags & ARITH_FLAGS) != expected || \
           below != (expected & 1) || \
           less != (!!(expected & 0x80) ^ !!(expected & 0x800)); \
}

SUB_TEST(sub8, "b", "b", 0xffu)
SUB_TEST(sub16, "w", "w", 0xffffu)
SUB_TEST(sub32, "l", "k", 0xffffffffu)

static int test_memory(void)
{
    u32 dst = 0x12340000, flags;

    asm volatile("lock subw $1, %[dst]\n\tpushfl\n\tpopl %[flags]"
                 : [dst] "+m" (dst), [flags] "=r" (flags) : : "cc");
    if (dst != 0x1234ffff || (flags & ARITH_FLAGS) != 0x95) {
        return 1;
    }
    /* Opcode 83 /5 sign-extends the immediate byte. */
    dst = 0x12340000;
    asm volatile(".byte 0x66, 0x83, 0xe8, 0xff\n\tpushfl\n\tpopl %1"
                 : "+a" (dst), "=r" (flags) : : "cc");
    if (dst != 0x12340001 || (flags & ARITH_FLAGS) != 0x11) {
        return 1;
    }
    /* A byte operation on AH must leave AL and the upper word intact. */
    dst = 0x1234805a;
    asm volatile("subb $1, %%ah\n\tpushfl\n\tpopl %1"
                 : "+a" (dst), "=r" (flags) : : "cc");
    return dst != 0x12347f5a || (flags & ARITH_FLAGS) != 0x810;
}

int main(void)
{
    static const u32 edges[] = {
        0, 1, 0xf, 0x10, 0x7fff, 0x8000, 0xffff,
        0x7fffffff, 0x80000000, 0xffffffff,
    };
    unsigned i, j;

    for (i = 0; i < 256; i++) {
        for (j = 0; j < 256; j++) {
            if (sub8(i, j)) {
                return 1;
            }
        }
    }
    for (i = 0; i < sizeof(edges) / sizeof(edges[0]); i++) {
        for (j = 0; j < sizeof(edges) / sizeof(edges[0]); j++) {
            if (sub16(edges[i] & 0xffff, edges[j] & 0xffff)) {
                return 2;
            }
            if (sub32(edges[i], edges[j])) {
                return 3;
            }
        }
    }
    return test_memory() ? 4 : 0;
}
