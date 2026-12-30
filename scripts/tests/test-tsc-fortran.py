#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare actual QEMU TSC and RDTSC helpers to a native Fortran oracle."""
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

RDTSC_STUBS = r"""
#include <inttypes.h>
#include <stdio.h>
#define CR4_TSD_MASK 4
#define HF_CPL_MASK 3
#define EXCP0D_GPF 13
#define SVM_EXIT_RDTSC 0x6e
#define GETPC() 0
#define R_EAX 0
#define R_EDX 1
static void raise_exception_ra(CPUX86State *env, int exc, uintptr_t pc)
{
    (void)env; (void)exc; (void)pc;
    assert(0);
}
static void cpu_svm_check_intercept_param(CPUX86State *env, int code,
                                          int param, uintptr_t pc)
{
    (void)env; (void)code; (void)param; (void)pc;
}
"""

DRIVER = r"""
int main(void)
{
    int enabled;
    CPUX86State env = {0};
    while (scanf("%d %" SCNd64 " %" SCNd64 " %" SCNd64 " %" SCNu64,
                 &enabled, &now, &env.tsc_khz, &elapsed, &env.tsc_offset) == 5) {
        tcg = enabled != 0;
        helper_rdtsc(&env);
        printf("%" PRIu64 " %" PRIu64 " %" PRIu64 "\n", cpu_get_tsc(&env),
               env.regs[R_EAX], env.regs[R_EDX]);
    }
    return 0;
}
"""


def vectors():
    lo, hi, mask = -(1 << 63), (1 << 63) - 1, (1 << 64) - 1
    for enabled, now, khz, elapsed, offset in product(
            (0, 1), (lo, -1000000, -1, 0, 1, 4, 5, 999999, 1000000, 10**9, hi-1, hi),
            (-1, 0, 1, 200000, 999999, 1000000, 1000001, 3000000, 2**32, hi//1000, hi),
            (-1, 0, 987654321), (0, 1, 2**32-1, 2**63, mask)):
        yield enabled, now, khz, elapsed, offset
    rng = random.Random(0x545343)
    for _ in range(10000):
        yield (rng.randrange(2), rng.randint(lo, hi), rng.randint(-1, hi),
               rng.randint(lo, hi), rng.randint(0, mask))


def extract(path, start, end):
    source = (ROOT / path).read_text(encoding="utf-8")
    first = source.index(start)
    return source[first:source.index(end, first)]


def main():
    fc = shlex.split(os.environ.get("WHP_HOST_FC", ""))
    if not fc:
        fc = next(([name] for name in ("flang", "flang-new", "gfortran")
                   if shutil.which(name)), [])
    if not fc:
        raise SystemExit("TSC reference requires native flang or gfortran; set WHP_HOST_FC")
    cc = shlex.split(os.environ.get("WHP_HOST_CC", "cc"))
    stubs = runpy.run_path(str(HERE / "test-x86-tcg-tsc.py"))["STUBS"]
    old = "    int64_t tsc_khz;\n"
    if stubs.count(old) != 1:
        raise RuntimeError("TSC test CPU state stub changed")
    stubs = stubs.replace(old, old + "    uint64_t tsc_offset, regs[2], cr[5], hflags;\n")
    core = extract("hw/i386/x86-cpu.c", "uint64_t cpu_get_tsc(", "\n/* IRQ handling */")
    rdtsc = extract("target/i386/tcg/misc_helper.c", "void helper_rdtsc(",
                    "\nG_NORETURN void helper_rdpmc(")
    cases = list(vectors())
    data = "".join(" ".join(map(str, case)) + "\n" for case in cases)
    with tempfile.TemporaryDirectory(prefix="whp-tsc-fortran-") as tmp:
        tmp = Path(tmp)
        c_src, c_exe, f_exe = tmp / "tsc.c", tmp / "tsc", tmp / "oracle"
        c_src.write_text(stubs + RDTSC_STUBS + core + rdtsc + DRIVER, encoding="utf-8")
        subprocess.run([*cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=undefined", str(c_src), "-o", str(c_exe)], check=True)
        subprocess.run([*fc, str(HERE / "tsc-reference.f90"), "-o", str(f_exe)], check=True)
        actual, expected = (
            subprocess.check_output([str(exe)], input=data, text=True).splitlines()
            for exe in (c_exe, f_exe))
    if len(actual) != len(cases) or len(expected) != len(cases):
        raise RuntimeError("TSC reference output length mismatch")
    for case, observed, wanted in zip(cases, actual, expected):
        if observed != wanted:
            raise AssertionError(f"TSC {case}: C={observed}; Fortran={wanted}")
    print(f"TSC Fortran reference: {len(cases)} cases agree")


if __name__ == "__main__":
    main()
