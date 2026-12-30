#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check TCG division/remainder folding with a native Fortran oracle."""
from itertools import product
import os
from pathlib import Path
import random
import shlex
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
STUBS = r"""
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <inttypes.h>
#include <stdlib.h>
typedef enum { TCG_TYPE_I32, TCG_TYPE_I64 } TCGType;
typedef enum {
    INDEX_op_divs, INDEX_op_divu, INDEX_op_rems, INDEX_op_remu
} TCGOpcode;
"""
DRIVER = r"""
int main(void)
{
    unsigned bits, op;
    uint64_t x, y;
    while (scanf("%u %u %" SCNu64 " %" SCNu64, &bits, &op, &x, &y) == 4) {
        printf("%" PRIu64 "\n",
               do_constant_folding(op, bits == 32 ? TCG_TYPE_I32 : TCG_TYPE_I64,
                                   x, y));
    }
    return 0;
}
"""


def extract(source):
    """Keep the actual helper, four switch arms, and width-normalizing wrapper."""
    start = source.index("static uint64_t fold_signed_divrem(")
    fold = source.index("static uint64_t do_constant_folding_2(", start)
    helper = source[start:fold]
    switch = source.index("    switch (op) {", fold)
    cases = source.index("    case INDEX_op_divs:", switch)
    end = source.index("    default:", cases)
    wrapper = source.index("static uint64_t do_constant_folding(", end)
    wrapper_end = source.index("\n}", wrapper) + 2
    signature = source[fold:source.index("{", fold)]
    return (helper + signature + "{\n    switch (op) {\n" + source[cases:end]
            + "    default: abort();\n    }\n}\n"
            + source[wrapper:wrapper_end] + "\n")


def vectors():
    mask = (1 << 64) - 1
    edges = (0, 1, 2, 3, (1 << 31) - 1, 1 << 31, (1 << 31) + 1,
             (1 << 32) - 1, 1 << 32, (1 << 63) - 1, 1 << 63,
             (1 << 63) + 1, mask - 1, mask)
    yield from product((32, 64), range(4), edges, edges)
    rng = random.Random(0x544347)
    for _ in range(20000):
        yield (rng.choice((32, 64)), rng.randrange(4),
               rng.getrandbits(64), rng.getrandbits(64))


def main():
    fc = shlex.split(os.environ.get("WHP_HOST_FC", ""))
    if not fc:
        fc = next(([name] for name in ("flang", "flang-new", "gfortran")
                   if shutil.which(name)), [])
    if not fc:
        raise SystemExit("TCG reference requires native flang or gfortran "
                         "(set WHP_HOST_FC)")
    cc = shlex.split(os.environ.get("WHP_HOST_CC", "cc"))
    source = (ROOT / "tcg/optimize.c").read_text(encoding="utf-8")
    cases = list(vectors())
    data = "".join(" ".join(map(str, case)) + "\n" for case in cases)
    with tempfile.TemporaryDirectory(prefix="whp-tcg-fortran-") as tmp:
        tmp = Path(tmp)
        c_src, c_exe, f_exe = tmp / "fold.c", tmp / "fold", tmp / "oracle"
        c_src.write_text(STUBS + extract(source) + DRIVER, encoding="utf-8")
        subprocess.run([*cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                        str(c_src), "-o", str(c_exe)], check=True)
        subprocess.run([*fc, str(HERE / "tcg-divrem-reference.f90"),
                        "-o", str(f_exe)], check=True)
        actual, expected = (
            subprocess.check_output([str(exe)], input=data, text=True).splitlines()
            for exe in (c_exe, f_exe))
    if len(actual) != len(cases) or len(expected) != len(cases):
        raise RuntimeError("TCG reference output length mismatch")
    for case, observed, wanted in zip(cases, actual, expected):
        if observed != wanted:
            raise AssertionError(f"TCG {case}: C={observed}; Fortran={wanted}")
    print(f"TCG Fortran reference: {len(cases)} cases agree")


if __name__ == "__main__":
    main()
