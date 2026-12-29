#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise real positional I/O wrappers and the optical/discard fallbacks."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "block/file-posix.c").read_text()
optical = source[source.index("static char *FindEjectableOpticalMedia("):
                 source.index("\nkern_return_t GetBSDPath(")]
discard = source[source.index("static int handle_aiocb_discard("):
                 source.index("\n/*\n * Help alignment probing")]
cc = shlex.split(os.environ.get("CC", "cc"))

# A minimal osdep header allows building the actual shared wrapper without
# configuring QEMU or using a disk image.
osdep = """
#include <stdbool.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>
#include <errno.h>
#ifndef __has_builtin
#define __has_builtin(x) 0
#endif
#if defined(__APPLE__)
#include <AvailabilityMacros.h>
#endif
"""
vector = r'''
#include "qemu/osdep.h"
#include "qemu/posix-iov.h"
#include <assert.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
int main(void)
{
    char first[] = "abc", second[] = "DEF";
    char one[3] = {0}, two[3] = {0};
    struct iovec write_iov[] = {{first, 3}, {second, 3}};
    struct iovec read_iov[] = {{one, 3}, {two, 3}};
    char path[] = "vector-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0 && unlink(path) == 0);
#ifdef EXPECT_UNAVAILABLE
    assert(!qemu_posix_iov_available());
    assert(qemu_pwritev(fd, write_iov, 2, 5) == -1 && errno == ENOSYS);
    assert(qemu_preadv(fd, read_iov, 2, 5) == -1 && errno == ENOSYS);
#else
    assert(qemu_posix_iov_available());
    assert(qemu_pwritev(fd, write_iov, 2, 5) == 6);
    assert(qemu_preadv(fd, read_iov, 2, 5) == 6);
    assert(!memcmp(one, first, 3) && !memcmp(two, second, 3));
    assert(lseek(fd, 0, SEEK_CUR) == 0);
    assert(qemu_preadv(fd, read_iov, 2, 9) == 2);
    assert(qemu_preadv(-1, read_iov, 2, 0) == -1 && errno == EBADF);
#endif
    assert(close(fd) == 0);
    return 0;
}
'''
optical_common = r'''
#include <assert.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define g_strdup strdup
#define trace_file_FindEjectableOpticalMedia(x) ((void)(x))
static void error_report(const char *fmt, ...) { (void)fmt; }
'''
optical_mock = r'''
typedef int kern_return_t;
typedef int io_iterator_t;
typedef int mach_port_t;
typedef const char *CFMutableDictionaryRef;
#define KERN_FAILURE 1
#define KERN_SUCCESS 0
#define MACH_PORT_NULL 0
#define IO_OBJECT_NULL 0
#define kIODVDMediaClass "DVD"
#define kIOCDMediaClass "CD"
#define kIOMediaEjectableKey "Ejectable"
#define kCFBooleanTrue 1
#define CFSTR(s) s
static int scenario, matches;
static CFMutableDictionaryRef IOServiceMatching(const char *s)
{
    if (scenario == 4 && !strcmp(s, "DVD")) {
        return NULL;
    }
    return s;
}
static void CFDictionarySetValue(CFMutableDictionaryRef d,
                                 const char *key, int value)
{
    assert(d && !strcmp(key, "Ejectable") && value);
}
static kern_return_t IOServiceGetMatchingServices(int port,
        CFMutableDictionaryRef d, io_iterator_t *iterator)
{
    assert(port == MACH_PORT_NULL && *iterator == IO_OBJECT_NULL);
    ++matches;
    if (!strcmp(d, "DVD")) {
        if (scenario == 1) {
            *iterator = 11;
            return KERN_SUCCESS;
        }
        if (scenario == 2 || scenario == 5) {
            *iterator = 99; /* an undefined output on failure */
            return KERN_FAILURE;
        }
    } else if (scenario == 2 || scenario == 4) {
        *iterator = 22;
    }
    return KERN_SUCCESS;
}
'''
optical_main = r'''
int main(void)
{
    for (scenario = 1; scenario <= 5; ++scenario) {
        io_iterator_t iterator = 77;
        matches = 0;
        char *type = FindEjectableOpticalMedia(&iterator);
        if (scenario == 1) {
            assert(type && !strcmp(type, "DVD") && iterator == 11);
            assert(matches == 1);
        } else if (scenario == 2 || scenario == 4) {
            assert(type && !strcmp(type, "CD") && iterator == 22);
            assert(matches == (scenario == 4 ? 1 : 2));
        } else {
            assert(!type && iterator == IO_OBJECT_NULL && matches == 2);
        }
        free(type);
    }
    return 0;
}
'''
discard_common = r'''
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
typedef struct { bool has_discard; int fd; } BDRVRawState;
typedef struct { BDRVRawState *opaque; } BlockDriverState;
typedef struct { BlockDriverState *bs; int aio_type, aio_offset, aio_nbytes; }
    RawPosixAIOData;
#define QEMU_AIO_BLKDEV 1
#ifdef F_PUNCHHOLE
typedef struct { int fp_flags, reserved, fp_offset, fp_length; } fpunchhole_t;
static int calls, failure;
static int fcntl(int fd, int request, fpunchhole_t *p)
{
    assert(fd == 7 && request == F_PUNCHHOLE);
    assert(!p->fp_flags && !p->reserved && p->fp_offset == 4 && p->fp_length == 8);
    if (++calls == 1) {
        errno = EINTR;
        return -1;
    }
    if (failure) {
        errno = failure;
        return -1;
    }
    return 0;
}
#endif
'''
discard_main = r'''
int main(void)
{
    BDRVRawState s = {true, 7};
    BlockDriverState bs = {&s};
    RawPosixAIOData a = {&bs, 0, 4, 8};
#ifdef F_PUNCHHOLE
    int errors[] = {0, ENODEV, ENOSYS, ENOTTY, EOPNOTSUPP, EINVAL, EACCES, EIO};
    for (int i = 0; i < sizeof(errors) / sizeof(errors[0]); ++i) {
        s.has_discard = true;
        calls = 0;
        failure = errors[i];
        int expected = i == 0 ? 0 : i < 5 ? -ENOTSUP : -failure;
        assert(handle_aiocb_discard(&a) == expected && calls == 2);
        assert(s.has_discard == (expected != -ENOTSUP));
        if (!s.has_discard) {
            assert(handle_aiocb_discard(&a) == -ENOTSUP && calls == 2);
        }
    }
#else
    assert(handle_aiocb_discard(&a) == -ENOTSUP && !s.has_discard);
#endif
    return 0;
}
'''

with tempfile.TemporaryDirectory(prefix="whp-io-compat-") as tmp:
    work = Path(tmp)
    (work / "qemu").mkdir()
    (work / "qemu/osdep.h").write_text(osdep)
    (work / "qemu/posix-iov.h").write_text(
        (ROOT / "include/qemu/posix-iov.h").read_text())

    def build(name, code, flags=(), run=True, libs=()):
        src = work / (name + ".c")
        exe = work / name
        src.write_text(code)
        subprocess.run(cc + ["-D_GNU_SOURCE", "-std=gnu11", "-Wall",
                            "-Wextra", "-Werror", "-Wno-unused-parameter",
                            "-Wno-sign-compare", "-I", str(work)]
                       + list(flags) + [str(src), "-o", str(exe)]
                       + list(libs), check=True, cwd=work)
        if run:
            subprocess.run([str(exe)], check=True, cwd=work)

    build("missing-vector", vector, ["-DEXPECT_UNAVAILABLE"])
    if sys.platform == "darwin":
        build("native-vector", vector, ["-DCONFIG_PREADV", "-DCONFIG_DARWIN",
                                      "-Werror=unguarded-availability"])
        # Link for Intel Catalina with today's SDK; do not execute it on an
        # Apple Silicon runner (nor claim a Catalina runtime test).
        build("legacy-deployment", vector,
              ["-DCONFIG_PREADV", "-DCONFIG_DARWIN",
               "-Werror=unguarded-availability", "-arch", "x86_64",
               "-mmacosx-version-min=10.15"], run=False)
        native_headers = """
#include <IOKit/IOKitLib.h>
#include <IOKit/storage/IOMedia.h>
#include <IOKit/storage/IOCDMedia.h>
#include <IOKit/storage/IODVDMedia.h>
#include <CoreFoundation/CoreFoundation.h>
"""
        build("native-optical", native_headers + optical_common + optical +
              r"""
int main(void) {
    io_iterator_t iterator;
    char *type = FindEjectableOpticalMedia(&iterator);
    free(type);
    if (iterator) { IOObjectRelease(iterator); }
    return 0;
}
""",
              ["-Werror=unguarded-availability", "-arch", "x86_64",
               "-mmacosx-version-min=10.15", "-Werror=deprecated-declarations"],
              run=False, libs=["-framework", "IOKit", "-framework", "CoreFoundation"])
    else:
        build("native-vector", vector, ["-DCONFIG_PREADV"])
        # Non-Clang/old deployment fallback must not call new symbols.
        build("old-deployment", vector,
              ["-DCONFIG_PREADV", "-DCONFIG_DARWIN",
               "-DMAC_OS_X_VERSION_MIN_REQUIRED=101500", "-DEXPECT_UNAVAILABLE"])
    build("optical", optical_common + optical_mock + optical + optical_main)
    build("discard", discard_common + discard + discard_main,
          ["-DCONFIG_DARWIN", "-DF_PUNCHHOLE=99"])
    build("old-sdk-discard", discard_common + discard + discard_main,
          ["-DCONFIG_DARWIN"])

print("Darwin I/O compatibility: vector I/O, optical selection, discard passed")
