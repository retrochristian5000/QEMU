#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Test the actual Meson memory-lock probes and OS helper without wiring RAM."""

import errno
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CC = shlex.split(os.environ.get("CC", "cc"))
MESON = shlex.split(os.environ.get("MESON", "meson"))


def probe(directory, host_os):
    # Extract the actual checks, not a separately maintained policy model.
    source = (ROOT / "meson.build").read_text()
    start = source.index("\n\n", source.index("return signalfd(")) + 2
    end = source.index("\nhave_l2tpv3", start)
    project = directory / host_os
    project.mkdir()
    (project / "meson.build").write_text(
        "project('memory-lock-probe', 'c')\n"
        "cc = meson.get_compiler('c')\n"
        "host_os = '" + host_os + "'\n"
        "config_host_data = configuration_data()\n"
        # Model a declared, linkable syscall stub, including both flag spellings.
        "osdep_prefix = '''\n#include <sys/mman.h>\n#include <errno.h>\n"
        "#ifndef MCL_ONFAULT\n#define MCL_ONFAULT 4\n#endif\n"
        "static int lock_stub(int flags) { (void)flags; return -1; }\n"
        "#define mlockall lock_stub\n'''\n"
        + source[start:end] +
        "\nconfigure_file(output: 'config.h', configuration: config_host_data)\n"
    )
    subprocess.run(MESON + ["setup", str(project / "build"), str(project)],
                   check=True, stdout=subprocess.DEVNULL)
    config = (project / "build/config.h").read_text()
    for macro in ("HAVE_MLOCKALL", "HAVE_MLOCK_ONFAULT"):
        enabled = "#define " + macro in config
        assert enabled == (host_os != "darwin"), (host_os, macro, config)


def helper(directory, filename, defines):
    source = (ROOT / filename).read_text()
    start = source.index("int os_mlock(bool on_fault)")
    end = source.index("\n}", start) + 2
    harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#define MCL_CURRENT 1
#define MCL_FUTURE 2
#define MCL_ONFAULT 4
static int called, flags_seen, fail;
static int mlockall(int flags)
{
    called++;
    flags_seen = flags;
    errno = fail;
    return fail ? -1 : 0;
}
'''
    harness += source[start:end]
    harness += r'''
int main(void)
{
    errno = EIO;
#ifndef HAVE_MLOCKALL
    assert(os_mlock(false) == -ENOSYS);
    assert(os_mlock(true) == -ENOSYS);
    assert(called == 0);
#else
    assert(os_mlock(false) == 0 && flags_seen == 3);
    fail = EPERM;
    assert(os_mlock(false) == -EPERM && flags_seen == 3);
    fail = ENOMEM;
    assert(os_mlock(false) == -ENOMEM);
    fail = ENOSYS;
    assert(os_mlock(false) == -ENOSYS);
    fail = 0;
#ifdef HAVE_MLOCK_ONFAULT
    assert(os_mlock(true) == 0 && flags_seen == 7);
    assert(called == 5);
#else
    assert(os_mlock(true) == -ENOTSUP && called == 4);
#endif
#endif
    return 0;
}
'''
    c = directory / "helper.c"
    exe = directory / "helper"
    c.write_text(harness)
    subprocess.run(CC + ["-std=c11", *defines, str(c), "-o", str(exe)],
                   check=True)
    subprocess.run([str(exe)], check=True)


def startup(directory):
    source = (ROOT / "system/vl.c").read_text()
    start = source.index("static void realtime_init(void)")
    end = source.index("\n}", start) + 2
    c = directory / "startup.c"
    exe = directory / "startup"
    c.write_text(r"""
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define error_report(...) fprintf(stderr, __VA_ARGS__)
static int mlock_state, status, calls;
static bool should_mlock(int state) { return state != 0; }
static bool is_mlock_on_fault(int state) { return state == 2; }
static int os_mlock(bool on_fault)
{
    assert(on_fault == (mlock_state == 2));
    calls++;
    errno = EIO; /* Deliberately stale; the return value is authoritative. */
    return status;
}
""" + source[start:end] + r"""
int main(int argc, char **argv)
{
    assert(argc == 3);
    mlock_state = atoi(argv[1]);
    status = -atoi(argv[2]);
    realtime_init();
    assert(calls == (mlock_state != 0));
    return 0;
}
""")
    subprocess.run(CC + ["-std=c11", str(c), "-o", str(exe)], check=True)
    for state, mode in ((0, "off"), (1, "on"), (2, "on-fault")):
        for error in (0, errno.EPERM, errno.ENOMEM, errno.ENOSYS):
            result = subprocess.run([str(exe), str(state), str(error)],
                                    capture_output=True, text=True)
            if error and state:
                assert result.returncode == 1, result
                assert "mem-lock=" + mode in result.stderr, result
                assert os.strerror(error) in result.stderr, result
            else:
                assert result.returncode == 0 and not result.stderr, result


def native_darwin(directory):
    # Passing zero cannot wire memory, even if a future kernel adds support.
    c = directory / "native.c"
    exe = directory / "native"
    c.write_text("""
#include <assert.h>
#include <errno.h>
#include <sys/mman.h>
int main(void)
{
    errno = 0;
    assert(mlockall(0) == -1 && errno == ENOSYS);
    assert(munlockall() == -1 && errno == ENOSYS);
    return 0;
}
""")
    subprocess.run(CC + [str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)


with tempfile.TemporaryDirectory(prefix="whp-xnu-lock-") as tmp:
    directory = Path(tmp)
    for host_os in ("darwin", "linux", "freebsd"):
        probe(directory, host_os)
    for filename in ("os-posix.c", "os-wasm.c"):
        for defines in ([], ["-DHAVE_MLOCKALL"],
                        ["-DHAVE_MLOCKALL", "-DHAVE_MLOCK_ONFAULT"]):
            helper(directory, filename, defines)
    startup(directory)
    if sys.platform == "darwin":
        native_darwin(directory)
        print("Native Darwin mlockall/munlockall stubs confirmed")

print("Darwin/Linux/FreeBSD Meson probes and six memory-lock helper variants and 12 startup cases passed")
