#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Test nested Darwin JIT protection state with a stubbed platform API."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
osdep = (root / "include/qemu/osdep.h").read_text()
start = osdep.index("enum {\n    QEMU_JIT_WRITE_PROTECT_UNKNOWN")
end = osdep.index("\n#else", start)
helpers = osdep[start:end]
tb = (root / "accel/tcg/tb-maint.c").read_text()
start = tb.index("static void do_tb_phys_invalidate(")
end = tb.index("\n}", start)
invalidate = tb[start:end]
assert invalidate.index("qemu_thread_jit_write_begin()") < invalidate.index(
    "tb_jmp_unlink(tb)")
assert invalidate.index("tb_jmp_unlink(tb)") < invalidate.index(
    "qemu_thread_jit_write_end(was_writable)")
region = (root / "tcg/region.c").read_text()
assert "#if defined(CONFIG_DARWIN) && !defined(CONFIG_TCG_INTERPRETER)" in (
    region[region.index("    prot = PROT_NONE;"):region.index("    flags |= MAP_JIT;")])

harness = r'''
#include <stdbool.h>
#include <assert.h>
#include <pthread.h>
static _Thread_local unsigned transitions;
static _Thread_local bool kernel_execute = true;
static void pthread_jit_write_protect_np(bool enabled)
{
    ++transitions;
    kernel_execute = enabled;
}
''' + helpers + r'''
__thread int qemu_jit_write_protected = QEMU_JIT_WRITE_PROTECT_UNKNOWN;
bool qemu_jit_write_protect_needed;
static void *check_thread(void *unused)
{
    (void)unused;
    assert(qemu_jit_write_protected == QEMU_JIT_WRITE_PROTECT_UNKNOWN);
    assert(transitions == 0);
    bool saved = qemu_thread_jit_write_begin();
    assert(!saved && !kernel_execute && transitions == 1);
    qemu_thread_jit_write_end(saved);
    assert(kernel_execute && transitions == 2);
    return NULL;
}
int main(void)
{
    bool outer, inner;
    pthread_t thread;
    outer = qemu_thread_jit_write_begin();
    qemu_thread_jit_write_end(outer);
    assert(transitions == 0);
    assert(qemu_jit_write_protected == QEMU_JIT_WRITE_PROTECT_UNKNOWN);
    qemu_jit_write_protect_needed = true;
    outer = qemu_thread_jit_write_begin();
    assert(!outer && !kernel_execute && transitions == 1);
    inner = qemu_thread_jit_write_begin();
    assert(inner && transitions == 1);
    qemu_thread_jit_write_end(inner);
    assert(!kernel_execute && transitions == 1);
    qemu_thread_jit_write_end(outer);
    assert(kernel_execute && transitions == 2);
    qemu_thread_jit_write();
    assert(transitions == 3);
    inner = qemu_thread_jit_write_begin();
    qemu_thread_jit_write_end(inner);
    assert(!kernel_execute && transitions == 3);
    assert(pthread_create(&thread, NULL, check_thread, NULL) == 0);
    assert(pthread_join(thread, NULL) == 0);
    assert(!kernel_execute && transitions == 3);
    qemu_thread_jit_execute();
    outer = qemu_thread_jit_write_begin();
    qemu_thread_jit_write_end(outer);
    assert(kernel_execute && transitions == 6);
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix="tcg-jit-state-") as directory:
    src = Path(directory) / "jit.c"
    exe = Path(directory) / "jit"
    src.write_text(harness)
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-std=c11", "-Wall", "-Wextra", "-Werror", "-pthread",
                    str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

print("TCG nested Darwin JIT write/execute state: passed")
