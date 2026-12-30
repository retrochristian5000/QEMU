#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from __future__ import annotations

import argparse
import hashlib
import os
import pathlib
import platform
import re
import shlex
import shutil
import subprocess
import sys
from typing import List

ROOT = pathlib.Path(__file__).resolve().parents[1]
if str(ROOT / "scripts") not in sys.path:
    sys.path.insert(0, str(ROOT / "scripts"))
from bootstrap_env import (seed_directory, native_cmake_environment,
                           compiler_target_marker, darwin_target_flags)
from bootstrap_env import reconcile_submodule, select_native_sdk, runtime_prefix_context
SUBMODULE_REL = pathlib.Path("toolchains/sdl")
SUBMODULE_DIR = ROOT / SUBMODULE_REL
SDL_BOOTSTRAP_SCHEMA = "4"
SDL_MIN_VERSION = (3, 2, 0)


def run_text(command: List[str], cwd: pathlib.Path | None = None) -> str:
    completed = subprocess.run(
        command,
        cwd=cwd,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    if completed.returncode != 0:
        detail = completed.stderr.strip() or completed.stdout.strip()
        raise RuntimeError(
            f"command failed: {' '.join(command)}"
            + (f": {detail}" if detail else "")
        )
    return completed.stdout.strip()


def run_logged(command: List[str], cwd: pathlib.Path | None = None,
               env: dict[str, str] | None = None) -> None:
    completed = subprocess.run(
        command,
        cwd=cwd,
        env=env,
        stdout=sys.stderr,
        stderr=sys.stderr,
        check=False,
    )
    if completed.returncode != 0:
        raise RuntimeError(
            f"command failed with exit status {completed.returncode}: "
            + " ".join(command)
        )


def git_checkout_available() -> bool:
    return shutil.which("git") is not None and (ROOT / ".git").exists()


def archive_source_signature() -> str:
    candidates = (
        SUBMODULE_DIR / "CMakeLists.txt",
        SUBMODULE_DIR / "include" / "SDL3" / "SDL_version.h",
    )
    if not candidates[0].is_file():
        raise RuntimeError(
            f"bundled SDL source is unavailable: {SUBMODULE_DIR}; "
            "initialize toolchains/sdl or use a Git checkout"
        )
    digest = hashlib.sha256()
    for path in candidates:
        if not path.is_file():
            continue
        digest.update(str(path.relative_to(SUBMODULE_DIR)).encode("utf-8"))
        digest.update(b"\0")
        digest.update(path.read_bytes())
        digest.update(b"\0")
    return f"archive-{digest.hexdigest()}"


def ensure_sdl_source() -> str:
    if not git_checkout_available():
        return archive_source_signature()

    revision = reconcile_submodule(ROOT, SUBMODULE_REL)

    dirty = run_text(
        [
            "git",
            "-C",
            str(SUBMODULE_DIR),
            "status",
            "--porcelain",
            "--untracked-files=no",
        ]
    )
    if dirty:
        raise RuntimeError(
            "bundled SDL submodule has tracked changes; commit them in the SDL fork "
            "and update the QEMU gitlink"
        )
    return revision


def command_path(name: str, env_name: str | None = None) -> str:
    requested = os.environ.get(env_name, "") if env_name else ""
    if requested:
        argv = shlex.split(requested)
        if len(argv) != 1:
            raise RuntimeError(f"{env_name} must name exactly one executable")
        candidate = argv[0]
        path = candidate if pathlib.Path(candidate).is_absolute() else shutil.which(candidate)
        if path and pathlib.Path(path).exists():
            return str(path)
        raise RuntimeError(f"{env_name} is not executable: {candidate}")

    path = shutil.which(name)
    if path:
        return path
    raise RuntimeError(f"{name} is required to bootstrap bundled SDL3")


def select_c_compiler() -> str:
    for env_name in ("CC", "CC_FOR_BUILD"):
        requested = os.environ.get(env_name, "")
        if not requested:
            continue
        argv = shlex.split(requested)
        if len(argv) != 1:
            raise RuntimeError(f"{env_name} must name exactly one executable")
        candidate = argv[0]
        path = candidate if pathlib.Path(candidate).is_absolute() else shutil.which(candidate)
        if path and pathlib.Path(path).exists():
            return str(path)
        raise RuntimeError(f"{env_name} is not executable: {candidate}")

    adapter = seed_directory(ROOT) / "cc.sh"
    if adapter.is_file() and os.access(adapter, os.X_OK):
        completed = subprocess.run(
            [str(adapter), "--print-cc"],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        candidate = completed.stdout.strip()
        if completed.returncode == 0 and candidate:
            return candidate
        detail = completed.stderr.strip()
        raise RuntimeError(
            "QEMU cc.sh could not resolve the SDL bootstrap compiler"
            + (f": {detail}" if detail else "")
        )

    raise RuntimeError("a native host C compiler is required to bootstrap SDL3")


def compiler_version(cc: str) -> str:
    completed = subprocess.run(
        [cc, "--version"],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    first = completed.stdout.splitlines()[0] if completed.stdout else ""
    if completed.returncode != 0 or not first:
        raise RuntimeError(f"could not identify SDL bootstrap compiler: {cc}")
    return first


def cmake_version(cmake: str) -> str:
    output = run_text([cmake, "--version"])
    return output.splitlines()[0] if output else ""


def ninja_version(ninja: str) -> str:
    return run_text([ninja, "--version"])


def macos_sdkroot() -> str:
    if platform.system() != "Darwin":
        return ""
    return select_native_sdk(ROOT)


def macos_deployment_target(sdkroot: str) -> str:
    if not sdkroot:
        return ""
    target = os.environ.get("MACOSX_DEPLOYMENT_TARGET", "")
    pinned = os.environ.get("WHP_PINNED_MACOS_DEPLOYMENT_TARGET", "")
    if pinned and target != pinned:
        raise RuntimeError("SDL3 deployment target differs from the pinned macOS target")
    if target and not re.fullmatch(r"[0-9]+(?:\.[0-9]+){0,2}", target):
        raise RuntimeError(f"invalid SDL3 macOS deployment target: {target}")
    return target


def macos_arch() -> str:
    if platform.system() != "Darwin":
        return ""
    # QEMU's selected Mach-O ABI, as for JACK, zlib and libisofs. A plain
    # arm64 SDL3 links into arm64e QEMU but dyld refuses to load it there.
    # SDL_MACOS_ARCH remains an explicit override.
    requested = (os.environ.get("SDL_MACOS_ARCH")
                 or os.environ.get("WHP_MACOS_ARCH")
                 or "auto")
    if requested == "auto":
        machine = platform.machine().lower()
        if machine in ("aarch64", "arm64"):
            return "arm64"
        if machine in ("amd64", "x86_64"):
            return "x86_64"
        raise RuntimeError(f"unsupported macOS architecture for SDL3: {machine}")
    if requested not in ("arm64", "arm64e", "x86_64"):
        raise RuntimeError(
            "SDL_MACOS_ARCH must be auto, arm64, arm64e, or x86_64: "
            f"{requested}"
        )
    return requested


def needs_objc_class_stub_fallback() -> bool:
    """Match QEMU's native Mach-O LLD compatibility policy for SDL .m files.

    Clang can emit _objc_msgSendClass$selector$_OBJC_CLASS_$_Class symbols
    which the selected WHP ld64.lld does not yet synthesize. The main QEMU
    wrapper adds the opt-out too late to affect SDL's earlier CMake bootstrap.
    Do not change ObjC code generation when Apple ld is selected.
    """
    return (
        platform.system() == "Darwin"
        and os.environ.get("NATIVE_LLVM_LDFLAG") == "-fuse-ld=lld"
        and pathlib.Path(os.environ.get("LD", "")).name == "ld64.lld"
    )


def version_tuple(value: str) -> tuple[int, ...]:
    pieces = []
    for part in value.strip().split("."):
        digits = ""
        for character in part:
            if character.isdigit():
                digits += character
            else:
                break
        if not digits:
            break
        pieces.append(int(digits))
    return tuple(pieces)


def system_sdl3_usable() -> bool:
    pkg_config = shutil.which("pkg-config") or shutil.which("pkgconf")
    if not pkg_config:
        return False
    completed = subprocess.run(
        [pkg_config, "--atleast-version=3.2.0", "sdl3"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    return completed.returncode == 0


def find_pkgconfig_file(prefix: pathlib.Path) -> pathlib.Path | None:
    # Only the fixed pkg-config directories that the managed-prefix restore
    # trusts. A recursive search returns matches in filesystem order and, in
    # a shared prefix such as /usr/local, can reach another installation's
    # sdl3.pc (Homebrew's Cellar, for one).
    for directory in ("lib", "lib64", "libdata", "share"):
        candidate = prefix / directory / "pkgconfig" / "sdl3.pc"
        if candidate.is_file():
            return candidate
    return None


def installed_version(pc_file: pathlib.Path) -> str:
    for line in pc_file.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("Version:"):
            return line.split(":", 1)[1].strip()
    return ""


def find_shared_sdl(prefix: pathlib.Path) -> pathlib.Path | None:
    """Verify that a dynamically loadable SDL3 library was installed."""
    system = platform.system()
    if system == "Darwin":
        searches = ((prefix / "lib", "libSDL3*.dylib"),)
    elif system == "Windows" or system.startswith(("MINGW", "MSYS", "CYGWIN")):
        searches = ((prefix / "bin", "SDL3.dll"),)
    else:
        searches = (
            (prefix / "lib", "libSDL3.so*"),
            (prefix / "lib64", "libSDL3.so*"),
        )
    for directory, pattern in searches:
        for candidate in sorted(directory.glob(pattern)):
            if candidate.is_file() and candidate.stat().st_size > 0:
                return candidate
    return None


def marker_text(
    revision: str,
    cmake: str,
    cmake_id: str,
    ninja: str,
    ninja_id: str,
    cc: str,
    cc_id: str,
    sdkroot: str,
    arch: str,
    deployment: str = "",
) -> str:
    return (
        f"SDL_BOOTSTRAP_SCHEMA={SDL_BOOTSTRAP_SCHEMA}\n"
        f"SOURCE_DIR={ROOT}\n"
        f"SDL_GIT_COMMIT={revision}\n"
        f"HOST_SYSTEM={platform.system()}\n"
        f"HOST_MACHINE={platform.machine()}\n"
        f"CMAKE={cmake}\n"
        f"CMAKE_VERSION={cmake_id}\n"
        f"NINJA={ninja}\n"
        f"NINJA_VERSION={ninja_id}\n"
        f"CC={cc}\n"
        f"CC_VERSION={cc_id}\n"
        f"SDKROOT={sdkroot}\n"
        f"MACOS_SDK_VERSION={os.environ.get('MACOS_SDK_VERSION', '')}\n"
        f"MACOS_SDK_VERSION_RAW={os.environ.get('MACOS_SDK_VERSION_RAW', '')}\n"
        f"MACOS_SDK_BUILD_VERSION={os.environ.get('MACOS_SDK_BUILD_VERSION', '')}\n"
        f"DEVELOPER_DIR={os.environ.get('DEVELOPER_DIR', '') if sdkroot else ''}\n"
        f"MACOSX_DEPLOYMENT_TARGET={deployment}\n"
        f"SDL_MACOS_ARCH={arch}\n"
        f"SDL_LINKER={os.environ.get('LD', '')}\n"
        f"SDL_OBJC_CLASS_STUB_FALLBACK={int(needs_objc_class_stub_fallback())}\n"
        "SDL_SHARED=ON\n"
        "SDL_STATIC=OFF\n"
    )


def cache_valid(prefix: pathlib.Path, marker: str) -> bool:
    marker_file = prefix / ".whp-sdl-bootstrap"
    if not marker_file.is_file():
        return False
    if marker_file.read_text(encoding="utf-8", errors="replace") != marker:
        return False
    pc_file = find_pkgconfig_file(prefix)
    if pc_file is None:
        return False
    return (version_tuple(installed_version(pc_file)) >= SDL_MIN_VERSION
            and find_shared_sdl(prefix) is not None)


def standard_sdl_install(prefix: pathlib.Path) -> bool:
    pc = prefix / "lib/pkgconfig/sdl3.pc"
    lib = find_shared_sdl(prefix)
    return (pc.is_file() and pc.resolve().parent == prefix / "lib/pkgconfig"
            and lib is not None and lib.resolve().parent == prefix / "lib")


def bootstrap(build_root: pathlib.Path, install_prefix: str = "") -> pathlib.Path:
    work_dir = build_root / "bootstrap" / "sdl3"
    with runtime_prefix_context(build_root, work_dir, install_prefix, "sdl3", ("sdl3",)) as prefix:
        return build_sdl(build_root, prefix, bool(install_prefix))


def build_sdl(build_root: pathlib.Path, prefix: pathlib.Path, shared_prefix: bool) -> pathlib.Path:
    revision = ensure_sdl_source()
    cmake = command_path("cmake", "CMAKE")
    ninja = command_path("ninja", "NINJA_CMD")
    cc = select_c_compiler()
    sdkroot = macos_sdkroot()
    arch = macos_arch()
    deployment = macos_deployment_target(sdkroot)
    environment = native_cmake_environment(os.environ)
    if sdkroot:
        environment["SDKROOT"] = sdkroot
        if deployment:
            environment["MACOSX_DEPLOYMENT_TARGET"] = deployment

    cmake_id = cmake_version(cmake)
    ninja_id = ninja_version(ninja)
    cc_id = compiler_version(cc)

    work_dir = build_root / "bootstrap" / "sdl3"
    marker = marker_text(
        revision,
        cmake,
        cmake_id,
        ninja,
        ninja_id,
        cc,
        cc_id,
        sdkroot,
        arch,
        deployment,
    )
    # CMake seeds its flags from the child environment on first configure.
    # Keep those inputs, including the selected triple, in the reuse key.
    flags = shlex.split(environment.get("CFLAGS", ""))
    flags += darwin_target_flags(sdkroot, arch, deployment)
    marker += compiler_target_marker("CC", [cc], flags, env=environment)
    marker += "".join(
        f"SDL_ENV_{key}={environment.get(key, '')!r}\n" for key in (
            "CFLAGS", "CXXFLAGS", "OBJCFLAGS", "OBJCXXFLAGS", "ASMFLAGS",
            "CPPFLAGS", "LDFLAGS", "CXX", "OBJC", "OBJCXX", "ASM",
            "AR", "RANLIB", "PKG_CONFIG_SYSROOT_DIR"))
    if shared_prefix:
        if (prefix / ".whp-sdl-bootstrap").is_symlink():
            raise RuntimeError("refusing symlinked SDL bootstrap marker")
        marker += f"INSTALL_PREFIX={prefix}\n"
    if cache_valid(prefix, marker) and (not shared_prefix or standard_sdl_install(prefix)):
        return prefix

    shutil.rmtree(work_dir, ignore_errors=True)
    if not shared_prefix:
        shutil.rmtree(prefix, ignore_errors=True)
    work_dir.parent.mkdir(parents=True, exist_ok=True)
    prefix.parent.mkdir(parents=True, exist_ok=True)

    command = [
        cmake,
        "-S",
        str(SUBMODULE_DIR),
        "-B",
        str(work_dir),
        "-G",
        "Ninja",
        f"-DCMAKE_MAKE_PROGRAM={ninja}",
        f"-DCMAKE_C_COMPILER={cc}",
        f"-DCMAKE_INSTALL_PREFIX={prefix}",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DSDL_SHARED=ON",
        "-DSDL_STATIC=OFF",
        "-DCMAKE_INSTALL_LIBDIR=lib",
        "-DSDL_INSTALL=ON",
        "-DSDL_TEST_LIBRARY=OFF",
        "-DSDL_TESTS=OFF",
        "-DSDL_EXAMPLES=OFF",
    ]
    if sdkroot:
        command.append(f"-DCMAKE_OSX_SYSROOT={sdkroot}")
        if deployment:
            command.append(f"-DCMAKE_OSX_DEPLOYMENT_TARGET={deployment}")
    if arch:
        command.append(f"-DCMAKE_OSX_ARCHITECTURES={arch}")
        # Force a relocatable dylib install name so @loader_path-backed
        # QEMU runtime paths keep working when the build tree is moved.
        command.extend((
            "-DSDL_FRAMEWORK=OFF",
            "-DCMAKE_MACOSX_RPATH=ON",
            "-DCMAKE_INSTALL_NAME_DIR=@rpath",
        ))
        if needs_objc_class_stub_fallback():
            # The pinned SDL fork compiles its .m files through a C target
            # with -x objective-c. Its opt-in CMake policy attaches this flag
            # to .m files only; CMAKE_OBJC_FLAGS alone would not affect them.
            # Do not change compilation of ordinary C sources.
            command.append("-DSDL_OBJC_NO_CLASS_SELECTOR_STUBS=ON")
            print(
                "WHP SDL3: disabling unsupported Objective-C class-message "
                "stubs for the selected Mach-O LLD.",
                file=sys.stderr,
            )

    print(f"WHP SDL3 bootstrap: {revision} -> {prefix}", file=sys.stderr)
    run_logged(command, env=environment)
    if shared_prefix:
        (prefix / ".whp-sdl-bootstrap").unlink(missing_ok=True)
    run_logged([ninja, "-C", str(work_dir), "install"], env=environment)

    pc_file = find_pkgconfig_file(prefix)
    if pc_file is None:
        raise RuntimeError(f"SDL3 bootstrap did not install sdl3.pc under {prefix}")
    version = installed_version(pc_file)
    if version_tuple(version) < SDL_MIN_VERSION:
        raise RuntimeError(
            f"bootstrapped SDL3 is too old for QEMU: {version or '<unknown>'} < 3.2.0"
        )
    shared_library = find_shared_sdl(prefix)
    if shared_library is None:
        raise RuntimeError(
            f"SDL3 bootstrap did not install a shared SDL3 library under {prefix}"
        )
    if shared_prefix and not standard_sdl_install(prefix):
        raise RuntimeError(f"SDL3 did not install into {prefix}/lib")
    print(f"WHP SDL3 shared library: {shared_library}", file=sys.stderr)

    (prefix / ".whp-sdl-bootstrap").write_text(marker, encoding="utf-8")
    return prefix


def main(argv: List[str]) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--install-prefix", default="")
    parser.add_argument("--mode", choices=("auto", "force"), default="auto")
    args = parser.parse_args(argv)

    if args.mode == "auto" and system_sdl3_usable():
        print("WHP SDL3 bootstrap: host SDL3 >= 3.2.0 is usable", file=sys.stderr)
        return 0

    try:
        prefix = bootstrap(pathlib.Path(args.build_dir).expanduser().resolve(), args.install_prefix)
    except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
        if args.mode == "auto" and not args.install_prefix:
            print(f"warning: optional WHP SDL3 bootstrap skipped: {exc}", file=sys.stderr)
            return 0
        print(f"error: WHP SDL3 bootstrap failed: {exc}", file=sys.stderr)
        return 1

    print(prefix)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
