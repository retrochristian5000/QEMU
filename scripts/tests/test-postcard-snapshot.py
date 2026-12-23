#!/usr/bin/env python3
"""Test the POSTcard VMState callback and host inspector without Cocoa."""

import argparse
from pathlib import Path
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path,
                    default=Path(__file__).resolve().parents[2])
root = parser.parse_args().root
card = (root / "hw/isa/postcard.c").read_text()
ui = (root / "ui/postcode.c").read_text()
header = (root / "include/ui/postcode.h").read_text()


def function(name):
    start = card.index(name + "(")
    start = card.rfind("\n", 0, start) + 1
    return card[start:card.index("\n}", start) + 2]


preamble = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define qatomic_set(p, value) __atomic_store_n(p, value, __ATOMIC_SEQ_CST)
#define qatomic_read(p) __atomic_load_n(p, __ATOMIC_SEQ_CST)
static unsigned atomic_updates;
static uint32_t qatomic_cmpxchg(uint32_t *p, uint32_t old, uint32_t next)
{
    atomic_updates++;
    __atomic_compare_exchange_n(p, &old, next, false,
                                __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return old;
}

static void (*reset_cb)(void *);
static void qemu_register_reset(void (*cb)(void *), void *opaque)
{
    assert(!reset_cb);
    reset_cb = cb;
}

typedef uint64_t hwaddr;
typedef struct {
    uint8_t code, previous;
    uint64_t count;
} ISAPostcardState;
typedef ISAPostcardState DeviceState;
#define ISA_POSTCARD(dev) (dev)
#define trace_isa_postcard_code(code, previous, count) ((void)0)
#define TYPE_ISA_POSTCARD "isa-postcard"
typedef int VMStateField;
#define VMSTATE_UINT8(field, type) 0
#define VMSTATE_UINT64(field, type) 0
#define VMSTATE_END_OF_LIST() 0
typedef struct {
    const char *name;
    int version_id, minimum_version_id;
    int (*post_load)(void *, int);
    const VMStateField *fields;
} VMStateDescription;
"""

tests = r"""
static void load(ISAPostcardState *s, uint8_t code, uint8_t prev,
                 uint64_t count, uint32_t expected)
{
    /* Simulate VMState restoring the existing version-one fields. */
    s->code = code;
    s->previous = prev;
    s->count = count;
    if (vmstate_postcard.post_load) {
        assert(vmstate_postcard.post_load(s, 1) == 0);
    }
    assert(qemu_postcode_snapshot() == expected);
}

int main(void)
{
    const uint32_t avail = POSTCODE_AVAILABLE;
    const uint32_t first = avail | POSTCODE_VALID;
    const uint32_t pair = first | POSTCODE_PREVIOUS_VALID;
    ISAPostcardState s;
    postcard_reset(&s);
    assert(qemu_postcode_snapshot() == 0);
    qemu_postcode_enable();
    qemu_postcode_enable();
    assert(qemu_postcode_snapshot() == avail);
    assert(reset_cb != NULL);

    postcard_write(&s, 0, 0xff, 1);
    assert(s.count == 1 && qemu_postcode_snapshot() == (first | 0xff));
    postcard_write(&s, 0, 0x52, 1);
    assert(s.count == 2 && qemu_postcode_snapshot() == (pair | 0xff52));

    /* Loading a state replaces both stale bytes and the validity flags. */
    load(&s, 0x31, 0x22, 2, pair | 0x2231);
    postcard_write(&s, 0, 0x31, 1);
    assert(s.count == 3 && s.previous == 0x31);
    assert(qemu_postcode_snapshot() == (pair | 0x3131));
    load(&s, 0xff, 0xff, 1, first | 0xff);
    load(&s, 0xff, 0xff, 0, avail);
    postcard_write(&s, 0, 0x00, 1);
    assert(s.count == 1 && qemu_postcode_snapshot() == first);
    load(&s, 0x12, 0x34, UINT64_MAX, pair | 0x3412);
    postcard_write(&s, 0, 0xab, 1);
    assert(s.count == UINT64_MAX);
    assert(qemu_postcode_snapshot() == (pair | 0x12ab));

    postcard_reset(&s);
    reset_cb(NULL);
    assert(s.count == 0 && s.code == 0xff && s.previous == 0xff);
    assert(qemu_postcode_snapshot() == avail);
    postcard_write(&s, 0, 0xff, 1);
    assert(qemu_postcode_snapshot() == (first | 0xff));
    /* All byte values, including FFh and 00h, can be I/O-delay writes.
     * The third identical write must not update the host display, but
     * every write must still update the ISA latch's count. */
    unsigned checks = 0;
    for (unsigned old = 0; old < 256; old++) {
        for (unsigned code = 0; code < 256; code++) {
            load(&s, old, old, 2, pair | (old << 8) | old);
            unsigned before = atomic_updates;
            postcard_write(&s, 0, code, 1);
            assert(qemu_postcode_snapshot() == (pair | (old << 8) | code));
            assert(atomic_updates == before + (old != code));
            postcard_write(&s, 0, code, 1);
            assert(qemu_postcode_snapshot() == (pair | (code << 8) | code));
            assert(atomic_updates == before + 2 * (old != code));
            for (unsigned n = 0; n < 4; n++) {
                postcard_write(&s, 0, code, 1);
            }
            assert(s.count == 8 && s.code == code && s.previous == code);
            assert(atomic_updates == before + 2 * (old != code));
            checks++;
        }
    }
    printf("%u exhaustive POSTcard byte-pair, I/O delay and count checks passed\n",
           checks);
    puts("POSTcard snapshot, saved-state restoration and reset passed");
}
"""

# Compile the real inspector and the card's VMState callback; replace only
# framework APIs that do not participate in the behavior under test.
ui = "\n".join(line for line in ui.splitlines() if not line.startswith("#include"))
vmstate = card[card.index("static const VMStateDescription vmstate_postcard"):
               card.index("\n};", card.index("static const VMStateDescription vmstate_postcard")) + 3]
post_load = function("postcard_post_load") if "postcard_post_load(" in card else ""
with tempfile.TemporaryDirectory() as temp:
    source = Path(temp) / "test.c"
    exe = Path(temp) / "test"
    source.write_text("\n".join((preamble, header, ui, function("postcard_reset"),
                                function("postcard_write"), post_load, vmstate,
                                tests)))
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", str(source), "-o", str(exe)],
                   check=True)
    subprocess.run([str(exe)], check=True)
