#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build a native CMake from the pinned fork, without CMake or LLVM inputs."""

from __future__ import annotations

import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from cmake_producer import CMakeProducerError, inspect_cmake
from bootstrap_env import seed_directory
from bootstrap_env import probe_timeout, require_uninterrupted_probe
from bootstrap_env import (clean_host_environment, reconcile_submodule, select_native_sdk,
                           select_host_config_shell, bind_host_config_shell)

SUBMODULE = Path("toolchains/cmake")
SCHEMA = "4"
MINIMUM = (3, 20)


def admitted_tool(seed: str, option: str) -> str:
    adapter = seed_directory(ROOT) / seed
    if not adapter.is_file():
        raise RuntimeError(f"native {seed} adapter is missing: {adapter}")
    # Several POSIX seed adapters are tracked without executable mode
    # (100644), including make.sh. Run their readable source via /bin/sh;
    # the selected compiler/Make binary still must be executable.
    result = subprocess.run(
        ["/bin/sh", str(adapter), option], capture_output=True,
        text=True, check=False,
    )
    path = result.stdout.strip()
    if (result.returncode or not path or "\n" in path
            or not Path(path).is_absolute() or not Path(path).is_file()
            or not os.access(path, os.X_OK)):
        raise RuntimeError(
            f"native {seed} did not select an executable: "
            f"{result.stderr.strip() or path or 'missing'}"
        )
    return path


def version(tool: str) -> str:
    result = subprocess.run(
        [tool, "--version"], capture_output=True, text=True, check=False,
    )
    if result.returncode or not result.stdout.strip():
        raise RuntimeError(f"native tool cannot report its version: {tool}")
    return result.stdout.splitlines()[0]


def usable(binary: Path) -> bool:
    if not binary.is_file() or not os.access(binary, os.X_OK):
        return False
    banner = subprocess.run(
        [str(binary), "--version"], capture_output=True, text=True,
        check=False, timeout=probe_timeout(),
    )
    require_uninterrupted_probe(banner, "cached CMake version")
    match = (re.match(r"^cmake version ([0-9]+)\.([0-9]+)", banner.stdout)
             if banner.returncode == 0 else None)
    if not match or tuple(map(int, match.groups())) < MINIMUM:
        return False
    features = subprocess.run(
        [str(binary), "-E", "capabilities"], capture_output=True,
        text=True, check=False, timeout=probe_timeout(),
    )
    require_uninterrupted_probe(features, "cached CMake capabilities")
    if features.returncode:
        return False
    try:
        generators = json.loads(features.stdout).get("generators")
        if not isinstance(generators, list) or not any(
                isinstance(item, dict) and item.get("name") == "Ninja"
                for item in generators):
            return False
        inspect_cmake(binary)
        return True
    except (ValueError, AttributeError, CMakeProducerError):
        return False


def bootstrap_features() -> tuple[str, ...]:
    cpack = os.environ.get("WHP_CMAKE_BUILD_CPACK", "0")
    if cpack not in ("0", "1"):
        raise RuntimeError("WHP_CMAKE_BUILD_CPACK must be 0 or 1")
    pch = os.environ.get("WHP_CMAKE_BUILD_PCH", "0")
    if pch not in ("0", "1"):
        raise RuntimeError("WHP_CMAKE_BUILD_PCH must be 0 or 1")
    debugger = os.environ.get("WHP_CMAKE_BUILD_DEBUGGER", "0")
    if debugger not in ("0", "1"):
        raise RuntimeError("WHP_CMAKE_BUILD_DEBUGGER must be 0 or 1")
    return ("-DCMAKE_USE_OPENSSL=OFF", "-DBUILD_TESTING=OFF",
            "-DCMake_BUILD_PROFILE=Minimal",
            "-DCMake_ENABLE_DEBUGGER=" + ("ON" if debugger == "1" else "OFF"),
            "-DBUILD_CursesDialog=OFF",
            "-DCMake_BUILD_PCH=" + ("ON" if pch == "1" else "OFF"),
            "-DCMake_BUILD_CPACK=" + ("ON" if cpack == "1" else "OFF"))


def select_cmake_config_shell() -> str:
    env = clean_host_environment(os.environ)
    explicit = env.get("WHP_BUILD_BASH", "")
    if env.get("CONFIG_SHELL") and not explicit:
        return select_host_config_shell(env)
    adapter = seed_directory(ROOT) / "bash.sh"
    result = subprocess.run(
        ["/bin/sh", str(adapter), "--print-bash" if explicit else "--print-seed"],
        env=env, capture_output=True, text=True, check=False, timeout=probe_timeout(),
    )
    require_uninterrupted_probe(result, "CMake Bash selection")
    if result.returncode == 0:
        selected = result.stdout.rstrip("\n")
        if not selected or "\n" in selected or "\r" in selected:
            raise RuntimeError("CMake Bash seed returned an invalid executable path")
        return select_host_config_shell(dict(env, WHP_BUILD_BASH=selected))
    if explicit or env.get("WHP_BASH_SEED") or env.get("WHP_BASH_BOOTSTRAP_SEED"):
        raise RuntimeError(result.stderr.strip() or "invalid explicit CMake Bash seed")
    return select_host_config_shell(env)


def identity(revision: str, cc: str, cxx: str, make: str,
             sdk: str, deployment: str,
             features: tuple[str, ...] | None = None,
             config_shell: str = "") -> str:
    if features is None:
        features = bootstrap_features()
    evidence = (SCHEMA, revision, features, platform.system(), platform.machine(),
                cc, version(cc), cxx, version(cxx), make, version(make),
                sdk, deployment,
                (config_shell, hashlib.sha256(Path(config_shell).read_bytes()).hexdigest())
                if config_shell else (),
                tuple(os.environ.get(key, "") for key in (
                    "DEVELOPER_DIR", "MACOS_SDK_VERSION",
                    "MACOS_SDK_VERSION_RAW", "MACOS_SDK_BUILD_VERSION",
                )) if sdk else ())
    archive_args = managed_archive_cmake_args(clean_host_environment(os.environ))
    if archive_args:
        evidence += (tuple(archive_args),)
    return hashlib.sha256(
        json.dumps(evidence).encode("utf-8")
    ).hexdigest()


def managed_archive_cmake_args(environment: dict[str, str]) -> list[str]:
    """CMake's generated graph needs cache arguments, not only env AR."""
    if environment.get("WHP_NATIVE_BINUTILS_EARLY") != "1":
        return []
    return ["-DCMAKE_AR:FILEPATH=" + environment["AR"],
            "-DCMAKE_RANLIB:FILEPATH=" + environment["RANLIB"]]


def host_environment(cc: str, cxx: str, make: str,
                     sdk: str, deployment: str) -> dict[str, str]:
    env = clean_host_environment(os.environ)
    for name in (
        "CMAKE_TOOLCHAIN_FILE", "CMAKE_SYSROOT", "CMAKE_FIND_ROOT_PATH",
        "CMAKE_GENERATOR", "CMAKE_GENERATOR_PLATFORM", "CMAKE_GENERATOR_TOOLSET",
        "CMAKE_GENERATOR_INSTANCE", "CMAKE_PROJECT_TOP_LEVEL_INCLUDES",
        "CMAKE_PROJECT_INCLUDE", "CMAKE_PROJECT_INCLUDE_BEFORE",
        "CMAKE_C_COMPILER_TARGET", "CMAKE_CXX_COMPILER_TARGET",
        "CMAKE_OSX_ARCHITECTURES",
        # These common packaging/assembler overrides may select a guest ABI
        # without changing CC/CXX or their reported default target triples.
        "ARCHFLAGS", "ASFLAGS", "ASMFLAGS", "CROSS_COMPILE",
    ):
        env.pop(name, None)
    env.update({"CC": cc, "CXX": cxx, "MAKE": make,
                "CFLAGS": "", "CXXFLAGS": "", "LDFLAGS": ""})
    if platform.system() == "Darwin":
        env["SDKROOT"] = sdk
        if deployment:
            env["MACOSX_DEPLOYMENT_TARGET"] = deployment
        else:
            env.pop("MACOSX_DEPLOYMENT_TARGET", None)
    else:
        for name in ("SDKROOT", "DEVELOPER_DIR", "MACOSX_DEPLOYMENT_TARGET"):
            env.pop(name, None)
    return env


def verify_native_compiler_pair(
    cc: str, cxx: str, environment: dict[str, str], sdk: str
) -> None:
    """Prove the selected build-machine C/C++ objects can link and execute.

    CMake is a native build tool even when QEMU or LLVM later targets a guest.
    Report driver triples as diagnostics only: Darwin kernel versions and
    macOS deployment versions do not have interchangeable numeric meanings.
    """
    def target_hint(driver: str) -> str:
        try:
            result = subprocess.run(
                [driver, "-dumpmachine"], env=environment,
                capture_output=True, text=True, check=False, timeout=probe_timeout(),
            )
        except (OSError, subprocess.TimeoutExpired):
            return "unavailable"
        return result.stdout.strip().splitlines()[0] if (
            result.returncode == 0 and result.stdout.strip()
        ) else "unavailable"

    # Test the selected native SDK, not an inherited target sysroot. Do not
    # inject guest --target/-arch flags into the compiler or linker commands.
    sdk_args = ["-isysroot", sdk] if sdk else []
    with tempfile.TemporaryDirectory(prefix="whp-cmake-host-abi-") as name:
        directory = Path(name)
        c_source = directory / "native.c"
        cxx_source = directory / "native.cc"
        c_object = directory / "native-c.o"
        cxx_object = directory / "native-cxx.o"
        executable = directory / "native-check"
        c_source.write_text(
            "int whp_cmake_native_c(int value) { return value + 2; }\n",
            encoding="utf-8",
        )
        cxx_source.write_text(
            'extern "C" int whp_cmake_native_c(int);\n'
            "int main() { return whp_cmake_native_c(40) == 42 ? 0 : 1; }\n",
            encoding="utf-8",
        )
        commands = (
            ("C compilation", [cc, *sdk_args, "-c", str(c_source),
                               "-o", str(c_object)]),
            ("C++ compilation", [cxx, *sdk_args, "-std=c++17", "-c",
                                 str(cxx_source), "-o", str(cxx_object)]),
            ("mixed C/C++ link", [cxx, *sdk_args, str(c_object),
                                   str(cxx_object), "-o", str(executable)]),
            ("native execution", [str(executable)]),
        )
        for stage, command in commands:
            try:
                result = subprocess.run(
                    command, env=environment, cwd=directory,
                    capture_output=True, text=True, check=False, timeout=probe_timeout(),
                )
            except (OSError, subprocess.TimeoutExpired) as exc:
                detail = str(exc)
            else:
                if result.returncode == 0:
                    continue
                detail = (result.stderr.strip() or result.stdout.strip()
                          or f"exit {result.returncode}")
            raise RuntimeError(
                f"CMake build/host compiler pair failed {stage}: {detail} "
                f"(C={cc}, triple={target_hint(cc)}; "
                f"C++={cxx}, triple={target_hint(cxx)}). "
                "The C and C++ drivers must produce compatible native "
                "objects; target triples alone do not establish that."
            )


def build(build_dir: Path) -> Path:
    git = os.environ.get("GIT") or os.environ.get("WHP_GIT_SEED") or "git"
    revision = reconcile_submodule(ROOT, SUBMODULE, git=git)
    source = ROOT / SUBMODULE
    if not (source / "bootstrap").is_file():
        raise RuntimeError(f"missing pinned CMake bootstrap: {source}")
    dirty = subprocess.run(
        [git, "-C", str(source), "status", "--porcelain", "--untracked-files=no"],
        capture_output=True, text=True, check=False,
    )
    if dirty.returncode or dirty.stdout.strip():
        raise RuntimeError("pinned CMake source is inaccessible or has tracked modifications")
    cc = admitted_tool("cc.sh", "--print-cc")
    cxx = admitted_tool("cxx.sh", "--print-cxx")
    make = admitted_tool("make.sh", "--print-make")
    sdk = select_native_sdk(ROOT) if platform.system() == "Darwin" else ""
    deployment = os.environ.get("MACOSX_DEPLOYMENT_TARGET", "") if sdk else ""
    if deployment and not re.fullmatch(r"[0-9]+(?:\.[0-9]+){1,2}", deployment):
        raise RuntimeError("invalid MACOSX_DEPLOYMENT_TARGET for host CMake")
    features = bootstrap_features()
    config_shell = select_cmake_config_shell()
    key = identity(revision, cc, cxx, make, sdk, deployment, features, config_shell)
    home = build_dir.resolve() / ".whp-host-tools"
    home.mkdir(parents=True, exist_ok=True)
    lane = home / f"cmake-{revision[:12]}-{key[:16]}"
    binary = lane / "install/bin/cmake"
    marker = lane / ".whp-cmake-bootstrap"
    jobs = os.environ.get("JOBS", "2")
    if not jobs.isdecimal() or int(jobs) < 1:
        raise RuntimeError(f"invalid CMake bootstrap JOBS: {jobs!r}")
    environment = host_environment(cc, cxx, make, sdk, deployment)

    # Keep interrupted CMake builds incremental and avoid concurrent writers.
    with (home / ".whp-cmake.lock").open("a+") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if marker.is_file() and marker.read_text(encoding="utf-8") == key + "\n":
            if usable(binary):
                return binary
            # A missing module tree can survive --version and capabilities.
            # Clear only the stale success marker; keep interrupted objects.
            marker.unlink()
        # Validate the C/C++ ABI at the source-build boundary, after a
        # reusable native CMake installation has already been considered.
        verify_native_compiler_pair(cc, cxx, environment, sdk)
        bind_host_config_shell(environment, config_shell)
        work = lane / "work"
        work.mkdir(parents=True, exist_ok=True)
        commands = [
            [config_shell, str(source / "bootstrap"),
             f"--prefix={lane / 'install'}", f"--parallel={jobs}",
             "--no-qt-gui", "--no-debugger", "--", *features,
             *managed_archive_cmake_args(environment)],
            [make, "-j", jobs],
            [make, "install"],
        ]
        print(f"WHP CMake bootstrap: source={revision[:12]}, compiler={cxx}",
              file=sys.stderr)
        for command in commands:
            subprocess.run(command, cwd=work, env=environment,
                           stdout=sys.stderr, stderr=sys.stderr, check=True)
        if not usable(binary):
            raise RuntimeError(f"installed fork CMake is not usable: {binary}")
        marker.write_text(key + "\n", encoding="utf-8")
    return binary


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build")
    args = parser.parse_args()
    os.umask(0o077)
    try:
        binary = build(args.build_dir)
    except (OSError, RuntimeError, subprocess.CalledProcessError,
            subprocess.TimeoutExpired) as exc:
        print(f"error: native CMake source bootstrap failed: {exc}", file=sys.stderr)
        return 1
    print(binary)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
