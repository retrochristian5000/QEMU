#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check guest CPU firmware selection, then optionally read loaded ROM bytes."""
import argparse
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser()
parser.add_argument("--qemu", type=Path)
args = parser.parse_args()
source = (ROOT / "hw/ppc/ppc.c").read_text()
start = source.index("static const char *ppc_openbios_tuned_name(")
end = source.index("\nstatic void cpu_ppc_tb_stop", start)
selection = source[start:end]
harness = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "target/ppc/cpu-models.h"
#define QEMU_FILE_TYPE_BIOS 1
static unsigned tries, warnings;
static const char *present, *last;
static char *qemu_find_file(int type, const char *name)
{
    assert(type == QEMU_FILE_TYPE_BIOS);
    ++tries;
    last = name;
    return present && strcmp(name, present) == 0 ? strdup(name) : NULL;
}
static void warn_report(const char *fmt, const char *name)
{
    assert(strstr(fmt, "not found") && strstr(name, "tuned"));
    ++warnings;
}
'''
main = r'''
static void check(uint32_t pvr, const char *expected)
{
    const char *name = NULL;
    char *path;
    tries = warnings = 0;
    present = expected;
    path = ppc_find_openbios(pvr, NULL, &name);
    assert(path && !strcmp(path, expected) && !strcmp(name, expected));
    assert(tries == 1 && warnings == 0);
    free(path);

    tries = warnings = 0;
    present = "openbios-ppc";
    path = ppc_find_openbios(pvr, NULL, &name);
    assert(path && !strcmp(path, present) && !strcmp(name, present));
    bool tuned = strcmp(expected, present) != 0;
    assert(tries == 1U + tuned && warnings == tuned);
    free(path);

    tries = warnings = 0;
    present = "explicit.rom";
    path = ppc_find_openbios(pvr, "explicit.rom", &name);
    assert(path && !strcmp(name, present) && tries == 1 && warnings == 0);
    free(path);

    tries = warnings = 0;
    present = "openbios-ppc";
    path = ppc_find_openbios(pvr, "missing.rom", &name);
    assert(!path && !strcmp(name, "missing.rom") && tries == 1 && warnings == 0);
}
int main(void)
{
    check(CPU_POWERPC_7x0_v31, "openbios-ppc-tuned-750");
    check(CPU_POWERPC_750CXE_v31, "openbios-ppc-tuned-750");
    check(CPU_POWERPC_750FX_v23, "openbios-ppc-tuned-750");
    check(CPU_POWERPC_750GX_v12, "openbios-ppc-tuned-750");
    check(CPU_POWERPC_7x0P, "openbios-ppc-tuned-750");
    check(CPU_POWERPC_7400_v29, "openbios-ppc-tuned-7400");
    check(CPU_POWERPC_7410_v14, "openbios-ppc-tuned-7400");
    check(CPU_POWERPC_7450_v21, "openbios-ppc-tuned-7450");
    check(CPU_POWERPC_74x5_v34, "openbios-ppc-tuned-7450");
    check(CPU_POWERPC_74x7A_v12, "openbios-ppc-tuned-7450");
    check(CPU_POWERPC_7448_v21, "openbios-ppc-tuned-7450");
    check(CPU_POWERPC_604, "openbios-ppc");
    check(CPU_POWERPC_603, "openbios-ppc");
    check(0xffffffff, "openbios-ppc");
#ifdef TARGET_PPC64
    check(CPU_POWERPC_970_v22, "openbios-ppc-tuned-970");
    check(CPU_POWERPC_970FX_v31, "openbios-ppc-tuned-970");
    check(CPU_POWERPC_970MP_v11, "openbios-ppc-tuned-970");
#else
    check(0x00390202, "openbios-ppc");
#endif
    present = NULL;
    const char *name;
    assert(!ppc_find_openbios(CPU_POWERPC_7400_v29, NULL, &name));
    assert(!strcmp(name, "openbios-ppc"));
    puts("OpenBIOS CPU / explicit firmware / missing ROM checks passed");
}
'''
with tempfile.TemporaryDirectory(prefix="openbios-cpu-rom-") as tmp:
    work = Path(tmp)
    test = work / "test.c"
    test.write_text(harness + "#include <stdbool.h>\n" + selection + main)
    for flags in ([], ["-DTARGET_PPC64"]):
        exe = work / "test"
        subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                       ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT)] +
                       flags + [str(test), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)

    # A raw ROM with a unique marker at its base is enough to observe the
    # exact populated PROM before any guest code executes.
    if args.qemu:
        binary = args.qemu.resolve()
        files = {"openbios-ppc": 0x34, "openbios-ppc-tuned-750": 0x75,
                 "openbios-ppc-tuned-7400": 0x74,
                 "openbios-ppc-tuned-7450": 0x45, "explicit.rom": 0x5a}
        for name, val in files.items():
            (work / name).write_bytes(bytes([val]) * (1024 * 1024))

        def loaded(machine, cpu, address, expected, explicit=None):
            command = [str(binary), "-M", machine, "-L", str(work),
                       "-display", "none", "-audio", "none", "-nodefaults",
                       "-serial", "none", "-monitor", "none", "-S", "-qmp", "stdio"]
            if cpu:
                command += ["-cpu", cpu]
            if explicit:
                command += ["-bios", str(work / explicit)]
            qmp = [{"execute": "qmp_capabilities"},
                   {"execute": "human-monitor-command",
                    "arguments": {"command-line": f"xp /1bx {address:#x}"}},
                   {"execute": "quit"}]
            result = subprocess.run(command, input="\n".join(map(json.dumps, qmp)) + "\n",
                                    capture_output=True, text=True, timeout=30)
            assert result.returncode == 0, result.stderr + result.stdout
            replies = [json.loads(line) for line in result.stdout.splitlines()]
            match = any(isinstance(r.get("return"), str) and
                        re.search(rf":\s+0x{expected:02x}\b", r["return"])
                        for r in replies)
            assert match, (machine, cpu, expected, result.stdout)
            print(f"{machine} {cpu or 'default'} loaded ROM marker {expected:#x}")

        loaded("g3beige", "750", 0xffc00000, 0x75)
        loaded("mac99", "7400_v2.9", 0xfff00000, 0x74)
        loaded("mac99", "7450", 0xfff00000, 0x45)
        loaded("powermac3_1", None, 0xfff00000, 0x74)
        loaded("powermac3_1", "7400", 0xfff00000, 0x5a, "explicit.rom")
        loaded("40p", "604", 0xfff00000, 0x34)
