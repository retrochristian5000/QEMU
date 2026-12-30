#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Optional host-only Fortran differential test of actual QEMU PIT helpers."""
from itertools import product
import os
from pathlib import Path
import random
import runpy
import shlex
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
DRIVER = r"""
#include <stdio.h>
#include <inttypes.h>
int main(void)
{
    int mode, count, gate;
    int64_t epoch, now, next;
    int out;
    while (scanf("%d %d %d %" SCNd64 " %" SCNd64,
                 &mode, &count, &gate, &epoch, &now) == 5) {
        PITChannelState s = { .count = count, .mode = mode, .gate = gate,
                              .count_load_time = epoch };
        pit_get_irq_timing(&s, now, &out, &next);
        printf("%d %" PRId64 "\n", out, next);
    }
    return 0;
}
"""


def vectors():
    lo, hi = -(1 << 63), (1 << 63) - 1
    for mode, count, gate, epoch in product(
            range(8), (0, 1, 2, 3, 5, 1000, 65535, 65536), (0, 1),
            (lo, -10**15, -10000, 0, 10000, hi - 100000, hi)):
        for now in sorted({lo, hi, hi - 1, epoch, max(lo, epoch - 1),
                           min(hi, epoch + 1), min(hi, epoch + 839),
                           min(hi, epoch + 100000000)}):
            yield mode, count, gate, epoch, now
    # Exercise both sides of exact tick boundaries for nonnegative clocks.
    for mode, count, tick in product(range(8), (2, 3, 5, 65536),
                                     (0, 1, 2, 3, 4, 5, 65535, 65536)):
        boundary = (tick * 1000000000 + 1193181) // 1193182
        for offset in (-1, 0, 1):
            yield mode, count, 1, 0, max(0, boundary + offset)
    rng = random.Random(8254)
    for _ in range(10000):
        yield (rng.randrange(8), rng.randrange(65537), rng.randrange(2),
               rng.randint(lo, hi), rng.randint(lo, hi))


def main():
    fc = shlex.split(os.environ.get("WHP_HOST_FC", ""))
    if not fc:
        fc = next(([name] for name in ("flang", "flang-new", "gfortran")
                   if shutil.which(name)), [])
    if not fc:
        raise SystemExit("Fortran reference requires a native flang or gfortran "
                         "(set WHP_HOST_FC explicitly)")
    cc = shlex.split(os.environ.get("WHP_HOST_CC", "cc"))
    helpers = runpy.run_path(str(HERE / "test-i8254-irq-timing.py"))
    source = (ROOT / "hw/timer/i8254_common.c").read_text(encoding="utf-8")
    start = source.index("static uint64_t pit_elapsed_ticks(")
    end = source.index("\nvoid pit_get_channel_info_common(", start)
    cases = list(vectors())
    data = "".join(" ".join(map(str, case)) + "\n" for case in cases)
    with tempfile.TemporaryDirectory(prefix="whp-pit-fortran-") as tmp:
        tmp = Path(tmp)
        c_src, c_exe, f_exe = tmp / "pit.c", tmp / "pit", tmp / "oracle"
        c_src.write_text(helpers["STUBS"] + source[start:end] + DRIVER,
                         encoding="utf-8")
        subprocess.run([*cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=undefined", str(c_src), "-o", str(c_exe)],
                       check=True)
        subprocess.run([*fc, str(HERE / "pit-reference.f90"), "-o", str(f_exe)],
                       check=True)
        actual, expected = (
            subprocess.check_output([str(exe)], input=data, text=True).splitlines()
            for exe in (c_exe, f_exe))
    if len(actual) != len(cases) or len(expected) != len(cases):
        raise RuntimeError("PIT reference output length mismatch")
    for case, observed, wanted in zip(cases, actual, expected):
        if observed != wanted:
            raise AssertionError(f"PIT {case}: C={observed}; Fortran={wanted}")
    print(f"PIT Fortran reference: {len(cases)} cases agree")


if __name__ == "__main__":
    main()
