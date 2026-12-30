#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare actual SoftFloat significand shifts against a native Fortran oracle."""
from itertools import product
import os
from pathlib import Path
import random
import re
import shlex
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
DRIVER = r"""
#include <inttypes.h>
#include <stdio.h>
int main(void)
{
    int op, count;
    uint64_t hi, lo, zh, zl;
    while (scanf("%d %d %" SCNx64 " %" SCNx64, &op, &count, &hi, &lo) == 4) {
        switch (op) {
        case 0: shift128Left(hi, lo, count, &zh, &zl); break;
        case 1: shift128Right(hi, lo, count, &zh, &zl); break;
        case 2: shift128RightJamming(hi, lo, count, &zh, &zl); break;
        default: return 1;
        }
        printf("%016" PRIX64 "%016" PRIX64 "\n", zh, zl);
    }
    return 0;
}
"""


def extract(source, name):
    match = re.search(r"static inline void\s+" + name + r"\s*\(", source)
    if not match:
        raise RuntimeError(f"missing SoftFloat helper {name}")
    end = source.index("\n}", match.start()) + 2
    return source[match.start():end] + "\n"


def vectors():
    mask = (1 << 64) - 1
    words = (0, 1, 2, 1 << 31, 1 << 63, mask, 0xaaaaaaaaaaaaaaaa)
    counts = (0, 1, 2, 31, 32, 63, 64, 65, 95, 96, 127, 128,
              129, 191, 192, 255, 1024, (1 << 31) - 1)
    yield from product(range(3), counts, words, words)
    for bit, count, op in product(range(128), counts, range(3)):
        value = 1 << bit
        yield op, count, value >> 64, value & mask
    rng = random.Random(0x5346)
    for _ in range(10000):
        yield rng.randrange(3), rng.randrange(257), rng.getrandbits(64), rng.getrandbits(64)


def main():
    fc = shlex.split(os.environ.get("WHP_HOST_FC", ""))
    if not fc:
        fc = next(([name] for name in ("flang", "flang-new", "gfortran")
                   if shutil.which(name)), [])
    if not fc:
        raise SystemExit("SoftFloat reference needs native flang or gfortran (WHP_HOST_FC)")
    cc = shlex.split(os.environ.get("WHP_HOST_CC", "cc"))
    source = (ROOT / "include/fpu/softfloat-macros.h").read_text(encoding="utf-8")
    code = "#include <stdint.h>\n" + "".join(extract(source, name) for name in
                    ("shift128Left", "shift128Right", "shift128RightJamming")) + DRIVER
    cases = list(vectors())
    data = "".join(f"{op} {count:10d} {hi:016X} {lo:016X}\n"
                   for op, count, hi, lo in cases)
    with tempfile.TemporaryDirectory(prefix="whp-softfloat-fortran-") as tmp:
        tmp = Path(tmp)
        c_src, c_exe, f_exe = tmp / "shift.c", tmp / "shift", tmp / "oracle"
        c_src.write_text(code, encoding="utf-8")
        subprocess.run([*cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                        str(c_src), "-o", str(c_exe)], check=True)
        subprocess.run([*fc, str(HERE / "softfloat-shift-reference.f90"),
                        "-o", str(f_exe)], check=True)
        actual, expected = (
            subprocess.check_output([str(exe)], input=data, text=True).splitlines()
            for exe in (c_exe, f_exe))
    if len(actual) != len(cases) or len(expected) != len(cases):
        raise RuntimeError("SoftFloat reference output length mismatch")
    for case, observed, wanted in zip(cases, actual, expected):
        if observed != wanted:
            raise AssertionError(f"SoftFloat {case}: C={observed}; Fortran={wanted}")
    print(f"SoftFloat Fortran reference: {len(cases)} cases agree")


if __name__ == "__main__":
    main()
