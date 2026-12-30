#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Execute TCG's exact Darwin mapping functions with fault injection or the SDK."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = (ROOT / "tcg/region.c").read_text()
parser = argparse.ArgumentParser()
parser.add_argument("--native", action="store_true")
parser.add_argument("--arm64e-link-only", action="store_true")
args = parser.parse_args()
assert not args.arm64e_link_only or args.native

# Include the production allocator and, on Darwin, its actual SDK includes.
start = SOURCE.find("static void *map_code_gen_buffer_anon(")
if start == -1:
    start = SOURCE.index("static int alloc_code_gen_buffer_anon(")
end = SOURCE.index("\n#ifndef CONFIG_TCG_INTERPRETER", start)
allocator = SOURCE[start:end]
start = SOURCE.index("#ifdef CONFIG_DARWIN\n#include", end)
end = SOURCE.index("#endif /* CONFIG_DARWIN */", start)
darwin = SOURCE[start:end].removeprefix("#ifdef CONFIG_DARWIN\n")
common = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
#include <sys/mman.h>
#include <unistd.h>
typedef struct Error { char message[256]; } Error;
static Error error;
static void error_setg(Error **errp, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(error.message, sizeof(error.message), fmt, ap);
    va_end(ap);
    *errp = &error;
}
static void error_setg_errno(Error **errp, int e, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(error.message, sizeof(error.message), fmt, ap);
    va_end(ap);
    size_t n = strlen(error.message);
    snprintf(error.message + n, sizeof(error.message) - n, ": %s", strerror(e));
    *errp = &error;
}
static struct { void *start_aligned; size_t total_size; } region;
static intptr_t tcg_splitwx_diff;
static int host_prot_read_exec(void) { return PROT_READ | PROT_EXEC; }
'''
mock = r'''
typedef unsigned long mach_vm_address_t;
typedef unsigned long mach_vm_size_t;
typedef unsigned long mach_vm_offset_t;
typedef int kern_return_t;
typedef int vm_map_t;
typedef int vm_prot_t;
typedef int vm_inherit_t;
typedef int boolean_t;
#define KERN_SUCCESS 0
#define VM_FLAGS_ANYWHERE 1
#define VM_INHERIT_NONE 2

static int failure, mapped, remapped, protected, unmapped;
static unsigned char storage[8192];
static void *fake_mmap(void *addr, size_t size, int prot, int flags,
                       int fd, off_t offset)
{
    assert(!addr && size == 4096 && fd == -1 && offset == 0);
    assert(prot == (PROT_READ | PROT_WRITE) || prot == PROT_NONE);
    assert(flags == (MAP_PRIVATE | MAP_ANONYMOUS));
    ++mapped;
    if (failure == 1) { errno = ENOMEM; return MAP_FAILED; }
    return storage;
}
static vm_map_t mach_task_self(void) { return 7; }
static kern_return_t mach_vm_remap(vm_map_t task, mach_vm_address_t *rx,
                                  mach_vm_size_t size, mach_vm_offset_t mask,
                                  int flags, vm_map_t src, mach_vm_address_t rw,
                                  boolean_t copy, vm_prot_t *cur,
                                  vm_prot_t *max, vm_inherit_t inherit)
{
    assert(task == 7 && src == task && !*rx && size == 4096 && !mask);
    assert(flags == VM_FLAGS_ANYWHERE && rw == (uintptr_t)storage);
    assert(!copy && inherit == VM_INHERIT_NONE);
    ++remapped;
    if (failure == 2) { return 17; }
    *rx = (uintptr_t)(storage + 4096);
    *cur = *max = PROT_READ | PROT_WRITE;
    return KERN_SUCCESS;
}
static __attribute__((unused)) const char *mach_error_string(kern_return_t ret)
{
    assert(ret == 17);
    return "simulated Mach failure";
}
static int fake_mprotect(void *addr, size_t size, int prot)
{
    assert(addr == storage + 4096 && size == 4096);
    assert(prot == (PROT_READ | PROT_EXEC));
    ++protected;
    if (failure == 3) { errno = EACCES; return -1; }
    return 0;
}
static int fake_munmap(void *addr, size_t size)
{
    assert(size == 4096);
    assert(addr == (unmapped == 0 && failure == 3 ? storage + 4096 : storage));
    ++unmapped;
    return 0;
}
#define mmap fake_mmap
#define mprotect fake_mprotect
#define munmap fake_munmap
'''
mock_main = r'''
int main(void)
{
    for (int scenario = 1; scenario <= 4; ++scenario) {
        Error *err = NULL;
        failure = scenario;
        region.start_aligned = NULL;
        region.total_size = 0;
        tcg_splitwx_diff = 0;
        mapped = remapped = protected = unmapped = 0;
        int result = alloc_code_gen_buffer_splitwx_vmremap(4096, &err);
        assert(mapped == 1);
        assert(remapped == (failure >= 2));
        assert(protected == (failure >= 3));
        if (failure <= 3) {
            assert(result == -1 && err);
            assert(!region.start_aligned && !region.total_size && !tcg_splitwx_diff);
            assert(unmapped == failure - 1);
            if (failure == 2) {
                assert(strstr(err->message, "simulated Mach failure") &&
                       strstr(err->message, "17"));
            }
            /* The unchanged single-map fallback can still allocate. */
            failure = 4;
            err = NULL;
            assert(alloc_code_gen_buffer_anon(4096, PROT_NONE,
                MAP_PRIVATE | MAP_ANONYMOUS, &err) == PROT_NONE);
            assert(region.start_aligned == storage && region.total_size == 4096);
            assert(!err && !tcg_splitwx_diff);
        } else {
            assert(result == (PROT_READ | PROT_WRITE) && !err);
            assert(region.start_aligned == storage && region.total_size == 4096);
            assert(tcg_splitwx_diff == 4096 && !unmapped);
        }
    }
    puts("TCG anonymous allocation, Mach remap, protection and success checks passed");
}
'''
native_main = r'''
int main(void)
{
    Error *err = NULL;
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    int result = alloc_code_gen_buffer_splitwx_vmremap(page, &err);
    if (result < 0) {
        fprintf(stderr, "%s\n", err->message);
        return 1;
    }
    assert(result == (PROT_READ | PROT_WRITE) && !err);
    assert(region.total_size == page && tcg_splitwx_diff);
    unsigned char *rw = region.start_aligned;
    unsigned char *rx = (void *)((uintptr_t)rw + tcg_splitwx_diff);
    memset(rw, 0x5a, page);
    for (size_t i = 0; i < page; ++i) {
        assert(rx[i] == 0x5a);
    }
    assert(munmap(rx, page) == 0);
    assert(munmap(rw, page) == 0);
    assert(alloc_code_gen_buffer_anon(page, PROT_NONE,
        MAP_PRIVATE | MAP_ANONYMOUS, &err) == PROT_NONE);
    assert(munmap(region.start_aligned, page) == 0);
    puts("Native Mach VM TCG aliases share data correctly");
}
'''

with tempfile.TemporaryDirectory(prefix="tcg-remap-") as temp:
    path = Path(temp)
    src = path / "test.c"
    binary = path / "test"
    if args.native:
        source = common + allocator + darwin + native_main
    else:
        vmremap = darwin[darwin.index("static int alloc_code_gen_buffer_splitwx_vmremap("):]
        source = common + mock + allocator + vmremap + mock_main
    src.write_text(source)
    command = shlex.split(os.environ.get("CC", "cc"))
    command += ["-std=gnu11", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(binary)]
    if args.arm64e_link_only:
        command += ["-arch", "arm64e"]
    subprocess.run(command, check=True)
    if args.arm64e_link_only:
        archs = subprocess.check_output(["lipo", "-archs", str(binary)], text=True)
        assert archs.strip() == "arm64e", archs
        print("Mach VM TCG hooks linked as arm64e (not executed)")
    else:
        subprocess.run([str(binary)], check=True)
