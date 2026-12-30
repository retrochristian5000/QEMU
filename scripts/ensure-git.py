#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build the pinned WHP Git fork without hiding Git's bootstrap cycle."""

from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import io
import os
import pathlib
import platform
import re
import shlex
import shutil
import subprocess
import struct
import sys
import tarfile
import tempfile
from typing import List

ROOT = pathlib.Path(__file__).resolve().parents[1]
if str(ROOT / "scripts") not in sys.path:
    sys.path.insert(0, str(ROOT / "scripts"))
from bootstrap_iconv import (provider as shared_iconv_provider,
                             library as iconv_library,
                             links_provider as iconv_link_usable,
                             links_system_provider, probe_system, probe_external,
                             provider_rpath_flags, system_iconv_inputs,
                              system_iconv_identity, iconv_header_directory)
from bootstrap_env import seed_directory
from bootstrap_env import reconcile_submodule
from bootstrap_env import (clean_host_environment, select_native_cc,
                           select_bootstrap_cflags, select_bootstrap_ldflags,
                           darwin_bootstrap_arch, darwin_target_flags)
SUBMODULE_REL = pathlib.Path("toolchains/git")
SUBMODULE_DIR = ROOT / SUBMODULE_REL
SHA1_REL = pathlib.Path("sha1collisiondetection")
GIT_ADAPTER = seed_directory(ROOT) / "git.sh"
GIT_BOOTSTRAP_SCHEMA = "13"


def run_text(command: List[str], *, cwd=None, env=None) -> str:
    completed = subprocess.run(
        command, cwd=cwd, env=env, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
    )
    if completed.returncode != 0:
        detail = completed.stderr.strip() or completed.stdout.strip()
        raise RuntimeError(
            f"command failed: {shlex.join(command)}"
            + (f": {detail}" if detail else "")
        )
    return completed.stdout.strip()


def run_logged(command: List[str], *, cwd=None, env=None) -> None:
    completed = subprocess.run(
        command, cwd=cwd, env=env,
        stdout=sys.stderr, stderr=sys.stderr, check=False,
    )
    if completed.returncode != 0:
        raise RuntimeError(
            f"command failed with exit status {completed.returncode}: "
            + shlex.join(command)
        )


def executable(value: str) -> str | None:
    if not value:
        return None
    path = value if pathlib.Path(value).is_absolute() else shutil.which(value)
    if path and pathlib.Path(path).is_file() and os.access(path, os.X_OK):
        return os.path.abspath(path)
    return None


def explicit_tool(name: str) -> str | None:
    value = os.environ.get(name, "")
    if not value:
        return None
    argv = shlex.split(value)
    if len(argv) != 1:
        raise RuntimeError(f"{name} must name exactly one executable")
    path = executable(argv[0])
    if not path:
        raise RuntimeError(f"{name} is not executable: {argv[0]}")
    return path


def seed_git() -> str:
    if not GIT_ADAPTER.is_file() or not os.access(GIT_ADAPTER, os.X_OK):
        raise RuntimeError(f"QEMU Git seed adapter is unavailable: {GIT_ADAPTER}")
    completed = subprocess.run(
        [str(GIT_ADAPTER), "--print-seed"],
        text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        check=False, env=os.environ.copy(),
    )
    path = completed.stdout.strip()
    if completed.returncode != 0 or not path:
        detail = completed.stderr.strip()
        raise RuntimeError(
            "QEMU git.sh could not resolve the Git bootstrap seed"
            + (f": {detail}" if detail else "")
        )
    return path


def select_gnu_make() -> str:
    requested = explicit_tool("MAKE_CMD") or explicit_tool("MAKE")
    candidates = [requested] if requested else [
        p for p in (executable("gmake"), executable("make")) if p
    ]
    for path in candidates:
        output = subprocess.run(
            [path, "--version"], text=True,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False,
        )
        if output.returncode == 0 and "GNU Make" in output.stdout:
            return path
    raise RuntimeError("GNU Make is required to bootstrap the WHP Git fork")


def select_cc() -> str:
    requested = explicit_tool("CC_FOR_BUILD")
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
            "QEMU cc.sh could not resolve the Git bootstrap compiler"
            + (f": {detail}" if detail else "")
        )

    raise RuntimeError("a native build C compiler is required to bootstrap Git")


def select_macos_sdkroot() -> str:
    """Reuse the selected Apple developer/SDK contract for the build C role."""
    if platform.system() != "Darwin":
        return ""
    helper = ROOT / "scripts/whp-build/macos-developer-tools.sh"
    requested = os.environ.get("SDKROOT", "")
    script = (
        '. "$1"; '
        'if [ -n "$2" ]; then '
        'whp_apple_check_sdkroot "$2" && printf "%s\n" "$2"; '
        'else whp_apple_find_sdk; fi'
    )
    sdkroot = run_text([
        "/bin/sh", "-c", script, "whp-git-sdk", str(helper), requested,
    ])
    if not sdkroot or not pathlib.Path(sdkroot).is_dir():
        raise RuntimeError("selected macOS SDK is unavailable for GNU Git")
    return sdkroot


def native_git_flags(sdkroot: str) -> tuple[str, list[str]]:
    if not sdkroot:
        return "", []
    arch, deployment = darwin_bootstrap_arch()
    return arch, darwin_target_flags(sdkroot, arch, deployment)


def darwin_binary_matches(path: pathlib.Path, arch: str) -> bool:
    if not arch:
        return True
    try:
        with path.open("rb") as binary:
            header = binary.read(12)
        if len(header) != 12:
            return False
        magic, cpu, subtype = struct.unpack("<III", header)
    except OSError:
        return False
    if magic != 0xfeedfacf:  # 64-bit little-endian Mach-O
        return False
    subtype &= 0x00ffffff  # strip ABI/version capability bits
    if arch == "arm64e":
        return cpu == 0x0100000c and subtype == 2
    if arch == "arm64":
        return cpu == 0x0100000c and subtype in (0, 1)
    return arch == "x86_64" and cpu == 0x01000007


def validate_build_compiler(
    cc: str, env: dict[str, str], work: pathlib.Path
) -> None:
    """Prove Git can include POSIX headers, link and run before make starts."""
    work.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="whp-git-cc-", dir=work) as tmp:
        directory = pathlib.Path(tmp)
        source = directory / "probe.c"
        output = directory / "probe"
        source.write_text(
            "#include <unistd.h>\n"
            "int main(void) { return access(\".\", F_OK) != 0; }\n",
            encoding="utf-8",
        )
        try:
            run_text([
                cc, *shlex.split(env.get("CFLAGS", "")),
                str(source), "-o", str(output),
                *shlex.split(env.get("LDFLAGS", "")),
            ], cwd=directory, env=env)
            expected_arch = env.get("WHP_GIT_EXPECTED_ARCH", "")
            if not darwin_binary_matches(output, expected_arch):
                raise RuntimeError(f"Git compiler did not produce {expected_arch} Mach-O")
            run_text([str(output)], cwd=directory, env=env)
        except RuntimeError as exc:
            raise RuntimeError(
                "Git bootstrap compiler cannot include unistd.h, link and "
                f"run (CC={cc}, SDKROOT={env.get('SDKROOT', '')}): {exc}"
            ) from exc



def ensure_source(seed: str) -> tuple[str, str]:
    revision = reconcile_submodule(ROOT, SUBMODULE_REL, git=seed)
    run_logged([
        seed, "-C", str(SUBMODULE_DIR), "submodule", "sync", "--", str(SHA1_REL),
    ])
    sha1_revision = reconcile_submodule(SUBMODULE_DIR, SHA1_REL, git=seed)
    return revision, sha1_revision


def archive(seed: str, repo: pathlib.Path, revision: str, destination: pathlib.Path) -> None:
    completed = subprocess.run(
        [seed, "-C", str(repo), "archive", "--format=tar", revision],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
    )
    if completed.returncode != 0:
        detail = completed.stderr.decode("utf-8", errors="replace").strip()
        raise RuntimeError(
            f"could not archive {repo} at {revision}"
            + (f": {detail}" if detail else "")
        )
    destination.mkdir(parents=True, exist_ok=True)
    with tarfile.open(fileobj=io.BytesIO(completed.stdout), mode="r:") as tf:
        tf.extractall(destination)


def source_version() -> str:
    text = (SUBMODULE_DIR / "GIT-VERSION-GEN").read_text(
        encoding="utf-8", errors="replace"
    )
    match = re.search(r"(?m)^DEF_VER=(v[^\s]+)$", text)
    return match.group(1) if match else "v0.0.GIT"


def copy_source(seed, revision, sha1_revision, destination) -> None:
    shutil.rmtree(destination, ignore_errors=True)
    archive(seed, SUBMODULE_DIR, revision, destination)
    archive(
        seed, SUBMODULE_DIR / SHA1_REL, sha1_revision,
        destination / SHA1_REL,
    )
    (destination / "version").write_text(source_version() + "\n", encoding="utf-8")


def discover_curl_prefix(candidates: List[str]) -> str:
    """Skip unconfigured PATH tools; select a coherent curl prefix instead."""
    seen: set[str] = set()
    for candidate in candidates:
        selected = executable(candidate)
        if not selected or selected in seen:
            continue
        seen.add(selected)
        try:
            prefix = run_text(
                [selected, "--prefix"],
                env=clean_host_environment(os.environ),
            )
        except RuntimeError:
            continue
        if not pathlib.Path(prefix).is_absolute():
            # curl-config.in returns a literal @prefix@ before generation.
            continue
        path = pathlib.Path(prefix).expanduser().resolve()
        if not (path / "include" / "curl").is_dir():
            continue
        # The prefix must provide its *own* configured curl-config, not just
        # headers with a stale PATH tool from a different installation.
        if not executable(str(path / "bin" / "curl-config")):
            continue
        try:
            curl_config_inputs(str(path))
        except RuntimeError:
            continue
        return str(path)
    return ""


def curl_prefix() -> str:
    explicit = os.environ.get("WHP_GIT_CURLDIR", "")
    if explicit:
        path = pathlib.Path(explicit).expanduser().resolve()
        if not (path / "include" / "curl").is_dir():
            raise RuntimeError(f"WHP_GIT_CURLDIR lacks curl headers: {path}")
        return str(path)

    candidates = [shutil.which("curl-config") or ""]
    if platform.system() == "Darwin":
        # macOS' first PATH tool may be an SDK/system curl while Homebrew's
        # configured, keg-only curl lives outside PATH.
        candidates.extend((
            "/opt/homebrew/opt/curl/bin/curl-config",
            "/usr/local/opt/curl/bin/curl-config",
        ))
    return discover_curl_prefix(candidates)


def curl_config_inputs(curl_dir: str) -> tuple[str, str, str, str]:
    """Validate the selected curl-config before Git compilation and cache reuse."""
    if curl_dir:
        # Never combine a selected prefix's headers with another PATH curl.
        candidate = pathlib.Path(curl_dir) / "bin" / "curl-config"
        path = executable(str(candidate))
    else:
        path = executable("curl-config")
    if not path:
        raise RuntimeError(
            f"Git HTTPS profile requires curl-config from {curl_dir or 'PATH'}"
        )

    # Check the producer first, not just the flags downstream. An untouched
    # curl-config.in reports @prefix@ and must never be mistaken for an
    # installed, configured libcurl.
    try:
        configured_prefix = run_text(
            [path, "--prefix"], env=clean_host_environment(os.environ)
        )
    except RuntimeError as exc:
        raise RuntimeError(
            f"Git HTTPS profile: {path} --prefix failed: {exc}"
        ) from exc
    if not pathlib.Path(configured_prefix).is_absolute():
        raise RuntimeError(
            f"Git HTTPS profile: {path} --prefix is not configured: "
            f"{configured_prefix!r} (check for curl-config.in on PATH)"
        )
    if curl_dir and (
        pathlib.Path(configured_prefix).resolve()
        != pathlib.Path(curl_dir).resolve()
    ):
        raise RuntimeError(
            f"Git HTTPS profile: {path} reports a different prefix "
            f"({configured_prefix}, expected {curl_dir})"
        )

    outputs = []
    for option in ("--cflags", "--libs", "--vernum"):
        try:
            value = run_text(
                [path, option], env=clean_host_environment(os.environ)
            )
        except RuntimeError as exc:
            raise RuntimeError(
                f"Git HTTPS profile: {path} {option} failed: {exc}"
            ) from exc
        if re.search(r"@[A-Za-z_][A-Za-z_0-9]*@", value):
            raise RuntimeError(
                f"Git HTTPS profile: {path} {option} returned unresolved "
                f"libcurl configure substitutions: {value}"
            )
        if "\n" in value or "\r" in value:
            raise RuntimeError(
                f"Git HTTPS profile: {path} {option} returned multiline flags"
            )
        outputs.append(value)
    if not re.fullmatch(r"[0-9a-fA-F]{6,8}", outputs[2]):
        raise RuntimeError(
            f"Git HTTPS profile: {path} --vernum is malformed: {outputs[2]}"
        )
    return (path, *outputs)


def iconv_prefix() -> tuple[str, str]:
    # Iconv functionality is required for Darwin PRECOMPOSE_UNICODE.
    # A separate GNU libiconv package is not: Git has a system workaround.
    return shared_iconv_provider()


def zlib_prefix() -> tuple[str, str]:
    explicit = os.environ.get("WHP_GIT_ZLIB_PREFIX", "")
    if not explicit:
        return "", ""
    path = pathlib.Path(explicit).expanduser().resolve()
    if not (path / "include" / "zlib.h").is_file():
        raise RuntimeError(f"WHP_GIT_ZLIB_PREFIX lacks zlib.h: {path}")
    if not (path / "lib" / "libz.a").is_file():
        raise RuntimeError(f"WHP_GIT_ZLIB_PREFIX lacks static libz.a: {path}")
    marker = path / ".whp-zlib-bootstrap"
    if not marker.is_file():
        raise RuntimeError(f"WHP_GIT_ZLIB_PREFIX lacks bootstrap marker: {path}")
    # A marker alone cannot prove that the archive has not changed.
    digest = hashlib.sha256(marker.read_bytes())
    for filename in ("include/zlib.h", "include/zconf.h", "lib/libz.a"):
        provider_file = path / filename
        if not provider_file.is_file():
            raise RuntimeError(f"WHP_GIT_ZLIB_PREFIX lacks {filename}: {path}")
        digest.update(filename.encode())
        with provider_file.open("rb") as stream:
            for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                digest.update(chunk)
    return str(path), digest.hexdigest()


def gettext_prefix() -> tuple[str, str]:
    explicit = os.environ.get("WHP_GIT_GETTEXT_PREFIX", "")
    if not explicit:
        return "", ""
    if platform.system() != "Darwin":
        raise RuntimeError("managed Git gettext runtime currently requires macOS")
    prefix = pathlib.Path(explicit).expanduser().resolve()
    digest = hashlib.sha256()
    for filename in ("include/libintl.h", "lib/libintl.dylib"):
        path = prefix / filename
        if not path.is_file() or not path.resolve().is_relative_to(prefix):
            raise RuntimeError(f"invalid Git gettext provider {path}")
        digest.update(filename.encode())
        digest.update(hashlib.sha256(path.read_bytes()).digest())
    return str(prefix), digest.hexdigest()


def gettext_link_usable(git_path: pathlib.Path, gettext_dir: str) -> bool:
    if not gettext_dir:
        return True
    library = pathlib.Path(gettext_dir) / "lib/libintl.dylib"
    otool = shutil.which("otool")
    if not otool:
        raise RuntimeError("otool is required to verify managed Git libintl")
    install_name = run_text([otool, "-D", str(library)]).splitlines()[-1].strip()
    # The pinned provider uses its own absolute install name. A generic
    # @rpath or system path cannot prove Git loaded this selected library.
    if (not pathlib.Path(install_name).is_absolute() or
            not pathlib.Path(install_name).resolve().is_relative_to(
                pathlib.Path(gettext_dir).resolve())):
        raise RuntimeError(f"unexpected managed libintl install name: {install_name}")
    linked = run_text([otool, "-L", str(git_path)]).splitlines()[1:]
    return any(line.strip().split(" (compatibility version", 1)[0] == install_name
               for line in linked)


def gettext_iconv_usable(git_path, gettext_dir, iconv_dir, arch):
    if not gettext_dir:
        return True
    intl = pathlib.Path(gettext_dir) / "lib/libintl.dylib"
    if iconv_dir:
        return iconv_link_usable(intl, iconv_dir, arch, executable=git_path)
    return not arch or links_system_provider(intl, arch)


def git_install_name(gettext_dir: str) -> str:
    return "git-gettext" if gettext_dir else "git"


def git_usable(path: pathlib.Path) -> bool:
    if not path.is_file() or not os.access(path, os.X_OK):
        return False
    completed = subprocess.run(
        [str(path), "--version"], text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False,
    )
    return completed.returncode == 0 and completed.stdout.startswith("git version ")


def has_https_transport(git_path: pathlib.Path) -> bool:
    if not git_usable(git_path):
        return False
    # An inherited GIT_EXEC_PATH can point to the seed's HTTPS helper and
    # falsely classify a locally built core-only Git as a full installation.
    env = os.environ.copy()
    env.pop("GIT_EXEC_PATH", None)
    completed = subprocess.run(
        [str(git_path), "--exec-path"], text=True, env=env,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
    )
    if completed.returncode != 0:
        return False
    reported = pathlib.Path(completed.stdout.strip())
    if not reported.is_absolute():
        return False
    try:
        prefix = git_path.parent.parent.resolve()
        helper = (reported / "git-remote-https").resolve(strict=True)
        helper.relative_to(prefix)
    except (OSError, RuntimeError, ValueError):
        return False
    return helper.is_file() and os.access(helper, os.X_OK)


def smoke_local(git_path: pathlib.Path) -> bool:
    with tempfile.TemporaryDirectory(prefix="whp-git-smoke-") as td:
        repo = pathlib.Path(td)
        commands = (
            [str(git_path), "init", "-q", str(repo)],
            [str(git_path), "-C", str(repo), "config", "user.name", "WHP Git"],
            [str(git_path), "-C", str(repo), "config", "user.email", "whp@example.invalid"],
        )
        for command in commands:
            if subprocess.run(command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode:
                return False
        (repo / "probe").write_text("git bootstrap probe\n", encoding="utf-8")
        for command in (
            [str(git_path), "-C", str(repo), "add", "probe"],
            [str(git_path), "-C", str(repo), "commit", "-q", "-m", "probe"],
            [str(git_path), "-C", str(repo), "rev-parse", "--verify", "HEAD"],
        ):
            if subprocess.run(command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode:
                return False
    return True


def select_native_linker(darwin_arch: str) -> str:
    """Use the launcher's exact selected linker, never a stale PATH lookup."""
    path = os.environ.get("WHP_GIT_NATIVE_LINKER", "")
    if path:
        if not darwin_arch:
            raise RuntimeError("WHP_GIT_NATIVE_LINKER is only supported on macOS")
        if not pathlib.Path(path).is_absolute() or not executable(path):
            raise RuntimeError("WHP_GIT_NATIVE_LINKER must name an absolute executable")
    return path


def executable_identity(path: str) -> str:
    """Detect an in-place compiler/linker replacement with the same banner."""
    stat = pathlib.Path(path).stat()
    return f"{stat.st_dev}:{stat.st_ino}:{stat.st_size}:{stat.st_mtime_ns}:{stat.st_ctime_ns}"


def marker_text(revision, sha1_revision, seed, cc, make, profile, curl_dir, iconv_dir, zlib_dir, zlib_id, sdkroot) -> str:
    return (
        f"GIT_BOOTSTRAP_SCHEMA={GIT_BOOTSTRAP_SCHEMA}\n"
        f"GIT_GIT_COMMIT={revision}\n"
        f"SHA1COLLISION_GIT_COMMIT={sha1_revision}\n"
        f"SEED_GIT={seed}: {run_text([seed, '--version']).splitlines()[0]}\n"
        f"CC={cc}: {run_text([cc, '--version']).splitlines()[0]}\n"
        f"CC_ID={executable_identity(cc)}\n"
        f"MAKE={make}: {run_text([make, '--version']).splitlines()[0]}\n"
        f"PROFILE={profile}\n"
        f"CURLDIR={curl_dir}\n"
        f"ICONVDIR={iconv_dir}\n"
        f"ZLIB_PATH={zlib_dir}\n"
        f"ZLIB_ID={zlib_id}\n"
        f"SDKROOT={sdkroot}\n"
        f"MACOSX_DEPLOYMENT_TARGET={os.environ.get('MACOSX_DEPLOYMENT_TARGET', '')}\n"
    )


def build_profile(seed, revision, sha1_revision, cc, make, build_root, profile, curl_dir, iconv_dir, zlib_dir, sdkroot, bootstrap_cflags, bootstrap_ldflags, marker, curl_config="", darwin_arch="", gettext_dir=""):
    name = git_install_name(gettext_dir)
    prefix = build_root / "deps" / name
    work = build_root / "bootstrap" / name
    source = work / "source"
    # Preserve a working Git prefix until its replacement passes validation.
    shutil.rmtree(work, ignore_errors=True)
    prefix.parent.mkdir(parents=True, exist_ok=True)
    work.mkdir(parents=True, exist_ok=True)
    copy_source(seed, revision, sha1_revision, source)

    env = clean_host_environment(os.environ)
    if bootstrap_cflags:
        env["CFLAGS"] = bootstrap_cflags
    if bootstrap_ldflags:
        env["LDFLAGS"] = bootstrap_ldflags
    for key in ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_EXEC_PATH"):
        env.pop(key, None)
    env["CC"] = cc
    env["MAKE"] = make
    env["GIT_BUILT_FROM_COMMIT"] = revision
    if sdkroot:
        env["SDKROOT"] = sdkroot
    if darwin_arch:
        env["WHP_GIT_EXPECTED_ARCH"] = darwin_arch

    # This is the same sanitized environment handed to Git Make. Catch
    # missing Xcode/CLT headers before compilation fans out to many files.
    validate_build_compiler(cc, env, work)
    if darwin_arch:
        iconv_flags = shlex.split(bootstrap_cflags) + shlex.split(bootstrap_ldflags)
        if iconv_dir:
            iconv_header, iconv_link = (pathlib.Path(iconv_dir) / "include/iconv.h",
                                        iconv_library(iconv_dir))
        else:
            iconv_header, iconv_link = system_iconv_inputs(sdkroot)
        iconv_include = iconv_header_directory(iconv_header, work / "iconv-include")
        if iconv_dir:
            probe_external([cc], iconv_flags, env, iconv_dir, darwin_arch, iconv_include)
        else:
            probe_system([cc], iconv_flags, env, darwin_arch, iconv_include)

    variables = [
        f"prefix={prefix}", f"CC={cc}",
        "NO_PERL=YesPlease", "NO_PYTHON=YesPlease",
        "NO_TCLTK=YesPlease", "NO_GITWEB=YesPlease", "NO_EXPAT=YesPlease",
        "NO_OPENSSL=YesPlease",
        "NO_INSTALL_HARDLINKS=YesPlease", "DC_SHA1_SUBMODULE=YesPlease",
    ]
    if gettext_dir:
        # Runtime localization is independent of msgfmt/catalog generation.
        # This late profile leaves the early gettext-free seed intact.
        variables.extend((f"LIBINTL_PATH={gettext_dir}",
                          f"LIBINTL_LIB={pathlib.Path(gettext_dir) / 'lib/libintl.dylib'}",
                          "NO_GETTEXT_CATALOGS=YesPlease"))
    else:
        variables.append("NO_GETTEXT=YesPlease")
    # Git's Makefile defines CFLAGS/LDFLAGS itself. Explicit append
    # assignments preserve its defaults and actually reach all recipes.
    if bootstrap_cflags:
        variables.append(f"CFLAGS_APPEND={bootstrap_cflags}")
    if bootstrap_ldflags:
        variables.append(f"LDFLAGS_APPEND={bootstrap_ldflags}")
    if darwin_arch:
        variables.append(f"DARWIN_ARCH={darwin_arch}")
    if darwin_arch == "arm64e":
        # Git's C fallback avoids mixing an ordinary Rust host archive
        # into the pointer-authenticated bootstrap executable.
        variables.append("NO_RUST=YesPlease")
    if profile == "core":
        variables.append("NO_CURL=YesPlease")
    else:
        if curl_dir:
            variables.append(f"CURLDIR={curl_dir}")
        # Git's Makefile invokes CURL_CONFIG through the shell. Quote paths.
        if not curl_config:
            curl_config, _, _, _ = curl_config_inputs(curl_dir)
        variables.append(f"CURL_CONFIG={shlex.quote(curl_config)}")

    if iconv_dir:
        variables.extend((
            "HAS_GOOD_LIBICONV=YesPlease",
            f"ICONVDIR={iconv_dir}",
            f"ICONV_LIB={iconv_library(iconv_dir)}",
        ))
    elif darwin_arch:
        # Bind the exact SDK stub, not -liconv (which can pick a foreign
        # -L directory). Do not add an SDK runtime rpath.
        variables.extend(("USE_HOMEBREW_LIBICONV=", "HAS_GOOD_LIBICONV=",
                          f"ICONVDIR={pathlib.Path(sdkroot) / 'usr'}",
                          f"ICONV_LIB={iconv_link}", "ICONV_LINK=",
                          "NO_FINK=YesPlease", "NO_DARWIN_PORTS=YesPlease",
                          "NEEDS_LIBICONV=YesPlease", "NEEDS_GOOD_LIBICONV=YesPlease"))

    if darwin_arch:
        # The pinned Git Makefile promotes the exact provider's isolated
        # iconv.h before gettext and generic include paths.
        variables.append(f"ICONV_INCLUDEDIR={iconv_include}")

    if zlib_dir:
        variables.append(f"ZLIB_PATH={zlib_dir}")
        variables.append(f"ZLIB_LIB={pathlib.Path(zlib_dir) / 'lib' / 'libz.a'}")

    print(
        f"WHP Git bootstrap: {revision} -> {prefix} "
        f"(profile {profile}, seed {seed})",
        file=sys.stderr,
    )
    run_logged(
        [make, "-C", str(source), "-j", str(max(1, int(os.environ.get("JOBS", os.cpu_count() or 1)))), *variables],
        env=env,
    )
    # Never discard a usable installation before replacement validation.
    # A leftover recovery directory is a hard stop, not scratch to overwrite.
    previous = prefix.with_name(f".whp-{name}-previous")
    if prefix.is_symlink() or previous.exists() or previous.is_symlink():
        raise RuntimeError(f"Git bootstrap prefix/recovery is not safe: {prefix}")
    if prefix.exists():
        prefix.rename(previous)
    try:
        run_logged([make, "-C", str(source), "install", *variables], env=env)
        git_path = prefix / "bin" / "git"
        if not darwin_binary_matches(git_path, darwin_arch):
            raise RuntimeError(f"built Git does not match requested {darwin_arch}: {git_path}")
        if (not iconv_link_usable(git_path, iconv_dir, darwin_arch) or
                (darwin_arch and not iconv_dir and not links_system_provider(git_path, darwin_arch))):
            raise RuntimeError(f"Git did not link selected iconv provider: {iconv_dir or 'system'}")
        if not gettext_link_usable(git_path, gettext_dir):
            raise RuntimeError(f"Git did not link selected libintl: {gettext_dir}")
        if not gettext_iconv_usable(git_path, gettext_dir, iconv_dir, darwin_arch):
            raise RuntimeError("Git and gettext must use the same iconv provider")
        if not git_usable(git_path) or not smoke_local(git_path):
            raise RuntimeError(f"bootstrapped Git failed local checks: {git_path}")
        if profile == "full" and not has_https_transport(git_path):
            raise RuntimeError("bootstrapped full Git lacks HTTPS transport")
        # Cache provenance is part of the transaction. If finalization fails,
        # restore the previous validated Git rather than keeping an unmarked one.
        (prefix / ".whp-git-bootstrap").write_text(marker, encoding="utf-8")
    except BaseException:
        if prefix.is_dir() and not prefix.is_symlink():
            shutil.rmtree(prefix)
        elif prefix.exists() or prefix.is_symlink():
            prefix.unlink()
        if previous.exists():
            previous.rename(prefix)
        raise
    if previous.exists():
        shutil.rmtree(previous)
    return prefix


@contextmanager
def git_bootstrap_lock(build_root: pathlib.Path):
    """Serialize Git cache checks/replacement without an abandoned lock dir."""
    import fcntl  # POSIX-only; main() rejects Windows.

    directory = build_root / "deps"
    directory.mkdir(parents=True, exist_ok=True)
    lock_path = directory / ".whp-git.lock"
    descriptor = os.open(
        lock_path, os.O_RDWR | os.O_CREAT | getattr(os, "O_NOFOLLOW", 0), 0o600
    )
    try:
        try:
            fcntl.flock(descriptor, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError as exc:
            raise RuntimeError(
                f"another WHP Git bootstrap is using {build_root}; "
                "existing cache was not modified"
            ) from exc
        yield
    finally:
        os.close(descriptor)


def bootstrap(build_root: pathlib.Path, mode: str) -> pathlib.Path:
    with git_bootstrap_lock(build_root):
        return _bootstrap_locked(build_root, mode)


def _bootstrap_locked(build_root: pathlib.Path, mode: str) -> pathlib.Path:
    seed = seed_git()
    revision, sha1_revision = ensure_source(seed)
    sdkroot = select_macos_sdkroot()
    if sdkroot:
        # Resolve once before cc.sh's native probe, then retain for Git make.
        os.environ["SDKROOT"] = sdkroot
    cc = select_cc()
    darwin_arch, native_flags = native_git_flags(sdkroot)
    bootstrap_cflags = shlex.join([
        *native_flags, *shlex.split(select_bootstrap_cflags("git", cc)),
    ])
    managed_linker = select_native_linker(darwin_arch)
    linker_flags = [f"--ld-path={managed_linker}"] if managed_linker else []
    bootstrap_ldflags = select_bootstrap_ldflags(
        "git", cc, cflags=shlex.join([
            *shlex.split(bootstrap_cflags), *linker_flags,
        ])
    )
    if managed_linker:
        bootstrap_ldflags = shlex.join([
            *shlex.split(bootstrap_ldflags), *linker_flags,
        ])
    make = select_gnu_make()
    curl_dir = curl_prefix()
    iconv_dir, iconv_id = iconv_prefix()
    if darwin_arch and not iconv_dir:
        iconv_id = system_iconv_identity(sdkroot)
    if iconv_dir and darwin_arch:
        bootstrap_ldflags = shlex.join([*shlex.split(bootstrap_ldflags),
                                         *provider_rpath_flags(iconv_dir, darwin_arch)])
    zlib_dir, zlib_id = zlib_prefix()
    gettext_dir, gettext_id = gettext_prefix()
    # A relocatable libintl dependency can inherit the final executable's
    # LC_RPATH. Check it with that executable after linking or on cache reuse.
    if gettext_dir and not iconv_dir and darwin_arch and not links_system_provider(
            pathlib.Path(gettext_dir) / "lib/libintl.dylib", darwin_arch):
        raise RuntimeError("Git and gettext must use the same system iconv provider")
    prefix = build_root / "deps" / git_install_name(gettext_dir)
    marker_path = prefix / ".whp-git-bootstrap"
    git_path = prefix / "bin" / "git"

    profiles = ["full"] if mode == "force" else ["full", "core"]
    if mode == "core":
        profiles = ["core"]

    # A corrupt curl-config is a dependency failure, not a Clang failure.
    # Force requires HTTPS. Automatic mode may retain local-only Git.
    curl_info = None
    if "full" in profiles:
        try:
            curl_info = curl_config_inputs(curl_dir)
        except RuntimeError as exc:
            if mode == "force":
                raise
            print(
                f"WHP Git HTTPS profile unavailable: {exc}; "
                "retaining local-only fallback",
                file=sys.stderr,
            )
            profiles = ["core"]

    markers = {}
    for profile in profiles:
        marker = marker_text(
            revision, sha1_revision, seed, cc, make, profile,
            curl_dir if profile == "full" else "",
            iconv_dir, zlib_dir, zlib_id, sdkroot,
        )
        if iconv_id:
            marker += f"ICONV_ID={iconv_id}\n"
        if gettext_dir:
            marker += f"LIBINTL_PATH={gettext_dir}\nLIBINTL_ID={gettext_id}\n"
        if darwin_arch:
            marker += f"GIT_DARWIN_ARCH={darwin_arch}\n"
        if bootstrap_cflags:
            marker += f"BOOTSTRAP_CFLAGS={bootstrap_cflags}\n"
        if bootstrap_ldflags:
            marker += f"BOOTSTRAP_LDFLAGS={bootstrap_ldflags}\n"
        if managed_linker:
            marker += f"LINKER_ID={executable_identity(managed_linker)}\n"
        if profile == "full" and curl_info is not None:
            curl_path, curl_cflags, curl_libs, curl_vernum = curl_info
            marker += (
                f"CURL_CONFIG={curl_path}\n"
                f"CURL_CONFIG_CFLAGS={curl_cflags}\n"
                f"CURL_CONFIG_LIBS={curl_libs}\n"
                f"CURL_CONFIG_VERNUM={curl_vernum}\n"
            )
        markers[profile] = marker

    # Reuse a verified existing core profile before attempting a full rebuild.
    # Force mode still requires the full HTTPS-capable profile.
    if marker_path.is_file():
        cached = marker_path.read_text(encoding="utf-8", errors="replace")
        for profile in profiles:
            if (cached == markers[profile] and
                    darwin_binary_matches(git_path, darwin_arch) and git_usable(git_path)
                    and iconv_link_usable(git_path, iconv_dir, darwin_arch)
                    and (not darwin_arch or iconv_dir or links_system_provider(git_path, darwin_arch))
                    and gettext_link_usable(git_path, gettext_dir)
                    and gettext_iconv_usable(git_path, gettext_dir, iconv_dir, darwin_arch)
                    and smoke_local(git_path) and
                    (profile != "full" or has_https_transport(git_path))):
                return prefix

    for profile in profiles:
        marker = markers[profile]
        try:
            built = build_profile(
                seed, revision, sha1_revision, cc, make, build_root,
                profile, curl_dir if profile == "full" else "", iconv_dir,
                zlib_dir, sdkroot, bootstrap_cflags, bootstrap_ldflags,
                marker,
                curl_config=curl_info[0] if profile == "full" and curl_info else "",
                darwin_arch=darwin_arch,
                gettext_dir=gettext_dir,
            )
        except RuntimeError:
            if mode == "force" or profile == profiles[-1]:
                raise
            print(
                "WHP Git full profile unavailable; retrying local profile",
                file=sys.stderr,
            )
            continue

        return built

    raise RuntimeError("no WHP Git bootstrap profile succeeded")


def main(argv: List[str]) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--mode", choices=("auto", "force", "core"), default="auto")
    args = parser.parse_args(argv)
    if platform.system() == "Windows":
        print("error: WHP Git bootstrap currently requires a POSIX host", file=sys.stderr)
        return 1
    try:
        prefix = bootstrap(
            pathlib.Path(args.build_dir).expanduser().resolve(), args.mode
        )
    except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
        print(f"error: WHP Git bootstrap failed: {exc}", file=sys.stderr)
        return 1
    print(prefix)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
