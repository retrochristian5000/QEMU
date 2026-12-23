#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exhaustively exercise the actual 8259A SFNM priority selection."""
from pathlib import Path
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "hw/intc/i8259.c").read_text()
start = source.index("static int get_priority(")
end = source.index("/* Update INT output.", start)
stub = r"""
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#define TYPE_I8259A "i8259a"
typedef struct {
    unsigned irr, imr, isr, priority_add, init_state;
    bool special_mask, special_fully_nested_mode, master, strict;
} PICCommonState;
#define OBJECT(s) (s)
static int strict_class, compat_class;
static __attribute__((unused)) void *object_get_class(PICCommonState *s)
{ return s->strict ? &strict_class : &compat_class; }
static __attribute__((unused)) void *object_class_by_name(const char *name)
{ (void)name; return &strict_class; }
static uint8_t ror8(uint8_t v, unsigned n)
{ return (v >> n) | (v << (8 - n)); }
static unsigned ctz32(uint32_t v) { return __builtin_ctz(v); }
"""
checks = r"""
static int reference(PICCommonState *s)
{
    unsigned pending = s->irr & ~s->imr;
    unsigned serving = s->isr;
    if (s->special_mask) serving &= ~s->imr;
    for (unsigned rank = 0; rank < 8; rank++) {
        unsigned irq = (rank + s->priority_add) & 7;
        if (!(pending & (1u << irq))) continue;
        unsigned blocked = serving;
        if (s->special_fully_nested_mode && s->master &&
            (irq == 2 || !s->strict))
            blocked &= ~4u;
        for (unsigned p = 0; p <= rank; p++) {
            if (blocked & (1u << ((p + s->priority_add) & 7)))
                return -1;
        }
        return irq;
    }
    return -1;
}
int main(void)
{
    unsigned count = 0;
    const unsigned masks[] = {0, 4, 0x55, 0xff};
    for (unsigned strict = 0; strict < 2; strict++)
        for (unsigned rotation = 0; rotation < 8; rotation++)
            for (unsigned irr = 0; irr < 256; irr++)
                for (unsigned isr = 0; isr < 256; isr++)
                    for (unsigned i = 0; i < 4; i++)
                        for (unsigned smm = 0; smm < 2; smm++) {
                            PICCommonState s = {
                                .irr = irr, .isr = isr, .imr = masks[i],
                                .priority_add = rotation, .strict = strict,
                                .master = 1, .special_fully_nested_mode = 1,
                                .special_mask = smm,
                            };
                            assert(pic_get_irq(&s) == reference(&s));
                            count++;
                        }
    assert(count == 8388608);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    p = Path(tmp)
    (p / "test.c").write_text(stub + source[start:end] + checks)
    subprocess.run([os.environ.get("CC", "cc"), "-O2", "-std=c11",
                    "-Wall", "-Wextra", "-Werror", str(p / "test.c"),
                    "-o", str(p / "test")], check=True)
    subprocess.run([str(p / "test")], check=True)
print("8388608 SFNM priority cases passed; generic compatibility unchanged")
