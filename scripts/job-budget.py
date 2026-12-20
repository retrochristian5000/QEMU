#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
from __future__ import annotations
import argparse
import os
import platform
import subprocess
from typing import Mapping

MACOS_POWER_PROFILES = ("auto", "eco", "balanced", "performance")
GIB = 1024 ** 3
# Scheduling estimate, not a hard limit on a compiler's resident memory.
MACOS_JOB_MEMORY = 3 * GIB // 2
# LLVM's heaviest translation units need about twice the general estimate.
LLVM_COMPILE_JOB_MEMORY = 3 * GIB
# The native LLVM compile pool was a fixed 2 on macOS; never go below it
# unless the CPU profile itself allows fewer jobs.
LLVM_COMPILE_POOL_FLOOR = 2
# Without LTO a release LLVM link stays well below this; links share the
# half of RAM that the compile pool leaves, and never drop below the former 2.
LLVM_LINK_JOB_MEMORY = 4 * GIB
LLVM_LINK_POOL_FLOOR = 2


def macos_usable_memory() -> int:
    """Prefer usable physical memory, falling back to installed capacity."""
    for key in ("hw.memsize_usable", "hw.memsize"):
        try:
            result = subprocess.run(
                ["/usr/sbin/sysctl", "-n", key],
                capture_output=True, text=True, check=True, timeout=2,
            )
            size = int(result.stdout.strip(), 10)
        except (OSError, subprocess.SubprocessError, ValueError):
            continue
        if size > 0:
            return size
    return 0


def macos_memory_job_limit(memory_bytes: int,
                           job_memory: int = MACOS_JOB_MEMORY) -> int:
    """Budget at most half the usable RAM for concurrent build jobs."""
    if memory_bytes <= 0:
        return 2
    return max(1, (memory_bytes // 2) // job_memory)


def _positive_int(name: str, value: str) -> int:
    try:
        number = int(value, 10)
    except ValueError as exc:
        raise ValueError(f"{name} must be a positive integer: {value}") from exc
    if number < 1:
        raise ValueError(f"{name} must be a positive integer: {value}")
    return number

def recommended_macos_jobs(profile: str, cpu_count: int) -> int:
    if profile not in MACOS_POWER_PROFILES:
        raise ValueError(
            "MACOS_BUILD_POWER must be one of: "
            + ", ".join(MACOS_POWER_PROFILES)
            + f": {profile}"
        )
    total = max(1, cpu_count)
    if profile == "performance":
        return total
    if profile == "eco":
        return min(2, total)
    # Auto uses the conservative CPU budget; resolve_jobs also caps by RAM.
    if total <= 2:
        return total
    return min(6, max(2, (total + 1) // 2))

def resolve_jobs(
    environ: Mapping[str, str] | None = None,
    *,
    system: str | None = None,
    cpu_count: int | None = None,
    memory_bytes: int | None = None,
) -> int:
    env = os.environ if environ is None else environ
    explicit = env.get("JOBS", "")
    if explicit:
        return _positive_int("JOBS", explicit)
    total = max(1, cpu_count if cpu_count is not None else (os.cpu_count() or 1))
    host_system = system if system is not None else platform.system()
    if host_system != "Darwin":
        return total
    profile = env.get("MACOS_BUILD_POWER", "balanced")
    cpu_jobs = recommended_macos_jobs(profile, total)
    memory = macos_usable_memory() if memory_bytes is None else memory_bytes
    return min(cpu_jobs, macos_memory_job_limit(memory))

def llvm_compile_pool(
    environ: Mapping[str, str] | None = None,
    *,
    cpu_count: int | None = None,
    memory_bytes: int | None = None,
) -> int:
    """Default macOS native LLVM compile pool.

    Follows the power profile and RAM like resolve_jobs, at the larger LLVM
    per-job estimate. Explicit JOBS sets the overall -j, not this pool.
    """
    env = os.environ if environ is None else environ
    total = max(1, cpu_count if cpu_count is not None else (os.cpu_count() or 1))
    profile = env.get("MACOS_BUILD_POWER", "balanced")
    cpu_jobs = recommended_macos_jobs(profile, total)
    memory = macos_usable_memory() if memory_bytes is None else memory_bytes
    scaled = min(cpu_jobs, macos_memory_job_limit(memory, LLVM_COMPILE_JOB_MEMORY))
    return max(min(LLVM_COMPILE_POOL_FLOOR, cpu_jobs), scaled)

def llvm_link_pool(
    environ: Mapping[str, str] | None = None,
    *,
    compile_jobs: int | None = None,
    cpu_count: int | None = None,
    memory_bytes: int | None = None,
) -> int:
    """Default macOS native LLVM link pool, alongside a given compile pool.

    compile_jobs of 0 means an unlimited compile pool, bounded by the CPU
    budget; None means the default compile pool.
    """
    env = os.environ if environ is None else environ
    total = max(1, cpu_count if cpu_count is not None else (os.cpu_count() or 1))
    cpu_jobs = recommended_macos_jobs(env.get("MACOS_BUILD_POWER", "balanced"), total)
    memory = macos_usable_memory() if memory_bytes is None else memory_bytes
    if compile_jobs is None:
        compile_jobs = llvm_compile_pool(env, cpu_count=total, memory_bytes=memory)
    elif compile_jobs == 0:
        compile_jobs = cpu_jobs
    spare = max(0, memory // 2 - compile_jobs * LLVM_COMPILE_JOB_MEMORY)
    return max(LLVM_LINK_POOL_FLOOR, min(cpu_jobs, spare // LLVM_LINK_JOB_MEMORY))

def main() -> int:
    parser = argparse.ArgumentParser()
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--print-jobs", action="store_true")
    mode.add_argument("--llvm-compile-pool", action="store_true")
    mode.add_argument("--llvm-link-pool", action="store_true")
    parser.add_argument("--compile-pool", type=int, metavar="JOBS",
                        help="compile pool in use; 0 means unlimited")
    args = parser.parse_args()
    if args.compile_pool is not None and not args.llvm_link_pool:
        parser.error("--compile-pool only applies to --llvm-link-pool")
    if args.compile_pool is not None and args.compile_pool < 0:
        parser.error("--compile-pool must not be negative")
    try:
        if args.llvm_link_pool:
            jobs = llvm_link_pool(compile_jobs=args.compile_pool)
        elif args.llvm_compile_pool:
            jobs = llvm_compile_pool()
        else:
            jobs = resolve_jobs()
    except ValueError as exc:
        parser.error(str(exc))
    print(jobs)
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
