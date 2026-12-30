/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Check x86 partial-register writes across TCG host architectures. */
#include <assert.h>
#include <stdint.h>

int main(void)
{
    uintptr_t value;

    asm volatile("movb $0x5a, %%al" : "=a"(value)
                 : "0"((uintptr_t)0x12345678));
    assert(value == 0x1234565a);
    asm volatile("movb $0xa5, %%ah" : "=a"(value)
                 : "0"((uintptr_t)0x12345678));
    assert(value == 0x1234a578);
    asm volatile("movw $0xbeef, %%ax" : "=a"(value)
                 : "0"((uintptr_t)0x12345678));
    assert(value == 0x1234beef);

#ifdef __x86_64__
    asm volatile("movb $0x5a, %%al" : "=a"(value)
                 : "0"(UINT64_C(0xabcdef0112345678)));
    assert(value == UINT64_C(0xabcdef011234565a));
    asm volatile("movb $0xa5, %%ah" : "=a"(value)
                 : "0"(UINT64_C(0xabcdef0112345678)));
    assert(value == UINT64_C(0xabcdef011234a578));
    asm volatile("movw $0xbeef, %%ax" : "=a"(value)
                 : "0"(UINT64_C(0xabcdef0112345678)));
    assert(value == UINT64_C(0xabcdef011234beef));
    asm volatile("movl $0x89abcdef, %%eax" : "=a"(value)
                 : "0"(UINT64_C(0xabcdef0112345678)));
    assert(value == UINT64_C(0x89abcdef));
#endif
    return 0;
}
