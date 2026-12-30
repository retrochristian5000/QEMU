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
import stat
import subprocess
import sys
import tempfile
from typing import List

ROOT = pathlib.Path(__file__).resolve().parents[1]
if str(ROOT / "scripts") not in sys.path:
    sys.path.insert(0, str(ROOT / "scripts"))
from bootstrap_env import seed_directory
from bootstrap_env import reconcile_submodule, select_native_sdk, runtime_prefix_context
from bootstrap_env import compiler_target_marker, is_libtool_environment
SUBMODULE_REL = pathlib.Path("toolchains/libisofs")
SUBMODULE_DIR = ROOT / SUBMODULE_REL
LIBISOFS_BOOTSTRAP_SCHEMA = "31"
LIBISOFS_MIN_VERSION = (1, 1, 2)
PKG_NAME = "libisofs-1"
LIBISOFS_C_STANDARD = "gnu11"
LIBISOFS_CONFIGURE_ARGS = (
    "--enable-shared",
    "--disable-static",
    "--disable-demo",
    "--disable-docs",
    "--disable-versioned-libs",
    "--disable-libacl",
    "--disable-xattr",
    "--disable-lfa-flags",
    "--disable-projid",
    "--disable-dir-rec-size-check",
    "--disable-debug",
    "--disable-libjte",
    "--disable-ldconfig-at-install",
)
LIBISOFS_INSTALL_TARGETS = (
    "install-libLTLIBRARIES",
    # Use Automake's stable aggregate for headers and generated pkg-config
    # data. nodist_pkgconfig_DATA generates install-nodist_pkgconfigDATA, not
    # install-pkgconfigDATA, so calling the leaf name directly is incorrect.
    "install-data",
)
QEMU_UNUSED_SOURCE_DIRS = (
    "demo",
    "doc",
    "test",
    ".github",
    ".settings",
)
QEMU_UNUSED_SOURCE_FILES = (
    ".cproject",
    ".cdtproject",
    ".project",
    ".bzrignore",
    "README_AI",
    "SECURITY.md",
    "TODO",
    "ChangeLog",
    "Roadmap",
)

# Autoconf/Automake owns its utility commands and Make source paths.
# Do not inherit the parent Make invocation, which can override srcdir or
# VPATH even when the generated Makefile sets them. Tool choices such as
# MAKE_CMD, CC and AR are intentional inputs and are not stripped here.
AUTOTOOLS_UTILITY_ENV = (
    "INSTALL",
    "INSTALL_PROGRAM",
    "INSTALL_SCRIPT",
    "INSTALL_DATA",
    "INSTALL_STRIP_PROGRAM",
    "MKDIR_P",
    "mkdir_p",
    "LN_S",
    "MAKEFLAGS",
    "GNUMAKEFLAGS",
    "MFLAGS",
    "MAKEOVERRIDES",
    "MAKEFILES",
    "VPATH",
)

DEPENDENCY_FLAG_ENV = (
    "CFLAGS",
    "CPPFLAGS",
    "CXXFLAGS",
    "OBJCFLAGS",
    "OBJCXXFLAGS",
    "LDFLAGS",
    "LIBS",
    "ICONV_LIBS",
    "CPP",
    "LD",
    # Ambient dependency search roots can silently reintroduce Homebrew or
    # another caller's libraries even after CPPFLAGS/LDFLAGS are cleared.
    "CPATH",
    "C_INCLUDE_PATH",
    "CPLUS_INCLUDE_PATH",
    "OBJC_INCLUDE_PATH",
    "LIBRARY_PATH",
    "DYLD_LIBRARY_PATH",
    "DYLD_FALLBACK_LIBRARY_PATH",
    "DYLD_INSERT_LIBRARIES",
    "CCC_OVERRIDE_OPTIONS",
    "COMPILER_PATH",
    "GCC_EXEC_PREFIX",
    "PKG_CONFIG_PATH",
    "PKG_CONFIG_LIBDIR",
    "PKG_CONFIG_SYSROOT_DIR",
    "CONFIG_SITE",
    "DESTDIR",
    "_lt_pkgdatadir",
    "LIBTOOLIZE_OPTIONS",
    "CONFIG_CACHE",
    "CACHE_FILE",
    "build_alias",
    "host_alias",
    "target_alias",
    "TARGET_TRIPLE",
    "TARGET_SYSROOT",
    "ARCHFLAGS",
)

AUTOCONF_CACHE_PREFIXES = ("ac_cv_", "ac_env_", "am_cv_", "lt_cv_",
                          "gl_cv_", "gt_cv_", "libisofs_cv_", "libburnia_cv_")

COMMAND_OUTPUT_TAIL_LINES = 80


def command_failure_detail(
    stage: str,
    command: List[str],
    *,
    cwd: pathlib.Path | None,
    returncode: int | None,
    output: str,
    launch_error: BaseException | None = None,
) -> str:
    location = str(cwd if cwd is not None else pathlib.Path.cwd())
    lines = output.rstrip().splitlines()
    tail = lines[-COMMAND_OUTPUT_TAIL_LINES:]
    rendered = [
        f"libisofs bootstrap stage '{stage}' failed",
        f"cwd: {location}",
        f"command: {shlex.join(command)}",
    ]
    if returncode is not None:
        rendered.append(f"exit status: {returncode}")
    if launch_error is not None:
        rendered.append(
            f"launch error: {type(launch_error).__name__}: {launch_error}"
        )
    if tail:
        omitted = len(lines) - len(tail)
        label = "output"
        if omitted:
            label += f" (last {len(tail)} lines; {omitted} earlier lines omitted)"
        rendered.append(label + ":")
        rendered.extend(f"  {line}" for line in tail)
    else:
        rendered.append("output: <none>")
    return "\n".join(rendered)


def run_text(
    command: List[str],
    *,
    stage: str | None = None,
    cwd: pathlib.Path | None = None,
    env: dict[str, str] | None = None,
) -> str:
    stage_name = stage or f"query {pathlib.Path(command[0]).name}"
    try:
        completed = subprocess.run(
            command,
            cwd=cwd,
            env=env,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
    except OSError as exc:
        raise RuntimeError(
            command_failure_detail(
                stage_name,
                command,
                cwd=cwd,
                returncode=None,
                output="",
                launch_error=exc,
            )
        ) from exc
    if completed.returncode != 0:
        combined = "\n".join(
            part for part in (completed.stderr.strip(), completed.stdout.strip())
            if part
        )
        raise RuntimeError(
            command_failure_detail(
                stage_name,
                command,
                cwd=cwd,
                returncode=completed.returncode,
                output=combined,
            )
        )
    return completed.stdout.strip()


def run_logged(
    command: List[str],
    *,
    stage: str,
    cwd: pathlib.Path | None = None,
    env: dict[str, str] | None = None,
) -> None:
    try:
        process = subprocess.Popen(
            command,
            cwd=cwd,
            env=env,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            bufsize=1,
        )
    except OSError as exc:
        raise RuntimeError(
            command_failure_detail(
                stage,
                command,
                cwd=cwd,
                returncode=None,
                output="",
                launch_error=exc,
            )
        ) from exc

    tail: list[str] = []
    assert process.stdout is not None
    for line in process.stdout:
        sys.stderr.write(line)
        sys.stderr.flush()
        tail.append(line.rstrip("\n"))
        if len(tail) > COMMAND_OUTPUT_TAIL_LINES:
            del tail[0]
    returncode = process.wait()
    if returncode != 0:
        raise RuntimeError(
            command_failure_detail(
                stage,
                command,
                cwd=cwd,
                returncode=returncode,
                output="\n".join(tail),
            )
        )


def git_checkout_available() -> bool:
    return shutil.which("git") is not None and (ROOT / ".git").exists()


def archive_source_signature() -> str:
    if not (SUBMODULE_DIR / "configure.ac").is_file():
        raise RuntimeError(
            f"bundled libisofs source is unavailable: {SUBMODULE_DIR}; "
            "initialize toolchains/libisofs or use a Git checkout"
        )
    digest = hashlib.sha256()
    # Unlike a Git checkout, an archive has no commit ID covering every file.
    # Use names and contents, not extraction timestamps, for its identity.
    for path in sorted(SUBMODULE_DIR.rglob("*")):
        relative = path.relative_to(SUBMODULE_DIR)
        if ".git" in relative.parts:
            continue
        if path.is_symlink() and path.is_dir():
            raise RuntimeError(f"unsupported libisofs archive directory symlink: {relative}")
        if path.is_file():
            digest.update(os.fsencode(relative))
            digest.update(b"\0")
            digest.update(hashlib.sha256(path.read_bytes()).digest())
    return f"archive-{digest.hexdigest()}"


def ensure_libisofs_source() -> str:
    if not git_checkout_available():
        return archive_source_signature()

    revision = reconcile_submodule(ROOT, SUBMODULE_REL)

    dirty = run_text([
        "git", "-C", str(SUBMODULE_DIR), "status", "--porcelain",
        "--untracked-files=no",
    ])
    if dirty:
        raise RuntimeError(
            "bundled libisofs submodule has tracked changes; commit them in "
            "the libisofs fork and update the QEMU gitlink"
        )
    return revision


def select_gnu_make() -> str:
    requested = os.environ.get("MAKE_CMD") or os.environ.get("MAKE", "")
    candidates: list[str] = []

    if requested:
        argv = shlex.split(requested)
        if len(argv) != 1:
            raise RuntimeError("MAKE_CMD/MAKE must name exactly one executable")
        candidate = argv[0]
        path = (
            candidate
            if pathlib.Path(candidate).is_absolute()
            else shutil.which(candidate)
        )
        if not path or not pathlib.Path(path).exists():
            raise RuntimeError(
                f"MAKE_CMD/MAKE is not executable: {candidate}"
            )
        candidates.append(str(path))
    else:
        for name in ("gmake", "make"):
            path = shutil.which(name)
            if path and path not in candidates:
                candidates.append(path)

    for path in candidates:
        try:
            version = run_text([path, "--version"])
        except RuntimeError:
            continue
        if version.startswith("GNU Make "):
            return str(pathlib.Path(path).absolute())
        if requested:
            raise RuntimeError(
                f"MAKE_CMD/MAKE must select GNU Make, not: {path}"
            )

    raise RuntimeError("GNU Make is required to bootstrap bundled libisofs")


def semantic_sed_usable(path: str) -> bool:
    probes = (
        ("alpha\n", ["-n", "s/^alpha$/beta/p"], "beta\n"),
        ("A B/C\n", ["s,[^A-Za-z0-9_.-],-,g"], "A-B-C\n"),
        (
            "AR=/tmp/llvm-ar|LLVM\n",
            ["-n", r"s#^AR=\([^|]*\)|.*$#\1#p"],
            "/tmp/llvm-ar\n",
        ),
        ("one\ntwo\n", ["-n", "1p"], "one\n"),
    )
    for data, args, expected in probes:
        completed = subprocess.run(
            [path, *args],
            input=data,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        if completed.returncode != 0 or completed.stdout != expected:
            return False
    return True


def select_sed() -> str:
    requested = os.environ.get("SED", "")
    if requested:
        argv = shlex.split(requested)
        if len(argv) != 1:
            raise RuntimeError("SED must name exactly one executable")
        candidate = argv[0]
        path = (
            candidate
            if pathlib.Path(candidate).is_absolute()
            else shutil.which(candidate)
        )
        if (
            not path
            or not pathlib.Path(path).is_file()
            or not os.access(path, os.X_OK)
            or not semantic_sed_usable(str(path))
        ):
            raise RuntimeError(f"SED is not a usable sed executable: {candidate}")
        return str(pathlib.Path(path).absolute())

    adapter = seed_directory(ROOT) / "sed.sh"
    if not adapter.is_file() or not os.access(adapter, os.X_OK):
        raise RuntimeError(f"QEMU sed seed adapter is unavailable: {adapter}")
    completed = subprocess.run(
        [str(adapter), "--print-seed"],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    path = completed.stdout.strip()
    if (
        completed.returncode != 0
        or not path
        or not pathlib.Path(path).is_file()
        or not os.access(path, os.X_OK)
        or not semantic_sed_usable(path)
    ):
        detail = completed.stderr.strip()
        raise RuntimeError(
            "QEMU sed.sh could not resolve a usable libisofs bootstrap sed"
            + (f": {detail}" if detail else "")
        )
    return str(pathlib.Path(path).absolute())


def isolate_autotools_utility_env(env: dict[str, str]) -> None:
    for name in AUTOTOOLS_UTILITY_ENV:
        env.pop(name, None)


def isolate_dependency_flag_env(env: dict[str, str]) -> None:
    """Keep QEMU host/compiler policy out of the private libisofs build."""
    for name in tuple(env):
        if (name in DEPENDENCY_FLAG_ENV or name.startswith(AUTOCONF_CACHE_PREFIXES)
                or is_libtool_environment(name)):
            env.pop(name, None)

def libtoolize_data_marker(libtoolize: str) -> str:
    # The GNU Libtool version banner can remain unchanged across fork
    # revisions. Track the managed installation supplying the macro data.
    tool = pathlib.Path(libtoolize).resolve()
    prefix = tool.parent.parent
    marker = prefix / ".whp-libtool-bootstrap"
    if not marker.is_file():
        return ""
    digest = hashlib.sha256()
    macro_dir = prefix / "share/aclocal"
    aux_dir = prefix / "share/libtool/build-aux"
    paths = (marker, tool, *(macro_dir / name for name in (
        "libtool.m4", "ltoptions.m4", "ltsugar.m4", "ltversion.m4",
        "lt~obsolete.m4", "ltargz.m4", "ltdl.m4",
    )), *(aux_dir / name for name in ("ltmain.sh", "config.guess", "config.sub", "install-sh")))
    for path in paths:
        if not path.is_file() or not path.stat().st_size:
            raise RuntimeError(f"incomplete managed Libtool data handoff: {path}")
        digest.update(os.fsencode(path.relative_to(prefix)))
        digest.update(b"\x00")
        digest.update(hashlib.sha256(path.read_bytes()).digest())
    return f"LIBTOOLIZE_DATA_SHA256={digest.hexdigest()}\n"


def apply_libisofs_cpu_tuning(cc: str, arch: str, env: dict[str, str]) -> None:
    cpu = env.pop("WHP_LIBISOFS_MTUNE", "")
    if not cpu:
        return
    if arch not in ("arm64", "arm64e"):
        raise RuntimeError("WHP_LIBISOFS_MTUNE requires a macOS arm64 or arm64e target")
    # Only accept a concrete CPU name. Neither native detection, ISA modifiers
    # nor other compiler options belong in this per-library setting.
    if cpu.lower() == "native" or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", cpu):
        raise RuntimeError("WHP_LIBISOFS_MTUNE must name one concrete CPU, e.g. apple-a18-pro")
    tune_flag = f"-mtune={cpu}"
    flags = shlex.split(env["CFLAGS"]) + shlex.split(env["CPPFLAGS"])
    with tempfile.TemporaryDirectory(prefix="whp-libisofs-tune-") as tmp:
        output = pathlib.Path(tmp) / "probe.o"
        run_text(
            [cc, *flags, tune_flag, "-Werror", "-x", "c", "-c", os.devnull,
             "-o", str(output)],
            stage=f"verify libisofs CPU tuning ({tune_flag})", env=env,
        )
        if not output.is_file() or output.stat().st_size == 0:
            raise RuntimeError(f"libisofs CPU tuning {tune_flag} produced no object file")
    # CFLAGS is part of the workspace and installed-library cache identities.
    env["CFLAGS"] += f" {tune_flag}"


def verify_darwin_compiler_target(cc: str, arch: str, deployment: str,
                                  env: dict[str, str]) -> None:
    if platform.system() != "Darwin":
        return
    flags = shlex.split(env["CFLAGS"]) + shlex.split(env["CPPFLAGS"])
    output = run_text(
        [cc, *flags, "-dM", "-E", "-x", "c", os.devnull],
        stage="verify libisofs compiler-selected Darwin ABI", env=env,
    )
    macros = {}
    for line in output.splitlines():
        fields = line.split(None, 2)
        if len(fields) == 3 and fields[0] == "#define":
            macros[fields[1]] = fields[2]
    actual = ("arm64e" if "__arm64e__" in macros else
              "arm64" if "__aarch64__" in macros or "__arm64__" in macros else
              "x86_64" if "__x86_64__" in macros else "unknown")
    if "__APPLE__" not in macros or actual != arch:
        raise RuntimeError(
            f"libisofs compiler ABI mismatch: expected Apple {arch}, found {actual}"
        )
    parts = version_tuple(deployment)
    if not parts or len(parts) > 3:
        raise RuntimeError(f"invalid libisofs deployment target: {deployment}")
    major, minor, patch = (*parts, 0, 0)[:3]
    expected = str(major * 10000 + minor * 100 + patch)
    actual_min = macros.get("__ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__", "")
    if actual_min != expected:
        raise RuntimeError(
            f"libisofs compiler macOS deployment mismatch: expected {deployment} "
            f"({expected}), found {actual_min or '<not macOS>'}"
        )


def verify_zlib_handoff(cc: str, archive: pathlib.Path, include: pathlib.Path,
                        arch: str, env: dict[str, str]) -> str:
    # Check the dependency itself, not just the final libisofs dylib.
    if platform.system() == "Darwin":
        architectures = macho_library_architectures(archive)
        if architectures != (arch,):
            raise RuntimeError(
                f"libisofs zlib handoff ABI mismatch: expected only {arch}, "
                f"found {' '.join(architectures)}: {archive}"
            )
        with tempfile.TemporaryDirectory(prefix="whp-libisofs-zlib-") as tmp:
            source = pathlib.Path(tmp) / "probe.c"
            source.write_text(
                "#include <zlib.h>\n"
                "int main(void) { return compressBound(1) == 0; }\n",
                encoding="utf-8",
            )
            run_text(
                [cc, *shlex.split(env["CFLAGS"]), *shlex.split(env["CPPFLAGS"]),
                 str(source), str(archive), "-Wl,-fatal_warnings",
                 "-o", str(pathlib.Path(tmp) / "probe")],
                stage=f"link exact zlib archive for libisofs ({arch})", env=env,
            )
    digest = hashlib.sha256()
    for path in (archive, include / "zlib.h", include / "zconf.h"):
        digest.update(path.read_bytes())
        digest.update(b"\x00")
    return f"ZLIB_HANDOFF_SHA256={digest.hexdigest()}\n"


def libisofs_target_marker(cc: str, env: dict[str, str]) -> str:
    # The selected SDK/ABI remains authoritative. Driver queries are cache
    # provenance, not permission to change that selection.
    return compiler_target_marker(
        "CC", [cc], shlex.split(env["CFLAGS"]) + shlex.split(env["CPPFLAGS"]),
        env=env,
    )

def gnu_m4_version(path: str) -> str:
    completed = subprocess.run(
        [path, "--gnu", "--version"],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    output = completed.stdout.strip()
    if completed.returncode != 0 or "GNU M4" not in output:
        detail = output.splitlines()[0] if output else "<no version output>"
        raise RuntimeError(
            f"not GNU M4 with --gnu support: {path}: {detail}"
        )
    return output.splitlines()[0]


def select_gnu_m4() -> str:
    # Share the Autoconf/Libtool GNU M4 admission and candidate priority.
    adapter = seed_directory(ROOT) / "gnum4.sh"
    if not adapter.is_file():
        raise RuntimeError(f"QEMU GNU M4 seed is unavailable: {adapter}")
    completed = subprocess.run(
        ["/bin/sh", str(adapter), "--print-seed"],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    selected = completed.stdout.strip()
    if completed.returncode or not selected:
        raise RuntimeError(
            "GNU M4 selection failed: "
            + (completed.stderr.strip() or "no usable GNU M4")
        )
    return str(pathlib.Path(selected).absolute())

def select_gnu_libtool(env_name: str, names: tuple[str, ...]) -> str:
    role = {"LIBTOOL": "libtool", "LIBTOOLIZE": "libtoolize"}[env_name]
    adapter = seed_directory(ROOT) / "libtool.sh"
    completed = subprocess.run(
        ["/bin/sh", str(adapter), "--print-" + role],
        text=True, capture_output=True, check=False,
    )
    if completed.returncode:
        raise RuntimeError(
            f"GNU Libtool is required ({'/'.join(names)}): "
            + completed.stderr.strip()
        )
    path = completed.stdout.rstrip("\n")
    if not path or "\n" in path or "\r" in path:
        raise RuntimeError(f"invalid GNU {role} seed output")
    return str(pathlib.Path(path).absolute())


def resolve_autotool(env_name: str, default_name: str) -> str:
    requested = os.environ.get(env_name, "")
    if requested:
        argv = shlex.split(requested)
        if len(argv) != 1:
            raise RuntimeError(f"{env_name} must name exactly one executable")
        candidate = argv[0]
    else:
        candidate = default_name

    path = (
        candidate
        if pathlib.Path(candidate).is_absolute()
        else shutil.which(candidate)
    )
    if not path or not pathlib.Path(path).is_file() or not os.access(path, os.X_OK):
        raise RuntimeError(f"{env_name or default_name} is not executable: {candidate}")
    return str(pathlib.Path(path).absolute())


def gnu_automake_version(path: str) -> str:
    line = run_text([path, "--version"]).splitlines()[0]
    if "GNU automake" not in line:
        raise RuntimeError(f"not a GNU Automake tool: {path}: {line}")
    version = line.rsplit(" ", 1)[-1]
    if not version_tuple(version):
        raise RuntimeError(f"could not parse GNU Automake version: {path}: {line}")
    return version


def select_automake_pair() -> tuple[str, str, str]:
    if bool(os.environ.get("AUTOMAKE")) != bool(os.environ.get("ACLOCAL")):
        raise RuntimeError("AUTOMAKE and ACLOCAL must be supplied as a pair")

    automake = resolve_autotool("AUTOMAKE", "automake")
    aclocal = resolve_autotool("ACLOCAL", "aclocal")
    automake_version = gnu_automake_version(automake)
    aclocal_version = gnu_automake_version(aclocal)
    if automake_version != aclocal_version:
        raise RuntimeError(
            "AUTOMAKE and ACLOCAL must come from the same GNU Automake "
            f"version: {automake_version} != {aclocal_version}"
        )
    return automake, aclocal, automake_version


def gnu_autoconf_version(path: str) -> str:
    line = run_text([path, "--version"]).splitlines()[0]
    if "GNU Autoconf" not in line:
        raise RuntimeError(f"not GNU Autoconf: {path}: {line}")
    version = line.rsplit(" ", 1)[-1]
    parsed = version_tuple(version)
    if not parsed:
        raise RuntimeError(f"could not parse GNU Autoconf version: {path}: {line}")
    if parsed < (2, 69):
        raise RuntimeError(
            f"GNU Autoconf 2.69 or newer is required by libisofs; found {version}"
        )
    return version


def select_autoconf() -> tuple[str, str]:
    autoconf = resolve_autotool("AUTOCONF", "autoconf")
    return autoconf, gnu_autoconf_version(autoconf)

def select_c_compiler() -> str:
    requested = os.environ.get("CC")
    if requested:
        argv = [requested] if pathlib.Path(requested).is_file() else shlex.split(requested)
        # The main runner can wrap its final artifact compiler. Do not
        # route the independent libisofs Autotools build through that cache.
        if len(argv) == 2 and pathlib.Path(argv[0]).name in ("ccache", "sccache"):
            argv.pop(0)
        if len(argv) != 1:
            raise RuntimeError("CC must name exactly one executable")
        candidate = argv[0]
        path = candidate if pathlib.Path(candidate).is_absolute() else shutil.which(candidate)
        if path and pathlib.Path(path).exists():
            return str(pathlib.Path(path).absolute())
        raise RuntimeError(f"CC is not executable: {candidate}")

    if platform.system() == "Darwin" and shutil.which("xcrun"):
        return run_text(["xcrun", "--sdk", "macosx", "--find", "clang"])

    for name in ("clang", "cc", "gcc"):
        path = shutil.which(name)
        if path:
            return str(pathlib.Path(path).absolute())
    raise RuntimeError("a host C compiler is required to bootstrap libisofs")


def compiler_version(cc: str) -> str:
    output = run_text([cc, "--version"])
    return output.splitlines()[0] if output else ""


def shell_usable(path: str) -> bool:
    completed = subprocess.run(
        [path, "-c", "exit 0"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    return completed.returncode == 0


def resolve_shell(requested: str, env_name: str) -> str:
    argv = shlex.split(requested)
    if len(argv) != 1:
        raise RuntimeError(f"{env_name} must name exactly one executable")
    candidate = argv[0]
    path = (
        candidate
        if pathlib.Path(candidate).is_absolute()
        else shutil.which(candidate)
    )
    if not path or not pathlib.Path(path).exists() or not shell_usable(str(path)):
        raise RuntimeError(f"{env_name} is not a usable shell: {candidate}")
    return str(pathlib.Path(path).absolute())


def select_config_shell() -> str:
    for env_name in ("WHP_BUILD_BASH", "CONFIG_SHELL"):
        requested = os.environ.get(env_name, "")
        if requested:
            return resolve_shell(requested, env_name)

    for name in ("bash", "sh"):
        path = shutil.which(name)
        if path and shell_usable(path):
            return str(pathlib.Path(path).absolute())
    raise RuntimeError("a usable configuration shell is required to bootstrap libisofs")


def shell_identity(path: str) -> str:
    completed = subprocess.run(
        [path, "--version"],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    first = completed.stdout.splitlines()[0] if completed.stdout else ""
    return f"{path}|{first}"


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


def pkg_config() -> str | None:
    requested = os.environ.get("PKG_CONFIG")
    if requested:
        tool = shutil.which(requested)
        if tool is None:
            raise RuntimeError(f"PKG_CONFIG is not executable: {requested}")
        return tool
    if not (shutil.which("pkg-config") or shutil.which("pkgconf")):
        return None
    # Build-machine overrides are independent of the QEMU host metadata tool.
    env = dict(os.environ, WHP_PKG_CONFIG_SEED="", PKG_CONFIG_FOR_BUILD="")
    return run_text(
        ["/bin/sh", str(seed_directory(ROOT) / "pkg-config.sh"), "--print-seed"],
        stage="select libisofs pkg-config tool", env=env,
    )


def libisofs_c_policy_flags() -> list[str]:
    return [
        f"-std={LIBISOFS_C_STANDARD}",
        "-Werror=strict-prototypes",
    ]


def libisofs_cpp_policy_flags(host_system: str | None = None) -> list[str]:
    """Return dependency-owned preprocessor inputs, never probe results."""
    system = host_system or platform.system()
    if system == "Darwin":
        return ["-D_DARWIN_C_SOURCE=1"]
    return []


def pkg_config_flags(
    pkgconf: str,
    *,
    static: bool,
    env: dict[str, str] | None = None,
) -> list[str]:
    command = [pkgconf]
    if static:
        command.append("--static")
    command += ["--cflags", "--libs", PKG_NAME]
    return shlex.split(
        run_text(
            command,
            stage="resolve libisofs pkg-config compile/link flags",
            env=env,
        )
    )


def verify_managed_header(
    cc: str,
    pkgconf: str,
    probe: pathlib.Path,
    library: pathlib.Path,
    compile_flags: list[str],
    env: dict[str, str] | None,
) -> None:
    """Check the header selected by Cflags, not merely includedir."""
    cflags = shlex.split(run_text([pkgconf, "--cflags", PKG_NAME],
                                 stage="resolve libisofs pkg-config Cflags", env=env))
    dependencies = run_text(
        [cc, *libisofs_c_policy_flags(), *compile_flags, *cflags,
         "-M", "-MT", "whp-libisofs-probe", str(probe)],
        stage="resolve managed libisofs consumer header", cwd=probe.parent, env=env,
    )
    headers = set()
    for item in shlex.split(dependencies.partition(":")[2].replace("\\\n", " ")):
        path = pathlib.Path(item)
        if path.name == "libisofs.h":
            headers.add((probe.parent / path).resolve())
    prefix = library.parent.parent.resolve()
    expected = (prefix / "include/libisofs/libisofs.h").resolve()
    if not expected.is_relative_to(prefix) or headers != {expected}:
        raise RuntimeError(
            f"managed libisofs Cflags selected libisofs.h from "
            f"{sorted(str(path) for path in headers)}; expected {expected}"
        )


def libisofs_link_probe(
    cc: str,
    pkgconf: str,
    *,
    static: bool,
    compile_flags: list[str] | None = None,
    link_flags: list[str] | None = None,
    env: dict[str, str] | None = None,
    diagnostics: list[str] | None = None,
    expected_library: pathlib.Path | None = None,
) -> bool:
    version_command = [pkgconf, "--atleast-version=1.1.2", PKG_NAME]
    try:
        run_text(
            version_command,
            stage="verify libisofs pkg-config minimum version",
            env=env,
        )
    except RuntimeError as exc:
        if diagnostics is not None:
            diagnostics.append(str(exc))
        return False

    try:
        flags = pkg_config_flags(pkgconf, static=static, env=env)
    except RuntimeError as exc:
        if diagnostics is not None:
            diagnostics.append(str(exc))
        return False

    if expected_library is not None:
        # Match Meson's managed dependency, rather than letting -lisofs
        # silently resolve a different SDK or Homebrew library.
        if static or flags.count("-lisofs") != 1:
            if diagnostics is not None:
                diagnostics.append("managed libisofs pkg-config must name -lisofs exactly once")
            return False
        flags = [str(expected_library) if flag == "-lisofs" else flag for flag in flags]

    source = """#include <sys/types.h>
#include <sys/stat.h>
#include <stdint.h>
#include <time.h>
#include <libisofs.h>
#ifdef __APPLE__
#ifndef __has_feature
#define __has_feature(x) 0
#endif
_Static_assert(sizeof(void *) == 8, "Darwin data pointers must be 64-bit");
_Static_assert(sizeof(size_t) == 8, "Darwin size_t must be 64-bit");
_Static_assert(sizeof(ssize_t) == 8, "Darwin ssize_t must be 64-bit");
_Static_assert(sizeof(off_t) == 8, "Darwin off_t must be 64-bit");
_Static_assert(sizeof(time_t) == 8, "Darwin time_t must be 64-bit");
_Static_assert(sizeof(ino_t) == 8, "Darwin ino_t must be 64-bit");
_Static_assert(sizeof(iso_node_xinfo_func) == sizeof(void *),
               "Darwin function pointer width drifted");
#if defined(__arm64e__) && !__has_feature(ptrauth_calls)
#error arm64e consumer without pointer-authenticated calls
#endif
#endif
int main(int argc, char **argv)
{
    (void) argv;
    if (iso_init() < 0)
        return 1;

    /*
     * Reference representative library APIs without executing unsafe calls.
     * All referenced APIs predate the declared libisofs >= 1.1.2 minimum.
     * zisofs/gzip pull zlib users; iso_set_local_charset pulls util.c, whose
     * translation unit contains libisofs' iconv users.
     */
    if (argc == 12345) {
        iso_file_add_zisofs_filter((IsoFile *) 0, 0);
        iso_file_add_gzip_filter((IsoFile *) 0, 0);
        iso_set_local_charset((char *) "UTF-8", 0);
    }

    iso_finish();
    return 0;
}
"""
    with tempfile.TemporaryDirectory(prefix="qemu-libisofs-probe-") as tmp:
        probe = pathlib.Path(tmp) / "probe.c"
        binary = pathlib.Path(tmp) / "probe"
        probe.write_text(source, encoding="utf-8")
        compile_command = [
            cc,
            *libisofs_c_policy_flags(),
            *(compile_flags or []),
            str(probe),
            *(link_flags or []),
            # A dylib built for a newer macOS must fail admission, not warn.
            *(["-Wl,-fatal_warnings"] if platform.system() == "Darwin" else []),
            *flags,
            "-o",
            str(binary),
        ]
        try:
            if expected_library is not None:
                verify_managed_header(cc, pkgconf, probe, expected_library,
                                      compile_flags or [], env)
            run_text(
                compile_command,
                stage="compile and link libisofs consumer probe",
                cwd=pathlib.Path(tmp),
                env=env,
            )
        except RuntimeError as exc:
            if diagnostics is not None:
                diagnostics.append(str(exc))
            return False

        run_command = [str(binary)]
        try:
            run_text(
                run_command,
                stage="execute libisofs consumer probe",
                cwd=pathlib.Path(tmp),
                env=env,
            )
        except RuntimeError as exc:
            if diagnostics is not None:
                diagnostics.append(str(exc))
            return False
        return True


def pkg_config_variable(pkgconf: str, name: str,
                        env: dict[str, str] | None = None) -> str:
    return run_text([pkgconf, f"--variable={name}", PKG_NAME],
                    stage=f"resolve libisofs pkg-config {name}", env=env)


def verify_managed_pkg_config(pkgconf: str, prefix: pathlib.Path,
                              env: dict[str, str]) -> None:
    for name, expected in (
        ("prefix", prefix),
        ("libdir", prefix / "lib"),
        ("includedir", prefix / "include"),
    ):
        value = pkg_config_variable(pkgconf, name, env)
        # QEMU's Meson handoff compares these variable values verbatim.
        if value != str(expected):
            raise RuntimeError(
                f"libisofs pkg-config {name} mismatch: expected {expected}, "
                f"found {value!r}"
            )


def system_libisofs_usable(cc: str) -> bool:
    pkgconf = pkg_config()
    if not pkgconf:
        return False
    try:
        selected_prefix = pkg_config_variable(pkgconf, "prefix")
    except RuntimeError:
        return False
    # A previously managed installation must pass the managed cache and
    # ABI admission path, not be mistaken for an independent system provider.
    if selected_prefix and (pathlib.Path(selected_prefix) / ".whp-libisofs-bootstrap").is_file():
        return False
    sdkroot, arch, deployment = macos_settings()
    architecture_flags = (
        [
            "-arch", arch,
            "-isysroot", sdkroot,
            f"-mmacosx-version-min={deployment}",
        ]
        if sdkroot else []
    )
    return libisofs_link_probe(
        cc,
        pkgconf,
        static=False,
        compile_flags=architecture_flags,
    )


def find_pkgconfig_file(prefix: pathlib.Path) -> pathlib.Path | None:
    for candidate in (
        prefix / "lib" / "pkgconfig" / "libisofs-1.pc",
        prefix / "lib64" / "pkgconfig" / "libisofs-1.pc",
        prefix / "libdata" / "pkgconfig" / "libisofs-1.pc",
    ):
        if candidate.is_file():
            return candidate
    for candidate in prefix.glob("**/pkgconfig/libisofs-1.pc"):
        if candidate.is_file():
            return candidate
    return None


def find_shared_library(prefix: pathlib.Path) -> pathlib.Path | None:
    candidate = prefix / "lib" / "libisofs.dylib"
    if candidate.is_file() and candidate.resolve().parent == (prefix / "lib").resolve():
        return candidate
    return None


def select_macho_lipo() -> str:
    requested = os.environ.get("LIPO", "")
    if requested:
        argv = shlex.split(requested)
        if len(argv) != 1:
            raise RuntimeError("LIPO must name exactly one executable")
        candidate = argv[0]
        path = (
            candidate
            if pathlib.Path(candidate).is_absolute()
            else shutil.which(candidate)
        )
        if not path or not pathlib.Path(path).is_file():
            raise RuntimeError(f"LIPO is not executable: {candidate}")
        return str(path)

    for name in ("llvm-lipo", "lipo"):
        path = shutil.which(name)
        if path:
            return path

    xcrun = shutil.which("xcrun")
    if xcrun:
        path = run_text([xcrun, "--sdk", "macosx", "--find", "lipo"])
        if path:
            return path

    raise RuntimeError("lipo/llvm-lipo is required to verify macOS libisofs ABI")


def macho_library_architectures(library: pathlib.Path) -> tuple[str, ...]:
    lipo = select_macho_lipo()
    output = run_text([lipo, "-archs", str(library)])
    architectures = tuple(output.split())
    if not architectures:
        raise RuntimeError(
            f"lipo returned no architecture for libisofs library: {library}"
        )
    return architectures


def verify_macho_library_architecture(
    library: pathlib.Path,
    arch: str,
) -> None:
    if platform.system() != "Darwin":
        return
    architectures = macho_library_architectures(library)
    if architectures != (arch,):
        found = " ".join(architectures)
        raise RuntimeError(
            f"libisofs library Mach-O ABI mismatch: expected only {arch}, "
            f"found {found}: {library}"
        )


def verify_macho_install_name(library: pathlib.Path) -> None:
    if platform.system() != "Darwin":
        return
    otool = run_text(["xcrun", "--find", "otool"])
    lines = run_text([otool, "-D", str(library)]).splitlines()
    if len(lines) != 2:
        raise RuntimeError(f"unexpected libisofs install-name output: {lines}")
    install_name = pathlib.Path(lines[1].strip())
    if (not install_name.is_absolute()
            or install_name.resolve() != library.resolve()):
        raise RuntimeError(
            f"libisofs install name does not identify the installed dylib: {install_name}"
        )


def prune_private_install_metadata(prefix: pathlib.Path) -> None:
    for candidate in prefix.glob("**/libisofs.la"):
        if candidate.is_file() or candidate.is_symlink():
            candidate.unlink()


def verify_private_install_surface(prefix: pathlib.Path, shared_prefix: bool = False) -> None:
    library = find_shared_library(prefix)
    if library is None:
        raise RuntimeError(f"libisofs install lost its shared library: {prefix}")

    header = prefix / "include" / "libisofs" / "libisofs.h"
    if not header.is_file():
        raise RuntimeError(f"libisofs install lost its public header: {header}")

    pc_file = find_pkgconfig_file(prefix)
    if pc_file is None or pc_file.resolve().parent != (prefix / "lib/pkgconfig").resolve():
        raise RuntimeError(f"libisofs install lost standard pkg-config metadata: {prefix}")
    if (prefix / "lib/libisofs.a").exists() or (prefix / "lib/libisofs.a").is_symlink():
        raise RuntimeError("unexpected static libisofs archive in shared-only bootstrap")
    if (prefix / "lib/libisofs.la").exists():
        raise RuntimeError("unexpected libisofs.la metadata")

    if not shared_prefix:
        for pattern in ("**/doc/html", "**/demo", "**/libisofs.la"):
            if any(prefix.glob(pattern)):
                raise RuntimeError(f"libisofs private install unexpectedly contains {pattern}")


def installed_version(pc_file: pathlib.Path) -> str:
    for line in pc_file.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("Version:"):
            return line.split(":", 1)[1].strip()
    return ""


def macos_settings() -> tuple[str, str, str]:
    if platform.system() != "Darwin":
        return "", "", ""

    sdkroot = select_native_sdk(ROOT)

    arch = os.environ.get("WHP_MACOS_ARCH", "auto")
    if arch == "auto":
        machine = platform.machine().lower()
        if machine == "arm64e":
            arch = "arm64e"
        elif machine in ("arm64", "aarch64"):
            arch = "arm64"
        elif machine in ("x86_64", "amd64"):
            arch = "x86_64"
        else:
            raise RuntimeError(f"unsupported macOS architecture: {machine}")
    if arch not in ("arm64", "arm64e", "x86_64"):
        raise RuntimeError(f"unsupported WHP_MACOS_ARCH for libisofs: {arch}")

    deployment = os.environ.get("MACOSX_DEPLOYMENT_TARGET", "")
    if not deployment:
        version = platform.mac_ver()[0]
        pieces = version.split(".")
        deployment = ".".join(pieces[:2]) if version else "11.0"

    if arch in ("arm64", "arm64e"):
        deployment_version = version_tuple(deployment)
        if not deployment_version or deployment_version[0] < 11:
            raise RuntimeError(
                f"{arch} requires MACOSX_DEPLOYMENT_TARGET >= 11.0, "
                f"not {deployment}"
            )

    return sdkroot, arch, deployment


def incremental_build_enabled() -> bool:
    value = os.environ.get("WHP_INCREMENTAL_BUILD", "1").strip().lower()
    if value in ("1", "y", "yes", "true", "on"):
        return True
    if value in ("0", "n", "no", "false", "off"):
        return False
    raise RuntimeError(
        "WHP_INCREMENTAL_BUILD must be 0 or 1 "
        f"(boolean aliases are accepted): {value}"
    )


def sdk_settings_marker(sdkroot: str) -> str:
    if not sdkroot:
        return ""
    # Track both metadata paths under the selected SDK. A version string
    # alone cannot distinguish a replacement at the same path or a
    # switch from SDKSettings.json to SDKSettings.plist.
    sdk = pathlib.Path(sdkroot)
    fields = []
    for name in ("SDKSettings.json", "SDKSettings.plist"):
        path = sdk / name
        value = (hashlib.sha256(path.read_bytes()).hexdigest()
                 if path.is_file() else "missing")
        fields.append(f"{name}:{value}")
    return "SDK_SETTINGS=" + " ".join(fields) + "\n"


def workspace_marker_text(
    cc: str,
    cc_id: str,
    sdkroot: str,
    arch: str,
    deployment: str,
    config_shell: str,
    libtoolize: str,
    libtoolize_id: str,
    automake: str,
    aclocal: str,
    automake_version: str,
    autoconf: str,
    autoconf_version: str,
    m4: str,
    m4_id: str,
    sed: str,
    cflags: str,
    cppflags: str,
    ldflags: str,
) -> str:
    return (
        f"LIBISOFS_BOOTSTRAP_SCHEMA={LIBISOFS_BOOTSTRAP_SCHEMA}\n"
        f"CC={cc}\n"
        f"CC_VERSION={cc_id}\n"
        f"HOST_SYSTEM={platform.system()}\n"
        f"HOST_MACHINE={platform.machine()}\n"
        f"SDKROOT={sdkroot}\n"
        f"{sdk_settings_marker(sdkroot)}"
        f"MACOS_SDK_VERSION={os.environ.get('MACOS_SDK_VERSION', '')}\n"
        f"MACOS_SDK_VERSION_RAW={os.environ.get('MACOS_SDK_VERSION_RAW', '')}\n"
        f"MACOS_SDK_BUILD_VERSION={os.environ.get('MACOS_SDK_BUILD_VERSION', '')}\n"
        f"WHP_MACOS_ARCH={arch}\n"
        f"MACOSX_DEPLOYMENT_TARGET={deployment}\n"
        f"CONFIG_SHELL={shell_identity(config_shell)}\n"
        f"LIBTOOLIZE={libtoolize}\n"
        f"LIBTOOLIZE_VERSION={libtoolize_id}\n"
        f"AUTOMAKE={automake}\n"
        f"ACLOCAL={aclocal}\n"
        f"AUTOMAKE_VERSION={automake_version}\n"
        f"AUTOCONF={autoconf}\n"
        f"AUTOCONF_VERSION={autoconf_version}\n"
        "ACLOCAL_PATH=ISOLATED\n"
        f"M4={m4}\n"
        f"M4_VERSION={m4_id}\n"
        f"SED={sed}\n"
        f"CFLAGS={cflags}\n"
        f"CPPFLAGS={cppflags}\n"
        f"LDFLAGS={ldflags}\n"
        "CXXFLAGS=UNUSED\n"
        "LINKER_POLICY=COMPILER_DEFAULT\n"
        f"CONFIGURE_ARGS={shlex.join(LIBISOFS_CONFIGURE_ARGS)}\n"
        f"INSTALL_TARGETS={shlex.join(LIBISOFS_INSTALL_TARGETS)}\n"
        "STRICT_PROTOTYPES=1\n"
        "SHARED=1\n"
        "STATIC=0\n"
    )


def marker_text(revision: str, workspace_marker: str) -> str:
    return workspace_marker + f"LIBISOFS_GIT_COMMIT={revision}\n"


def publish_cache_stamp(path: pathlib.Path, contents: str) -> None:
    """Replace generated metadata without writing through the old inode."""
    if path.is_symlink():
        raise RuntimeError(f"refusing symlinked libisofs cache stamp: {path}")

    temporary = None
    try:
        with tempfile.NamedTemporaryFile(
            mode="w", encoding="utf-8", dir=path.parent,
            prefix=path.name + ".", delete=False,
        ) as stamp:
            temporary = pathlib.Path(stamp.name)
            stamp.write(contents)
        temporary.replace(path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def prune_qemu_bootstrap_source(source: pathlib.Path) -> None:
    """Remove maintainer-only material after Autotools generated the build."""
    for relative in QEMU_UNUSED_SOURCE_DIRS:
        shutil.rmtree(source / relative, ignore_errors=True)

    for relative in QEMU_UNUSED_SOURCE_FILES:
        path = source / relative
        try:
            if path.is_dir():
                shutil.rmtree(path)
            else:
                path.unlink()
        except FileNotFoundError:
            pass

def prepare_workspace(
    work_dir: pathlib.Path,
    prefix: pathlib.Path,
    source_copy: pathlib.Path,
    workspace_marker: str,
    *,
    incremental: bool,
    shared_prefix: bool = False,
) -> bool:
    marker_file = work_dir / ".whp-libisofs-workspace"
    if marker_file.is_symlink():
        raise RuntimeError(f"refusing symlinked libisofs workspace stamp: {marker_file}")
    reuse = False
    if incremental and marker_file.is_file():
        try:
            reuse = (
                marker_file.read_text(encoding="utf-8", errors="replace")
                == workspace_marker
            )
        except OSError:
            reuse = False

    if reuse:
        # Same inputs: keep the configured objects and installed prefix.
        shutil.rmtree(source_copy, ignore_errors=True)
        return True

    # Changed source or build settings cannot safely share objects.
    # WHP_INCREMENTAL_BUILD=0 also deliberately lands
    # here even when the workspace marker is otherwise compatible.
    shutil.rmtree(work_dir, ignore_errors=True)
    if not shared_prefix:
        shutil.rmtree(prefix, ignore_errors=True)
    work_dir.mkdir(parents=True, exist_ok=True)
    prefix.parent.mkdir(parents=True, exist_ok=True)
    return False


def cache_valid(prefix: pathlib.Path, marker: str, shared_prefix: bool = False) -> bool:
    marker_file = prefix / ".whp-libisofs-bootstrap"
    if not marker_file.is_file():
        return False
    if marker_file.read_text(encoding="utf-8", errors="replace") != marker:
        return False
    pc_file = find_pkgconfig_file(prefix)
    if pc_file is None or find_shared_library(prefix) is None:
        return False
    if version_tuple(installed_version(pc_file)) < LIBISOFS_MIN_VERSION:
        return False
    try:
        if shared_prefix:
            verify_private_install_surface(prefix, shared_prefix=True)
        else:
            verify_private_install_surface(prefix)
    except RuntimeError:
        return False
    return True


def validate_installed_link(prefix: pathlib.Path, cc: str, sdkroot: str,
                            arch: str, deployment: str,
                            dependency_link_flags: list[str]) -> None:
    library = find_shared_library(prefix)
    if library is None:
        raise RuntimeError(f"missing managed libisofs dylib: {prefix}")
    verify_macho_library_architecture(library, arch)
    verify_macho_install_name(library)
    pc_file = find_pkgconfig_file(prefix)
    if pc_file is None:
        raise RuntimeError(
            f"libisofs bootstrap did not install libisofs-1.pc under {prefix}"
        )
    version = installed_version(pc_file)
    if version_tuple(version) < LIBISOFS_MIN_VERSION:
        raise RuntimeError(
            f"bootstrapped libisofs is too old: "
            f"{version or '<unknown>'} < 1.1.2"
        )

    pkgconf = pkg_config()
    if not pkgconf:
        raise RuntimeError(
            "pkg-config/pkgconf is required to validate bootstrapped libisofs"
        )
    probe_env = os.environ.copy()
    isolate_dependency_flag_env(probe_env)
    pc_dir = str(pc_file.parent)
    # Validate exactly the private install. An inherited pkg-config sysroot or
    # search path could otherwise make the smoke test pass against another
    # libisofs or dependency set.
    probe_env["PKG_CONFIG_PATH"] = pc_dir
    probe_env["PKG_CONFIG_LIBDIR"] = pc_dir
    verify_managed_pkg_config(pkgconf, prefix, probe_env)
    static_flags = pkg_config_flags(pkgconf, static=True, env=probe_env)
    if "-lz" not in static_flags:
        raise RuntimeError(
            "bootstrapped libisofs does not export its zlib dependency"
        )
    if "-lpthread" not in static_flags:
        raise RuntimeError(
            "bootstrapped libisofs does not export its pthread dependency"
        )
    architecture_flags = (
        [
            "-arch", arch,
            "-isysroot", sdkroot,
            f"-mmacosx-version-min={deployment}",
        ]
        if sdkroot else []
    )
    probe_diagnostics: list[str] = []
    if not libisofs_link_probe(
        cc,
        pkgconf,
        static=False,
        compile_flags=architecture_flags,
        link_flags=dependency_link_flags,
        env=probe_env,
        diagnostics=probe_diagnostics,
        expected_library=library,
    ):
        detail = "\n\n".join(probe_diagnostics) or (
            "libisofs consumer probe returned failure without diagnostic output"
        )
        raise RuntimeError(
            "bootstrapped libisofs failed post-install consumer validation:\n"
            + detail
        )


def bootstrap(build_root: pathlib.Path, cc: str, install_prefix: str = "") -> pathlib.Path:
    work_dir = build_root / "bootstrap" / "libisofs"
    with runtime_prefix_context(build_root, work_dir, install_prefix, "libisofs", (PKG_NAME,)) as prefix:
        return build_libisofs(build_root, cc, prefix, bool(install_prefix))


def validate_shared_install_directories(prefix: pathlib.Path) -> None:
    """Probe libisofs write destinations without creating install directories."""
    checked = set()
    for relative in (".", "lib", "lib/pkgconfig", "include/libisofs"):
        destination = prefix / relative
        ancestor = destination
        try:
            if destination.resolve() != destination:
                raise RuntimeError(f"refusing symlinked libisofs install directory: {destination}")
            while True:
                try:
                    info = ancestor.lstat()
                except FileNotFoundError:
                    if ancestor == prefix:
                        raise
                    ancestor = ancestor.parent
                else:
                    if not stat.S_ISDIR(info.st_mode):
                        raise RuntimeError(f"libisofs install path is not a directory: {ancestor}")
                    break
            if ancestor not in checked:
                # Try a real create/remove: mode bits alone miss ACLs and
                # read-only mounts, and do not model the current credentials.
                with tempfile.NamedTemporaryFile(dir=ancestor, prefix=".whp-libisofs-write-"):
                    pass
                checked.add(ancestor)
        except OSError as exc:
            raise RuntimeError(
                f"cannot write managed libisofs install directory {destination} "
                f"(checked {ancestor}): {exc.strerror or exc}. "
                "Choose a writable PREFIX or disable WHP_BOOTSTRAP_RUNTIME_PREFIX "
                "for a private build."
            ) from exc


def build_libisofs(build_root: pathlib.Path, cc: str, prefix: pathlib.Path,
                   shared_prefix: bool) -> pathlib.Path:
    revision = ensure_libisofs_source()
    make = select_gnu_make()
    libtoolize = select_gnu_libtool(
        "LIBTOOLIZE", ("glibtoolize", "libtoolize")
    )
    config_shell = select_config_shell()
    sdkroot, arch, deployment = macos_settings()
    cc_id = compiler_version(cc)
    libtoolize_id = run_text([libtoolize, "--version"]).splitlines()[0]
    automake, aclocal, automake_version = select_automake_pair()
    autoconf, autoconf_version = select_autoconf()
    m4 = select_gnu_m4()
    m4_id = gnu_m4_version(m4)
    sed = select_sed()
    incremental = incremental_build_enabled()

    work_dir = build_root / "bootstrap" / "libisofs"
    source_copy = work_dir / "source"
    object_dir = work_dir / "build"

    env = os.environ.copy()
    # Autoconf/Automake must own their portable install/mkdir/symlink
    # variables. A QEMU caller can intentionally select compiler/binutils
    # tools, but must not replace commands generated for this source tree.
    isolate_autotools_utility_env(env)
    isolate_dependency_flag_env(env)

    # LIBTOOL is project-generated. LD is intentionally isolated above too:
    # QEMU may export native ld64.lld, while libisofs Darwin/arm64e configure
    # and link probes must let the selected Clang driver choose its platform
    # linker unless libisofs itself explicitly gains a linker policy.
    env.pop("LIBTOOL", None)
    env["CC"] = cc
    env["LIBTOOLIZE"] = libtoolize
    env["AUTOMAKE"] = automake
    env["ACLOCAL"] = aclocal
    env["AUTOCONF"] = autoconf
    env["ACLOCAL_PATH"] = ""
    autotools_dirs = [
        str(pathlib.Path(automake).parent),
        str(pathlib.Path(autoconf).parent),
    ]
    env["PATH"] = os.pathsep.join(
        list(dict.fromkeys(autotools_dirs)) + [env.get("PATH", "")]
    )
    env["M4"] = m4
    env["SED"] = sed
    env["CONFIG_SHELL"] = config_shell
    env["SHELL"] = config_shell
    compile_flags = ["-O3", *libisofs_c_policy_flags()]
    cpp_flags = libisofs_cpp_policy_flags()
    dependency_link_flags: list[str] = []
    zlib_prefix_value = os.environ.get("WHP_ZLIB_PREFIX", "").strip()
    if zlib_prefix_value:
        zlib_prefix = pathlib.Path(zlib_prefix_value).expanduser().resolve()
        zlib_include = zlib_prefix / "include"
        zlib_lib = zlib_prefix / "lib"
        if not (zlib_include / "zlib.h").is_file():
            raise RuntimeError(
                f"WHP_ZLIB_PREFIX has no zlib.h: {zlib_prefix}"
            )
        if not (zlib_lib / "libz.a").is_file():
            raise RuntimeError(
                f"WHP_ZLIB_PREFIX has no static libz.a: {zlib_prefix}"
            )
        cpp_flags.append(f"-I{zlib_include}")
        dependency_link_flags.append(f"-L{zlib_lib}")
    if sdkroot:
        compile_flags += [
            "-arch", arch,
            "-isysroot", sdkroot,
            f"-mmacosx-version-min={deployment}",
        ]
        env["SDKROOT"] = sdkroot
        env["MACOSX_DEPLOYMENT_TARGET"] = deployment

    # CFLAGS carries the Darwin ABI triplet through compile and the
    # compiler-driver link commands. LDFLAGS stays empty so those flags are
    # not duplicated and QEMU-specific linker policy cannot leak in.
    env["CFLAGS"] = " ".join(compile_flags)
    env["CPPFLAGS"] = " ".join(cpp_flags)
    env["LDFLAGS"] = " ".join(dependency_link_flags)
    env["CONFIG_SITE"] = os.devnull

    apply_libisofs_cpu_tuning(cc, arch, env)
    verify_darwin_compiler_target(cc, arch, deployment, env)
    zlib_identity = ""
    if zlib_prefix_value:
        zlib_identity = verify_zlib_handoff(cc, zlib_lib / "libz.a", zlib_include,
                                            arch, env)

    workspace_marker = workspace_marker_text(
        cc,
        cc_id,
        sdkroot,
        arch,
        deployment,
        config_shell,
        libtoolize,
        libtoolize_id,
        automake,
        aclocal,
        automake_version,
        autoconf,
        autoconf_version,
        m4,
        m4_id,
        sed,
        env["CFLAGS"],
        env["CPPFLAGS"],
        env["LDFLAGS"],
    )
    workspace_marker += libisofs_target_marker(cc, env)
    workspace_marker += libtoolize_data_marker(libtoolize)
    workspace_marker += zlib_identity
    cache_stamp = prefix / ".whp-libisofs-bootstrap"
    if cache_stamp.is_symlink():
        raise RuntimeError(f"refusing symlinked libisofs bootstrap marker: {cache_stamp}")
    if shared_prefix:
        workspace_marker += f"INSTALL_PREFIX={prefix}\n"
    marker = marker_text(revision, workspace_marker)
    if incremental and cache_valid(prefix, marker, shared_prefix):
        try:
            validate_installed_link(prefix, cc, sdkroot, arch, deployment,
                                    dependency_link_flags)
        except RuntimeError as exc:
            print(f"WHP libisofs cached link rejected: {exc}", file=sys.stderr)
            incremental = False
        else:
            return prefix

    # A cache hit needs no install writes. Check only when about to rebuild
    # into the selected shared prefix, before touching the workspace.
    if shared_prefix:
        validate_shared_install_directories(prefix)

    # Migrate only an archive belonging to a previously managed install.
    old_archive = prefix / "lib/libisofs.a"
    migrate_archive = (
        shared_prefix and cache_stamp.is_file()
        and "STATIC=1\n" in cache_stamp.read_text(encoding="utf-8")
    )
    reused_workspace = prepare_workspace(
        work_dir,
        prefix,
        source_copy,
        marker,
        incremental=incremental,
        shared_prefix=shared_prefix,
    )
    work_dir.mkdir(parents=True, exist_ok=True)
    prefix.parent.mkdir(parents=True, exist_ok=True)
    shutil.copytree(
        SUBMODULE_DIR,
        source_copy,
        ignore=shutil.ignore_patterns(".git"),
    )

    if reused_workspace:
        print(
            f"WHP libisofs incremental rebuild: {revision} -> {prefix}",
            file=sys.stderr,
        )
    else:
        print(
            f"WHP libisofs bootstrap: {revision} -> {prefix}",
            file=sys.stderr,
        )

    run_logged(
        [config_shell, "bootstrap"],
        stage="generate libisofs Autotools files",
        cwd=source_copy,
        env=env,
    )
    prune_qemu_bootstrap_source(source_copy)

    object_dir.mkdir(parents=True, exist_ok=True)
    configure = source_copy / "configure"
    run_logged(
        [
            config_shell,
            str(configure),
            f"--prefix={prefix}",
            f"--libdir={prefix / 'lib'}",
            f"--cache-file={os.devnull}",
            *LIBISOFS_CONFIGURE_ARGS,
        ],
        stage="configure private libisofs build",
        cwd=object_dir,
        env=env,
    )
    local_libtool = object_dir / "libtool"
    if not local_libtool.is_file():
        raise RuntimeError(
            "libisofs configure did not generate its project-local libtool"
        )
    run_logged(
        [make, "-j", str(max(1, int(os.environ.get("JOBS", os.cpu_count() or 1))))],
        stage="compile private libisofs dylib",
        cwd=object_dir,
        env=env,
    )
    # Neither a private nor a shared partial install is reusable.
    cache_stamp.unlink(missing_ok=True)
    run_logged(
        [make, *LIBISOFS_INSTALL_TARGETS],
        stage="install private libisofs artifacts",
        cwd=object_dir,
        env=env,
    )

    if migrate_archive:
        old_archive.unlink(missing_ok=True)
    if shared_prefix:
        (prefix / "lib/libisofs.la").unlink(missing_ok=True)
        verify_private_install_surface(prefix, shared_prefix=True)
    else:
        prune_private_install_metadata(prefix)
        verify_private_install_surface(prefix)
    validate_installed_link(prefix, cc, sdkroot, arch, deployment,
                            dependency_link_flags)

    # Publish reuse state only after install and validation have succeeded.
    # A failed build therefore cannot bless a new ABI/configuration identity.
    publish_cache_stamp(work_dir / ".whp-libisofs-workspace", marker)
    publish_cache_stamp(cache_stamp, marker)
    return prefix

def main(argv: List[str]) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--install-prefix", default="")
    parser.add_argument("--mode", choices=("auto", "force"), default="auto")
    args = parser.parse_args(argv)

    if platform.system() != "Darwin":
        if args.mode == "force":
            print(
                "error: WHP libisofs bootstrap is supported only on Darwin",
                file=sys.stderr,
            )
            return 1
        print(
            "WHP libisofs bootstrap: skipped on non-Darwin host",
            file=sys.stderr,
        )
        return 0

    if os.environ.get("WHP_LIBISOFS_MTUNE") and (
            args.mode != "force" or args.install_prefix):
        print(
            "error: WHP_LIBISOFS_MTUNE requires BOOTSTRAP_LIBISOFS=1 "
            "and a private build (WHP_BOOTSTRAP_RUNTIME_PREFIX=0)",
            file=sys.stderr,
        )
        return 1

    try:
        cc = select_c_compiler()
        if args.mode == "auto" and system_libisofs_usable(cc):
            print(
                "WHP libisofs bootstrap: host libisofs >= 1.1.2 passes "
                "-Wstrict-prototypes",
                file=sys.stderr,
            )
            return 0

        prefix = bootstrap(
            pathlib.Path(args.build_dir).expanduser().resolve(), cc, args.install_prefix
        )
    except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
        if args.mode == "auto" and not args.install_prefix:
            print(
                f"warning: optional WHP libisofs bootstrap skipped: {exc}",
                file=sys.stderr,
            )
            return 0
        print(f"error: WHP libisofs bootstrap failed: {exc}", file=sys.stderr)
        return 1

    print(prefix)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
