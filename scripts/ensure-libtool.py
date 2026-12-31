#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
import pathlib
import platform
import shlex
import shutil
import subprocess
import sys
import tarfile
from typing import List

ROOT = pathlib.Path(__file__).resolve().parents[1]
if str(ROOT / "scripts") not in sys.path:
    sys.path.insert(0, str(ROOT / "scripts"))
from bootstrap_env import (seed_directory, compiler_target_marker,
                           darwin_target_flags, clean_host_environment)
from bootstrap_env import (reconcile_submodule, select_native_sdk,
                           select_host_config_shell, probe_timeout,
                           require_uninterrupted_probe)
SUBMODULE_REL = pathlib.Path("toolchains/libtool")
SUBMODULE_DIR = ROOT / SUBMODULE_REL
NESTED_SUBMODULES = (
    pathlib.Path("gnulib"),
    pathlib.Path("gl-mod/bootstrap"),
)
LIBTOOL_BOOTSTRAP_SCHEMA = "17"

# These commands are discovered by Autoconf/Automake for the staged Libtool
# tree. Do not inherit unrelated caller values; compiler/binutils selections
# remain explicit inputs and are intentionally handled elsewhere.
AUTOTOOLS_UTILITY_ENV = (
    "INSTALL",
    "INSTALL_PROGRAM",
    "INSTALL_SCRIPT",
    "INSTALL_DATA",
    "INSTALL_STRIP_PROGRAM",
    "MKDIR_P",
    "mkdir_p",
    "LN_S",
)

# Libtool enables Fortran 77 and modern Fortran language probes for users of
# its generated libtool, but neither compiler is a QEMU host-tool prerequisite.
# Never let a guest/cross compilation environment select a native probe.
# Fortran tools can still be detected from the host PATH when installed.
TARGET_FORTRAN_ENV = (
    "FC", "F77", "F90", "F95", "F03", "F08",
    "FCFLAGS", "FFLAGS", "F90FLAGS", "F95FLAGS",
    "F03FLAGS", "F08FLAGS",
    "GNU_FC", "GNU_F77", "GNU_FCFLAGS", "GNU_FFLAGS",
)


def run_text(
    command: List[str],
    *,
    cwd: pathlib.Path | None = None,
    env: dict[str, str] | None = None,
) -> str:
    completed = subprocess.run(
        command,
        cwd=cwd,
        env=env,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    if completed.returncode != 0:
        detail = completed.stderr.strip() or completed.stdout.strip()
        raise RuntimeError(
            f"command failed: {shlex.join(command)}"
            + (f": {detail}" if detail else "")
        )
    return completed.stdout.strip()


def run_logged(
    command: List[str],
    *,
    cwd: pathlib.Path | None = None,
    env: dict[str, str] | None = None,
) -> None:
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
            + shlex.join(command)
        )


def git_checkout_available() -> bool:
    return shutil.which("git") is not None and (ROOT / ".git").exists()



def ensure_nested_submodules() -> dict[pathlib.Path, str]:
    run_logged([
        "git", "-C", str(SUBMODULE_DIR), "submodule", "sync", "--",
        *[str(path) for path in NESTED_SUBMODULES],
    ])
    revisions: dict[pathlib.Path, str] = {}
    for relpath in NESTED_SUBMODULES:
        revisions[relpath] = reconcile_submodule(SUBMODULE_DIR, relpath)
        nested = SUBMODULE_DIR / relpath
        dirty = run_text([
            "git", "-C", str(nested), "status", "--porcelain",
            "--untracked-files=no",
        ])
        if dirty:
            raise RuntimeError(
                f"nested Libtool submodule has tracked changes: {relpath}"
            )
    return revisions


def archive_source_signature() -> str:
    candidates = (
        SUBMODULE_DIR / "bootstrap",
        SUBMODULE_DIR / "bootstrap.conf",
        SUBMODULE_DIR / "configure.ac",
        SUBMODULE_DIR / "m4" / "libtool.m4",
        SUBMODULE_DIR / "libltdl" / "configure.ac",
        SUBMODULE_DIR / "Makefile.am",
        SUBMODULE_DIR / "libtoolize.in",
        SUBMODULE_DIR / "build-aux" / "ltmain.in",
    )
    if not candidates[0].is_file():
        raise RuntimeError(
            f"bundled Libtool source is unavailable: {SUBMODULE_DIR}; "
            "initialize toolchains/libtool or use a Git checkout"
        )
    for relpath in NESTED_SUBMODULES:
        if not (SUBMODULE_DIR / relpath).is_dir():
            raise RuntimeError(
                f"bundled Libtool nested source is unavailable: "
                f"{SUBMODULE_DIR / relpath}"
            )

    digest = hashlib.sha256()
    for path in candidates:
        digest.update(str(path.relative_to(SUBMODULE_DIR)).encode("utf-8"))
        digest.update(b"\0")
        digest.update(path.read_bytes())
        digest.update(b"\0")
    return f"archive-{digest.hexdigest()}"


def ensure_libtool_source() -> tuple[str, dict[pathlib.Path, str]]:
    if not git_checkout_available():
        return archive_source_signature(), {}

    revision = reconcile_submodule(ROOT, SUBMODULE_REL)
    nested = ensure_nested_submodules()
    dirty = run_text([
        "git", "-C", str(SUBMODULE_DIR), "status", "--porcelain",
        "--untracked-files=no",
    ])
    if dirty:
        raise RuntimeError(
            "bundled Libtool submodule has tracked changes; commit them in "
            "the Libtool fork and update the QEMU gitlink"
        )
    return revision, nested


def extract_git_archive(
    repo_dir: pathlib.Path, revision: str, destination: pathlib.Path
) -> None:
    completed = subprocess.run(
        ["git", "-C", str(repo_dir), "archive", "--format=tar", revision],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    if completed.returncode != 0:
        detail = completed.stderr.decode(
            "utf-8", errors="replace"
        ).strip()
        raise RuntimeError(
            f"could not archive pinned source {revision}"
            + (f": {detail}" if detail else "")
        )
    destination.mkdir(parents=True, exist_ok=True)
    with tarfile.open(fileobj=io.BytesIO(completed.stdout), mode="r:") as archive:
        archive.extractall(destination)


def copy_libtool_source(
    revision: str,
    nested_revisions: dict[pathlib.Path, str],
    destination: pathlib.Path,
    config_shell: str,
) -> None:
    shutil.rmtree(destination, ignore_errors=True)
    if git_checkout_available() and (SUBMODULE_DIR / ".git").exists():
        extract_git_archive(SUBMODULE_DIR, revision, destination)
        for relpath, nested_revision in nested_revisions.items():
            extract_git_archive(
                SUBMODULE_DIR / relpath,
                nested_revision,
                destination / relpath,
            )

        version_helper = (
            SUBMODULE_DIR / "gnulib" / "build-aux" / "git-version-gen"
        )
        if not version_helper.is_file():
            raise RuntimeError(
                f"pinned gnulib git-version-gen is unavailable: {version_helper}"
            )
        version = run_text(
            [config_shell, str(version_helper), ".tarball-version"],
            cwd=SUBMODULE_DIR,
        )
        (destination / ".tarball-version").write_text(
            version + "\n", encoding="utf-8"
        )

        # git archive deliberately removes .git, so Libtool's Makefile cannot
        # regenerate .serial with its normal git-log rule. Recreate the same
        # numeric input from the pinned checkout before leaving Git context.
        serial = run_text(
            [
                "git", "-C", str(SUBMODULE_DIR),
                "rev-list", "--count", revision,
            ]
        )
        if not serial.isdigit() or int(serial) < 1:
            raise RuntimeError(
                f"invalid Libtool macro serial for {revision}: {serial!r}"
            )
        (destination / ".serial").write_text(
            serial + "\n", encoding="utf-8"
        )
        return

    shutil.copytree(
        SUBMODULE_DIR,
        destination,
        ignore=shutil.ignore_patterns(".git"),
    )


def command_path(
    name: str,
    env_name: str | None = None,
    aliases: tuple[str, ...] = (),
) -> str:
    requested = os.environ.get(env_name, "") if env_name else ""
    if requested:
        argv = shlex.split(requested)
        if len(argv) != 1:
            raise RuntimeError(f"{env_name} must name exactly one executable")
        candidate = argv[0]
        path = (
            candidate
            if pathlib.Path(candidate).is_absolute()
            else shutil.which(candidate)
        )
        if path and pathlib.Path(path).exists():
            return str(path)
        raise RuntimeError(f"{env_name} is not executable: {candidate}")

    for candidate in (name, *aliases):
        path = shutil.which(candidate)
        if path:
            return path
    raise RuntimeError(f"{name} is required to bootstrap bundled Libtool")


def gnu_libtool_version(path: str, role: str | None = None) -> str:
    output = run_text([path, "--version"],
                      env=clean_host_environment(os.environ))
    first = output.splitlines()[0] if output else ""
    if role is not None:
        names = {
            "libtool": ("libtool", "glibtool", "ltmain.sh"),
            "libtoolize": ("libtoolize", "glibtoolize"),
        }[role]
        if not any(first.startswith(name + " (GNU libtool) ") for name in names):
            raise RuntimeError(f"not GNU {role}: {path}")
    elif "GNU libtool" not in first:
        raise RuntimeError(f"not GNU Libtool: {path}")
    return first


def select_gnu_make() -> str:
    requested = os.environ.get("MAKE") or os.environ.get("MAKE_CMD", "")
    candidates: list[str] = []
    if requested:
        argv = shlex.split(requested)
        if len(argv) != 1:
            raise RuntimeError("MAKE/MAKE_CMD must name exactly one executable")
        candidate = argv[0]
        path = (
            candidate
            if pathlib.Path(candidate).is_absolute()
            else shutil.which(candidate)
        )
        if not path or not pathlib.Path(path).exists():
            raise RuntimeError(f"MAKE/MAKE_CMD is not executable: {candidate}")
        candidates.append(str(path))
    else:
        for name in ("gmake", "make"):
            path = shutil.which(name)
            if path and path not in candidates:
                candidates.append(path)

    for path in candidates:
        try:
            output = run_text([path, "--version"],
                              env=clean_host_environment(os.environ))
        except RuntimeError:
            continue
        if "GNU Make" in output:
            return path
    raise RuntimeError("GNU Make is required to bootstrap bundled Libtool")


def system_libtool_pair() -> tuple[str, str] | None:
    requested_tool = os.environ.get("WHP_LIBTOOL_SEED") or os.environ.get("LIBTOOL", "")
    requested_toolize = os.environ.get("WHP_LIBTOOLIZE_SEED") or os.environ.get("LIBTOOLIZE", "")

    adapter = seed_directory(ROOT) / "libtool.sh"

    def resolve(role: str, requested: str) -> str | None:
        env = os.environ.copy()
        # Host discovery must not trust an inherited derived handoff.
        env.pop("WHP_LIBTOOL_PREFIX", None)
        completed = subprocess.run(
            ["/bin/sh", str(adapter), "--print-" + role], env=env,
            text=True, capture_output=True, check=False,
        )
        if completed.returncode:
            if requested:
                raise RuntimeError(completed.stderr.strip() or f"invalid GNU {role}")
            return None
        path = completed.stdout.rstrip("\n")
        if not path or "\n" in path or "\r" in path:
            raise RuntimeError(f"invalid GNU {role} seed output")
        return path

    tool = resolve("libtool", requested_tool)
    toolize = resolve("libtoolize", requested_toolize)

    def release(path: str, role: str) -> str:
        # Distribution suffixes (e.g. Debian-2.5.4-4) are not the GNU release.
        return gnu_libtool_version(path, role).split("(GNU libtool)", 1)[1].split()[0]

    if tool and toolize:
        if release(tool, "libtool") == release(toolize, "libtoolize"):
            pair = (os.path.abspath(tool), os.path.abspath(toolize))
            if any("\n" in path or "\r" in path for path in pair):
                raise RuntimeError("GNU Libtool paths must not contain line breaks")
            return pair
        if requested_tool or requested_toolize:
            raise RuntimeError("LIBTOOL and LIBTOOLIZE GNU versions do not match")
        return None
    if requested_tool or requested_toolize:
        raise RuntimeError(
            "LIBTOOL and LIBTOOLIZE must resolve to a complete GNU Libtool pair"
        )
    return None


def select_c_compiler() -> str:
    requested = os.environ.get("CC", "")
    if requested:
        argv = shlex.split(requested)
        if len(argv) == 1:
            candidate = argv[0]
            path = (
                candidate
                if pathlib.Path(candidate).is_absolute()
                else shutil.which(candidate)
            )
            if path and pathlib.Path(path).exists():
                return str(path)

    if platform.system() == "Darwin" and shutil.which("xcrun"):
        return run_text(["xcrun", "--sdk", "macosx", "--find", "clang"])
    for name in ("cc", "clang", "gcc"):
        path = shutil.which(name)
        if path:
            return path
    raise RuntimeError("a host C compiler is required to bootstrap Libtool")


def compiler_version(cc: str) -> str:
    output = run_text([cc, "--version"],
                      env=clean_host_environment(os.environ))
    return output.splitlines()[0] if output else ""


def executable_path(candidate: str) -> str | None:
    path = (
        candidate
        if pathlib.Path(candidate).is_absolute()
        else shutil.which(candidate)
    )
    if path and pathlib.Path(path).is_file() and os.access(path, os.X_OK):
        # Preserve the invoked filename. LLVM uses multicall/symlink aliases
        # such as llvm-ranlib -> llvm-ar and llvm-strip -> llvm-objcopy; fully
        # resolving the symlink changes argv[0] and therefore tool semantics.
        return os.path.abspath(path)
    return None


def explicit_tool(env_name: str) -> str | None:
    requested = os.environ.get(env_name, "")
    if not requested:
        return None
    argv = shlex.split(requested)
    if len(argv) != 1:
        raise RuntimeError(f"{env_name} must name exactly one executable")
    path = executable_path(argv[0])
    if not path:
        raise RuntimeError(f"{env_name} is not executable: {argv[0]}")
    return path


def select_gnu_m4() -> str:
    # One validated GNU M4 selection for all maintainer-source consumers.
    # The seed checks the Autoconf 1.4.16 floor and GNU macro execution,
    # including explicitly requested M4/WHP_M4_SEED implementations.
    adapter = seed_directory(ROOT) / "gnum4.sh"
    if not adapter.is_file():
        raise RuntimeError(f"QEMU GNU M4 seed is unavailable: {adapter}")
    env = clean_host_environment(os.environ)
    # M4 is an explicit seed selector, not cached configure state.
    if "M4" in os.environ:
        env["M4"] = os.environ["M4"]
    completed = subprocess.run(
        ["/bin/sh", str(adapter), "--print-seed"],
        env=env,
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
    return selected

def compiler_is_llvm(cc: str) -> bool:
    version = compiler_version(cc).lower()
    return "clang" in version or "llvm" in version


def llvm_roots(cc: str) -> list[pathlib.Path]:
    roots: list[pathlib.Path] = []
    for env_name in ("NATIVE_LLVM_DIR", "WHP_SHARED_LLVM_DIR"):
        value = os.environ.get(env_name, "")
        if value:
            root = pathlib.Path(value).expanduser().resolve() / "bin"
            if root not in roots:
                roots.append(root)

    # A tool next to the selected compiler belongs to the same installation
    # only when that compiler is itself LLVM/Clang.  Do not let /usr/bin/gcc
    # accidentally acquire an unrelated /usr/bin/llvm-ar merely because both
    # executables share a broad system bin directory.
    if compiler_is_llvm(cc):
        # Prefer the sibling of the *invoked* compiler path. On macOS,
        # /var/... and /private/var/... are aliases, and Path.resolve()
        # silently canonicalizes them. A canonical sibling changes the
        # selected path even when the caller supplied a coherent toolchain
        # directory. Preserve argv[0] and keep a realpath fallback when
        # the invoked compiler is a symlink to the actual LLVM bin dir.
        candidate = cc if "/" in cc else (shutil.which(cc) or cc)
        cc_invoked_dir = pathlib.Path(os.path.abspath(candidate)).parent
        cc_real_dir = pathlib.Path(candidate).resolve().parent
        for cc_dir in (cc_invoked_dir, cc_real_dir):
            if cc_dir not in roots:
                roots.append(cc_dir)
    return roots


def select_llvm_tool(
    env_name: str,
    llvm_name: str,
    fallback_names: tuple[str, ...],
    cc: str,
) -> str:
    requested = explicit_tool(env_name)
    if requested:
        return requested

    for root in llvm_roots(cc):
        path = executable_path(str(root / llvm_name))
        if path:
            return path

    # Do not search an unrelated global llvm-* executable here.  If LLVM is
    # not explicitly managed and no sibling exists beside the selected Clang,
    # use the platform/native fallback below.  This keeps GCC and Apple tool
    # families portable instead of cross-wiring archive tools by PATH order.

    for name in fallback_names:
        path = executable_path(name)
        if path:
            return path
    raise RuntimeError(
        f"{env_name} tool is required; tried {llvm_name} and "
        + ", ".join(fallback_names)
    )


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
        return str(path)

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
            "QEMU sed.sh could not resolve a usable Libtool bootstrap sed"
            + (f": {detail}" if detail else "")
        )
    return path


def isolate_autotools_utility_env(env: dict[str, str]) -> None:
    for name in AUTOTOOLS_UTILITY_ENV:
        env.pop(name, None)


def isolate_host_fortran_env(env: dict[str, str]) -> None:
    """Remove guest Fortran selectors before native Libtool configure.

    LT_LANG(Fortran 77) and LT_LANG(Fortran) are optional capabilities.
    Their probes must discover real host compilers rather than trying a
    QEMU guest compiler injected through the inherited environment.
    """
    for name in TARGET_FORTRAN_ENV:
        env.pop(name, None)


def select_arflags(ar: str) -> str | None:
    # Libtool gives the legacy AR_FLAGS variable priority over ARFLAGS.
    # Preserve an explicit choice, but otherwise use the conservative archive
    # creation mode for llvm-ar instead of inheriting unrelated host settings.
    for env_name in ("AR_FLAGS", "ARFLAGS"):
        if env_name in os.environ:
            value = os.environ[env_name].strip()
            if not value:
                raise RuntimeError(f"{env_name} must not be empty")
            return value

    if pathlib.Path(ar).name.startswith("llvm-ar"):
        return "cr"
    return None


def select_linker(cc: str, arch: str) -> str:
    # The pinned Mach-O LLD supports authenticated arm64e relocations, but
    # bundled Libtool's own Darwin link/runtime path has not been validated
    # with the QEMU ARM64e LLD opt-in. Preserve Apple ld for this independent
    # bootstrap instead of leaking QEMU's experimental linker selection.
    if platform.system() == "Darwin" and arch == "arm64e":
        if shutil.which("xcrun"):
            return run_text(["xcrun", "--find", "ld"])
        path = executable_path("ld")
        if path:
            return path
        raise RuntimeError("Apple ld is required for the arm64e Libtool path")

    requested = explicit_tool("LD")
    if requested:
        return requested

    # Do not assume every non-Darwin host uses the ELF linker driver.
    # Other environments (e.g. MinGW/MSYS and Cygwin) keep their native ld.
    system = platform.system()
    llvm_linker = None
    if system == "Darwin":
        llvm_linker = "ld64.lld"
    elif system in ("Linux", "FreeBSD", "NetBSD", "OpenBSD", "DragonFly"):
        llvm_linker = "ld.lld"
    if llvm_linker:
        for root in llvm_roots(cc):
            path = executable_path(str(root / llvm_linker))
            if path:
                return path
        path = executable_path(llvm_linker)
        if path:
            return path

    if platform.system() == "Darwin" and shutil.which("xcrun"):
        return run_text(["xcrun", "--find", "ld"])
    path = executable_path("ld")
    if path:
        return path
    raise RuntimeError("a host linker is required to bootstrap Libtool")


def select_config_shell() -> str:
    # Explicit managed/seed Bash must be a real native Bash. The shared
    # adapter also implements Darwin's numerical Homebrew/PATH preference.
    # An explicit POSIX CONFIG_SHELL without a Bash lock remains authoritative.
    env = clean_host_environment(os.environ)
    explicit_bash = env.get("WHP_BUILD_BASH", "")
    if env.get("CONFIG_SHELL") and not explicit_bash:
        return select_host_config_shell(env)

    adapter = seed_directory(ROOT) / "bash.sh"
    completed = subprocess.run(
        ["/bin/sh", str(adapter), "--print-bash" if explicit_bash else "--print-seed"],
        env=env, capture_output=True, text=True, check=False, timeout=probe_timeout(),
    )
    require_uninterrupted_probe(completed, "Libtool Bash selection")
    if completed.returncode == 0:
        selected = completed.stdout.rstrip("\n")
        if selected and "\n" not in selected and "\r" not in selected:
            return select_host_config_shell(dict(env, WHP_BUILD_BASH=selected))
        raise RuntimeError("Libtool Bash seed returned an invalid executable path")
    if explicit_bash or env.get("WHP_BASH_SEED") or env.get("WHP_BASH_BOOTSTRAP_SEED"):
        raise RuntimeError(completed.stderr.strip() or "invalid explicit Libtool Bash seed")
    return select_host_config_shell(env)


def configured_libtool_shell(path: pathlib.Path, env: dict[str, str]) -> str:
    config = run_text([str(path), "--config"], env=env)
    lines = [line for line in config.splitlines() if line.startswith("SHELL=")]
    if len(lines) != 1:
        raise RuntimeError("generated Libtool config has no unique SHELL")
    values = shlex.split(lines[0].split("=", 1)[1])
    if len(values) != 1:
        raise RuntimeError("generated Libtool config has an invalid SHELL")
    return values[0]


def host_pair_matches_shell(pair: tuple[str, str], shell: str) -> bool:
    """A host pair must not bypass an explicitly selected newer interpreter."""
    try:
        for name in pair:
            with open(name, "rb") as stream:
                header = stream.readline(4096).decode("utf-8", errors="replace").strip()
            if not header.startswith("#!") or header[2:].strip() != shell:
                return False
        return configured_libtool_shell(pathlib.Path(pair[0]),
                                        clean_host_environment(os.environ)) == shell
    except (OSError, RuntimeError, ValueError):
        return False


def shell_identity(path: str) -> str:
    completed = subprocess.run(
        [path, "--version"],
        env=clean_host_environment(os.environ),
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    first = completed.stdout.splitlines()[0] if completed.stdout else ""
    return f"{path}|{first}"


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
        raise RuntimeError(f"unsupported WHP_MACOS_ARCH for Libtool: {arch}")

    deployment = os.environ.get("MACOSX_DEPLOYMENT_TARGET", "")
    if not deployment:
        version = platform.mac_ver()[0]
        pieces = version.split(".")
        deployment = ".".join(pieces[:2]) if version else "11.0"
    return sdkroot, arch, deployment


def tool_identity(path: str) -> str:
    env = clean_host_environment(os.environ)
    for option in ("--version", "-v", "-V"):
        completed = subprocess.run(
            [path, option],
            env=env,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            check=False,
        )
        output = completed.stdout.strip()
        if output:
            return f"{path}|{output.splitlines()[0]}"
    return f"{path}|<version unavailable>"


def tool_file_identity(path: str) -> str:
    """Identify replaced tools without changing their invoked filename."""
    real = pathlib.Path(path).resolve(strict=True)
    info = real.stat()
    return json.dumps({
        "realpath": str(real),
        "file": [info.st_dev, info.st_ino, info.st_size,
                 info.st_mtime_ns, info.st_ctime_ns],
    }, sort_keys=True)


def marker_text(
    revision: str,
    nested_revisions: dict[pathlib.Path, str],
    cc: str,
    sdkroot: str,
    arch: str,
    deployment: str,
    config_shell: str,
    tools: dict[str, str],
    arflags: str | None,
) -> str:
    nested = ",".join(
        f"{path}={nested_revisions[path]}"
        for path in sorted(nested_revisions, key=str)
    )
    lines = [
        f"LIBTOOL_BOOTSTRAP_SCHEMA={LIBTOOL_BOOTSTRAP_SCHEMA}",
        f"LIBTOOL_GIT_COMMIT={revision}",
        f"NESTED_GITLINKS={nested}",
        f"HOST_SYSTEM={platform.system()}",
        f"HOST_MACHINE={platform.machine()}",
        f"CC={cc}",
        f"CC_VERSION={compiler_version(cc)}",
        f"SDKROOT={sdkroot}",
        f"MACOS_SDK_VERSION={os.environ.get('MACOS_SDK_VERSION', '')}",
        f"MACOS_SDK_VERSION_RAW={os.environ.get('MACOS_SDK_VERSION_RAW', '')}",
        f"MACOS_SDK_BUILD_VERSION={os.environ.get('MACOS_SDK_BUILD_VERSION', '')}",
        f"WHP_MACOS_ARCH={arch}",
        f"MACOSX_DEPLOYMENT_TARGET={deployment}",
        f"CONFIG_SHELL={shell_identity(config_shell)}",
        f"TOOL_FILE_CONFIG_SHELL={tool_file_identity(config_shell)}",
        "LTDL_INSTALL=disabled",
        "INSTALL_LAYOUT=bin,lib,share/aclocal,share/libtool/build-aux",
    ]
    if arflags is not None:
        lines.append(f"ARFLAGS={arflags}")
    for name in sorted(tools):
        lines.append(f"{name}={tool_identity(tools[name])}")
        lines.append(f"TOOL_FILE_{name}={tool_file_identity(tools[name])}")
    return "\n".join(lines) + "\n"


LIBTOOL_REQUIRED_MACROS = (
    "libtool.m4", "ltargz.m4", "ltdl.m4", "ltoptions.m4",
    "ltsugar.m4", "ltversion.m4", "lt~obsolete.m4",
)
LIBTOOL_REQUIRED_AUX = (
    "ltmain.sh", "config.guess", "config.sub", "install-sh",
)


def libtool_install_paths(prefix: pathlib.Path) -> list[pathlib.Path]:
    return [
        prefix / "bin" / name for name in ("libtool", "libtoolize")
    ] + [
        prefix / "share" / "aclocal" / name for name in LIBTOOL_REQUIRED_MACROS
    ] + [
        prefix / "share" / "libtool" / "build-aux" / name
        for name in LIBTOOL_REQUIRED_AUX
    ]


def verify_install_layout(prefix: pathlib.Path) -> None:
    """Require the scripts and data used by downstream libtoolize."""
    for path in libtool_install_paths(prefix):
        if (not path.is_file() or path.stat().st_size == 0
                or not path.resolve().is_relative_to(prefix.resolve())):
            raise RuntimeError(f"Libtool install layout missing or foreign file: {path}")
        if path.parent == prefix / "bin" and not os.access(path, os.X_OK):
            raise RuntimeError(f"Libtool installed tool is not executable: {path}")


def install_data_digest(prefix: pathlib.Path) -> str:
    verify_install_layout(prefix)
    digest = hashlib.sha256()
    for path in libtool_install_paths(prefix):
        digest.update(os.fsencode(path.relative_to(prefix)))
        digest.update(b"\x00")
        digest.update(hashlib.sha256(path.read_bytes()).digest())
    return digest.hexdigest()


def cache_valid(prefix: pathlib.Path, marker: str) -> bool:
    marker_file = prefix / ".whp-libtool-bootstrap"
    libtool = prefix / "bin" / "libtool"
    libtoolize = prefix / "bin" / "libtoolize"
    if not marker_file.is_file():
        return False
    if marker_file.read_text(encoding="utf-8", errors="replace") != marker:
        return False
    try:
        recorded = (prefix / ".whp-libtool-data-sha256").read_bytes().strip()
        if recorded != install_data_digest(prefix).encode("ascii"):
            return False
        gnu_libtool_version(str(libtool), "libtool")
        gnu_libtool_version(str(libtoolize), "libtoolize")
    except (OSError, RuntimeError):
        return False
    return True


def verify_archive_smoke(
    libtool: pathlib.Path,
    cc: str,
    env: dict[str, str],
    work_dir: pathlib.Path,
) -> None:
    smoke_dir = work_dir / "archive-smoke"
    shutil.rmtree(smoke_dir, ignore_errors=True)
    smoke_dir.mkdir(parents=True)
    source = smoke_dir / "archive-smoke.c"
    source.write_text(
        "int whp_libtool_archive_smoke(void) { return 0; }\n",
        encoding="utf-8",
    )

    smoke_env = env.copy()
    # Exercise the exact failure mode: an empty run-time ARFLAGS must fall
    # back to the archive operation recorded when Libtool was configured.
    smoke_env["ARFLAGS"] = ""
    smoke_env.pop("AR_FLAGS", None)

    run_logged(
        [
            str(libtool), "--mode=compile", "--tag=CC", cc,
            *shlex.split(env.get("CFLAGS", "")),
            "-c", str(source), "-o", "archive-smoke.lo",
        ],
        cwd=smoke_dir,
        env=smoke_env,
    )
    run_logged(
        [
            str(libtool), "--mode=link", "--tag=CC", cc,
            *shlex.split(env.get("CFLAGS", "")),
            "-static", "-o", "libwhp-ar-smoke.la", "archive-smoke.lo",
        ],
        cwd=smoke_dir,
        env=smoke_env,
    )
    archive = smoke_dir / ".libs" / "libwhp-ar-smoke.a"
    if not archive.is_file() or archive.stat().st_size == 0:
        raise RuntimeError(
            "Libtool archive smoke test did not produce a static archive"
        )


def verify_darwin_link_smoke(libtool: pathlib.Path, cc: str,
                             env: dict[str, str], work_dir: pathlib.Path,
                             arch: str) -> None:
    """Link an address-taken function through the selected Mach-O ABI."""
    if platform.system() != "Darwin":
        return
    smoke_dir = work_dir / "dylib-smoke"
    shutil.rmtree(smoke_dir, ignore_errors=True)
    smoke_dir.mkdir(parents=True)
    source = smoke_dir / "callback.c"
    source.write_text(
        "static int callback(void) { return 42; }\n"
        "int (*volatile whp_callback)(void) = callback;\n"
        "int whp_invoke(void) { return whp_callback(); }\n",
        encoding="utf-8",
    )
    flags = shlex.split(env.get("CFLAGS", ""))
    run_logged(
        [str(libtool), "--mode=compile", "--tag=CC", cc, *flags,
         "-c", str(source), "-o", "callback.lo"],
        cwd=smoke_dir, env=env,
    )
    run_logged(
        [str(libtool), "--mode=link", "--tag=CC", cc, *flags,
         "-no-undefined", "-rpath", str(smoke_dir), "-avoid-version",
         "-o", "libwhp-callback.la", "callback.lo"],
        cwd=smoke_dir, env=env,
    )
    dylib = smoke_dir / ".libs" / "libwhp-callback.dylib"
    for artifact in (work_dir / "archive-smoke" / ".libs" / "libwhp-ar-smoke.a", dylib):
        if not artifact.is_file():
            raise RuntimeError(f"Libtool smoke artifact missing: {artifact}")
        actual = run_text([env["LIPO"], "-archs", str(artifact)], env=env).split()
        if actual != [arch]:
            raise RuntimeError(f"Libtool smoke ABI mismatch: {artifact}: expected {arch}, found {actual}")
    # Validate linkage, not runtime eligibility under the host's arm64e policy.
    consumer = smoke_dir / "consumer.c"
    consumer.write_text(
        "extern int whp_invoke(void);\n"
        "int main(void) { return whp_invoke() != 42; }\n",
        encoding="utf-8",
    )
    run_logged([cc, *flags, str(consumer), str(dylib), "-o", str(smoke_dir / "consumer")],
               cwd=smoke_dir, env=env)


def verify_consumer_smoke(prefix: pathlib.Path, tools: dict[str, str],
                          env: dict[str, str], work_dir: pathlib.Path) -> None:
    """Exercise the installed macro distributor in independent source trees."""
    smoke_dir = work_dir / "consumer-smoke"
    shutil.rmtree(smoke_dir, ignore_errors=True)
    smoke_dir.mkdir(parents=True)
    consumer_env = env.copy()
    for key in ("LIBTOOL", "_lt_pkgdatadir", "LIBTOOLIZE_OPTIONS"):
        consumer_env.pop(key, None)
    consumer_env["LIBTOOLIZE"] = str(prefix / "bin/libtoolize")
    consumer_env["ACLOCAL_PATH"] = str(prefix / "share/aclocal")
    consumer_env["PATH"] = str(prefix / "bin") + os.pathsep + env.get("PATH", "")
    # MPFR/MPC/libffi use a dedicated m4 directory; libisofs uses the root.
    for name, macro_dir in (("nested-macros", "m4"), ("root-macros", ".")):
        source = smoke_dir / name / "source"
        objects = smoke_dir / name / "build"
        (source / macro_dir).mkdir(parents=True)
        (source / "build-aux").mkdir()
        objects.mkdir(parents=True)
        (source / "configure.ac").write_text(
            "AC_INIT([whp-libtool-consumer], [1.0])\n"
            "AC_CONFIG_SRCDIR([probe.c])\n"
            "AC_CONFIG_AUX_DIR([build-aux])\n"
            f"AC_CONFIG_MACRO_DIRS([{macro_dir}])\n"
            "AM_INIT_AUTOMAKE([foreign])\n"
            "AC_PROG_CC\nLT_INIT\nAC_CONFIG_FILES([Makefile])\nAC_OUTPUT\n",
            encoding="utf-8",
        )
        (source / "Makefile.am").write_text(
            "lib_LTLIBRARIES = libprobe.la\n"
            "libprobe_la_SOURCES = probe.c\n"
            "libprobe_la_LDFLAGS = -no-undefined\n"
            "noinst_PROGRAMS = probe-client\n"
            "probe_client_SOURCES = client.c\n"
            "probe_client_LDADD = libprobe.la\n",
            encoding="utf-8",
        )
        (source / "probe.c").write_text(
            "int whp_probe(void) { return 42; }\n", encoding="utf-8")
        (source / "client.c").write_text(
            "extern int whp_probe(void);\n"
            "int main(void) { return whp_probe() != 42; }\n", encoding="utf-8")
        run_logged([consumer_env["LIBTOOLIZE"], "--copy", "--force"],
                   cwd=source, env=consumer_env)
        run_logged([tools["AUTORECONF"], "-fi"], cwd=source, env=consumer_env)
        # A version banner is insufficient when fork and system macros have
        # the same release. Prove which actual files were copied and included.
        aclocal = (source / "aclocal.m4").read_text(encoding="utf-8")
        for macro in ("libtool.m4", "ltoptions.m4", "ltsugar.m4",
                      "ltversion.m4", "lt~obsolete.m4"):
            local = source / macro_dir / macro
            installed = prefix / "share/aclocal" / macro
            if local.read_bytes() != installed.read_bytes():
                raise RuntimeError(f"Libtool consumer copied foreign macro: {local}")
            relative = local.relative_to(source).as_posix()
            if f"m4_include([{relative}])" not in aclocal and (
                    f"m4_include([./{relative}])" not in aclocal):
                raise RuntimeError(f"Libtool consumer did not include local macro: {local}")
        if (source / "build-aux/ltmain.sh").read_bytes() != (
                prefix / "share/libtool/build-aux/ltmain.sh").read_bytes():
            raise RuntimeError(f"Libtool consumer copied foreign ltmain.sh: {source}")
        run_logged([consumer_env["CONFIG_SHELL"], str(source / "configure"),
                    "--enable-static", "--enable-shared",
                    f"--cache-file={os.devnull}"], cwd=objects, env=consumer_env)
        generated = objects / "libtool"
        if configured_libtool_shell(generated, consumer_env) != consumer_env["CONFIG_SHELL"]:
            raise RuntimeError("consumer Libtool changed the selected configuration shell")
        run_logged([tools["MAKE"], f"SHELL={consumer_env['CONFIG_SHELL']}", "-j2"],
                   cwd=objects, env=consumer_env)
        for artifact in ("libtool", ".libs/libprobe.a", "libprobe.la", "probe-client"):
            if not (objects / artifact).is_file() or not (objects / artifact).stat().st_size:
                raise RuntimeError(f"Libtool consumer build missing {artifact}: {objects}")
        # Link the consumer but do not execute it: native arm64e runtime
        # eligibility can depend on the host's platform signing policy.
        print(f"WHP Libtool independent consumer: {name} passed", file=sys.stderr)


def bootstrap(build_root: pathlib.Path) -> pathlib.Path:
    revision, nested_revisions = ensure_libtool_source()
    cc = select_c_compiler()
    sdkroot, arch, deployment = macos_settings()
    config_shell = select_config_shell()

    adapter = seed_directory(ROOT) / "autom4te.sh"
    autoconf = run_text(["/bin/sh", str(adapter), "--print-autoconf"])
    autom4te = run_text(["/bin/sh", str(adapter), "--print-autom4te"])
    autoreconf = run_text(["/bin/sh", str(seed_directory(ROOT) / "autoreconf.sh"),
                           "--print-seed"], env={**os.environ,
                           "WHP_AUTOCONF_SEED": autoconf,
                           "WHP_AUTOM4TE_SEED": autom4te})

    tools = {
        "AR": select_llvm_tool("AR", "llvm-ar", ("ar",), cc),
        "RANLIB": select_llvm_tool("RANLIB", "llvm-ranlib", ("ranlib",), cc),
        "NM": select_llvm_tool("NM", "llvm-nm", ("nm",), cc),
        "OBJDUMP": select_llvm_tool(
            "OBJDUMP", "llvm-objdump", ("objdump", "false"), cc
        ),
        "STRIP": select_llvm_tool("STRIP", "llvm-strip", ("strip",), cc),
        "LD": select_linker(cc, arch),
        "MAKE": select_gnu_make(),
        "AUTOCONF": autoconf,
        "AUTOMAKE": command_path("automake", "AUTOMAKE"),
        "ACLOCAL": command_path("aclocal", "ACLOCAL"),
        "AUTOHEADER": command_path("autoheader", "AUTOHEADER"),
        "AUTOM4TE": autom4te,
        "AUTORECONF": autoreconf,
        "HELP2MAN": command_path("help2man", "HELP2MAN"),
        "MAKEINFO": command_path("makeinfo", "MAKEINFO"),
        "XZ": command_path("xz", "XZ"),
        "M4": select_gnu_m4(),
        "SED": select_sed(),
        "PERL": command_path("perl", "PERL"),
    }
    if platform.system() == "Darwin":
        tools["DSYMUTIL"] = select_llvm_tool(
            "DSYMUTIL", "llvm-dsymutil", ("dsymutil",), cc
        )
        tools["LIPO"] = select_llvm_tool(
            "LIPO", "llvm-lipo", ("lipo",), cc
        )
        tools["OTOOL"] = select_llvm_tool(
            "OTOOL", "llvm-otool", ("otool",), cc
        )

    arflags = select_arflags(tools["AR"])

    prefix = build_root / "deps" / "libtool"
    work_dir = build_root / "bootstrap" / "libtool"
    source_copy = work_dir / "source"
    object_dir = work_dir / "build"
    env = clean_host_environment(os.environ)
    isolate_autotools_utility_env(env)
    isolate_host_fortran_env(env)
    for key in (
        "LIBTOOL", "LIBTOOLIZE", "WHP_LIBTOOL_PREFIX", "BASH_ENV", "ENV",
        "CFLAGS", "CPPFLAGS", "LDFLAGS", "ARFLAGS", "AR_FLAGS",
        "DESTDIR", "_lt_pkgdatadir", "LIBTOOLIZE_OPTIONS",
    ):
        env.pop(key, None)
    env["CONFIG_SITE"] = os.devnull
    env["CC"] = cc
    env["CONFIG_SHELL"] = config_shell
    env["SHELL"] = config_shell
    for name, path in tools.items():
        env[name] = path
    if arflags is not None:
        # Keep Automake's ARFLAGS and Libtool's legacy AR_FLAGS synchronized.
        env["ARFLAGS"] = arflags
        env["AR_FLAGS"] = arflags

    # Preserve env-bash invocations alongside explicit CONFIG_SHELL/SHELL.
    tool_dirs: list[str] = []
    if pathlib.Path(config_shell).name == "bash" and config_shell not in ("/bin/bash", "/usr/bin/bash"):
        tool_dirs.append(str(pathlib.Path(config_shell).parent))
    tool_dirs.append(str(pathlib.Path(cc).parent))
    for path in tools.values():
        parent = str(pathlib.Path(path).parent)
        if parent not in tool_dirs:
            tool_dirs.append(parent)
    env["PATH"] = os.pathsep.join(tool_dirs + [env.get("PATH", "")])

    if sdkroot:
        flags = shlex.join(darwin_target_flags(sdkroot, arch, deployment))
        env["CFLAGS"] = flags
        env["LDFLAGS"] = flags
        env["SDKROOT"] = sdkroot
        env["MACOSX_DEPLOYMENT_TARGET"] = deployment


    marker = marker_text(
        revision,
        nested_revisions,
        cc,
        sdkroot,
        arch,
        deployment,
        config_shell,
        tools,
        arflags,
    )
    marker += compiler_target_marker(
        "CC", [cc], darwin_target_flags(sdkroot, arch, deployment), env=env)
    if cache_valid(prefix, marker):
        return prefix

    shutil.rmtree(prefix, ignore_errors=True)
    shutil.rmtree(work_dir, ignore_errors=True)
    prefix.parent.mkdir(parents=True, exist_ok=True)
    work_dir.mkdir(parents=True, exist_ok=True)
    copy_libtool_source(
        revision, nested_revisions, source_copy, config_shell
    )
    object_dir.mkdir(parents=True, exist_ok=True)


    print(
        f"WHP Libtool bootstrap: {revision} -> {prefix}",
        file=sys.stderr,
    )
    print(
        f"WHP Libtool archiver: {tools['AR']} {arflags or '<default>'}",
        file=sys.stderr,
    )
    run_logged(
        [
            config_shell, str(source_copy / "bootstrap"),
            "--skip-po",
            "--no-git",
            "--copy",
            f"--gnulib-srcdir={source_copy / 'gnulib'}",
        ],
        cwd=source_copy,
        env=env,
    )
    configure = source_copy / "configure"
    if not configure.is_file():
        raise RuntimeError("Libtool bootstrap did not generate configure")

    run_logged(
        [
            config_shell, str(configure),
            f"--prefix={prefix}",
            f"--bindir={prefix / 'bin'}",
            f"--libdir={prefix / 'lib'}",
            f"--datadir={prefix / 'share'}",
            "--disable-ltdl-install",
            f"--cache-file={os.devnull}",
        ],
        cwd=object_dir,
        env=env,
    )
    configured_libtool = object_dir / "libtool"
    if configured_libtool.is_file():
        config_dump = run_text(
            [config_shell, str(configured_libtool), "--config"],
            cwd=object_dir,
            env=env,
        )
        for line in config_dump.splitlines():
            if line.startswith(
                (
                    "SHELL=", "AR=", "RANLIB=", "AR_FLAGS=",
                    "lt_ar_flags=", "old_archive_cmds=",
                )
            ):
                print(f"WHP Libtool generated config: {line}", file=sys.stderr)
        shell_lines = [
            line for line in config_dump.splitlines()
            if line.startswith("SHELL=")
        ]
        if not shell_lines:
            raise RuntimeError("generated Libtool config has no SHELL")
        generated_shell = shell_lines[0].split("=", 1)[1].strip().strip('"')
        if generated_shell != config_shell:
            raise RuntimeError(
                "generated Libtool shell diverged from bootstrap shell: "
                f"{generated_shell} != {config_shell}"
            )

    jobs = str(max(1, int(os.environ.get("JOBS", os.cpu_count() or 1))))
    run_logged(
        [tools["MAKE"], f"SHELL={config_shell}", "-j", jobs],
        cwd=object_dir,
        env=env,
    )
    run_logged([tools["MAKE"], f"SHELL={config_shell}", "install", "DESTDIR="],
               cwd=object_dir, env=env)
    verify_install_layout(prefix)

    libtool = prefix / "bin" / "libtool"
    libtoolize = prefix / "bin" / "libtoolize"
    gnu_libtool_version(str(libtool), "libtool")
    if configured_libtool_shell(libtool, env) != config_shell:
        raise RuntimeError("installed Libtool changed the selected configuration shell")
    verify_archive_smoke(libtool, cc, env, work_dir)
    verify_darwin_link_smoke(libtool, cc, env, work_dir, arch)
    gnu_libtool_version(str(libtoolize), "libtoolize")
    verify_consumer_smoke(prefix, tools, env, work_dir)
    (prefix / ".whp-libtool-data-sha256").write_text(
        install_data_digest(prefix) + "\n", encoding="ascii")
    (prefix / ".whp-libtool-bootstrap").write_text(
        marker, encoding="utf-8"
    )
    return prefix


def main(argv: List[str]) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--mode", choices=("auto", "force"), default="auto")
    parser.add_argument("--report-host-pair", action="store_true",
                        help="report selected host pair instead of empty stdout")
    args = parser.parse_args(argv)

    requested_pair = bool(
        os.environ.get("LIBTOOL") or os.environ.get("LIBTOOLIZE")
        or os.environ.get("WHP_LIBTOOL_SEED") or os.environ.get("WHP_LIBTOOLIZE_SEED")
    )
    build_root = pathlib.Path(args.build_dir).expanduser().resolve()
    # A marker is a request to revalidate, not evidence of a valid cache.
    managed_requested = (build_root / "deps/libtool/.whp-libtool-bootstrap").is_file()
    shell_rebuild_required = False
    try:
        if args.mode == "auto" and not managed_requested:
            pair = system_libtool_pair()
            if pair and platform.system() == "Darwin":
                selected_shell = select_config_shell()
                if (selected_shell not in ("/bin/sh", "/usr/bin/sh", "/bin/bash", "/usr/bin/bash")
                        and not host_pair_matches_shell(pair, selected_shell)):
                    if requested_pair:
                        raise RuntimeError("explicit GNU Libtool pair does not use the selected shell: "
                                           + selected_shell)
                    print("WHP Libtool host pair uses a different shell; building pinned Libtool",
                          file=sys.stderr)
                    shell_rebuild_required = True
                    pair = None
            if pair:
                print(
                    f"WHP Libtool bootstrap: using host GNU Libtool "
                    f"({pair[0]}, {pair[1]})",
                    file=sys.stderr,
                )
                if args.report_host_pair:
                    print("host", *pair, sep="\n")
                return 0

        prefix = bootstrap(build_root)
    except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
        if (args.mode == "auto" and not requested_pair and not managed_requested
                and not shell_rebuild_required):
            print(
                f"warning: optional WHP Libtool bootstrap skipped: {exc}",
                file=sys.stderr,
            )
            return 0
        print(f"error: WHP Libtool bootstrap failed: {exc}", file=sys.stderr)
        return 1

    print(prefix)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
