/* Test FISTTP integer widths and rounding-control independence. */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

union u {
    struct { uint64_t sig; uint16_t sign_exp; } s;
    long double ld;
};

volatile union u ld_invalid_1 = { .s = { 1, 1234 } };

static int test_rounding(void)
{
    uint16_t saved, control;
    int ret = 0;

    __asm__ volatile ("fnstcw %0" : "=m" (saved));
    for (unsigned rc = 0; rc < 4; rc++) {
        int16_t a;
        int32_t b;
        int64_t c;

        control = (saved & ~0x0c00u) | (rc << 10);
        __asm__ volatile ("fldcw %0" : : "m" (control));
        __asm__ volatile ("fisttps %0" : "=m" (a) : "t" (1.75L) : "st");
        __asm__ volatile ("fisttpl %0" : "=m" (b) : "t" (-1.75L) : "st");
        __asm__ volatile ("fisttpll %0" : "=m" (c) : "t" (1.75L) : "st");
        if (a != 1 || b != -1 || c != 1) {
            printf("FAIL: FISTTP rounding control %u\n", rc);
            ret = 1;
        }
    }
    __asm__ volatile ("fldcw %0" : : "m" (saved));
    return ret;
}

int main(void)
{
    int ret = test_rounding();
    int16_t res_16;
    int32_t res_32;
    int64_t res_64;
    __asm__ volatile ("fisttps %0" : "=m" (res_16) : "t" (32768.0L) : "st");
    if (res_16 != INT16_MIN) {
        printf("FAIL: fisttps overflow\n");
        ret = 1;
    }
    __asm__ volatile ("fisttpl %0" : "=m" (res_32) : "t" (0x1p100L) : "st");
    if (res_32 != INT32_MIN) {
        printf("FAIL: fisttpl 0x1p100\n");
        ret = 1;
    }
    __asm__ volatile ("fisttpl %0" : "=m" (res_32) : "t" (-0x1p100L) : "st");
    if (res_32 != INT32_MIN) {
        printf("FAIL: fisttpl -0x1p100\n");
        ret = 1;
    }
    __asm__ volatile ("fisttpl %0" : "=m" (res_32) : "t" (__builtin_infl()) :
                      "st");
    if (res_32 != INT32_MIN) {
        printf("FAIL: fisttpl inf\n");
        ret = 1;
    }
    __asm__ volatile ("fisttpl %0" : "=m" (res_32) : "t" (-__builtin_infl()) :
                      "st");
    if (res_32 != INT32_MIN) {
        printf("FAIL: fisttpl -inf\n");
        ret = 1;
    }
    __asm__ volatile ("fisttpl %0" : "=m" (res_32) : "t" (__builtin_nanl("")) :
                      "st");
    if (res_32 != INT32_MIN) {
        printf("FAIL: fisttpl nan\n");
        ret = 1;
    }
    __asm__ volatile ("fisttpl %0" : "=m" (res_32) :
                      "t" (-__builtin_nanl("")) : "st");
    if (res_32 != INT32_MIN) {
        printf("FAIL: fisttpl -nan\n");
        ret = 1;
    }
    __asm__ volatile ("fisttpl %0" : "=m" (res_32) : "t" (ld_invalid_1.ld) :
                      "st");
    if (res_32 != INT32_MIN) {
        printf("FAIL: fisttpl invalid\n");
        ret = 1;
    }
    __asm__ volatile ("fisttpll %0" : "=m" (res_64) : "t" (0x1p100L) : "st");
    if (res_64 != INT64_MIN) {
        printf("FAIL: fisttpll 0x1p100\n");
        ret = 1;
    }
    __asm__ volatile ("fisttpll %0" : "=m" (res_64) : "t" (-0x1p100L) : "st");
    if (res_64 != INT64_MIN) {
        printf("FAIL: fisttpll -0x1p100\n");
        ret = 1;
    }
    __asm__ volatile ("fisttpll %0" : "=m" (res_64) : "t" (__builtin_infl()) :
                      "st");
    if (res_64 != INT64_MIN) {
        printf("FAIL: fisttpll inf\n");
        ret = 1;
    }
    __asm__ volatile ("fisttpll %0" : "=m" (res_64) : "t" (-__builtin_infl()) :
                      "st");
    if (res_64 != INT64_MIN) {
        printf("FAIL: fisttpll -inf\n");
        ret = 1;
    }
    __asm__ volatile ("fisttpll %0" : "=m" (res_64) :
                      "t" (__builtin_nanl("")) : "st");
    if (res_64 != INT64_MIN) {
        printf("FAIL: fisttpll nan\n");
        ret = 1;
    }
    __asm__ volatile ("fisttpll %0" : "=m" (res_64) :
                      "t" (-__builtin_nanl("")) : "st");
    if (res_64 != INT64_MIN) {
        printf("FAIL: fisttpll -nan\n");
        ret = 1;
    }
    __asm__ volatile ("fisttpll %0" : "=m" (res_64) : "t" (ld_invalid_1.ld) :
                      "st");
    if (res_64 != INT64_MIN) {
        printf("FAIL: fisttpll invalid\n");
        ret = 1;
    }
    return ret;
}
