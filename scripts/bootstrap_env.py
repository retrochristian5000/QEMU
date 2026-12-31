#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Sanitize child environments for QEMU's native host-tool bootstraps."""

from __future__ import annotations

import json
import hashlib
import os
import pathlib
import platform
import subprocess
import re
import shlex
import shutil
import signal
import sys
import tempfile
from collections.abc import Mapping

def cache_absolute_path(value: str, environ: Mapping[str, str]) -> pathlib.Path:
    if value.startswith("~/"):
        home = environ.get("HOME") or environ.get("USERPROFILE")
        if not home:
            raise RuntimeError("HOME required for tilde cache path")
        value = str(pathlib.Path(home) / value[2:])
    if "\n" in value or "\r" in value:
        raise RuntimeError("cache directory contains a newline")
    path = pathlib.Path(value)
    if not path.is_absolute():
        raise RuntimeError(f"cache directory must be absolute: {value}")
    return path.resolve()


def user_cache_root(system: str, environ: Mapping[str, str] | None = None) -> pathlib.Path:
    """Same per-user root as whp_user_cache_root in shell-functions.sh."""
    if environ is None:
        environ = os.environ
    if environ.get("WHP_CACHE_ROOT"):
        value = environ["WHP_CACHE_ROOT"]
    elif environ.get("XDG_CACHE_HOME"):
        value = str(pathlib.Path(environ["XDG_CACHE_HOME"]) / "whp-qemu")
    elif environ.get("HOME"):
        home = pathlib.Path(environ["HOME"])
        relative = "Library/Caches/whp-qemu" if system == "Darwin" else ".cache/whp-qemu"
        value = str(home / relative)
    elif system == "Windows" and environ.get("USERPROFILE"):
        home = pathlib.Path(environ["USERPROFILE"])
        value = str(home / ".cache/whp-qemu")
    else:
        raise RuntimeError("select WHP_CACHE_ROOT when HOME and XDG_CACHE_HOME are unavailable")
    return cache_absolute_path(value, environ)


# Git -C is not sufficient when the caller exports repository overrides.
# Keep connection/authentication settings while clearing only the variables
# that would redirect Git away from the requested worktree and object store.
GIT_REPOSITORY_ENV = (
    "GIT_DIR", "GIT_WORK_TREE", "GIT_COMMON_DIR", "GIT_INDEX_FILE",
    "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES",
    "GIT_PREFIX", "GIT_NAMESPACE",
)


def clean_git_environment(source: Mapping[str, str]) -> dict[str, str]:
    """Retain transport/authentication but never inherit another Git checkout."""
    return {key: value for key, value in source.items()
            if key not in GIT_REPOSITORY_ENV and key != "GIT_EXEC_PATH"}


def reconcile_submodule(parent: pathlib.Path, relpath: pathlib.Path,
                        *, git: str = "git") -> str:
    """Initialize or fast-forward one submodule; never rewind local history.

    Return the *actual* checkout SHA, which may be newer than the parent's
    gitlink. Callers must use it for build/cache provenance, not the old pin.
    """
    parent = pathlib.Path(parent).resolve()
    relpath = pathlib.Path(relpath)
    if relpath.is_absolute() or ".." in relpath.parts or not relpath.parts:
        raise RuntimeError(f"invalid submodule path: {relpath}")
    target = parent / relpath
    if target.is_symlink():
        raise RuntimeError(f"refusing symlinked submodule: {relpath}")

    def run(repo: pathlib.Path, *args: str, check: bool = True):
        command = [git, "-C", str(repo), *map(str, args)]
        env = clean_git_environment(os.environ)
        result = subprocess.run(
            command, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, check=False, env=env,
        )
        if check and result.returncode:
            raise RuntimeError(
                f"Git {' '.join(map(str, args))} failed in {repo}: "
                f"{result.stderr.strip() or f'exit {result.returncode}'}"
            )
        return result

    entry = run(parent, "ls-tree", "HEAD", "--", str(relpath)).stdout.split()
    if len(entry) != 4 or entry[0] != "160000" or entry[1] != "commit":
        raise RuntimeError(f"missing gitlink for {relpath} in {parent}")
    pin = entry[2]

    if not (target / ".git").exists():
        run(parent, "submodule", "update", "--init", "--depth", "1",
            "--", str(relpath))
        current = run(target, "rev-parse", "--verify", "HEAD").stdout.strip()
        if current != pin:
            raise RuntimeError(f"new submodule {relpath} differs from pin {pin}")
        return current

    top = run(target, "rev-parse", "--show-toplevel").stdout.strip()
    # resolve() alone does not normalize case on case-insensitive APFS/HFS+.
    # samefile() compares device/inode identity and still rejects foreign trees.
    if not pathlib.Path(top).samefile(target):
        raise RuntimeError(
            f"submodule {relpath} has an unexpected worktree "
            f"(Git: {pathlib.Path(top).resolve()}; expected: {target.resolve()})"
        )
    current = run(target, "rev-parse", "--verify", "HEAD").stdout.strip()
    if current == pin:
        return current

    if run(target, "cat-file", "-e", pin + "^{commit}",
           check=False).returncode:
        # Fetch objects only. Do not switch branches or check out a revision.
        run(target, "fetch", "--no-tags", "--no-recurse-submodules",
            "origin", pin)

    def ancestor(older: str, newer: str) -> bool:
        result = run(target, "merge-base", "--is-ancestor", older, newer,
                     check=False)
        if result.returncode not in (0, 1):
            raise RuntimeError(
                f"cannot establish submodule ancestry for {relpath}: "
                f"{result.stderr.strip()}"
            )
        return result.returncode == 0

    if ancestor(pin, current):
        print(
            f"WHP submodule {relpath}: preserving newer {current[:12]} "
            f"(parent pin {pin[:12]})", file=sys.stderr,
        )
        return current
    behind = ancestor(current, pin)
    if not behind and run(target, "rev-parse", "--is-shallow-repository").stdout.strip() == "true":
        # Recover a depth-one descendant without ever moving HEAD or changing
        # source files. Bound network work for large Python/LLVM repositories.
        for depth in (64, 256, 1024):
            run(target, "fetch", f"--deepen={depth}", "--no-tags",
                "--no-recurse-submodules", "origin", current)
            if ancestor(pin, current):
                print(
                    f"WHP submodule {relpath}: preserving newer shallow "
                    f"{current[:12]} (parent pin {pin[:12]})",
                    file=sys.stderr,
                )
                return current
            if ancestor(current, pin):
                behind = True
                break
    if not behind:
        raise RuntimeError(
            f"submodule {relpath} diverges from pin or has incomplete history "
            f"({current[:12]} vs {pin[:12]}); refusing checkout "
            "(deepen Git history if shallow)"
        )
    dirty = run(target, "status", "--porcelain",
                "--untracked-files=all").stdout
    if dirty.strip():
        raise RuntimeError(
            f"submodule {relpath} has local changes; refusing checkout"
        )
    attached = run(target, "symbolic-ref", "--quiet", "--short", "HEAD",
                   check=False)
    if attached.returncode == 0:
        raise RuntimeError(
            f"submodule {relpath} is on branch {attached.stdout.strip()}; "
            "refusing checkout"
        )
    if attached.returncode != 1:
        raise RuntimeError(f"cannot inspect submodule {relpath} branch")
    run(parent, "submodule", "update", "--init", "--no-fetch",
        "--", str(relpath))
    advanced = run(target, "rev-parse", "--verify", "HEAD").stdout.strip()
    if advanced != pin:
        raise RuntimeError(
            f"submodule {relpath} did not fast-forward to {pin}"
        )
    return advanced


# Never erase the caller's environment. Preserve PATH, HOME, SDKROOT,
# DEVELOPER_DIR, CC_FOR_BUILD and WHP seed identities. Tool-specific
# executables are restored explicitly by each native bootstrap stage.
# Ignore local Perl startup/library injections and foreign Autotools data
# directory overrides. Each native bootstrap selects its own macro producer.
DROP = frozenset("""
BASH_ENV ENV POSIXLY_CORRECT ZDOTDIR SHELLOPTS BASHOPTS MAKEFLAGS MFLAGS GNUMAKEFLAGS MAKEFILES
MAKEOVERRIDES MAKELEVEL MAKE MAKE_CMD CC CXX CPP CXXCPP OBJC OBJCXX FC F77 F90
AR ARFLAGS AR_FLAGS AS LD NM RANLIB STRIP OBJCOPY OBJDUMP DLLTOOL
CC_LD CXX_LD OBJC_LD OBJCXX_LD FC_LD ASFLAGS ASMFLAGS ARCHFLAGS CROSS_COMPILE
CFLAGS CXXFLAGS CPPFLAGS LDFLAGS OBJCFLAGS OBJCXXFLAGS FCFLAGS FFLAGS LIBS
HOST_CC HOST_CXX HOST_CPP HOST_CFLAGS HOST_CXXFLAGS HOST_CPPFLAGS HOST_LDFLAGS
HOSTCFLAGS HOSTCPPFLAGS HOSTLDFLAGS CFLAGS_FOR_BUILD CXXFLAGS_FOR_BUILD
CPPFLAGS_FOR_BUILD LDFLAGS_FOR_BUILD
TARGET TARGET_ARCH TARGET_OS TARGET_ABI TARGET_VENDOR TARGET_TRIPLE TARGET_SYSROOT
TARGET_CC TARGET_CXX TARGET_CPP TARGET_LD TARGET_AR TARGET_RANLIB TARGET_STRIP
TARGET_CFLAGS TARGET_CXXFLAGS TARGET_CPPFLAGS TARGET_LDFLAGS
CC_FOR_TARGET CXX_FOR_TARGET CPP_FOR_TARGET LD_FOR_TARGET AR_FOR_TARGET
RANLIB_FOR_TARGET STRIP_FOR_TARGET PKG_CONFIG_FOR_TARGET CARGO_BUILD_TARGET
LIBRARY_PATH CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH OBJC_INCLUDE_PATH
PKG_CONFIG PKG_CONFIG_PATH PKG_CONFIG_LIBDIR PKG_CONFIG_SYSROOT_DIR
CMAKE_PREFIX_PATH CMAKE_LIBRARY_PATH CMAKE_INCLUDE_PATH
CONFIG_SITE CONFIG_CACHE CACHE_FILE ACLOCAL_PATH
GCC_COMPARE_DEBUG
GREP_OPTIONS SED_OPTIONS PKG_CONFIG_ALLOW_CROSS
M4PATH AC_MACRODIR autom4te_perllibdir trailer_m4 AUTOM4TE_NO_FATAL
AUTOMAKE_UNINSTALLED AUTOMAKE_LIBDIR ACLOCAL_AUTOMAKE_DIR
CMAKE_TOOLCHAIN_FILE CMAKE_SYSROOT CMAKE_FIND_ROOT_PATH
CMAKE_C_COMPILER_TARGET CMAKE_CXX_COMPILER_TARGET CMAKE_ASM_COMPILER_TARGET
CMAKE_OBJC_COMPILER_TARGET CMAKE_OBJCXX_COMPILER_TARGET
CMAKE_C_COMPILER_EXTERNAL_TOOLCHAIN CMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN
CMAKE_ASM_COMPILER_EXTERNAL_TOOLCHAIN
CMAKE_OSX_ARCHITECTURES CMAKE_OSX_SYSROOT CMAKE_OSX_DEPLOYMENT_TARGET
CMAKE_APPLE_SILICON_PROCESSOR
CMAKE_GENERATOR CMAKE_GENERATOR_PLATFORM CMAKE_GENERATOR_TOOLSET
CMAKE_GENERATOR_INSTANCE CMAKE_PROJECT_TOP_LEVEL_INCLUDES
CMAKE_PROJECT_INCLUDE CMAKE_PROJECT_INCLUDE_BEFORE CCC_OVERRIDE_OPTIONS
AUTOM4TE_CFG AUTOM4TE_CACHE WARNINGS M4 AUTOPOINT LIBTOOL LIBTOOLIZE
LIBTOOLIZE_OPTIONS _lt_pkgdatadir
build_alias host_alias target_alias
IPHONEOS_DEPLOYMENT_TARGET IPHONESIMULATOR_DEPLOYMENT_TARGET
TVOS_DEPLOYMENT_TARGET WATCHOS_DEPLOYMENT_TARGET XROS_DEPLOYMENT_TARGET
DRIVERKIT_DEPLOYMENT_TARGET PLATFORM_NAME EFFECTIVE_PLATFORM_NAME SDK_NAME
LD_LIBRARY_PATH LD_PRELOAD COMPILER_PATH GCC_EXEC_PREFIX
DYLD_LIBRARY_PATH DYLD_FALLBACK_LIBRARY_PATH
DYLD_INSERT_LIBRARIES ASAN_OPTIONS LSAN_OPTIONS UBSAN_OPTIONS
TSAN_OPTIONS MSAN_OPTIONS
PERL5LIB PERLLIB PERL5OPT PERL5DB PERL_LOCAL_LIB_ROOT PERL_MM_OPT PERL_MB_OPT
""".split())
DROP_PREFIXES = (
    "ac_cv_", "gl_cv_", "am_cv_", "gt_cv_", "lt_cv_", "make_cv_",
    "sed_cv_", "bash_cv_", "ac_env_", "CARGO_TARGET_",
)


# Libtool has public configure/runtime overrides and private generated
# variables. A native bootstrap must derive these from its own compiler,
# linker and platform, not inherit another project's generated settings.
# WHP_* seed identities remain independent of this namespace.
LIBTOOL_ENV_NAMES = frozenset((
    "LTCC", "LTCFLAGS", "LIBTOOL", "LIBTOOLIZE", "LIBTOOLIZE_OPTIONS",
))
LIBTOOL_ENV_PREFIXES = ("LT_", "_lt_", "lt_cv_")


def is_libtool_environment(name: str) -> bool:
    return name in LIBTOOL_ENV_NAMES or name.startswith(LIBTOOL_ENV_PREFIXES)


def clean_host_environment(source: Mapping[str, str]) -> dict[str, str]:
    env = {
        key: val for key, val in source.items()
        if key not in DROP and not key.startswith(DROP_PREFIXES)
        and not is_libtool_environment(key)
        and key not in GIT_REPOSITORY_ENV and key != "GIT_EXEC_PATH"
    }
    # Before LLVM is built, actual native configure/Make consumers need AR
    # and RANLIB, not just their *_FOR_BUILD aliases. Rebind only the exact
    # pair admitted by the managed Binutils producer, never target AR.
    if source.get("WHP_NATIVE_BINUTILS_EARLY") == "1":
        prefix = source.get("WHP_NATIVE_BINUTILS_PREFIX", "")
        if source.get("WHP_NATIVE_BINUTILS_ADMITTED") != "1" or not os.path.isabs(prefix):
            raise RuntimeError("native Binutils handoff is not admitted")
        for name in ("AR", "RANLIB"):
            expected = os.path.join(prefix, "bin", name.lower())
            if (source.get(name + "_FOR_BUILD") != expected
                    or not os.path.isfile(expected) or not os.access(expected, os.X_OK)):
                raise RuntimeError(f"admitted native Binutils {name} unavailable: {expected}")
            env[name] = expected
    return env


def bind_host_archive_tools(source: Mapping[str, str], env: dict[str, str], label: str) -> None:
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
                raise RuntimeError(f"{label} archive seed {name} changed: {path}")
        elif explicit:
            path = source.get(name + "_FOR_BUILD", "")
            path = shutil.which(path, path=env.get("PATH")) if path else None
        else:
            # A standalone helper has no launcher seed session.
            path = shutil.which(name.lower(), path=env.get("PATH"))
        if not path or not os.path.isfile(path) or not os.access(path, os.X_OK):
            raise RuntimeError(f"{label} archive tool {name} unavailable: {path}")
        env[name] = os.path.abspath(path)
    env["ARFLAGS"] = "cr"


def host_linker_identity(env: dict[str, str]) -> str:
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


def bind_host_linker(source: Mapping[str, str], env: dict[str, str], label: str) -> None:
    requested = source.get("LD_FOR_BUILD", "")
    if requested:
        path = shutil.which(requested, path=env.get("PATH"))
        if not path:
            raise RuntimeError(f"{label} selected build linker unavailable: {requested}")
        env["LD"] = os.path.abspath(path)


def host_linker_flag(env: dict[str, str], bridge: pathlib.Path, label: str) -> str:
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
        raise RuntimeError(f"{label} selected linker flag contains whitespace: {flag}")
    return flag


def select_host_config_shell(source: Mapping[str, str] | None = None) -> str:
    """Select the admitted shell, never the user's interactive SHELL.

    An explicit selection is an executable path/name, not a shell command.
    Retain the invocation name (a symlink named sh can select POSIX mode).
    Probe shell behavior rather than accepting a version banner or exit 0.
    """
    source = os.environ if source is None else source
    env = clean_host_environment(source)
    marker = "whp-config-shell-ok"
    probe = ('words="one two"; set -- $words; '
             'test "$#" = 2 && test "$1" = one && test "$2" = two && '
             'printf "%s\\n" ' + marker)

    def usable(requested: str) -> str | None:
        if "/" in requested or os.path.isabs(requested):
            candidate = os.path.abspath(requested)
        else:
            candidate = shutil.which(requested, path=source.get("PATH", os.defpath))
        if not candidate or not os.path.isfile(candidate) or not os.access(candidate, os.X_OK):
            return None
        candidate = os.path.abspath(candidate)
        try:
            result = subprocess.run(
                [candidate, "-c", probe], env=env, capture_output=True,
                text=True, check=False, timeout=probe_timeout())
        except (OSError, subprocess.TimeoutExpired):
            return None
        require_uninterrupted_probe(result, "configuration shell probe")
        return candidate if result.returncode == 0 and result.stdout == marker + "\n" else None

    for name in ("WHP_BUILD_BASH", "CONFIG_SHELL"):
        requested = source.get(name, "")
        if requested:
            result = usable(requested)
            if result:
                return result
            raise RuntimeError(f"{name} is not a usable POSIX configuration shell: {requested!r}")
    # Prefer available PATH shells over a fixed system directory. On macOS
    # an independently installed Bash may be newer than Apple's /bin/sh.
    # Other hosts prefer dash for configure when it is available. Probe each
    # PATH entry, so an earlier obsolete executable cannot hide a usable one.
    host = source.get("WHP_HOST_OS", platform.system()).lower()
    names = ("bash", "dash", "sh") if host in {"darwin", "macos"} else ("dash", "bash", "sh")
    for name in names:
        for directory in os.get_exec_path(source):
            candidate = os.path.abspath(os.path.join(directory, name))
            result = usable(candidate)
            if result:
                return result
    for candidate in ("/bin/sh", "/usr/bin/sh"):
        result = usable(candidate)
        if result:
            return result
    raise RuntimeError("no usable native POSIX configuration shell")


def bind_host_config_shell(env: dict[str, str], shell: str) -> None:
    """Use the same executable for configure re-entry and build recipes."""
    env["CONFIG_SHELL"] = shell
    env["SHELL"] = shell



# Native artifact builds retain dependency search paths and the selected
# tools, but must not inherit a foreign CMake toolchain or driver override.
NATIVE_CMAKE_TARGET_ENV = frozenset("""
CMAKE_TOOLCHAIN_FILE CMAKE_SYSROOT CMAKE_FIND_ROOT_PATH
CMAKE_C_COMPILER_TARGET CMAKE_CXX_COMPILER_TARGET CMAKE_ASM_COMPILER_TARGET
CMAKE_OBJC_COMPILER_TARGET CMAKE_OBJCXX_COMPILER_TARGET
CMAKE_C_COMPILER_EXTERNAL_TOOLCHAIN CMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN
CMAKE_ASM_COMPILER_EXTERNAL_TOOLCHAIN
CMAKE_OSX_ARCHITECTURES CMAKE_OSX_SYSROOT CMAKE_OSX_DEPLOYMENT_TARGET
CMAKE_APPLE_SILICON_PROCESSOR CMAKE_GENERATOR_PLATFORM CMAKE_GENERATOR_TOOLSET
CMAKE_PROJECT_TOP_LEVEL_INCLUDES CMAKE_PROJECT_INCLUDE CMAKE_PROJECT_INCLUDE_BEFORE
CCC_OVERRIDE_OPTIONS
""".split())


def native_cmake_environment(source: Mapping[str, str]) -> dict[str, str]:
    return {key: value for key, value in source.items()
            if key not in NATIVE_CMAKE_TARGET_ENV}


def darwin_bootstrap_arch() -> tuple[str, str]:
    """Select one explicit macOS ABI for managed C bootstrap providers."""
    arch = os.environ.get("WHP_MACOS_ARCH", "auto").strip()
    if arch == "auto":
        machine = platform.machine().lower()
        arch = {"arm64e": "arm64e", "arm64": "arm64", "aarch64": "arm64",
                "x86_64": "x86_64", "amd64": "x86_64"}.get(machine, machine)
    if arch not in ("arm64", "arm64e", "x86_64"):
        raise RuntimeError(f"unsupported macOS bootstrap architecture: {arch}")
    deployment = os.environ.get("MACOSX_DEPLOYMENT_TARGET", "")
    if not deployment:
        version = platform.mac_ver()[0]
        deployment = ".".join(version.split(".")[:2]) if version else "11.0"
    return arch, deployment


def darwin_target_flags(sdkroot: str, arch: str, deployment: str) -> list[str]:
    if not sdkroot:
        return []
    if arch != "arm64e":
        return ["-arch", arch, "-isysroot", sdkroot,
                "-mmacosx-version-min=" + deployment]
    spec = pathlib.Path(__file__).resolve().parents[1] / (
        "comspecs/arm64e-apple-macosx.spec")
    try:
        profile = json.loads(spec.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        raise RuntimeError(f"cannot read compiler specification {spec}: {exc}") from exc
    # A spec is data, not shell code or a GCC driver specs program.
    # Preserve the native ABI and runtime SDK/deployment substitutions.
    required = ["-arch", "arm64e", "-isysroot", "{SDKROOT}",
                "-mmacosx-version-min={MACOSX_DEPLOYMENT_TARGET}"]
    if (not isinstance(profile, dict) or profile.get("schema") != 1
            or profile.get("target") != "arm64e-apple-macosx"
            or profile.get("arguments") != required):
        raise RuntimeError(f"invalid native ARM64e compiler specification: {spec}")
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+){0,2}", deployment):
        raise RuntimeError(f"invalid ARM64e deployment version: {deployment}")
    values = {"SDKROOT": sdkroot, "MACOSX_DEPLOYMENT_TARGET": deployment}
    return [argument.format_map(values) for argument in profile["arguments"]]


# Probe timeouts only catch hangs. macOS checks a new or rebuilt executable
# before its first run, which can take several seconds, longer when many
# start at once; a probe of a freshly built tool must not fail on that.
PROBE_TIMEOUT_DEFAULT = 120


def probe_timeout():
    """Seconds allowed for a quick tool probe; WHP_PROBE_TIMEOUT overrides."""
    value = os.environ.get("WHP_PROBE_TIMEOUT", "")
    if not value:
        return PROBE_TIMEOUT_DEFAULT
    if not value.isdigit() or int(value) == 0:
        raise RuntimeError(
            f"WHP_PROBE_TIMEOUT must be a positive number of seconds: {value!r}")
    return int(value)


# Named rather than numbered: SIGBUS and SIGSYS differ between Linux and
# macOS, and on arm64 a trap instruction (__builtin_trap, a failed pointer
# authentication check) arrives as SIGTRAP rather than SIGILL.
CRASH_SIGNALS = frozenset(
    getattr(signal, name) for name in (
        "SIGSEGV", "SIGBUS", "SIGILL", "SIGTRAP", "SIGABRT", "SIGFPE", "SIGSYS",
        "SIGEMT")
    if hasattr(signal, name))


def wrapped_crash_signal(returncode):
    """Return the crash signal behind a shell or launcher status of 128 + N."""
    number = returncode - 128
    return signal.Signals(number) if number in CRASH_SIGNALS else None


# Do not call cancellation a compiler crash. A shell/launcher can encode
# either as 128 + signal; neither is evidence that an option is unsupported.
TERMINATION_SIGNALS = frozenset(
    getattr(signal, name) for name in (
        "SIGHUP", "SIGINT", "SIGQUIT", "SIGKILL", "SIGTERM",
        "SIGPIPE", "SIGXCPU", "SIGXFSZ")
    if hasattr(signal, name))


def wrapped_failure_signal(returncode):
    """Possible signal behind a launcher status, using host signal numbers."""
    number = returncode - 128
    if number in TERMINATION_SIGNALS:
        return signal.Signals(number)
    return wrapped_crash_signal(returncode)


def is_interrupted_status(returncode):
    return returncode < 0 or wrapped_failure_signal(returncode) is not None


def require_uninterrupted_probe(result, context):
    """Fail rather than silently dropping a flag or selecting another tool."""
    if not is_interrupted_status(result.returncode):
        return
    if result.returncode < 0:
        number = -result.returncode
        try:
            name = signal.Signals(number).name
        except ValueError:
            name = f"signal {number}"
        detail = f"terminated by {name}"
    else:
        name = wrapped_failure_signal(result.returncode).name
        detail = f"exit {result.returncode} (possible wrapped {name})"
    raise RuntimeError(f"{context}: {shlex.join(result.args)}: {detail}")


def compiler_target_identity(argv, flags=(), *, env=None):
    """Cache provenance, not an ABI admission test.

    Record the compiler's reported default and flag-selected triples without
    collapsing Darwin versions, ARM64e, ARM64EC or ILP32. GCC's -dumpmachine
    fallback reports its configured target, not necessarily the effective ABI.
    """
    env = os.environ.copy() if env is None else env
    argv, flags = list(argv), list(flags)
    executable = shutil.which(argv[0], path=env.get("PATH"))
    if not executable:
        raise RuntimeError(f"compiler unavailable: {argv[0]}")
    real = pathlib.Path(executable).resolve()
    info = real.stat()

    def query(extra):
        for option in ("-print-effective-triple", "-print-target-triple",
                       "-dumpmachine"):
            command = [*argv, *extra, option]
            try:
                result = subprocess.run(command, env=env, text=True,
                                        capture_output=True, timeout=probe_timeout(), check=False)
            except subprocess.TimeoutExpired as exc:
                raise RuntimeError(f"compiler target query timed out: {argv[0]}") from exc
            if is_interrupted_status(result.returncode):
                result.check_returncode()
            target = result.stdout.strip()
            if result.returncode == 0 and re.fullmatch(
                    r"[A-Za-z0-9_.+]+(?:-[A-Za-z0-9_.+]+)+", target):
                return {"query": option, "triple": target}
        return {"query": "unavailable", "triple": ""}

    default = query([])
    return {
        "argv": argv, "realpath": str(real),
        "file": [info.st_dev, info.st_ino, info.st_size,
                 info.st_mtime_ns, info.st_ctime_ns],
        "default": default,
        "selected": query(flags) if flags else default,
        "flags": flags,
        "environment": {key: env.get(key, "") for key in (
            "PATH", "HOME", "SDKROOT", "DEVELOPER_DIR",
            "MACOSX_DEPLOYMENT_TARGET", "CCC_OVERRIDE_OPTIONS",
            "CLANG_CONFIG_FILE_SYSTEM_DIR", "CLANG_CONFIG_FILE_USER_DIR",
            "COMPILER_PATH", "GCC_EXEC_PREFIX")},
    }


def compiler_target_marker(name, argv, flags=(), *, env=None):
    return name + "_TARGET_IDENTITY=" + json.dumps(
        compiler_target_identity(argv, flags, env=env), sort_keys=True) + "\n"


# Ordinary CFLAGS remain QEMU-owned. Each managed host bootstrap may opt in to
# these two independent pools; no global ABI, target, sanitizer or LTO options
# should ever be forwarded to a different project's configure or make.
_COMMON_CFLAG = re.compile(r"-O[0-3sgz]|-g[0-3]?|-pipe|-fPIC|-fpic")
_LOCAL_CFLAG = re.compile(r"-(?:W|f)[A-Za-z0-9_.,=+/-]+|-[DUI][^\s]+")
_FORBIDDEN_CFLAG = (
    "-flto", "-fno-lto", "-fsanitize", "-fno-sanitize",
    "-fprofile", "-fcoverage", "-fuse-ld", "-fplugin",
    "-fuse-linker-plugin", "-fno-use-linker-plugin",
    # A successful C link does not establish the safety of experimental
    # C++ ABI, codegen, interpreter, library or module options. Keep both
    # spellings and graduated aliases out of ordinary dependency flag pools.
    "-fexperimental-", "-fno-experimental-",
    "-fglobal-isel", "-fno-global-isel",
    "-fmodules-reduced-bmi", "-fno-modules-reduced-bmi",
    # Pointer authentication is part of the target ABI that -arch selects.
    # The fragment probe builds for the default arch, where these are
    # accepted, but in an arm64e tool -fno-ptrauth-calls hands libSystem
    # unsigned callbacks (atexit, qsort) that fail authentication.
    "-fptrauth-", "-fno-ptrauth-",
)


def select_bootstrap_cflags(
    repository: str, cc: str, source: Mapping[str, str] | None = None
) -> str:
    """Return supported, non-ABI-changing flags for one native C bootstrap.

    WHP_BOOTSTRAP_COMMON_CFLAGS applies only to consumers of this function.
    WHP_BOOTSTRAP_<REPOSITORY>_CFLAGS is a separate, explicit repository lane.
    Inherited CFLAGS, target flags, CPU architecture, LTO and sanitizers never
    participate. Unsupported individual options are reported and skipped.
    """
    if not re.fullmatch(r"[a-z][a-z0-9_]*", repository):
        raise ValueError(f"invalid bootstrap repository name: {repository}")
    if source is None:
        source = os.environ
    common = "WHP_BOOTSTRAP_COMMON_CFLAGS"
    local = f"WHP_BOOTSTRAP_{repository.upper()}_CFLAGS"
    requested: list[tuple[str, str]] = []
    for variable in (common, local):
        try:
            fragments = shlex.split(source.get(variable, ""))
        except ValueError as exc:
            raise ValueError(f"{variable} has invalid quoting: {exc}") from exc
        requested.extend((variable, fragment) for fragment in fragments)
    if not requested:
        return ""

    env = clean_host_environment(source)
    # The compiler identity was established separately by the native cc.sh
    # adapter; these probes must not consume the target CC or linker settings.
    env.pop("LD_PRELOAD", None)
    env.pop("COMPILER_PATH", None)
    env.pop("GCC_EXEC_PREFIX", None)
    selected: list[str] = []
    with tempfile.TemporaryDirectory(prefix="whp-bootstrap-cflags-") as name:
        directory = pathlib.Path(name)
        test = directory / "probe.c"
        output = directory / "probe"
        test.write_text(
            "#include <stddef.h>\n"
            "int main(void) { return sizeof(size_t) == 0; }\n",
            encoding="utf-8",
        )
        for variable, fragment in requested:
            is_common = variable == common
            structurally_safe = (
                not any(c.isspace() or c == "\0" for c in fragment)
                and not fragment.startswith(_FORBIDDEN_CFLAG)
                and (
                    bool(_COMMON_CFLAG.fullmatch(fragment))
                    if is_common else
                    bool(_COMMON_CFLAG.fullmatch(fragment) or
                         _LOCAL_CFLAG.fullmatch(fragment))
                )
                and not fragment.startswith(("-Wl,", "-Wa,", "-Wp,"))
            )
            if not structurally_safe:
                print(
                    f"WHP {repository}: ignoring nonportable {variable} "
                    f"fragment: {fragment!r}", file=sys.stderr,
                )
                continue
            # A previous successful probe must not mask a compile-only or
            # syntax-only flag that reports success without linking anything.
            output.unlink(missing_ok=True)
            probe = subprocess.run(
                [cc, *selected, fragment, str(test), "-o", str(output)],
                cwd=directory, env=env, text=True,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
            )
            require_uninterrupted_probe(probe, f"WHP {repository} flag probe {fragment!r}")
            diagnostics = (probe.stdout + probe.stderr).lower()
            if probe.returncode or not output.is_file() or (
                "unknown warning option" in diagnostics
                or "unrecognized command-line option" in diagnostics
            ):
                print(
                    f"WHP {repository}: compiler rejected {variable} "
                    f"fragment: {fragment!r}", file=sys.stderr,
                )
                continue
            selected.append(fragment)
    return " ".join(selected)



# Link flags are independent from compiler flags. Common choices are tightly
# limited to host-link features; local choices opt into linker hardening.
# Never inherit arbitrary -L/-l, rpaths, alternate linkers, -static/-shared,
# sysroots, deployment targets, architecture flags, sanitizers, or LTO.
_COMMON_LDFLAGS = frozenset(("-pthread", "-Wl,-z,relro"))
_LOCAL_LDFLAGS = _COMMON_LDFLAGS | frozenset((
    "-Wl,-z,now", "-Wl,-z,noexecstack",
    "-Wl,-dead_strip", "-Wl,-headerpad_max_install_names",
))


def select_bootstrap_ldflags(
    repository: str, cc: str, source: Mapping[str, str] | None = None,
    cflags: str = "",
) -> str:
    """Return native, runnable link flags from isolated bootstrap pools.

    Successful compiler exit is not sufficient: each cumulative flag set
    must link a fresh executable and run it on the build machine, including
    this repository's admitted CFLAGS.
    """
    if not re.fullmatch(r"[a-z][a-z0-9_]*", repository):
        raise ValueError(f"invalid bootstrap repository name: {repository}")
    if source is None:
        source = os.environ
    common = "WHP_BOOTSTRAP_COMMON_LDFLAGS"
    local = f"WHP_BOOTSTRAP_{repository.upper()}_LDFLAGS"
    requested: list[tuple[str, str]] = []
    for variable in (common, local):
        try:
            fragments = shlex.split(source.get(variable, ""))
        except ValueError as exc:
            raise ValueError(f"{variable} has invalid quoting: {exc}") from exc
        requested.extend((variable, fragment) for fragment in fragments)
    if not requested:
        return ""

    env = clean_host_environment(source)
    cflag_tokens = shlex.split(cflags)
    selected: list[str] = []
    with tempfile.TemporaryDirectory(prefix="whp-bootstrap-ldflags-") as name:
        directory = pathlib.Path(name)
        test = directory / "probe.c"
        output = directory / "probe"
        test.write_text(
            "#include <stddef.h>\n"
            "int main(void) { return sizeof(size_t) == 0; }\n",
            encoding="utf-8",
        )
        for variable, fragment in requested:
            allowed = _COMMON_LDFLAGS if variable == common else _LOCAL_LDFLAGS
            if fragment not in allowed:
                print(
                    f"WHP {repository}: ignoring unsafe {variable} "
                    f"fragment: {fragment!r}", file=sys.stderr,
                )
                continue
            if fragment in selected:
                continue
            output.unlink(missing_ok=True)
            probe = subprocess.run(
                [cc, *cflag_tokens, str(test), "-o", str(output),
                 *selected, fragment],
                cwd=directory, env=env, text=True,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
            )
            require_uninterrupted_probe(probe, f"WHP {repository} flag probe {fragment!r}")
            diagnostics = (probe.stdout + probe.stderr).lower()
            ignored = "warning:" in diagnostics and any(
                word in diagnostics for word in
                ("unknown", "unrecognized", "unsupported", "ignored", "unused")
            )
            if probe.returncode or ignored or not output.is_file():
                print(
                    f"WHP {repository}: linker rejected {variable} "
                    f"fragment: {fragment!r}", file=sys.stderr,
                )
                continue
            try:
                run = subprocess.run(
                    [str(output)], cwd=directory, env=env, check=False,
                    stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=probe_timeout(),
                )
                require_uninterrupted_probe(
                    run, f"WHP {repository} native link smoke test {fragment!r}")
                usable = run.returncode == 0
            except (OSError, subprocess.TimeoutExpired):
                usable = False
            if not usable:
                print(
                    f"WHP {repository}: native executable failed for "
                    f"{variable} fragment: {fragment!r}", file=sys.stderr,
                )
                continue
            selected.append(fragment)
    return " ".join(selected)


def select_native_sdk(root: pathlib.Path) -> str:
    """Preserve the exact selected Xcode/CLT SDK for all native tools."""
    if platform.system() != "Darwin":
        return ""
    result = subprocess.run(
        [
            "/bin/sh", "-c", '. "$1" && sdk=$(whp_apple_select_sdk) && '
            'if [ -n "${WHP_PINNED_MACOS_SDKROOT:-}" ]; then '
            'whp_apple_verify_sdk_identity "$sdk" >/dev/null || exit 1; fi && '
            'printf "%s\\n" "$sdk"',
            "whp-native-bootstrap-sdk",
            str(root / "scripts/whp-build/macos-developer-tools.sh"),
        ],
        text=True, capture_output=True, check=False,
    )
    sdkroot = result.stdout.strip()
    if (
        result.returncode or not sdkroot or "\n" in sdkroot or
        not pathlib.Path(sdkroot).is_dir()
    ):
        raise RuntimeError(
            "selected macOS SDK is unavailable for native bootstrap"
            + (f": {result.stderr.strip()}" if result.stderr.strip() else "")
        )
    return sdkroot


def seed_directory(root: pathlib.Path) -> pathlib.Path:
    """Resolve the user override without trusting inherited derived paths."""
    requested = os.environ.get("BUILD_SEEDS_DIR")
    if not requested:
        return root / "seeds"
    try:
        selected = pathlib.Path(requested).resolve(strict=True)
    except OSError as exc:
        raise RuntimeError(f"invalid BUILD_SEEDS_DIR: {requested}") from exc
    if not selected.is_dir():
        raise RuntimeError(f"BUILD_SEEDS_DIR is not a directory: {requested}")
    return selected


def select_native_cc(root: pathlib.Path) -> str:
    """Resolve the validated C role via the existing cc.sh adapter."""
    result = subprocess.run(
        [str(seed_directory(root) / "cc.sh"), "--print-cc"],
        text=True, capture_output=True, check=False,
    )
    path = result.stdout.strip()
    if (
        result.returncode or not path or "\n" in path or
        not pathlib.Path(path).is_absolute() or
        not pathlib.Path(path).is_file() or not os.access(path, os.X_OK)
    ):
        detail = result.stderr.strip()
        raise RuntimeError(
            "QEMU cc.sh could not select a valid native bootstrap compiler"
            + (f": {detail}" if detail else "")
        )
    return path


RUNTIME_OWNER_MARKER = ".whp-runtime-bootstrap"


def runtime_prefix_state_dir(prefix):
    """Choose exactly one state/lock location for a physical install prefix."""
    prefix = pathlib.Path(prefix)
    if not prefix.is_absolute() or prefix == pathlib.Path("/") or prefix.resolve() != prefix:
        raise RuntimeError(f"invalid or symlinked managed runtime prefix: {prefix}")
    root_name = ".whp-runtime-state"
    if prefix.name.casefold() == root_name:
        raise RuntimeError(f"managed runtime prefix is a reserved state directory: {prefix}")

    # Keep the original basename, so case aliases on a case-insensitive
    # filesystem refer to the same registry entry as well as the same prefix.
    external = prefix.parent / root_name / prefix.name
    legacy_lock = prefix / (RUNTIME_OWNER_MARKER + ".lock")
    legacy = (legacy_lock.exists() or legacy_lock.is_symlink() or
              any(prefix.glob(".whp-runtime-*.identity.json")))
    if legacy and (external.exists() or external.is_symlink()):
        raise RuntimeError(
            f"both legacy and external managed runtime state exist: {prefix}, {external}"
        )
    state = prefix if legacy else external
    if state.resolve() != state or (state.exists() and not state.is_dir()):
        raise RuntimeError(f"invalid or symlinked managed runtime state directory: {state}")
    return state


def validate_runtime_owner(prefix, build_root):
    """Check the shared prefix owner without rewriting an existing record."""
    state = runtime_prefix_state_dir(prefix)
    record = state / (RUNTIME_OWNER_MARKER + ".identity.json")
    expected = pathlib.Path(build_root)
    try:
        expected = expected.resolve()
        if record.is_symlink() or not record.is_file():
            raise ValueError("missing or symlinked identity")
        # Preserve object pairs so duplicate build_root entries are not
        # silently accepted. Whitespace and JSON escaping are immaterial.
        fields = json.loads(record.read_bytes(), object_pairs_hook=list)
        if (not isinstance(fields, list) or len(fields) != 1 or
                not isinstance(fields[0], tuple) or fields[0][0] != "build_root" or
                not isinstance(fields[0][1], str)):
            raise ValueError("invalid identity record")
        owner = pathlib.Path(fields[0][1])
        if not owner.is_absolute():
            raise ValueError("recorded build directory is not absolute")
        if owner != expected:
            # On a case-insensitive volume, two physical spellings can be
            # the same directory. Do not let a retargeted symlink move ownership.
            if (owner.resolve() != owner or not owner.is_dir() or
                    not expected.is_dir() or not owner.samefile(expected)):
                raise ValueError(f"recorded owner is {owner}")
    except (OSError, RuntimeError, ValueError) as exc:
        raise RuntimeError(
            f"managed runtime prefix identity mismatch: {record}; "
            f"expected owner build directory: {expected} ({exc}). "
            "Reuse that prefix's original build directory, select a fresh PREFIX, "
            "or disable WHP_BOOTSTRAP_RUNTIME_PREFIX for a private build."
        ) from exc


def runtime_prefix_context(build_root, work_dir, install_prefix, provider, modules):
    """Share the GLib normal-prefix ownership/locking contract on POSIX."""
    from contextlib import nullcontext
    if not install_prefix:
        return nullcontext(build_root / "deps" / provider)
    import importlib.util
    import pathlib
    import platform
    from contextlib import contextmanager
    if platform.system() not in ("Linux", "Darwin"):
        raise RuntimeError("managed runtime prefix currently supports native Linux and macOS")
    spec = importlib.util.spec_from_file_location(
        "whp_runtime_prefix", pathlib.Path(__file__).resolve().with_name("ensure-glib.py"))
    glib = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(glib)
    prefix = glib.dependency_root(build_root, install_prefix)
    if work_dir.resolve() != work_dir or prefix.is_relative_to(work_dir):
        raise RuntimeError('runtime prefix must not overlap a disposable bootstrap workspace')

    @contextmanager
    def locked():
        work_dir.parent.mkdir(parents=True, exist_ok=True)
        with glib.dependency_install_lock(work_dir, prefix, build_root, install_prefix):
            glib.claim_runtime_provider(prefix, provider, modules)
            yield prefix

    return locked()



if __name__ == "__main__":
    if len(sys.argv) == 4 and sys.argv[1] == "--validate-runtime-owner":
        try:
            validate_runtime_owner(*sys.argv[2:])
        except RuntimeError as exc:
            sys.exit(f"error: {exc}")
        sys.exit(0)
    # Shell consumers need flag groups, not executable shell source.
    if len(sys.argv) != 5 or sys.argv[1] != "--darwin-target-flags":
        sys.exit("usage: bootstrap_env.py --darwin-target-flags SDK ARCH DEPLOYMENT")
    try:
        flags = darwin_target_flags(*sys.argv[2:])
        if len(flags) != 5 or any("\n" in flag for flag in flags):
            raise RuntimeError("invalid Darwin flag groups")
        print(" ".join(flags[:2]))
        print(" ".join(flags[2:4]))
        print(flags[4])
    except RuntimeError as exc:
        sys.exit(f"error: {exc}")
