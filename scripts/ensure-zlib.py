#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from __future__ import annotations

from contextlib import contextmanager

import argparse
import hashlib
import os
import pathlib
import platform
import shlex
import shutil
import subprocess
import sys
import tempfile
from typing import List

ROOT = pathlib.Path(__file__).resolve().parents[1]
if str(ROOT / "scripts") not in sys.path:
    sys.path.insert(0, str(ROOT / "scripts"))
from bootstrap_env import seed_directory, compiler_target_marker, darwin_target_flags
from bootstrap_env import reconcile_submodule, select_native_sdk, darwin_bootstrap_arch
from bootstrap_env import bind_host_archive_tools, clean_host_environment
SUBMODULE_REL = pathlib.Path("toolchains/zlib")
SUBMODULE_DIR = ROOT / SUBMODULE_REL
ZLIB_BOOTSTRAP_SCHEMA = "5"
PKG_NAME = "zlib"


def run_text(command: List[str], *, cwd: pathlib.Path | None = None,
             env: dict[str, str] | None = None) -> str:
    completed = subprocess.run(
        command, cwd=cwd, env=env, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
    )
    if completed.returncode != 0:
        detail = completed.stderr.strip() or completed.stdout.strip()
        raise RuntimeError(
            f"command failed: {' '.join(command)}"
            + (f": {detail}" if detail else "")
        )
    return completed.stdout.strip()


def run_logged(command: List[str], *, cwd: pathlib.Path | None = None,
               env: dict[str, str] | None = None) -> None:
    completed = subprocess.run(
        command, cwd=cwd, env=env, stdout=sys.stderr, stderr=sys.stderr,
        check=False,
    )
    if completed.returncode != 0:
        raise RuntimeError(
            f"command failed with exit status {completed.returncode}: "
            + " ".join(command)
        )


def select_git(role: str = "artifact") -> str | None:
    # Git's own zlib dependency precedes managed Git; artifact zlib follows it.
    order = ("WHP_GIT_SEED", "GIT") if role == "bootstrap" else ("GIT", "WHP_GIT_SEED")
    for env_name in order:
        requested = os.environ.get(env_name, "")
        if not requested:
            continue
        argv = shlex.split(requested)
        if len(argv) != 1:
            raise RuntimeError(f"{env_name} must name exactly one executable")
        candidate = argv[0]
        path = candidate if pathlib.Path(candidate).is_absolute() else shutil.which(candidate)
        if path and pathlib.Path(path).is_file() and os.access(path, os.X_OK):
            return os.path.abspath(path)
        raise RuntimeError(f"{env_name} is not executable: {candidate}")
    return shutil.which("git")


def git_checkout_available(git: str | None) -> bool:
    return git is not None and (ROOT / ".git").exists()


def content_signature(root: pathlib.Path, candidates) -> str:
    """Hash relative filenames and bytes, independent of stale mtimes."""
    digest = hashlib.sha256()
    for path in sorted(candidates):
        digest.update(str(path.relative_to(root)).encode("utf-8"))
        digest.update(b"\0")
        digest.update(hashlib.sha256(path.read_bytes()).digest())
    return digest.hexdigest()


def archive_source_signature() -> str:
    if not (SUBMODULE_DIR / "configure").is_file():
        raise RuntimeError(
            f"bundled zlib source is unavailable: {SUBMODULE_DIR}; "
            "initialize toolchains/zlib or use a Git checkout"
        )
    candidates = {SUBMODULE_DIR / name for name in (
        "configure", "Makefile.in", "zlib.pc.in", "zlib.3"
    )}
    candidates.update(SUBMODULE_DIR.glob("*.[chS]"))
    candidates.update((SUBMODULE_DIR / "test").glob("*.c"))
    candidates.update(path for path in
                      (SUBMODULE_DIR / "contrib/crc32vx").rglob("*")
                      if path.is_file())
    return f"archive-{content_signature(SUBMODULE_DIR, candidates)}"


def ensure_zlib_source(role: str = "artifact") -> str:
    git = select_git(role)
    if not git_checkout_available(git):
        return archive_source_signature()

    revision = reconcile_submodule(ROOT, SUBMODULE_REL, git=git)

    dirty = run_text([
        git, "-C", str(SUBMODULE_DIR), "status", "--porcelain",
        "--untracked-files=no",
    ])
    if dirty:
        raise RuntimeError(
            "bundled zlib submodule has tracked changes; commit them in the "
            "ZLIB fork and update the QEMU gitlink"
        )
    return revision


def select_c_compiler(explicit: str = "") -> str:
    if explicit:
        argv = shlex.split(explicit)
        if len(argv) != 1:
            raise RuntimeError("--cc must name exactly one executable")
        candidate = argv[0]
        path = candidate if pathlib.Path(candidate).is_absolute() else shutil.which(candidate)
        if path and pathlib.Path(path).exists():
            return str(path)
        raise RuntimeError(f"--cc is not executable: {candidate}")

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
            [str(adapter), "--print-cc"], text=True,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
        )
        candidate = completed.stdout.strip()
        if completed.returncode == 0 and candidate:
            return candidate
        detail = completed.stderr.strip()
        raise RuntimeError(
            "QEMU cc.sh could not resolve the zlib bootstrap compiler"
            + (f": {detail}" if detail else "")
        )

    for candidate in ("cc", "clang", "gcc"):
        path = shutil.which(candidate)
        if path:
            return path
    raise RuntimeError("a native host C compiler is required to bootstrap zlib")


def select_make() -> str:
    requested = os.environ.get("MAKE_CMD") or os.environ.get("MAKE", "")
    if requested:
        argv = shlex.split(requested)
        if len(argv) != 1:
            raise RuntimeError("MAKE_CMD/MAKE must name exactly one executable")
        candidate = argv[0]
        path = candidate if pathlib.Path(candidate).is_absolute() else shutil.which(candidate)
        if path and pathlib.Path(path).exists():
            return str(path)
        raise RuntimeError(f"MAKE_CMD/MAKE is not executable: {candidate}")
    for candidate in ("gmake", "make"):
        path = shutil.which(candidate)
        if path:
            return path
    raise RuntimeError("make is required to bootstrap bundled zlib")


def compiler_version(cc: str) -> str:
    output = run_text([cc, "--version"])
    return output.splitlines()[0] if output else ""


def make_version(make: str) -> str:
    output = run_text([make, "--version"])
    return output.splitlines()[0] if output else make


def macos_settings() -> tuple[str, str, str]:
    if platform.system() != "Darwin":
        return "", "", ""

    sdkroot = select_native_sdk(ROOT)

    arch, deployment = darwin_bootstrap_arch()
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


def zlib_cflags(sdkroot: str, arch: str, deployment: str) -> list[str]:
    flags = ["-O3"]
    flags += darwin_target_flags(sdkroot, arch, deployment)
    return flags


def pkg_config() -> str | None:
    return shutil.which("pkg-config") or shutil.which("pkgconf")


def system_zlib_usable(cc: str, build_root: pathlib.Path) -> bool:
    pkgconf = pkg_config()
    if not pkgconf:
        return False
    # The system probe must not succeed against either output of this build.
    # In particular, an old artifact zlib must not stand in for the host
    # zlib needed before Git (and before the artifact compiler is ready).
    env = os.environ.copy()
    managed = tuple((build_root / "deps" / name).resolve()
                    for name in ("git-zlib", "zlib"))
    for key in ("PKG_CONFIG_PATH", "PKG_CONFIG_LIBDIR"):
        if key not in env:
            continue
        env[key] = os.pathsep.join(
            entry for entry in env[key].split(os.pathsep)
            if not entry or not any(pathlib.Path(entry).resolve().is_relative_to(p)
                                    for p in managed)
        )
    if subprocess.run(
        [pkgconf, "--exists", PKG_NAME], env=env,
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False,
    ).returncode != 0:
        return False

    flags = shlex.split(run_text([pkgconf, "--cflags", "--libs", PKG_NAME],
                                 env=env))
    sdkroot, arch, deployment = macos_settings()
    return zlib_link_usable(
        cc, zlib_cflags(sdkroot, arch, deployment), flags, env=env
    )


def zlib_link_usable(cc: str, cflags: list[str], libraries: list[str],
                     *, env=None) -> bool:
    """Check the real stream API, not only zlibVersion()."""
    with tempfile.TemporaryDirectory(prefix="whp-zlib-probe-") as tmp:
        root = pathlib.Path(tmp)
        source = root / "probe.c"
        binary = root / "probe"
        source.write_text(
            "#include <zlib.h>\n"
            "int main(void) {\n"
            "    z_stream stream = {0};\n"
            "    if (!zlibVersion() || inflateInit(&stream) != Z_OK) return 1;\n"
            "    int ret = inflateReset(&stream);\n"
            "    return inflateEnd(&stream) != Z_OK || ret != Z_OK;\n"
            "}\n",
            encoding="utf-8",
        )
        completed = subprocess.run(
            [cc, *cflags, str(source), *libraries, "-o", str(binary)],
            env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, check=False,
        )
        if completed.returncode:
            print(f"WHP zlib link probe failed: {completed.stderr.strip()}",
                  file=sys.stderr)
        return completed.returncode == 0


def managed_zlib_usable(prefix: pathlib.Path, cc: str,
                        cflags: list[str]) -> bool:
    # A full archive filename avoids the SDK or another -L provider.
    return zlib_link_usable(
        cc, [*cflags, f"-I{prefix / 'include'}"],
        [str(prefix / "lib" / "libz.a")],
    )


def find_pkgconfig_file(prefix: pathlib.Path) -> pathlib.Path | None:
    for candidate in (
        prefix / "lib" / "pkgconfig" / "zlib.pc",
        prefix / "lib64" / "pkgconfig" / "zlib.pc",
        prefix / "libdata" / "pkgconfig" / "zlib.pc",
    ):
        if candidate.is_file():
            return candidate
    return None


def zlib_archive_environment(source: dict[str, str], role: str) -> dict[str, str]:
    env = source.copy()
    # GNU Libtool belongs to Autotools. zlib uses a native archive pair,
    # including for the private pre-LLVM Git dependency.
    env.pop("LIBTOOL", None)
    root_pair = any(source.get(name) for name in
                    ("WHP_ARCHIVE_ROOT_AR", "WHP_ARCHIVE_ROOT_RANLIB",
                     "AR_FOR_BUILD", "RANLIB_FOR_BUILD"))
    if root_pair and (role == "bootstrap" or not (source.get("AR") and source.get("RANLIB"))):
        selected = clean_host_environment(source)
        bind_host_archive_tools(source, selected, "zlib")
        env.update({name: selected[name] for name in ("AR", "RANLIB", "ARFLAGS")})
    else:
        for name in ("AR", "RANLIB"):
            if not env.get(name):
                selected = shutil.which(name.lower(), path=env.get("PATH"))
                if not selected:
                    raise RuntimeError(f"zlib native archive tool missing: {name}")
                env[name] = selected
        env.setdefault("ARFLAGS", "rc")
    # The configure-generated Makefile treats these values as shell words.
    for name in ("AR", "RANLIB"):
        if pathlib.Path(env[name]).is_file():
            env[name] = shlex.quote(os.path.abspath(env[name]))
    return env


def archive_tool_marker(env: dict[str, str]) -> str:
    records = []
    for name, default in (("AR", "ar"), ("RANLIB", "ranlib"), ("NM", "nm")):
        requested = env.get(name, default)
        argv = shlex.split(requested)
        path = shutil.which(argv[0], path=env.get("PATH")) if argv else None
        records.append(f"{name}={requested}\n")
        if path:
            stat = pathlib.Path(path).stat()
            records.append(f"{name}_FILE={path}:{stat.st_size}:{stat.st_mtime_ns}\n")
    for name in ("ARFLAGS", "CPP", "SFLAGS", "LDSHARED"):
        records.append(f"{name}={env.get(name, '')}\n")
    return "".join(records)


def workspace_marker_text(cc: str, cc_id: str, make: str, make_id: str,
                          shell: str, sdkroot: str, arch: str,
                          deployment: str, cflags: str, role: str) -> str:
    return (
        f"ZLIB_BOOTSTRAP_SCHEMA={ZLIB_BOOTSTRAP_SCHEMA}\n"
        f"ROLE={role}\n"
        f"HOST_SYSTEM={platform.system()}\n"
        f"HOST_MACHINE={platform.machine()}\n"
        f"CC={cc}\n"
        f"CC_VERSION={cc_id}\n"
        f"MAKE={make}\n"
        f"MAKE_VERSION={make_id}\n"
        f"CONFIG_SHELL={shell}\n"
        f"SDKROOT={sdkroot}\n"
        f"MACOS_SDK_VERSION={os.environ.get('MACOS_SDK_VERSION', '')}\n"
        f"MACOS_SDK_VERSION_RAW={os.environ.get('MACOS_SDK_VERSION_RAW', '')}\n"
        f"MACOS_SDK_BUILD_VERSION={os.environ.get('MACOS_SDK_BUILD_VERSION', '')}\n"
        f"WHP_MACOS_ARCH={arch}\n"
        f"MACOSX_DEPLOYMENT_TARGET={deployment}\n"
        f"CFLAGS={cflags}\n"
        "SHARED=0\n"
        "STATIC=1\n"
    )


def marker_text(revision: str, workspace_marker: str) -> str:
    return workspace_marker + f"ZLIB_GIT_COMMIT={revision}\n"


def installed_marker(prefix: pathlib.Path, marker: str) -> str:
    pc = find_pkgconfig_file(prefix)
    if pc is None:
        raise FileNotFoundError(f"zlib.pc missing at {prefix}")
    if list((prefix / "lib").glob("libz*.dylib")) or list(
            (prefix / "lib").glob("libz*.so*")):
        raise OSError(f"unexpected shared zlib in static prefix {prefix}")
    files = [prefix / name for name in
             ("include/zlib.h", "include/zconf.h", "lib/libz.a")]
    files.append(pc)
    return marker + f"INSTALLED_SHA256={content_signature(prefix, files)}\n"


def cache_valid(prefix: pathlib.Path, marker: str) -> bool:
    try:
        return (prefix / ".whp-zlib-bootstrap").read_text(
            encoding="utf-8", errors="replace"
        ) == installed_marker(prefix, marker)
    except OSError:
        return False


def workspace_manifest(work_dir: pathlib.Path, marker: str) -> str:
    files = [work_dir / name for name in
             ("Makefile", "zconf.h", "zlib.pc", "libz.a")]
    files.extend(work_dir.glob("*.o"))
    return marker + f"WORKSPACE_SHA256={content_signature(work_dir, files)}\n"


def prepare_workspace(work_dir: pathlib.Path, prefix: pathlib.Path,
                      workspace_marker: str, *, incremental: bool) -> bool:
    for path in (work_dir, prefix):
        if path.is_symlink():
            raise RuntimeError(f"refusing symlinked zlib cache: {path}")
    marker_file = work_dir / ".whp-zlib-workspace"
    reuse = False
    if incremental:
        try:
            reuse = marker_file.read_text(
                encoding="utf-8", errors="replace"
            ) == workspace_manifest(work_dir, workspace_marker)
        except OSError:
            pass
    # A valid workspace can reinstall a missing or stale provider without
    # recompiling. Never mix old install files into the new static prefix.
    if prefix.exists():
        shutil.rmtree(prefix)
    if not reuse and work_dir.exists():
        shutil.rmtree(work_dir)
    work_dir.mkdir(parents=True, exist_ok=True)
    prefix.parent.mkdir(parents=True, exist_ok=True)
    return reuse


@contextmanager
def zlib_bootstrap_lock(build_root: pathlib.Path, role: str):
    """One writer per isolated zlib provider (Git or artifact)."""
    import fcntl

    directory = build_root / "deps"
    directory.mkdir(parents=True, exist_ok=True)
    lock = directory / f".whp-zlib-{role}.lock"
    fd = os.open(lock, os.O_CREAT | os.O_RDWR | getattr(os, "O_NOFOLLOW", 0),
                 0o600)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX)
        yield
    finally:
        os.close(fd)


def write_marker(path: pathlib.Path, value: str) -> None:
    temporary = path.with_name(path.name + ".tmp")
    temporary.write_text(value, encoding="utf-8")
    temporary.replace(path)


def bootstrap(build_root: pathlib.Path, cc: str, role: str) -> pathlib.Path:
    with zlib_bootstrap_lock(build_root, role):
        return bootstrap_locked(build_root, cc, role)


def bootstrap_locked(build_root: pathlib.Path, cc: str, role: str) -> pathlib.Path:
    revision = ensure_zlib_source(role)
    make = select_make()
    shell = os.environ.get("CONFIG_SHELL", "") or shutil.which("sh")
    if not shell:
        raise RuntimeError("a POSIX shell is required to configure zlib")
    shell_argv = shlex.split(shell)
    if len(shell_argv) != 1:
        raise RuntimeError("CONFIG_SHELL must name exactly one executable")
    shell = shell_argv[0]

    sdkroot, arch, deployment = macos_settings()
    target_flags = zlib_cflags(sdkroot, arch, deployment)
    cflags = " ".join(target_flags)
    incremental = incremental_build_enabled()
    if role == "bootstrap":
        work_name = "zlib-git-bootstrap"
        prefix_name = "git-zlib"
    else:
        work_name = "zlib"
        prefix_name = "zlib"
    work_dir = build_root / "bootstrap" / work_name
    prefix = build_root / "deps" / prefix_name
    workspace_marker = workspace_marker_text(
        cc, compiler_version(cc), make, make_version(make), shell,
        sdkroot, arch, deployment, cflags, role,
    )
    workspace_marker += compiler_target_marker(
        "CC", [cc], zlib_cflags(sdkroot, arch, deployment))
    env = zlib_archive_environment(os.environ, role)
    workspace_marker += archive_tool_marker(env)
    workspace_marker += (f"SOURCE_DIR={SUBMODULE_DIR.resolve()}\n"
                         f"WORK_DIR={work_dir}\nPREFIX={prefix}\n")
    workspace_marker = marker_text(revision, workspace_marker)
    marker = workspace_marker
    if work_dir.is_symlink() or prefix.is_symlink():
        raise RuntimeError(f"refusing symlinked zlib cache: {prefix}")
    if incremental and cache_valid(prefix, marker):
        if managed_zlib_usable(prefix, cc, target_flags):
            return prefix
        # An incomplete archive or a mismatched ABI is not a usable cache.
        # Rebuild both the objects and archive, not just the install copy.
        incremental = False

    reused = prepare_workspace(
        work_dir, prefix, workspace_marker, incremental=incremental
    )
    work_dir.mkdir(parents=True, exist_ok=True)
    prefix.parent.mkdir(parents=True, exist_ok=True)

    for key in (
        "CFLAGS", "CPPFLAGS", "CXXFLAGS", "OBJCFLAGS", "OBJCXXFLAGS",
        "LDFLAGS", "LIBS", "CHOST", "CROSS_PREFIX", "DESTDIR",
        "MAKEFLAGS", "MFLAGS", "MAKEOVERRIDES",
        "prefix", "exec_prefix", "libdir", "sharedlibdir", "includedir",
        "mandir", "pkgconfigdir",
    ):
        env.pop(key, None)
    env["CC"] = cc
    env["CFLAGS"] = cflags
    env["LDFLAGS"] = ""
    if sdkroot:
        env["SDKROOT"] = sdkroot
        env["MACOSX_DEPLOYMENT_TARGET"] = deployment

    if reused:
        print(
            f"WHP zlib reinstall from verified workspace: {revision} -> {prefix}",
            file=sys.stderr,
        )
    else:
        print(
            f"WHP zlib bootstrap ({role}): {revision} -> {prefix}",
            file=sys.stderr,
        )

    if not reused:
        run_logged(
            [shell, str(SUBMODULE_DIR / "configure"), "--static",
             f"--prefix={prefix}"],
            cwd=work_dir, env=env,
        )
        jobs = max(1, int(os.environ.get("JOBS", os.cpu_count() or 1)))
        run_logged([make, "-j", str(jobs)], cwd=work_dir, env=env)
    run_logged([make, "install"], cwd=work_dir, env=env)

    pc_file = find_pkgconfig_file(prefix)
    if pc_file is None:
        raise RuntimeError(f"zlib bootstrap did not install zlib.pc under {prefix}")
    if not (prefix / "lib" / "libz.a").is_file():
        raise RuntimeError(f"zlib bootstrap did not install libz.a under {prefix}")
    if not (prefix / "include" / "zlib.h").is_file():
        raise RuntimeError(f"zlib bootstrap did not install zlib.h under {prefix}")
    shared = list((prefix / "lib").glob("libz*.dylib"))
    shared += list((prefix / "lib").glob("libz*.so*"))
    if shared:
        raise RuntimeError(
            "static zlib bootstrap unexpectedly installed shared libraries: "
            + ", ".join(str(path) for path in shared)
        )

    if not managed_zlib_usable(prefix, cc, target_flags):
        raise RuntimeError(f"zlib archive lacks a usable inflateReset API: {prefix}")

    write_marker(work_dir / ".whp-zlib-workspace",
                 workspace_manifest(work_dir, workspace_marker))
    write_marker(prefix / ".whp-zlib-bootstrap",
                 installed_marker(prefix, marker))
    return prefix


def main(argv: List[str]) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--mode", choices=("auto", "force"), default="auto")
    parser.add_argument("--role", choices=("bootstrap", "artifact"), default="artifact")
    parser.add_argument("--cc", default="")
    args = parser.parse_args(argv)

    try:
        cc = select_c_compiler(args.cc)
        build_root = pathlib.Path(args.build_dir).expanduser().resolve()
        if args.mode == "auto" and system_zlib_usable(cc, build_root):
            print("WHP zlib bootstrap: host zlib is usable", file=sys.stderr)
            return 0
        prefix = bootstrap(build_root, cc, args.role)
    except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
        if args.mode == "auto":
            print(
                f"warning: optional WHP zlib bootstrap skipped: {exc}",
                file=sys.stderr,
            )
            return 0
        print(f"error: WHP zlib bootstrap failed: {exc}", file=sys.stderr)
        return 1

    print(prefix)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
