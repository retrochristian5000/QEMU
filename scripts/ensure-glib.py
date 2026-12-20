#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build the pinned GLib fork as an isolated native QEMU host library."""

import argparse
from contextlib import contextmanager
import errno
import fcntl
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shlex
import shutil
import signal
import stat
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT / "scripts") not in sys.path:
    sys.path.insert(0, str(ROOT / "scripts"))
from bootstrap_env import (RUNTIME_OWNER_MARKER, compiler_target_identity,
                           runtime_prefix_state_dir, validate_runtime_owner,
                           wrapped_crash_signal)
MODULES = ("glib-2.0", "gobject-2.0", "gio-2.0", "gio-unix-2.0",
           "gmodule-2.0", "gmodule-export-2.0", "gmodule-no-export-2.0")
INPUTS = ("libffi >= 3.4.8", "libpcre2-8 >= 10.42", "zlib")
INPUT_HEADERS = {
    "libffi": ("ffi.h", "ffitarget.h"),
    "libpcre2-8": ("pcre2.h",),
    "zlib": ("zlib.h", "zconf.h"),
}
SEARCH_ENV = (
    "CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "OBJC_INCLUDE_PATH",
    "LIBRARY_PATH", "LD_LIBRARY_PATH", "LD_PRELOAD", "DYLD_LIBRARY_PATH",
    "DYLD_FALLBACK_LIBRARY_PATH", "DYLD_INSERT_LIBRARIES",
)
GLIB_FLAG_PATH = re.compile(
    r"(?:^|[/=:,])(?:glib(?:-2\.0)?|gobject-2\.0|"
    r"gio(?:-unix)?-2\.0|gmodule(?:-export|-no-export)?-2\.0|"
    r"gthread-2\.0|lib(?:glib|gobject|gio|gmodule|gthread)-2\.0"
    r"(?:\.[^/=:,]+)?)(?:$|[/=:,])"
)
GLIB_LIBRARY_FLAG = re.compile(
    r"(?:^|,)-l(?:glib|gobject|gio|gmodule|gthread)-2\.0(?:$|,)"
)
# Keep the optional host-tool profile and its cache identity in one place.
# Do not disable GIO filesystem/security backends or public core APIs.
MESON_PROFILE = (
    "--default-library=shared", "--buildtype=release",
    "-Dtests=false", "-Dinstalled_tests=false", "-Ddocumentation=false",
    "-Dintrospection=disabled", "-Dman-pages=disabled", "-Dnls=disabled",
    "-Ddtrace=disabled", "-Dsystemtap=disabled", "-Dmultiarch=false",
    "-Dsysprof=disabled", "-Dlibelf=disabled", "-Doss_fuzz=disabled",
)
PROBE = r"""
#define _GNU_SOURCE
#include <glib.h>
#include <glib-object.h>
#include <gio/gio.h>
#include <gmodule.h>
#include <dlfcn.h>
#include <stdio.h>

static int show_library(void *symbol)
{
    Dl_info info;
    if (!dladdr(symbol, &info) || !info.dli_fname)
        return 1;
    puts(info.dli_fname);
    return 0;
}
int main(void)
{
    if (sizeof(size_t) != GLIB_SIZEOF_SIZE_T ||
        glib_major_version != GLIB_MAJOR_VERSION ||
        glib_minor_version != GLIB_MINOR_VERSION ||
        glib_micro_version != GLIB_MICRO_VERSION ||
        !g_module_supported())
        return 1;
    return show_library((void *)g_get_monotonic_time) ||
           show_library((void *)g_object_get_type) ||
           show_library((void *)g_io_error_quark) ||
           show_library((void *)g_module_supported);
}
"""


def run(command, *, env=None, capture=True):
    result = subprocess.run(
        command, env=env, text=True, check=True,
        stdout=subprocess.PIPE if capture else sys.stderr,
        stderr=subprocess.PIPE if capture else sys.stderr,
    )
    return result.stdout.strip() if capture else ""


def is_signal_failure(exc):
    return isinstance(exc, subprocess.CalledProcessError) and (
        exc.returncode < 0 or wrapped_crash_signal(exc.returncode) is not None
    )


def describe_failure(exc):
    if not isinstance(exc, subprocess.CalledProcessError):
        return str(exc)
    argv = exc.cmd
    command_text = argv if isinstance(argv, str) else shlex.join(argv)
    if exc.returncode < 0:
        number = -exc.returncode
        try:
            name = signal.Signals(number).name
        except ValueError:
            name = "unknown signal"
        status = f"terminated by signal {number} ({name})"
    elif wrapped_crash_signal(exc.returncode) is not None:
        name = wrapped_crash_signal(exc.returncode).name
        status = f"exited with status {exc.returncode} (possible wrapped {name})"
    else:
        status = f"exited with status {exc.returncode}"
    return f"{command_text}: {status}"


def command(value):
    argv = shlex.split(value)
    if not argv:
        raise RuntimeError("empty tool command")
    exe = shutil.which(argv[0])
    if not exe:
        raise RuntimeError(f"tool unavailable: {argv[0]}")
    return [str(Path(exe).absolute()), *argv[1:]]


def tool_identity(tool):
    # Apple's cctools ar has no portable --version option. The executable
    # identity still distinguishes updates without rejecting Apple ar.
    executable = Path(tool[0]).resolve()
    stat = executable.stat()
    try:
        version = run([*tool, "--version"])
    except subprocess.CalledProcessError as exc:
        if is_signal_failure(exc):
            raise
        version = ""
    identity = {
        "argv": tool, "path": str(executable), "size": stat.st_size,
        "mtime_ns": stat.st_mtime_ns, "version": version,
    }
    # A compiler launcher may survive a compiler rebuild with the same
    # version banner. Fingerprint the actual compiler as well as the launcher.
    if Path(tool[0]).name in ("sccache", "ccache") and len(tool) > 1:
        compiler = shutil.which(tool[1])
        if not compiler:
            raise RuntimeError(f"compiler unavailable behind cache: {tool[1]}")
        actual = Path(compiler).resolve()
        metadata = actual.stat()
        identity["compiler"] = {
            "path": str(actual), "size": metadata.st_size,
            "mtime_ns": metadata.st_mtime_ns,
        }
    return identity


def pinned_source(parent, relative, git, allow_init, *, shallow=True):
    target = parent / relative
    entry = run([*git, "-C", str(parent), "ls-tree", "HEAD", "--",
                 relative]).split()
    if len(entry) != 4 or entry[:2] != ["160000", "commit"]:
        raise RuntimeError(f"missing pinned gitlink: {relative}")
    if target.is_symlink():
        raise RuntimeError(f"refusing symlinked source: {target}")
    if not (target / ".git").exists():
        if not allow_init:
            raise RuntimeError(f"initialize pinned source first: {target}")
        depth = ["--depth", "1"] if shallow else ["--no-recommend-shallow"]
        run([*git, "-C", str(parent), "submodule", "update", "--init",
             *depth, "--", relative], capture=False)
    top = Path(run([*git, "-C", str(target), "rev-parse",
                    "--show-toplevel"]))
    if not top.samefile(target):
        raise RuntimeError(f"unexpected Git worktree: {target}")
    actual = run([*git, "-C", str(target), "rev-parse", "HEAD"])
    if actual != entry[2]:
        raise RuntimeError(f"{target} differs from its parent pin; "
                           "preserve the checkout and update the gitlink")
    if run([*git, "-C", str(target), "status", "--porcelain",
            "--untracked-files=normal", "--ignore-submodules=all"]):
        raise RuntimeError(f"uncommitted source changes: {target}")
    return target, actual


def pc_environment(prefix=None):
    env = os.environ.copy()
    if prefix:
        path = str(prefix / "lib/pkgconfig")
        env["PKG_CONFIG_PATH"] = os.pathsep.join(
            [path] + ([env["PKG_CONFIG_PATH"]]
                      if env.get("PKG_CONFIG_PATH") else []))
    return env


def validate_managed_flags(flags, label):
    """Reject explicitly injected GLib providers, not shared host paths."""
    for flag in flags:
        # Handle joined -I/-L forms as well as separate path arguments.
        path = re.sub(r"^-(?:isystem|iquote|idirafter|I|L|F)", "", flag)
        if GLIB_LIBRARY_FLAG.search(flag) or GLIB_FLAG_PATH.search(path):
            raise RuntimeError(
                f"managed GLib conflicts with {label}: {flag}; "
                "remove explicit GLib paths or libraries"
            )


def verify_header_origin(dependencies, prefix):
    # GCC/Clang -M uses make escaping for spaces and line continuations.
    headers = shlex.split(dependencies.replace("\\\n", " "))
    prefix = prefix.resolve()
    include = prefix / "include/glib-2.0"
    expected = {
        "glib.h": include / "glib.h",
        "glibconfig.h": prefix / "lib/glib-2.0/include/glibconfig.h",
        "glib-object.h": include / "glib-object.h",
        "gio.h": include / "gio/gio.h",
        "gmodule.h": include / "gmodule.h",
    }
    for name, path in expected.items():
        actual = {Path(item).resolve() for item in headers
                  if Path(item).name == name}
        selected = path.resolve()
        if not selected.is_relative_to(prefix) or actual != {selected}:
            raise RuntimeError(
                f"managed GLib header {name} selected from "
                f"{sorted(str(item) for item in actual)}; expected {path}"
            )


def requires_arm64e():
    return platform.system() == "Darwin" and os.environ.get("WHP_MACOS_ARCH") == "arm64e"


def probe_source():
    if requires_arm64e():
        return ('#ifndef __arm64e__\n'
                '#error QEMU requires an arm64e GLib probe target\n'
                '#endif\n' + PROBE)
    return PROBE


def probe(pc, cc, cflags, ldflags, prefix=None):
    env = pc_environment(prefix)
    run([*pc, "--exists", "glib-2.0 >= 2.66.0", *MODULES], env=env)
    if prefix:
        expected = (prefix / "lib/pkgconfig").resolve()
        for module in MODULES:
            actual = Path(run([*pc, "--variable=pcfiledir", module],
                              env=env)).resolve()
            if actual != expected:
                raise RuntimeError(f"{module} selected from {actual}, "
                                   f"expected {expected}")
            # Match QEMU's Meson provider check: the .pc file can be in
            # the right directory and still declare an old install prefix.
            declared = run([*pc, "--variable=prefix", module], env=env)
            if declared != str(prefix):
                raise RuntimeError(
                    f"{module} pkg-config prefix is {declared!r}; expected {str(prefix)!r}"
                )
    includes = shlex.split(run([*pc, "--cflags", *MODULES], env=env))
    libraries = shlex.split(run([*pc, "--libs", *MODULES], env=env))
    extra = [f"-Wl,-rpath,{prefix / 'lib'}"] if prefix else []
    if platform.system() == "Linux":
        extra.append("-ldl")
    with tempfile.TemporaryDirectory(prefix="whp-glib-probe-") as directory:
        source = Path(directory) / "probe.c"
        binary = Path(directory) / "probe"
        source.write_text(probe_source(), encoding="utf-8")
        if prefix:
            # Check the inherited include order before executing a probe
            # that may otherwise compile against foreign GLib headers.
            deps = run([*cc, *cflags, *includes, "-M", "-MT",
                        "whp-glib-probe", str(source)], env=env)
            verify_header_origin(deps, prefix)
        run([*cc, *cflags, *includes, "-fPIC", str(source), "-o", str(binary),
             *ldflags, *libraries, *extra], env=env)
        libs = run([str(binary)], env=env).splitlines()
        if len(libs) != 4:
            raise RuntimeError("GLib loader probe did not identify four libraries")
        if prefix and any(Path(lib).resolve().parent != prefix / "lib"
                          for lib in libs):
            raise RuntimeError(f"GLib loader selected external libraries: {libs}")


def machine_array(values):
    # Meson machine files require single-quoted strings.
    if any("'" in item or "\n" in item or "\r" in item for item in values):
        raise RuntimeError("unsupported quote/newline in native tool or flag")
    return "[" + ", ".join("'" + item.replace("\\", "\\\\") + "'"
                          for item in values) + "]"


def dependency_include_dirs(flags):
    tokens = iter(shlex.split(flags))
    for token in tokens:
        for option in ("-I", "-isystem", "-idirafter"):
            if token.startswith(option):
                yield token[len(option):] or next(tokens, "")
                break


def dependency_files(pc, package, pcfiledir, flags):
    """Identify in-place provider updates without scanning install trees."""
    module = package.split()[0]
    libdir = run([*pc, "--variable=libdir", package])
    paths = []
    if Path(pcfiledir).is_absolute():
        paths.append(Path(pcfiledir) / (module + ".pc"))
    if Path(libdir).is_absolute():
        library = "libz" if module == "zlib" else module
        paths.extend(Path(libdir) / (library + suffix)
                     for suffix in (".a", ".so", ".dylib"))
    # Some providers install headers outside includedir, while pkg-config
    # can omit system include directories from its emitted flags.
    includedir = run([*pc, "--variable=includedir", package])
    for directory in (includedir, *dependency_include_dirs(flags)):
        if Path(directory).is_absolute():
            paths.extend(Path(directory) / header for header in INPUT_HEADERS[module])
    files = {}
    for path in dict.fromkeys(paths):
        try:
            metadata = path.stat()
        except FileNotFoundError:
            continue
        files[str(path)] = {
            "realpath": str(path.resolve()), "device": metadata.st_dev,
            "inode": metadata.st_ino, "size": metadata.st_size,
            "mtime_ns": metadata.st_mtime_ns, "ctime_ns": metadata.st_ctime_ns,
        }
    return files


def dependency_inputs(pc, *, report_missing=True):
    """Fingerprint available host inputs; let Meson resolve missing ones."""
    inputs = []
    for package in INPUTS:
        try:
            run([*pc, "--exists", package])
        except subprocess.CalledProcessError as exc:
            if exc.returncode != 1:
                raise
            # A missing .pc provider is not fatal: the pinned wrap may be
            # available from the source/cache, even in offline mode.
            inputs.append({"requirement": package, "pkg_config": "unavailable"})
            if report_missing:
                print(f"WHP GLib: {package} unavailable via pkg-config; "
                      "deferring dependency resolution to Meson", file=sys.stderr)
            continue
        pcfiledir = run([*pc, "--variable=pcfiledir", package])
        flags = run([*pc, "--cflags", "--libs", package])
        inputs.append({
            "requirement": package,
            "pkg_config": "available",
            "version": run([*pc, "--modversion", package]),
            "flags": flags,
            "pcfiledir": pcfiledir,
            "files": dependency_files(pc, package, pcfiledir, flags),
        })
    return inputs


def verify_artifact_zlib(inputs, prefix):
    """A staged artifact zlib must win over package-manager defaults."""
    if not prefix:
        return
    zlib = next(item for item in inputs if item["requirement"] == "zlib")
    directory = zlib.get("pcfiledir")
    if not directory or not Path(directory).resolve().is_relative_to(
            Path(prefix).resolve()):
        raise RuntimeError(
            f"GLib requires the selected artifact zlib at {prefix}; "
            f"pkg-config selected {directory or 'no provider'}"
        )


def artifact_zlib_identity(prefix):
    """Track the staged archive, not just its path and reported version."""
    if not prefix:
        return ""
    root = Path(prefix).resolve()
    files = ["lib/libz.a", "include/zlib.h", "include/zconf.h"]
    for directory in ("lib", "lib64", "libdata", "share"):
        pc = f"{directory}/pkgconfig/zlib.pc"
        if (root / pc).is_file():
            files.append(pc)
    hashes = {}
    for relative in files:
        path = root / relative
        if not path.is_file():
            raise RuntimeError(f"incomplete artifact zlib: missing {path}")
        hashes[relative] = hashlib.sha256(path.read_bytes()).hexdigest()
    return {"prefix": str(root), "sha256": hashes}


def translation_catalog_profile(env):
    """GTK/PulseAudio catalogs are independent of their libintl runtime."""
    enabled = env.get("WHP_TRANSLATION_CATALOGS", "0")
    if enabled == "0":
        return "-Dtranslation_catalogs=false", {}
    if enabled != "1":
        raise RuntimeError("WHP_TRANSLATION_CATALOGS must be 0 or 1")
    path = shutil.which("msgfmt", path=env.get("PATH", ""))
    if not path:
        raise RuntimeError("WHP_TRANSLATION_CATALOGS=1 requires native GNU msgfmt")
    version = run([path, "--version"], env=env)
    if "GNU gettext" not in version:
        raise RuntimeError("WHP_TRANSLATION_CATALOGS=1 requires GNU msgfmt")
    info = Path(path).resolve().stat()
    return "-Dtranslation_catalogs=true", {
        "path": str(Path(path).resolve()), "version": version,
        "size": info.st_size, "mtime_ns": info.st_mtime_ns,
    }


def gettext_provider():
    """Select an installed native gettext runtime without installing anything."""
    explicit = os.environ.get("WHP_GLIB_GETTEXT_PREFIX", "")
    provider = os.environ.get("WHP_MACOS_DEPENDENCY_PROVIDER", "")
    if platform.system() != "Darwin":
        if explicit:
            raise RuntimeError("WHP_GLIB_GETTEXT_PREFIX requires native macOS")
        return {}
    if explicit:
        prefix = Path(explicit)
    elif provider == "homebrew":
        brew = os.environ.get("WHP_HOMEBREW_BREW", "")
        if not brew:
            raise RuntimeError("Homebrew selected without an admitted brew executable")
        result = run([*command(shlex.quote(brew)), "--prefix", "gettext"])
        if not result:
            raise RuntimeError("Homebrew returned an empty gettext prefix")
        prefix = Path(result)
        if not prefix.exists():
            print("WHP GLib: Homebrew gettext is not installed; "
                  "using normal Meson intl discovery", file=sys.stderr)
            return {}
    else:
        return {}
    if not prefix.is_absolute() or not prefix.is_dir():
        raise RuntimeError(f"invalid gettext provider directory: {prefix}")
    prefix = prefix.resolve()
    files = {}
    for relative in ("include/libintl.h", "lib/libintl.dylib"):
        file = prefix / relative
        if not file.is_file():
            raise RuntimeError(f"incomplete gettext provider: missing {file}")
        actual = file.resolve()
        if not actual.is_relative_to(prefix):
            raise RuntimeError(f"gettext provider file escapes prefix: {file}")
        metadata = actual.stat()
        files[relative] = {"path": str(actual), "size": metadata.st_size,
                           "mtime_ns": metadata.st_mtime_ns}
    return {"prefix": str(prefix), "files": files}


def wrap_mode(allow_download):
    return "default" if allow_download else "nodownload"


@contextmanager
def cache_lock(work):
    """Serialize writers for one cache identity without deleting the lock."""
    lock = work.parent / (work.name + ".lock")
    fd = os.open(lock, os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW | os.O_NONBLOCK,
                 0o600)
    try:
        if not stat.S_ISREG(os.fstat(fd).st_mode):
            raise RuntimeError(f"GLib cache lock is not a regular file: {lock}")
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError as exc:
            raise RuntimeError(
                f"GLib cache is already being prepared: {work}"
            ) from exc
        yield
    finally:
        os.close(fd)


@contextmanager
def glib_sccache_environment(mode):
    """Apply request-level cache controls to this bootstrap process only."""
    if mode not in ("inherit", "normal", "recache", "no-cache", "bypass"):
        raise RuntimeError(
            "WHP_GLIB_SCCACHE_MODE must be inherit, normal, recache, "
            "no-cache, or bypass")
    if mode == "inherit":
        yield
        return
    controls = ("SCCACHE_RECACHE", "SCCACHE_NO_CACHE")
    previous = {key: os.environ.get(key) for key in controls}
    try:
        for key in controls:
            os.environ.pop(key, None)
        if mode == "recache":
            os.environ["SCCACHE_RECACHE"] = "1"
        elif mode == "no-cache":
            os.environ["SCCACHE_NO_CACHE"] = "1"
        yield
    finally:
        for key, value in previous.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value


def glib_c_compiler(cc, mode, *, language="C"):
    """Select a managed compiler without changing its flags."""
    wrapped = Path(cc[0]).name == "sccache"
    if mode in ("recache", "no-cache") and not wrapped:
        raise RuntimeError(f"WHP_GLIB_SCCACHE_MODE={mode} requires sccache")
    if mode == "bypass" and wrapped:
        if len(cc) < 2:
            raise RuntimeError(f"sccache command lacks its {language} compiler")
        compiler = shutil.which(cc[1])
        if not compiler:
            raise RuntimeError(f"compiler unavailable behind cache: {cc[1]}")
        return [str(Path(compiler).absolute()), *cc[2:]]
    if mode == "bypass" and Path(cc[0]).name == "ccache":
        raise RuntimeError("GLib sccache bypass does not support ccache")
    return cc


def bootstrap(args):
    mode = os.environ.get("WHP_GLIB_SCCACHE_MODE", "inherit")
    with glib_sccache_environment(mode):
        return bootstrap_with_cache_mode(args, mode)


# Restrict normalization to standalone, well-defined driver options. Do not
# deduplicate include directories, libraries, warning flags or forwarded options.
GLIB_DRIVER_SELECTORS = ("-arch", "-isysroot", "-target", "--target",
                         "--sysroot", "-mmacosx-version-min", "-mtune",
                         "-mcpu", "-march")
GLIB_DRIVER_OPERANDS = {
    "-Xclang", "-Xlinker", "-Xassembler", "-Xpreprocessor", "-mllvm",
    "-I", "-L", "-F", "-isystem", "-iquote", "-idirafter", "-iframework",
    "-include", "-include-pch", "-include-pth", "-imacros", "-D", "-U", "-B", "-o", "-x", "-MF", "-MT",
    "-MQ", "-dependency-file", "-fmodule-file", "-resource-dir",
    "-gcc-toolchain", "--gcc-toolchain", "-fuse-ld", "--ld-path",
}
GLIB_OPT_FLAG = re.compile(r"^-O(?:[0-3]|g|s|z|fast)?$")


def glib_driver_options(flags):
    """Yield driver option spans without interpreting forwarded operands."""
    i = 0
    while i < len(flags):
        flag = flags[i]
        end = i + 1
        key = value = None
        if flag == "--":
            yield flags[i:], None, None
            return
        if flag in GLIB_DRIVER_SELECTORS or flag in GLIB_DRIVER_OPERANDS:
            if end == len(flags):
                raise RuntimeError(f"managed GLib: missing operand for {flag}")
            end += 1
            if flag in GLIB_DRIVER_SELECTORS:
                key, value = flag, flags[i + 1]
        elif "=" in flag and flag.split("=", 1)[0] in GLIB_DRIVER_SELECTORS:
            key, value = flag.split("=", 1)
        elif GLIB_OPT_FLAG.fullmatch(flag):
            key, value = "optimization", "-O1" if flag == "-O" else flag
        if key == "--target":
            key = "-target"
        yield flags[i:end], key, value
        i = end


GLIB_LTO_FLAGS = {
    "-flto", "-fno-lto", "-ffat-lto-objects", "-fno-fat-lto-objects",
    "-object_path_lto", "-cache_path_lto", "-lto_library",
    "-prune_interval_lto", "-prune_after_lto", "-max_relative_cache_size_lto",
    "-flto-codegen-only",
}


def reject_glib_lto_flags(flags, label):
    """Keep the managed dependency's ISA flags, but not consumer LTO options."""
    for tokens, _, _ in glib_driver_options(flags):
        flag = tokens[0]
        if flag == "--":
            break
        if flag in ("-Xlinker", "-Xclang"):
            candidates = tokens[1:]
        elif flag.startswith(("-Xlinker=", "-Xclang=")):
            candidates = [flag.split("=", 1)[1]]
        elif flag.startswith("-Wl,"):
            candidates = flag[4:].split(",")
        else:
            candidates = [flag]
        for candidate in candidates:
            option = candidate.split("=", 1)[0]
            if (option in GLIB_LTO_FLAGS or
                    option.startswith(("-flto-", "-fno-lto-", "--lto-", "--thinlto-"))):
                raise RuntimeError(
                    f"managed GLib: {label} contains LTO option {candidate!r}; "
                    "use QEMU_HOST_LTO for QEMU or configure LTO in a "
                    "separate GLib build")


GLIB_EXTERNAL_PCH_FLAGS = {
    "-include-pch", "-include-pth", "-emit-pch", "-fpch-preprocess",
}


def reject_glib_pch_flags(flags, label):
    # A precompiled header belongs to its original compiler, language and
    # configuration. GLib's mixed-language probes cannot share caller PCHs.
    for tokens, _, _ in glib_driver_options(flags):
        flag = tokens[0]
        if flag == "--":
            break
        if flag == "-Xclang":
            candidate = tokens[1]
        elif flag.startswith("-Xclang="):
            candidate = flag.split("=", 1)[1]
        elif flag == "-include" and tokens[1].endswith((".pch", ".gch", ".pth")):
            candidate = "-include-pch"
        else:
            candidate = flag
        if candidate.split("=", 1)[0] in GLIB_EXTERNAL_PCH_FLAGS:
            raise RuntimeError(
                f"managed GLib: {label} contains PCH option "
                f"{' '.join(tokens)!r}; remove precompiled-header flags "
                "from the shared toolchain or use a separate GLib build")


def reject_glib_build_flags(flags, label):
    reject_glib_lto_flags(flags, label)
    reject_glib_pch_flags(flags, label)


def glib_build_flags(cc, cflags, ldflags, setting):
    """Give Meson a single optimization policy and reject conflicting selectors."""
    levels = {"0", "1", "2", "3", "g"}
    if setting != "inherit" and setting not in levels:
        raise RuntimeError("WHP_GLIB_OPTIMIZATION must be inherit, 0, 1, 2, 3, or g")
    seen = {}
    optimizations = set()
    for label, flags in (("compiler command", cc), ("CFLAGS/CPPFLAGS", cflags),
                         ("LDFLAGS", ldflags)):
        for _, key, value in glib_driver_options(flags):
            if key == "optimization":
                if setting != "inherit" and label == "CFLAGS/CPPFLAGS":
                    continue
                optimizations.add(value)
            elif key is not None:
                previous = seen.setdefault(key, value)
                if previous != value:
                    raise RuntimeError(
                        f"managed GLib: conflicting {key} values: "
                        f"{previous!r} and {value!r} ({label})")
    if len(optimizations) > 1:
        raise RuntimeError("managed GLib: conflicting optimization flags: "
                           + ", ".join(sorted(optimizations)))
    external_opt = next(iter(optimizations), None)
    if setting != "inherit" and external_opt not in (None, "-O" + setting):
        raise RuntimeError("managed GLib: compiler command or LDFLAGS conflicts "
                           "with WHP_GLIB_OPTIMIZATION")
    # Keep unusual explicit optimization flags (e.g. -Os and -Oz) exactly as
    # supplied, since Meson's size level is compiler-dependent.
    option = None
    if setting != "inherit":
        option = setting
    elif external_opt:
        level = external_opt[2:]
        option = level if level in levels else "plain"

    normalized = []
    emitted = {key for _, key, _ in glib_driver_options(cc)
               if key == "-arch"}
    for tokens, key, value in glib_driver_options(cflags):
        if key == "-arch":
            if key in emitted:
                continue
            emitted.add(key)
        if key == "optimization" and option in levels:
            continue
        normalized.extend(tokens)
    return normalized, option


def objc_inherited_c_flags(cflags):
    """Reuse shared C driver options without forcing the C input dialect."""
    for tokens, _, _ in glib_driver_options(cflags):
        flag = tokens[0]
        if flag in ("-ansi", "-x", "-xc", "-xc-header", "-xcpp-output",
                    "-xnone") or flag.startswith(("-std=", "--std=")):
            continue
        yield from tokens


def darwin_objc(cc, cflags, ldflags, cache_mode="inherit"):
    """Use the selected C driver/SDK for GLib's Objective-C framework checks."""
    if platform.system() != "Darwin":
        return None, []
    explicit = os.environ.get("OBJC", "")
    objc = command(explicit) if explicit else list(objc_inherited_c_flags(cc))
    if explicit and cache_mode == "bypass":
        objc = glib_c_compiler(objc, cache_mode, language="Objective-C")
    flags = [*objc_inherited_c_flags(cflags),
             *shlex.split(os.environ.get("OBJCFLAGS", ""))]
    # A separate Objective-C command still needs the architecture and SDK
    # selectors embedded in the C driver command (not just its CFLAGS).
    selectors = {}
    for tokens, key, value in glib_driver_options([*cc, *cflags, *ldflags]):
        if key is not None and key != "optimization":
            selectors[key] = (tokens, value)
    selected = {}
    for _, key, value in glib_driver_options([*objc, *flags]):
        if key is None or key == "optimization":
            continue
        if (key in selectors and selectors[key][1] != value or
                key in selected and selected[key] != value):
            raise RuntimeError(f"managed GLib: conflicting Objective-C {key}: {value!r}")
        selected[key] = value
    # Only inherit compile-time selectors here; link-only options stay in
    # LDFLAGS. If the C command already contains them, do not duplicate them.
    for tokens, key, value in glib_driver_options([*cc, *cflags]):
        if key is not None and key != "optimization":
            if key not in selected:
                flags = [*tokens, *flags]
                selected[key] = value
    return objc, flags


def bootstrap_with_cache_mode(args, cache_mode):
    if platform.system() not in ("Linux", "Darwin"):
        raise RuntimeError("managed GLib supports native Linux and macOS")
    cc = glib_c_compiler(command(args.cc), cache_mode)
    ar = command(args.ar)
    if cache_mode != "inherit":
        print(f"WHP GLib: sccache request mode: {cache_mode}",
              file=sys.stderr)
    pc = command(args.pkg_config)
    cflags = shlex.split(args.cflags) + shlex.split(os.environ.get("CPPFLAGS", ""))
    ldflags = shlex.split(args.ldflags)
    for label, flags in (("C compiler command", cc[1:]),
                         ("CFLAGS/CPPFLAGS", cflags), ("LDFLAGS", ldflags)):
        reject_glib_build_flags(flags, label)
    consumer_cflags = cflags + shlex.split(args.consumer_cflags)
    consumer_ldflags = ldflags + shlex.split(args.consumer_ldflags)
    test_setting = os.environ.get("WHP_GLIB_TESTS", "0")
    if test_setting not in ("0", "1"):
        raise RuntimeError("WHP_GLIB_TESTS must be 0 or 1")
    run_tests = test_setting == "1"
    if run_tests and args.mode != "1":
        raise RuntimeError("WHP_GLIB_TESTS=1 requires BOOTSTRAP_GLIB=1")
    profile = tuple("-Dtests=true" if run_tests and arg == "-Dtests=false"
                    else arg for arg in MESON_PROFILE)
    if requires_arm64e():
        profile += ("-Dwhp_require_arm64e=true",)
    if args.mode == "auto":
        try:
            probe(pc, cc, consumer_cflags, consumer_ldflags)
        except (OSError, RuntimeError, subprocess.CalledProcessError) as exc:
            if is_signal_failure(exc):
                raise
            print("WHP GLib: installed provider failed native probe; "
                  f"trying pinned fork: {describe_failure(exc)}", file=sys.stderr)
        else:
            print("WHP GLib: installed provider is usable", file=sys.stderr)
            return None

    cflags, optimization = glib_build_flags(
        cc, cflags, ldflags, os.environ.get("WHP_GLIB_OPTIMIZATION", "inherit"))
    if optimization is not None:
        profile += ("-Doptimization=" + optimization,)
        print(f"WHP GLib: Meson optimization level: {optimization}", file=sys.stderr)

    objc, objc_flags = darwin_objc(cc, cflags, ldflags, cache_mode)
    # Meson may discover these optional compilers from its environment.
    reject_glib_build_flags(shlex.split(os.environ.get("CXX", ""))[1:], "CXX")
    reject_glib_build_flags(shlex.split(os.environ.get("CXXFLAGS", "")), "CXXFLAGS")
    if objc:
        reject_glib_build_flags(objc[1:], "Objective-C compiler command")
        reject_glib_build_flags(objc_flags, "Objective-C flags")
        reject_glib_build_flags(shlex.split(os.environ.get("OBJCXX", ""))[1:], "OBJCXX")
        reject_glib_build_flags(shlex.split(os.environ.get("OBJCXXFLAGS", "")), "OBJCXXFLAGS")
    # GLib also probes an optional C++ compiler. Strip its explicit launcher
    # in bypass mode without replacing Meson's discovery on other builds.
    cxx = None
    explicit_cxx = os.environ.get("CXX", "")
    if cache_mode == "bypass" and explicit_cxx:
        cxx = glib_c_compiler(command(explicit_cxx), cache_mode, language="C++")
        validate_managed_flags(cxx[1:], "C++ compiler command")
    if objc:
        validate_managed_flags(objc[1:], "Objective-C compiler command")
        validate_managed_flags(objc_flags, "Objective-C flags")
    validate_managed_flags(cc[1:], "compiler command")
    validate_managed_flags(consumer_cflags, "CFLAGS/CPPFLAGS/extra CFLAGS")
    validate_managed_flags(consumer_ldflags, "LDFLAGS/extra LDFLAGS")
    for key in SEARCH_ENV:
        validate_managed_flags(os.environ.get(key, "").split(os.pathsep), key)

    meson, ninja = command(args.meson), command(args.ninja)
    git = command(os.environ.get("GIT", "git"))
    source, revision = pinned_source(ROOT, "toolchains/glib", git,
                                     args.allow_source_init)
    _, gvdb = pinned_source(source, "subprojects/gvdb", git,
                            args.allow_source_init)
    inputs = dependency_inputs(pc)
    artifact_zlib = os.environ.get("WHP_ZLIB_PREFIX", "")
    verify_artifact_zlib(inputs, artifact_zlib)
    gettext = gettext_provider()
    if gettext:
        profile += ("-Dwhp_gettext_prefix=" + gettext["prefix"],)
        print(f"WHP GLib: selected gettext runtime at {gettext['prefix']}",
              file=sys.stderr)
    root = Path(args.build_dir).resolve()
    dep_root = dependency_root(root, args.install_prefix)
    identity = {
        **dependency_location_identity(root, dep_root, args.install_prefix),
        "schema": 11, "gettext": gettext, "source": str(source), "glib": revision, "gvdb": gvdb,
        "host": [platform.system(), platform.machine()],
        "tools": [tool_identity(tool)
                  for tool in (cc, ar, pc, meson, ninja, [sys.executable]) +
                  ((objc,) if objc else ()) + ((cxx,) if cxx else ())],
        "compiler_targets": {
            "c": compiler_target_identity(cc, cflags),
            "objc": compiler_target_identity(objc, objc_flags) if objc else None,
        },
        "objc_flags": objc_flags,
        "python": {"version": sys.version, "base_prefix": sys.base_prefix,
                   "prefix": sys.prefix},
        "cflags": cflags, "ldflags": ldflags,
        # Consumer-only flags are validated on every reuse, but are not
        # passed to Meson when building GLib. Do not key artifacts on them.
        "environment": {key: os.environ.get(key, "") for key in (
            "SDKROOT", "DEVELOPER_DIR", "MACOS_SDK_VERSION", "MACOS_SDK_VERSION_RAW", "MACOS_SDK_BUILD_VERSION", "MACOSX_DEPLOYMENT_TARGET",
            "PKG_CONFIG_PATH", "PKG_CONFIG_LIBDIR", "PKG_CONFIG_SYSROOT_DIR",
            "CC_LD", "CXX", "CXXFLAGS", "CXX_LD", "OBJC", "OBJCFLAGS", "OBJC_LD",
            "OBJCXX", "OBJCXXFLAGS", "PATH", *SEARCH_ENV)},
        "inputs": inputs,
        "artifact_zlib": artifact_zlib_identity(artifact_zlib),
        # Download permission is not a library ABI input. Online and offline
        # runs can reuse an identical validated installation.
        "profile": list(profile),
    }
    manifest = json.dumps(identity, sort_keys=True, indent=2) + "\n"
    key = hashlib.sha256(manifest.encode()).hexdigest()[:24]
    prefix = dep_root if args.install_prefix else dep_root / "glib" / key
    work = root / "bootstrap/glib" / key
    for directory in (prefix, work):
        if directory.resolve() != directory:
            raise RuntimeError(f"refusing symlinked GLib build path: {directory}")
    work.parent.mkdir(parents=True, exist_ok=True)
    with dependency_install_lock(work, prefix, root, args.install_prefix):
        if args.install_prefix:
            claim_runtime_provider(prefix, "glib", MODULES)
        # Retain the exact identity even if setup or compilation fails.
        # Keep it outside the Meson build directory, which may not exist yet.
        record_cache_identity(work, manifest)
        return prepare_cache(args, source, revision, manifest, prefix, work,
                             cc, ar, pc, meson, ninja, cflags, ldflags,
                             consumer_cflags, consumer_ldflags, profile,
                             run_tests, objc, objc_flags, cxx=cxx)


def dependency_root(build_root, install_prefix=""):
    """Return the private dependency root without creating directories."""
    if not install_prefix:
        return build_root / "deps"
    prefix = Path(install_prefix)
    if not prefix.is_absolute() or prefix == Path("/") or prefix.resolve() != prefix:
        raise RuntimeError("managed runtime prefix must be an absolute, non-symlink path other than /")
    if os.environ.get("DESTDIR"):
        raise RuntimeError("managed runtime prefix does not support DESTDIR staging")
    for name in ("bin", "lib", "lib/pkgconfig", "include", "share", "libexec", "etc"):
        directory = prefix / name
        if directory.resolve() != directory:
            raise RuntimeError(f"refusing symlinked installation directory: {directory}")
    return prefix


def dependency_location_identity(build_root, dep_root, install_prefix):
    # Keep the default GLib cache key unchanged. In the opt-in layout,
    # bind the key to its work tree; the prefix itself has a shared lock.
    if not install_prefix:
        return {}
    return {"dependency_root": str(dep_root), "build_root": str(build_root)}


@contextmanager
def dependency_install_lock(work, prefix, build_root, install_prefix):
    """Serialize the normal-prefix installs across providers and cache keys."""
    with cache_lock(work):
        if not install_prefix:
            yield
            return
        prefix.mkdir(parents=True, exist_ok=True)
        state = runtime_prefix_state_dir(prefix)
        try:
            state.mkdir(parents=True, exist_ok=True)
        except OSError as exc:
            fallback = state != prefix and exc.errno in (errno.EACCES, errno.EPERM, errno.EROFS)
            if fallback:
                try:
                    state.lstat()
                except FileNotFoundError:
                    pass
                except OSError:
                    # Inaccessible state is not proof that no owner exists.
                    fallback = False
                else:
                    fallback = False
            # Keep the original failed path (which may be a parent) and
            # errno visible through the provider's top-level error handler.
            failed_path = exc.filename or state
            reason = errno.errorcode.get(exc.errno, str(exc.errno))
            detail = f"{failed_path}: {exc.strerror or exc} ({reason})"
            if not fallback:
                hint = (
                    "; use a prefix with a writable parent/state directory "
                    "or disable WHP_BOOTSTRAP_RUNTIME_PREFIX"
                    if exc.errno in (errno.EACCES, errno.EPERM, errno.EROFS)
                    else ""
                )
                raise RuntimeError(
                    f"cannot create shared runtime state at {state}: {detail}{hint}"
                ) from exc
            print(f"WHP runtime: cannot create shared state ({detail}); "
                  f"keeping shared state in {prefix}", file=sys.stderr)
            # Creating the legacy lock makes this location sticky. The check
            # under that lock still rejects an external directory appearing
            # concurrently, so we never install under both lock layouts.
            state = prefix
        owner = state / RUNTIME_OWNER_MARKER
        with cache_lock(owner):
            if runtime_prefix_state_dir(prefix) != state:
                raise RuntimeError(f"managed runtime state changed while locking {prefix}")
            record = owner.with_name(owner.name + ".identity.json")
            if record.exists() or record.is_symlink():
                validate_runtime_owner(prefix, build_root)
            else:
                claim = next(state.glob(".whp-runtime-*.identity.json"), None)
                if claim is not None:
                    raise RuntimeError(
                        f"missing managed runtime prefix identity: {record}; "
                        f"existing provider claim: {claim}. "
                        "Restore the original owner record or choose a fresh prefix."
                    )
                manifest = json.dumps({"build_root": str(build_root.resolve())},
                                      sort_keys=True) + "\n"
                record_cache_identity(owner, manifest, kind="managed runtime prefix")
            yield


def claim_runtime_provider(prefix, provider, modules):
    # A dedicated QEMU prefix may be upgraded by its owning build tree.
    # Refuse to take over an existing, independently installed provider.
    claim = runtime_prefix_state_dir(prefix) / (".whp-runtime-" + provider)
    record = claim.with_name(claim.name + ".identity.json")
    claimed = record.exists() or record.is_symlink()
    for module in modules:
        pc = prefix / "lib/pkgconfig" / (module + ".pc")
        try:
            info = pc.lstat()
        except FileNotFoundError:
            continue
        if not claimed:
            raise RuntimeError(f"refusing to overwrite unmanaged provider: {pc}")
        # A provider claim authorizes replacing its regular metadata, not
        # writing through aliases or treating a directory as a .pc file.
        if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
            raise RuntimeError(
                f"unsafe managed pkg-config entry: {pc}; "
                "expected a regular file with no other hard links"
            )
    record_cache_identity(claim, json.dumps({"provider": provider}) + "\n",
                          kind=f"managed {provider} provider")


def selected_glib_prefix(dep_root, glib_prefix, install_prefix):
    if install_prefix:
        return glib_prefix == dep_root
    return glib_prefix.parent == dep_root / "glib"


def record_cache_identity(work, manifest, *, kind="GLib cache", hint=""):
    record = work.parent / (work.name + ".identity.json")
    if record.is_symlink():
        raise RuntimeError(f"refusing symlinked {kind} identity: {record}{hint}")
    if record.exists():
        # Compare the serialized record so invalid UTF-8 is reported as an
        # ownership mismatch, not as an uncaught decoder exception.
        if not record.is_file() or record.read_bytes() != manifest.encode("utf-8"):
            raise RuntimeError(f"{kind} identity mismatch: {record}{hint}")
        return
    with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8",
                                     dir=work.parent, delete=False) as stamp:
        stamp.write(manifest)
        temporary = Path(stamp.name)
    try:
        temporary.replace(record)
    finally:
        temporary.unlink(missing_ok=True)


def prepare_cache(args, source, revision, manifest, prefix, work, cc, ar, pc,
                  meson, ninja, cflags, ldflags, consumer_cflags,
                  consumer_ldflags, profile, run_tests, objc, objc_flags, *, cxx=None):
    marker = prefix / ".whp-glib-bootstrap"
    if marker.is_symlink():
        raise RuntimeError(f"refusing symlinked GLib marker: {marker}")
    if marker.is_file() and marker.read_text(encoding="utf-8") == manifest:
        try:
            probe(pc, cc, consumer_cflags, consumer_ldflags, prefix)
        except (OSError, RuntimeError, subprocess.CalledProcessError) as exc:
            if is_signal_failure(exc):
                raise
            print("WHP GLib: cached installation failed validation; "
                  f"repairing the existing build: {describe_failure(exc)}",
                  file=sys.stderr)
            marker.unlink()
        else:
            print(f"WHP GLib: reusing {revision[:12]} at {prefix}", file=sys.stderr)
            return prefix

    prefix.mkdir(parents=True, exist_ok=True)
    native = work.parent / (work.name + ".ini")
    if native.is_symlink():
        raise RuntimeError(f"refusing symlinked native file: {native}")
    native.write_text(
        "[binaries]\nc = " + machine_array(cc) +
        "\nar = " + machine_array(ar) +
        "\npython = " + machine_array([sys.executable]) +
        "\npkg-config = " + machine_array(pc) +
        ("\nobjc = " + machine_array(objc) if objc else "") +
        ("\ncpp = " + machine_array(cxx) if cxx else "") +
        "\n[built-in options]\nc_args = " + machine_array(cflags) +
        "\nc_link_args = " + machine_array(cflags + ldflags) +
        ("\nobjc_args = " + machine_array(objc_flags) +
         "\nobjc_link_args = " + machine_array(objc_flags + ldflags)
         if objc else "") + "\n",
        encoding="utf-8",
    )
    env = pc_environment()
    for key in ("CC", "AR", "CFLAGS", "CPPFLAGS", "LDFLAGS", "DESTDIR"):
        env.pop(key, None)
    if cxx:
        env.pop("CXX", None)
    if objc:
        env.pop("OBJC", None)
        env.pop("OBJCFLAGS", None)
        if not env.get("OBJC_LD") and env.get("CC_LD"):
            env["OBJC_LD"] = env["CC_LD"]
    if len(ninja) != 1:
        raise RuntimeError("Ninja must name one executable")
    env["NINJA"] = ninja[0]
    setup = [*meson, "setup"]
    if (work / "meson-private/coredata.dat").is_file():
        setup.append("--reconfigure")
    mode = wrap_mode(args.allow_download)
    print(f"WHP GLib: building {revision[:12]} -> {prefix} "
          f"(wrap-mode={mode})", file=sys.stderr)
    run([*setup, str(work), str(source), "--native-file", str(native),
         "--prefix", str(prefix), "--libdir", "lib", "--bindir", "bin",
         f"--wrap-mode={mode}", *profile], env=env, capture=False)
    jobs = max(1, int(os.environ.get("JOBS") or min(os.cpu_count() or 1, 8)))
    run([*ninja, "-C", str(work), "-j", str(jobs)], env=env, capture=False)
    if run_tests:
        run([*meson, "test", "-C", str(work), "--no-rebuild",
             "--print-errorlogs", "--num-processes", str(jobs),
             "atomic", "thread", "convert", "regex", "closure", "signals"],
             env=env, capture=False)
    if args.install_prefix:
        marker.unlink(missing_ok=True)
    run([*meson, "install", "-C", str(work), "--no-rebuild"],
        env=env, capture=False)
    probe(pc, cc, consumer_cflags, consumer_ldflags, prefix)
    with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8",
                                     dir=prefix, delete=False) as stamp:
        stamp.write(manifest)
        temp_marker = Path(stamp.name)
    try:
        temp_marker.replace(marker)
    finally:
        temp_marker.unlink(missing_ok=True)
    return prefix


def main():
    # The outer configuration cache uses the same provider identity as
    # the managed build. No dependency build or source checkout is needed.
    if len(sys.argv) == 3 and sys.argv[1] == "--dependency-inputs":
        try:
            inputs = dependency_inputs(command(shlex.quote(sys.argv[2])),
                                       report_missing=False)
            print(json.dumps(inputs, sort_keys=True))
        except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as exc:
            print(f"error: WHP GLib dependency discovery failed: {describe_failure(exc)}",
                  file=sys.stderr)
            return 1
        return 0
    if sys.argv[1:] == ["--gettext-identity"]:
        try:
            print(json.dumps(gettext_provider(), sort_keys=True))
        except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as exc:
            print(f"error: WHP GLib gettext discovery failed: {describe_failure(exc)}",
                  file=sys.stderr)
            return 1
        return 0
    if sys.argv[1:] == ["--artifact-zlib-identity"]:
        try:
            print(json.dumps(artifact_zlib_identity(
                os.environ.get("WHP_ZLIB_PREFIX", "")), sort_keys=True))
        except (OSError, RuntimeError) as exc:
            print(f"error: WHP GLib artifact zlib discovery failed: {exc}",
                  file=sys.stderr)
            return 1
        return 0
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--install-prefix", default="", help="opt-in final private dependency root")
    parser.add_argument("--mode", required=True, choices=("auto", "1"))
    parser.add_argument("--allow-source-init", action="store_true",
                        help="initialize missing pinned GLib/GVDB sources")
    parser.add_argument("--allow-download", action="store_true",
                        help="allow Meson to fetch missing pinned wrap dependencies")
    for name in ("meson", "ninja", "cc", "ar", "pkg-config"):
        parser.add_argument("--" + name, required=True)
    parser.add_argument("--cflags", default="")
    parser.add_argument("--ldflags", default="")
    parser.add_argument("--consumer-cflags", default="")
    parser.add_argument("--consumer-ldflags", default="")
    try:
        prefix = bootstrap(parser.parse_args())
    except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as exc:
        print(f"error: WHP GLib bootstrap failed: {describe_failure(exc)}",
              file=sys.stderr)
        if isinstance(exc, subprocess.CalledProcessError) and exc.stderr:
            print(exc.stderr.strip(), file=sys.stderr)
        return 1
    if prefix:
        print(prefix)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
