#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build the pinned WHP GNU sed as a deterministic host-side build tool.

GNU sed's own Git bootstrap uses sed, so this is intentionally a two-stage
bootstrap: a host sed is the seed only while the pinned GNU sed is generated
and built.  The caller then publishes the validated GNU sed through SED/PATH.
"""

from __future__ import annotations

import argparse
import hashlib
import io
import os
import pathlib
import platform
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
from typing import List

ROOT = pathlib.Path(__file__).resolve().parents[1]
if str(ROOT / "scripts") not in sys.path:
    sys.path.insert(0, str(ROOT / "scripts"))
from bootstrap_env import seed_directory
from bootstrap_env import (reconcile_submodule, clean_host_environment, clean_git_environment,
                           select_host_config_shell, bind_host_config_shell)
from bootstrap_env import select_bootstrap_cflags, select_bootstrap_ldflags
SUBMODULE_REL = pathlib.Path("toolchains/sed")
SUBMODULE_DIR = ROOT / SUBMODULE_REL
NESTED_REL = pathlib.Path("gnulib")
SED_ADAPTER = seed_directory(ROOT) / "sed.sh"
SED_BOOTSTRAP_SCHEMA = "8"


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


def executable(candidate: str) -> str | None:
    if not candidate:
        return None
    path = (
        candidate
        if pathlib.Path(candidate).is_absolute()
        else shutil.which(candidate)
    )
    if path and pathlib.Path(path).is_file() and os.access(path, os.X_OK):
        return os.path.abspath(path)
    return None


def explicit_executable(env_name: str) -> str | None:
    requested = os.environ.get(env_name, "")
    if not requested:
        return None
    argv = shlex.split(requested)
    if len(argv) != 1:
        raise RuntimeError(f"{env_name} must name exactly one executable")
    path = executable(argv[0])
    if not path:
        raise RuntimeError(f"{env_name} is not executable: {argv[0]}")
    return path


def semantic_sed_usable(path: str) -> bool:
    probes = (
        ("alpha\n", ["-n", "s/^alpha$/beta/p"], "beta\n"),
        ("A B/C\n", ["s,[^A-Za-z0-9_.-],-,g"], "A-B-C\n"),
        ("AR=/tmp/llvm-ar|LLVM\n", ["-n", r"s#^AR=\([^|]*\)|.*$#\1#p"], "/tmp/llvm-ar\n"),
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


def gnu_sed_usable(path: str) -> bool:
    if not semantic_sed_usable(path):
        return False
    completed = subprocess.run(
        [path, "--version"],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    return completed.returncode == 0 and "GNU sed" in completed.stdout


def darwin_binary_matches(path: pathlib.Path, arch: str, kind: int = 2) -> bool:
    """Inspect the actual thin Mach-O, ignoring subtype capability bits."""
    if not arch:
        return True
    try:
        with pathlib.Path(path).open("rb") as binary:
            header = binary.read(32)
        if len(header) != 32:
            return False
        magic, cpu, subtype, filetype = struct.unpack_from("<IIII", header)
    except (OSError, struct.error):
        return False
    if magic != 0xFEEDFACF or filetype != kind:
        return False
    subtype &= 0x00FFFFFF
    if arch == "arm64e":
        return cpu == 0x0100000C and subtype == 2
    if arch == "arm64":
        return cpu == 0x0100000C and subtype in (0, 1)
    return arch == "x86_64" and cpu == 0x01000007


def managed_sed_usable(path: pathlib.Path, arch: str) -> bool:
    return darwin_binary_matches(path, arch) and gnu_sed_usable(str(path))


def configure_host_args(source: pathlib.Path, config_shell: str, arch: str,
                        env: dict[str, str]) -> list[str]:
    if arch != "arm64e":
        return []
    host = "arm64e-apple-darwin" + platform.release()
    canonical = run_text([config_shell, str(source / "build-aux/config.sub"), host],
                         cwd=source, env=env)
    if canonical != host:
        raise RuntimeError(f"GNU sed config.sub changed arm64e host: {host} -> {canonical}")
    # The compiler probe proved this selected ABI runs on the build machine.
    # Equal aliases retain Autoconf's native runtime feature checks.
    return [f"--build={host}", f"--host={host}"]


def seed_sed() -> str:
    if not SED_ADAPTER.is_file() or not os.access(SED_ADAPTER, os.X_OK):
        raise RuntimeError(f"QEMU sed seed adapter is unavailable: {SED_ADAPTER}")

    completed = subprocess.run(
        [str(SED_ADAPTER), "--print-seed"],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
        env=os.environ.copy(),
    )
    seed = completed.stdout.strip()
    if completed.returncode != 0 or not seed:
        detail = completed.stderr.strip()
        raise RuntimeError(
            "QEMU sed.sh could not resolve the GNU sed bootstrap seed"
            + (f": {detail}" if detail else "")
        )
    if not semantic_sed_usable(seed):
        raise RuntimeError(f"resolved seed sed failed semantic probes: {seed}")
    return seed


def command_path(
    name: str,
    env_name: str | None = None,
    aliases: tuple[str, ...] = (),
) -> str:
    requested = explicit_executable(env_name) if env_name else None
    if requested:
        return requested
    for candidate in (name, *aliases):
        path = executable(candidate)
        if path:
            return path
    raise RuntimeError(f"{name} is required to bootstrap GNU sed")


def select_gnu_make() -> str:
    requested = explicit_executable("MAKE_CMD") or explicit_executable("MAKE")
    candidates: list[str] = []
    if requested:
        candidates.append(requested)
    else:
        for name in ("gmake", "make"):
            path = executable(name)
            if path and path not in candidates:
                candidates.append(path)

    for path in candidates:
        completed = subprocess.run(
            [path, "--version"],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            check=False,
        )
        if completed.returncode == 0 and "GNU Make" in completed.stdout:
            return path
    raise RuntimeError("GNU Make is required to bootstrap GNU sed")


def select_cc() -> str:
    requested = explicit_executable("CC_FOR_BUILD")
    if requested:
        return requested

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
            "QEMU cc.sh could not resolve the GNU sed bootstrap compiler"
            + (f": {detail}" if detail else "")
        )

    raise RuntimeError("a native build C compiler is required to bootstrap GNU sed")


def compiler_version(cc: str) -> str:
    return run_text([cc, "--version"]).splitlines()[0]


def seed_identity(path: str) -> str:
    completed = subprocess.run(
        [path, "--version"],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    first = completed.stdout.splitlines()[0] if completed.stdout else "<no version>"
    return f"{path}: {first}"


def git_checkout_available() -> bool:
    return shutil.which("git") is not None and (ROOT / ".git").exists()



def archive_source_signature() -> tuple[str, str]:
    required = (
        SUBMODULE_DIR / "bootstrap",
        SUBMODULE_DIR / "bootstrap.conf",
        SUBMODULE_DIR / "configure.ac",
        SUBMODULE_DIR / "Makefile.am",
        SUBMODULE_DIR / "m4/whp-arm64e.m4",
        SUBMODULE_DIR / "build-aux/whp-arm64e-macho.sh",
    )
    for path in required:
        if not path.is_file():
            raise RuntimeError(
                f"bundled GNU sed source is unavailable: {SUBMODULE_DIR}"
            )
    nested = SUBMODULE_DIR / NESTED_REL
    if not (nested / "gnulib-tool").is_file():
        raise RuntimeError(
            f"bundled GNU sed gnulib source is unavailable: {nested}"
        )

    digest = hashlib.sha256()
    for path in dict.fromkeys((*required, *sorted((SUBMODULE_DIR / "m4").glob("whp-*.m4")),
                               *sorted((SUBMODULE_DIR / "sed").glob("*.mk")))):
        digest.update(path.read_bytes())
        digest.update(b"\0")
    for path in (nested / "gnulib-tool", nested / "build-aux/config.guess", nested / "build-aux/config.sub"):
        if not path.is_file():
            raise RuntimeError(f"bundled GNU sed gnulib input is unavailable: {path}")
        digest.update(path.read_bytes())
        digest.update(b"\0")
    return f"archive-{digest.hexdigest()}", "archive-nested"


def ensure_source() -> tuple[str, str]:
    if not git_checkout_available():
        return archive_source_signature()

    revision = reconcile_submodule(ROOT, SUBMODULE_REL)
    run_logged([
        "git", "-C", str(SUBMODULE_DIR), "submodule", "sync", "--",
        str(NESTED_REL),
    ], env=clean_git_environment(os.environ))
    nested_revision = reconcile_submodule(SUBMODULE_DIR, NESTED_REL)

    dirty = run_text([
        "git", "-C", str(SUBMODULE_DIR), "status", "--porcelain",
        "--untracked-files=no",
    ], env=clean_git_environment(os.environ))
    if dirty:
        raise RuntimeError(
            "GNU sed submodule has tracked changes; commit them in the sed fork "
            "and update the QEMU gitlink"
        )
    return revision, nested_revision


def extract_git_archive(
    repo: pathlib.Path, revision: str, destination: pathlib.Path
) -> None:
    completed = subprocess.run(
        ["git", "-C", str(repo), "archive", "--format=tar", revision],
        env=clean_git_environment(os.environ),
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    if completed.returncode != 0:
        detail = completed.stderr.decode("utf-8", errors="replace").strip()
        raise RuntimeError(
            f"could not archive {repo} at {revision}"
            + (f": {detail}" if detail else "")
        )
    destination.mkdir(parents=True, exist_ok=True)
    with tarfile.open(fileobj=io.BytesIO(completed.stdout), mode="r:") as archive:
        archive.extractall(destination)


def latest_release_version() -> str:
    """Return the newest numbered release documented in sed's NEWS file."""
    news = (SUBMODULE_DIR / "NEWS").read_text(
        encoding="utf-8", errors="replace"
    )
    match = re.search(
        r"(?m)^\* Noteworthy changes in release "
        r"([0-9]+(?:\.[0-9]+)+) \(",
        news,
    )
    return match.group(1) if match else "0"


def fallback_staged_version(revision: str) -> str:
    """Return a truthful deterministic version when Git history is incomplete."""
    base = latest_release_version()
    if revision.startswith("archive-"):
        identity = revision.removeprefix("archive-")[:12]
        kind = "archive"
    else:
        identity = revision[:12]
        kind = "git"
    identity = re.sub(r"[^0-9A-Za-z]+", "", identity) or "unknown"
    return f"{base}.{kind}-{identity}"


def live_checkout_version(revision: str) -> str:
    """Use gnulib's version generator from the live sed checkout.

    GNU sed does not track build-aux/git-version-gen directly. bootstrap.conf
    imports it from the pinned gnulib submodule before Autoconf evaluates
    configure.ac. QEMU needs a version earlier because it converts the live
    checkout into an isolated git-archive tree, so use that exact gnulib
    helper against the live checkout and persist its answer as
    .tarball-version in the staged tree.
    """
    version_helper = (
        SUBMODULE_DIR / NESTED_REL / "build-aux" / "git-version-gen"
    )
    if not version_helper.is_file():
        raise RuntimeError(
            "pinned gnulib lacks build-aux/git-version-gen: "
            f"{version_helper}"
        )

    version = run_text(
        [
            "/bin/sh",
            str(version_helper),
            str(SUBMODULE_DIR / ".tarball-version"),
        ],
        cwd=SUBMODULE_DIR, env=clean_git_environment(os.environ),
    ).strip()

    # A shallow submodule may not carry a reachable release tag, in which
    # case upstream git-version-gen correctly reports UNKNOWN. Do not fetch
    # extra history behind the user's back just to name a build; the exact
    # QEMU gitlink is already authoritative, so preserve the newest documented
    # sed release plus the pinned commit identity instead.
    if not version or version == "UNKNOWN":
        version = fallback_staged_version(revision)
    return version


def copy_source(
    revision: str, nested_revision: str, destination: pathlib.Path
) -> None:
    shutil.rmtree(destination, ignore_errors=True)
    if git_checkout_available() and (SUBMODULE_DIR / ".git").exists():
        version = live_checkout_version(revision)
        extract_git_archive(SUBMODULE_DIR, revision, destination)
        extract_git_archive(
            SUBMODULE_DIR / NESTED_REL,
            nested_revision,
            destination / NESTED_REL,
        )
        (destination / ".tarball-version").write_text(
            version + "\n", encoding="utf-8"
        )
        return

    shutil.copytree(
        SUBMODULE_DIR,
        destination,
        ignore=shutil.ignore_patterns(".git"),
    )
    tarball_version = destination / ".tarball-version"
    if not tarball_version.is_file():
        tarball_version.write_text(
            fallback_staged_version(revision) + "\n",
            encoding="utf-8",
        )


def gettext_aclocal_dir(autopoint: str) -> str:
    """Optional external macro dir, not an autopoint prerequisite.

    GNU gettext can install autopoint separately from its system aclocal
    macros (notably on Homebrew). The sed maintainer bootstrap copies
    gettext.m4 into its own m4/ directory; check that staged result instead.
    """
    path = pathlib.Path(autopoint)
    for candidate in (path, path.resolve()):
        directory = candidate.parent.parent / "share" / "aclocal"
        if (directory / "gettext.m4").is_file():
            return str(directory)
    return ""


def require_staged_gettext_macro(source: pathlib.Path) -> None:
    if not (source / "m4" / "gettext.m4").is_file():
        raise RuntimeError(
            "GNU sed bootstrap did not stage m4/gettext.m4; verify the "
            "selected autopoint installation and its gettext data files"
        )


def report_configure_failure(log: pathlib.Path) -> None:
    """Report the C compiler failure block without dumping env settings."""
    if not log.is_file():
        print(f"GNU sed configure diagnostic unavailable: {log}", file=sys.stderr)
        return
    lines = log.read_text(encoding="utf-8", errors="replace").splitlines()
    hits = [
        i for i, line in enumerate(lines)
        if "checking whether the C compiler works" in line
    ]
    if not hits:
        print(f"GNU sed configure failed; inspect {log}", file=sys.stderr)
        return
    start = hits[-1]
    print("GNU sed configure compiler diagnostics (config.log):", file=sys.stderr)
    for line in lines[start:min(len(lines), start + 65)]:
        print(line, file=sys.stderr)


def select_macos_sdkroot() -> str:
    """Use the same selected Xcode/CLT SDK guard as the compiler adapter."""
    helper = ROOT / "scripts/whp-build/macos-developer-tools.sh"
    requested = os.environ.get("SDKROOT", "")
    script = (
        '. "$1"; '
        'if [ -n "$2" ]; then '
        'whp_apple_check_sdkroot "$2" && printf "%s\\n" "$2"; '
        'else whp_apple_find_sdk; fi'
    )
    return run_text([
        "/bin/sh", "-c", script, "whp-sed-sdk", str(helper), requested
    ])


def macos_environment(env: dict[str, str]) -> tuple[str, str, str]:
    if platform.system() != "Darwin":
        return "", "", ""

    arch = os.environ.get("WHP_MACOS_ARCH", "auto")
    if arch not in ("auto", "arm64", "arm64e", "x86_64"):
        raise RuntimeError(f"unsupported WHP_MACOS_ARCH for GNU sed: {arch}")

    sdkroot = select_macos_sdkroot()
    env["SDKROOT"] = sdkroot
    deployment = os.environ.get("MACOSX_DEPLOYMENT_TARGET", "")
    if arch == "auto":
        # Even without explicit -arch flags, SDKROOT is a build dependency:
        # include it in the cache marker and share it with the CC probe.
        return sdkroot, "", deployment

    if not deployment:
        version = platform.mac_ver()[0]
        parts = version.split(".")
        deployment = ".".join(parts[:2]) if version else "11.0"
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+){0,2}", deployment):
        raise RuntimeError(
            f"invalid macOS deployment target for GNU sed: {deployment}"
        )
    if any(char.isspace() for char in sdkroot):
        raise RuntimeError(
            "macOS SDKROOT containing whitespace cannot be passed safely "
            "through Autoconf CFLAGS/LDFLAGS for explicit GNU sed -arch"
        )

    # Autoconf expands CFLAGS/LDFLAGS as shell words, not a shell command.
    # shlex.join would insert quotes that become literal arguments there.
    flags = " ".join([
        "-arch", arch,
        "-isysroot", sdkroot,
        f"-mmacosx-version-min={deployment}",
    ])
    env["CFLAGS"] = flags
    env["LDFLAGS"] = flags
    env["MACOSX_DEPLOYMENT_TARGET"] = deployment
    return sdkroot, arch, deployment


def validate_configure_compiler(
    cc: str, env: dict[str, str], work: pathlib.Path, arch: str = ""
) -> None:
    """Compile/link/run with exactly the sanitized sed configure flags."""
    work.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="whp-sed-cc-", dir=work) as tmp:
        directory = pathlib.Path(tmp)
        source = directory / "probe.c"
        output = directory / "probe"
        source.write_text(
            '#include <stdio.h>\n'
            'int main(void) { return puts("whp-sed-native-cc") < 0; }\n',
            encoding="utf-8",
        )
        cflags = shlex.split(env.get("CFLAGS", ""))
        cppflags = shlex.split(env.get("CPPFLAGS", ""))
        ldflags = shlex.split(env.get("LDFLAGS", ""))
        try:
            if "AR" in env and "RANLIB" in env:
                member = directory / "member.c"
                member.write_text('int whp_sed_archive_member(void) { return 7; }\n')
                source.write_text(
                    '#include <stdio.h>\nint whp_sed_archive_member(void);\n'
                    'int main(void) { return whp_sed_archive_member()!=7 || '
                    'puts("whp-sed-native-cc") < 0; }\n'
                )
                member_obj = directory / "member.o"
                archive = directory / "probe.a"
                obj = directory / "probe.o"
                for cfile, ofile in ((member, member_obj), (source, obj)):
                    run_text([cc, *cppflags, *cflags, "-c", str(cfile), "-o", str(ofile)],
                             cwd=directory, env=env)
                    if arch and not darwin_binary_matches(ofile, arch, kind=1):
                        raise RuntimeError(f"GNU sed compiler did not produce a thin {arch} Mach-O object")
                run_text([env["AR"], *shlex.split(env["ARFLAGS"]), str(archive), str(member_obj)],
                         cwd=directory, env=env)
                run_text([env["RANLIB"], str(archive)], cwd=directory, env=env)
                run_text([cc, *cflags, *ldflags, str(obj), str(archive), "-o", str(output)],
                         cwd=directory, env=env)
                if arch and not darwin_binary_matches(output, arch):
                    raise RuntimeError(f"GNU sed linker did not produce a thin {arch} Mach-O executable")
            elif arch:
                obj = directory / "probe.o"
                run_text([cc, *cppflags, *cflags, "-c", str(source), "-o", str(obj)],
                         cwd=directory, env=env)
                if not darwin_binary_matches(obj, arch, kind=1):
                    raise RuntimeError(f"GNU sed compiler did not produce a thin {arch} Mach-O object")
                run_text([cc, *cflags, *ldflags, str(obj), "-o", str(output)],
                         cwd=directory, env=env)
                if not darwin_binary_matches(output, arch):
                    raise RuntimeError(f"GNU sed linker did not produce a thin {arch} Mach-O executable")
            else:
                run_text([cc, *cppflags, *cflags, str(source), "-o", str(output), *ldflags],
                         cwd=directory, env=env)
            message = run_text([str(output)], cwd=directory, env=env)
            if message != "whp-sed-native-cc":
                raise RuntimeError(
                    f"unexpected native compiler probe output: {message!r}"
                )
        except RuntimeError as exc:
            raise RuntimeError(
                "GNU sed configure compiler cannot compile/link/run "
                "with the sanitized build flags "
                f"(CC={cc}, SDKROOT={env.get('SDKROOT', '')}, "
                f"CFLAGS={env.get('CFLAGS', '')}, "
                f"LDFLAGS={env.get('LDFLAGS', '')}): {exc}"
            ) from exc


def marker_text(
    revision: str,
    nested_revision: str,
    cc: str,
    seed: str,
    sdkroot: str,
    arch: str,
    deployment: str,
    aclocal_path: str,
    autopoint: str,
    make: str,
    m4: str,
    config_shell: str,
) -> str:
    return (
        f"SED_BOOTSTRAP_SCHEMA={SED_BOOTSTRAP_SCHEMA}\n"
        f"SED_GIT_COMMIT={revision}\n"
        f"GNULIB_GIT_COMMIT={nested_revision}\n"
        f"HOST_SYSTEM={platform.system()}\n"
        f"HOST_MACHINE={platform.machine()}\n"
        f"CC={cc}\n"
        f"CC_VERSION={compiler_version(cc)}\n"
        f"SEED_SED={seed_identity(seed)}\n"
        f"MAKE={make}: {run_text([make, '--version']).splitlines()[0]}\n"
        f"SDKROOT={sdkroot}\n"
        f"WHP_MACOS_ARCH={arch}\n"
        f"MACOSX_DEPLOYMENT_TARGET={deployment}\n"
        f"ACLOCAL_PATH={aclocal_path}\n"
        f"M4={m4}: {run_text([m4, '--version']).splitlines()[0]}\n"
        f"CONFIG_SHELL={config_shell}\n"
        f"AUTOPOINT={autopoint}: {run_text([autopoint, '--version']).splitlines()[0]}\n"
    )


def select_sed_m4() -> str:
    # The selected GNU M4 is a dependency, not an arbitrary macro override.
    # Preserve explicit admitted seed identity but scrub foreign macro data
    # paths even while verifying its behavior.
    env = clean_host_environment(os.environ)
    if os.environ.get("M4"):
        env["M4"] = os.environ["M4"]
    return run_text([str(seed_directory(ROOT) / "gnum4.sh"), "--print-seed"], env=env)


def bind_sed_archive_tools(source: dict[str, str], env: dict[str, str]) -> None:
    """Use one admitted host archive pair; never rediscover it after promotion."""
    managed = source.get("WHP_NATIVE_BINUTILS_EARLY") == "1"
    root = any("WHP_ARCHIVE_ROOT_" + name in source for name in ("AR", "RANLIB"))
    explicit = any(source.get(name + "_FOR_BUILD") for name in ("AR", "RANLIB"))
    for name in ("AR", "RANLIB"):
        if managed:
            # clean_host_environment checked the exact producer contract.
            path = env[name]
        elif root and source.get("WHP_NATIVE_BINUTILS_ADMITTED") != "1":
            path = source.get("WHP_ARCHIVE_ROOT_" + name, "")
            if source.get(name + "_FOR_BUILD") != path or not os.path.isabs(path):
                raise RuntimeError(f"GNU sed archive seed {name} changed: {path}")
        elif explicit:
            path = source.get(name + "_FOR_BUILD", "")
            path = executable(path) if path else None
        else:
            # A standalone helper has no launcher seed session.
            path = shutil.which(name.lower(), path=env.get("PATH"))
        if not path or not os.path.isfile(path) or not os.access(path, os.X_OK):
            raise RuntimeError(f"GNU sed archive tool {name} unavailable: {path}")
        env[name] = os.path.abspath(path)
    env["ARFLAGS"] = "cr"


def sed_linker_identity(env: dict[str, str]) -> str:
    """Fingerprint tools, including an in-place replacement at the same path."""
    records = []
    for name in ("AR", "RANLIB", "LD"):
        if name in env:
            path = pathlib.Path(env[name])
            digest = hashlib.sha256()
            with path.open("rb") as tool:
                for block in iter(lambda: tool.read(1024 * 1024), b""):
                    digest.update(block)
            records.append(f"{name}={path}|{digest.hexdigest()}\n")
    records.append(f"ARFLAGS={env.get('ARFLAGS', '')}\n")
    return "".join(records)


def bind_sed_linker(source: dict[str, str], env: dict[str, str]) -> None:
    requested = source.get("LD_FOR_BUILD", "")
    if requested:
        path = executable(requested)
        if not path:
            raise RuntimeError(f"GNU sed selected build linker unavailable: {requested}")
        env["LD"] = path


def selected_linker_flag(env: dict[str, str], bridge: pathlib.Path) -> str:
    """Use the compiler-driver invocation validated by the ld seed adapter."""
    # Autoconf treats tool variables and flags as shell words. Preserve
    # the tool's invocation basename (LLVM multicall) and use private
    # whitespace-free aliases only where the original path needs them.
    for name in ("AR", "RANLIB", "LD"):
        if name in env and any(char.isspace() for char in env[name]):
            tool = pathlib.Path(env[name])
            directory = bridge / ("alias-" + name.lower())
            directory.mkdir(parents=True, exist_ok=True)
            alias = directory / tool.name
            alias.symlink_to(tool)
            env[name] = str(alias)
    if "LD" not in env:
        return ""
    if platform.system() == "Darwin":
        flag = "--ld-path=" + env["LD"]
    else:
        bridge.mkdir(parents=True, exist_ok=True)
        (bridge / "ld").symlink_to(env["LD"])
        flag = "-B" + str(bridge) + "/"
    if any(char.isspace() for char in flag):
        raise RuntimeError(f"GNU sed selected linker flag contains whitespace: {flag}")
    return flag


def sed_bootstrap_environment(source: dict[str, str], cc: str, make: str,
                              seed: str, m4: str, config_shell: str,
                              autopoint: str, gettext_m4: str) -> dict[str, str]:
    env = clean_host_environment(source)
    env.pop("GNULIB_SRCDIR", None)
    bind_sed_linker(source, env)
    if source.get("WHP_NATIVE_BINUTILS_EARLY") == "1" or any(
        key in source for key in ("WHP_ARCHIVE_ROOT_AR", "WHP_ARCHIVE_ROOT_RANLIB",
                                  "AR_FOR_BUILD", "RANLIB_FOR_BUILD")
    ):
        bind_sed_archive_tools(source, env)
    env.update(CC=cc, CC_FOR_BUILD=cc, MAKE=make, MAKE_CMD=make, M4=m4)
    env["WHP_SED_SEED"] = seed
    env["SED"] = str(SED_ADAPTER)
    env["AUTOPOINT"] = autopoint
    # Ordinary ACLOCAL_PATH may point into an already completed dependency.
    # The admitted gettext provider is the default; extra directories must
    # be scoped to sed rather than inherited from a different project.
    dirs = [gettext_m4] if gettext_m4 else []
    if source.get("WHP_SED_ACLOCAL_PATH"):
        for item in source["WHP_SED_ACLOCAL_PATH"].split(os.pathsep):
            path = pathlib.Path(item)
            if not item or not path.is_absolute() or not path.is_dir() or "\n" in item or "\r" in item:
                raise RuntimeError(f"invalid GNU sed WHP_SED_ACLOCAL_PATH: {item!r}")
            dirs.append(str(path))
    env["ACLOCAL_PATH"] = os.pathsep.join(dict.fromkeys(dirs))
    bind_host_config_shell(env, config_shell)
    return env


def bootstrap(build_root: pathlib.Path) -> pathlib.Path:
    revision, nested_revision = ensure_source()
    seed = seed_sed()
    cc = select_cc()
    make = select_gnu_make()

    prefix = build_root / "deps" / "sed"
    work = build_root / "bootstrap" / "sed"
    source = work / "source"
    objects = work / "build"
    sed_path = prefix / "bin" / "sed"
    marker_path = prefix / ".whp-sed-bootstrap"

    # The stage owns its process environment; do not reuse another
    # dependency's cached compiler answers, include paths or macro directories.
    autopoint = command_path("autopoint", "AUTOPOINT")
    gettext_m4 = gettext_aclocal_dir(autopoint)
    m4 = select_sed_m4()
    config_shell = select_host_config_shell()
    env = sed_bootstrap_environment(os.environ, cc, make, seed, m4,
                                    config_shell, autopoint, gettext_m4)
    if "AR" not in env or "RANLIB" not in env:
        bind_sed_archive_tools(os.environ, env)
    sdkroot, arch, deployment = macos_environment(env)
    bootstrap_cflags = select_bootstrap_cflags("sed", cc)
    bootstrap_ldflags = select_bootstrap_ldflags(
        "sed", cc, cflags=" ".join(
            part for part in (env.get("CFLAGS", ""), bootstrap_cflags) if part
        )
    )
    if bootstrap_cflags:
        env["CFLAGS"] = " ".join(
            part for part in (env.get("CFLAGS", ""), bootstrap_cflags) if part
        )
    if bootstrap_ldflags:
        env["LDFLAGS"] = " ".join(
            part for part in (env.get("LDFLAGS", ""), bootstrap_ldflags) if part
        )

    # A successful installed sed with matching CC/SDK/architecture and
    # configuration inputs needs no second throwaway compiler smoke. Only
    # actual rebuilds must validate the final sanitized configure flags.
    marker = marker_text(
        revision, nested_revision, cc, seed, sdkroot, arch, deployment,
        env["ACLOCAL_PATH"], autopoint, make, m4, config_shell,
    )
    marker += sed_linker_identity(env)
    if bootstrap_cflags:
        marker += f"BOOTSTRAP_CFLAGS={bootstrap_cflags}\n"
    if bootstrap_ldflags:
        marker += f"BOOTSTRAP_LDFLAGS={bootstrap_ldflags}\n"
    if (
        marker_path.is_file()
        and marker_path.read_text(encoding="utf-8", errors="replace") == marker
        and managed_sed_usable(sed_path, arch)
    ):
        return sed_path

    with tempfile.TemporaryDirectory(prefix="whp-sed-ld-") as link_dir:
        linker_flag = selected_linker_flag(env, pathlib.Path(link_dir))
        if linker_flag:
            env["LDFLAGS"] = " ".join(
                part for part in (env.get("LDFLAGS", ""), linker_flag) if part
            )
        # The seed admission probe does not validate sed's final configure flags.
        # Test only on a cache miss, BEFORE deleting any prior installation or
        # staging directory. An unusable compiler cannot destroy the cached sed.
        validate_configure_compiler(cc, env, work, arch)

        shutil.rmtree(prefix, ignore_errors=True)
        shutil.rmtree(work, ignore_errors=True)
        prefix.parent.mkdir(parents=True, exist_ok=True)
        work.mkdir(parents=True, exist_ok=True)
        copy_source(revision, nested_revision, source)
        objects.mkdir(parents=True, exist_ok=True)

        # Bootstrap scripts invoke literal 'sed'. Put only the QEMU seed adapter
        # at the front of PATH; it delegates to WHP_SED_SEED. This avoids exposing
        # the seed sed's whole system directory, where host Automake or other tools
        # could otherwise shadow managed WHP dependencies.
        seed_bin = work / "seed-bin"
        seed_bin.mkdir(parents=True, exist_ok=True)
        seed_link = seed_bin / "sed"
        try:
            seed_link.symlink_to(SED_ADAPTER)
        except OSError:
            shutil.copy2(SED_ADAPTER, seed_link)
            seed_link.chmod(seed_link.stat().st_mode | 0o111)
        m4_link = seed_bin / "m4"
        try:
            m4_link.symlink_to(m4)
        except OSError:
            shutil.copy2(m4, m4_link)
            m4_link.chmod(m4_link.stat().st_mode | 0o111)
        env["PATH"] = str(seed_bin) + os.pathsep + env.get("PATH", "")

        print(
            f"WHP GNU sed bootstrap: {revision} -> {prefix} "
            f"(seed {seed})",
            file=sys.stderr,
        )
        run_logged(
            [
                config_shell,
                str(source / "bootstrap"),
                "--skip-po",
                "--no-git",
                "--copy",
                f"--gnulib-srcdir={source / NESTED_REL}",
            ],
            cwd=source,
            env=env,
        )
        require_staged_gettext_macro(source)

        configure = source / "configure"
        if not configure.is_file():
            raise RuntimeError("GNU sed bootstrap did not generate configure")

        try:
            run_logged(
                [
                    config_shell,
                    str(configure),
                    f"--prefix={prefix}",
                    *configure_host_args(source, config_shell, arch, env),
                    "--disable-gcc-warnings",
                    "--disable-nls",
                ],
                cwd=objects,
                env=env,
            )
        except RuntimeError:
            report_configure_failure(objects / "config.log")
            raise
        run_logged(
            [make, "-j", str(max(1, int(os.environ.get("JOBS", os.cpu_count() or 1))))],
            cwd=objects,
            env=env,
        )
        if not managed_sed_usable(objects / "sed/sed", arch):
            raise RuntimeError(f"GNU sed build did not produce a usable {arch or 'native'} executable")
        run_logged([make, "install"], cwd=objects, env=env)

        if not managed_sed_usable(sed_path, arch):
            raise RuntimeError(
                f"bootstrapped GNU sed failed semantic/version checks: {sed_path}"
            )
        marker_path.write_text(marker, encoding="utf-8")
        return sed_path


def main(argv: List[str]) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", required=True)
    args = parser.parse_args(argv)
    try:
        path = bootstrap(pathlib.Path(args.build_dir).expanduser().resolve())
    except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
        print(f"error: WHP GNU sed bootstrap failed: {exc}", file=sys.stderr)
        return 1
    print(path)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
