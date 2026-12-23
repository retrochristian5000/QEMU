#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build the pinned gettext libintl for native Darwin consumers."""
from __future__ import annotations

import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT / "scripts") not in sys.path:
    sys.path.insert(0, str(ROOT / "scripts"))
from bootstrap_iconv import (provider as shared_iconv_provider,
                             library as iconv_library,
                             links_provider as iconv_link_usable,
                             links_system_provider, probe_system)
from bootstrap_env import (
    GIT_REPOSITORY_ENV, clean_host_environment, compiler_target_identity,
    reconcile_submodule, seed_directory, select_native_sdk,
    darwin_bootstrap_arch, darwin_target_flags,
)
SUBMODULE = Path("toolchains/gettext")
GNULIB_URL = "https://git.savannah.gnu.org/git/gnulib.git"


def run(argv, *, env=None, cwd=None, capture=False):
    result = subprocess.run(
        list(map(str, argv)), env=env, cwd=cwd, check=True, text=True,
        stdout=subprocess.PIPE if capture else sys.stderr, stderr=sys.stderr,
    )
    return result.stdout.strip() if capture else ""


def executable(value):
    argv = shlex.split(value)
    if len(argv) != 1:
        raise RuntimeError(f"expected one executable, got {value!r}")
    path = shutil.which(argv[0])
    if not path:
        raise RuntimeError(f"tool unavailable: {value}")
    return str(Path(path).absolute())


def select_config_shell():
    # Standalone invocation may use POSIX sh; the public build selects Bash.
    requested = (os.environ.get("WHP_BUILD_BASH")
                 or os.environ.get("CONFIG_SHELL") or "/bin/sh")
    return executable(shlex.quote(requested))


def seed(name, option):
    path = run(["/bin/sh", seed_directory(ROOT) / name, option], capture=True)
    if not Path(path).is_absolute() or not os.access(path, os.X_OK):
        raise RuntimeError(f"invalid {name} seed: {path}")
    return path


def tool_identity(path):
    info = Path(path).resolve().stat()
    return [path, str(Path(path).resolve()), info.st_size, info.st_mtime_ns]


def verify(prefix, cc, flags, arch, env, lipo, iconv_dir=""):
    header = prefix / "include/libintl.h"
    library = prefix / "lib/libintl.dylib"
    for path in (header, library):
        if not path.is_file() or not path.resolve().is_relative_to(prefix):
            raise RuntimeError(f"invalid managed gettext artifact: {path}")
    if (not iconv_link_usable(library, iconv_dir) or
            (not iconv_dir and not links_system_provider(library))):
        raise RuntimeError(f"gettext did not link selected iconv provider: {iconv_dir or 'system'}")
    actual = run([lipo, "-archs", library], env=env, capture=True).split()
    if actual != [arch]:
        raise RuntimeError(f"gettext ABI mismatch: expected {arch}, found {actual}")
    with tempfile.TemporaryDirectory(prefix="whp-gettext-link-") as tmp:
        source, binary = Path(tmp) / "probe.c", Path(tmp) / "probe"
        source.write_text(
            '#include <libintl.h>\n#include <string.h>\n#include <stdlib.h>\n'
            'static int compare(const void *a, const void *b) { '
            'return *(const int *)a - *(const int *)b; }\n'
            'int main(void) { int data[] = {2, 1}; '
            'qsort(data, 2, sizeof(data[0]), compare); '
            'return data[0] != 1 || data[1] != 2 || '
            '!bindtextdomain("whp-probe", "/") || '
            'strcmp(dgettext("whp-probe", "ready"), "ready") || '
            'strcmp(dngettext("whp-probe", "one", "many", 2), "many"); }\n',
            encoding="utf-8")
        run([*cc, *flags, "-I" + str(header.parent), source, library,
             "-Wl,-fatal_warnings", "-o", binary], env=env)
        actual = run([lipo, "-archs", binary], env=env, capture=True).split()
        if actual != [arch]:
            raise RuntimeError(f"gettext link probe ABI mismatch: {actual}, expected {arch}")
        run([binary], env=env)
        if iconv_dir:
            source.write_text(
                '#include <iconv.h>\n'
                'int main(void) { char input[] = "A", output[4] = {0}; '
                'char *in = input, *out = output; size_t n = 1, m = 4; '
                'iconv_t cd = iconv_open("UTF-16LE", "UTF-8"); '
                'if (cd == (iconv_t)-1) return 1; '
                'size_t converted = iconv(cd, &in, &n, &out, &m); '
                'return iconv_close(cd) || converted == (size_t)-1 || '
                'n != 0 || m != 2 || output[0] != 65 || output[1] != 0; }\n',
                encoding="utf-8")
            run([*cc, *flags, "-I" + str(Path(iconv_dir) / "include"),
                 source, iconv_library(iconv_dir), "-Wl,-fatal_warnings",
                 "-o", binary], env=env)
            if not iconv_link_usable(binary, iconv_dir):
                raise RuntimeError("gettext iconv smoke probe linked wrong provider")
            run([binary], env=env)


def check_target_macros(arch, macros):
    expected = {"arm64": "__aarch64__", "arm64e": "__arm64e__",
                "x86_64": "__x86_64__"}[arch]
    if (f"#define {expected} " not in macros or
            (arch == "arm64" and "#define __arm64e__ " in macros) or
            "#define __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ " not in macros):
        raise RuntimeError(f"gettext compiler does not target macOS {arch}")
    # __arm64e__ alone is not the pointer-authentication ABI: Clang 18
    # defines it for an arm64e target without signing any pointer.
    if arch == "arm64e" and "#define __PTRAUTH__ " not in macros:
        raise RuntimeError(
            "gettext compiler targets arm64e without pointer authentication")
    if arch == "arm64e" and "#define WHP_GETTEXT_PTRAUTH_CALLS 1" not in macros:
        raise RuntimeError("gettext arm64e compiler disables authenticated indirect calls")


TARGET_PROBE = """\
#ifndef __has_feature
# define __has_feature(x) 0
#endif
#if __has_feature(ptrauth_calls)
# define WHP_GETTEXT_PTRAUTH_CALLS 1
#endif
"""


def target_macros(cc, flags, env):
    with tempfile.TemporaryDirectory(prefix="whp-gettext-target-") as tmp:
        source = Path(tmp) / "target.c"
        source.write_text(TARGET_PROBE, encoding="utf-8")
        return run([*cc, *flags, "-dM", "-E", "-x", "c", source],
                   env=env, capture=True)


def build(build_dir):
    if platform.system() != "Darwin":
        raise RuntimeError("managed gettext libintl currently supports native macOS only")
    git = executable(os.environ.get("GIT") or os.environ.get("WHP_GIT_SEED") or "git")
    git_env = {k: v for k, v in os.environ.items() if k not in GIT_REPOSITORY_ENV}
    revision = reconcile_submodule(ROOT, SUBMODULE, git=git)
    source = ROOT / SUBMODULE
    if run([git, "-C", source, "status", "--porcelain",
            "--untracked-files=no", "--ignore-submodules=all"],
           env=git_env, capture=True):
        raise RuntimeError("gettext source has tracked modifications")
    entry = run([git, "-C", source, "ls-tree", revision, "--", "gnulib"],
                env=git_env, capture=True).split()
    if len(entry) != 4 or entry[:2] != ["160000", "commit"] or entry[3] != "gnulib":
        raise RuntimeError("gettext has no pinned gnulib gitlink")
    gnulib = entry[2]

    cc = shlex.split(os.environ.get("CC") or os.environ.get("CC_FOR_BUILD") or "cc")
    cc[0] = executable(shlex.quote(cc[0]))
    sdk = select_native_sdk(ROOT)
    arch, deployment = darwin_bootstrap_arch()
    if not re.fullmatch(r"\d+(?:\.\d+){0,2}", deployment):
        raise RuntimeError("invalid gettext deployment target")
    flags = ["-O2", *darwin_target_flags(sdk, arch, deployment)]
    iconv_dir, iconv_id = shared_iconv_provider()
    if any(c.isspace() for c in iconv_dir):
        raise RuntimeError("gettext bootstrap requires libiconv paths without whitespace")
    if any(any(c.isspace() for c in flag) for flag in flags):
        raise RuntimeError("gettext bootstrap requires SDK paths without whitespace")

    tools = {name: executable(os.environ.get(var) or name) for name, var in (
        ("autoconf", "AUTOCONF"), ("autoheader", "AUTOHEADER"),
        ("automake", "AUTOMAKE"), ("aclocal", "ACLOCAL"),
        ("m4", "M4"), ("sed", "SED"), ("make", "MAKE_CMD"),
        ("ar", "AR"), ("ranlib", "RANLIB"), ("lipo", "LIPO"),
    )}
    tools["libtoolize"] = seed("libtoolize.sh", "--print-seed")
    tools["bison"] = seed("bison.sh", "--print-bison")
    tools["git"] = git
    config_shell = select_config_shell()
    version = run([tools["bison"], "--version"], capture=True).splitlines()[0]
    match = re.search(r"(\d+)\.(\d+)", version)
    if "GNU Bison" not in version or not match or tuple(map(int, match.groups())) < (3, 0):
        raise RuntimeError("gettext maintainer source requires GNU Bison >= 3.0")

    env = clean_host_environment(os.environ)
    for key in (*GIT_REPOSITORY_ENV, "SHELLOPTS", "BASHOPTS"):
        env.pop(key, None)
    env.update({"CC": shlex.join(cc), "CFLAGS": " ".join(flags),
                "CPPFLAGS": "", "LDFLAGS": "", "CONFIG_SITE": os.devnull,
                "SDKROOT": sdk, "MACOSX_DEPLOYMENT_TARGET": deployment,
                "AR": tools["ar"], "RANLIB": tools["ranlib"],
                "M4": tools["m4"], "SED": tools["sed"],
                "LIBTOOLIZE": tools["libtoolize"], "CONFIG_SHELL": config_shell,
                "SHELL": config_shell, "INTLBISON": tools["bison"]})
    if iconv_dir:
        env["CPPFLAGS"] = "-I" + str(Path(iconv_dir) / "include")
        env["LDFLAGS"] = "-L" + str(Path(iconv_dir) / "lib")
    if not iconv_dir:
        probe_system(cc, flags, env)
    macros = target_macros(cc, flags, env)
    check_target_macros(arch, macros)

    identity = {
        "schema": 5, "revision": revision, "gnulib": gnulib,
        "iconv_prefix": iconv_dir, "iconv_identity": iconv_id,
        "config_shell": tool_identity(config_shell),
        "compiler": compiler_target_identity(cc, flags, env=env),
        "tools": {name: tool_identity(path) for name, path in tools.items()},
        "sdk": sdk, "sdk_metadata": {k: os.environ.get(k, "") for k in
            ("DEVELOPER_DIR", "MACOS_SDK_VERSION", "MACOS_SDK_VERSION_RAW",
             "MACOS_SDK_BUILD_VERSION")},
        "flags": flags,
    }
    key = hashlib.sha256(json.dumps(identity, sort_keys=True).encode()).hexdigest()
    home = build_dir.resolve() / ".whp-host-tools"
    home.mkdir(parents=True, exist_ok=True)
    lane = home / ("gettext-runtime-" + key)
    prefix = lane / "install"
    marker = lane / ".whp-gettext-runtime"
    jobs = os.environ.get("JOBS", "2")
    if not jobs.isdecimal() or int(jobs) < 1:
        raise RuntimeError("invalid gettext bootstrap JOBS")
    with (home / ".whp-gettext.lock").open("a+") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if marker.is_file() and marker.read_text(encoding="utf-8") == key + "\n":
            verify(prefix, cc, flags, arch, env, tools["lipo"], iconv_dir)
            return prefix
        lane.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="stage-", dir=lane) as tmp:
            stage = Path(tmp) / "source"
            aliases = Path(tmp) / "bin"
            aliases.mkdir()
            for name, path in tools.items():
                wrapper = aliases / name
                wrapper.write_text("#!/bin/sh\nexec " + shlex.quote(path) + ' "$@"\n',
                                   encoding="utf-8")
                wrapper.chmod(0o700)
            env["PATH"] = str(aliases) + os.pathsep + env.get("PATH", "")
            run([git, "clone", "--no-hardlinks", "--no-checkout", source, stage],
                env=git_env)
            run([git, "-C", stage, "checkout", "--detach", revision], env=git_env)
            run([git, "-C", stage, "-c", "submodule.gnulib.url=" + GNULIB_URL,
                 "submodule", "update", "--init", "--checkout", "--depth", "1",
                 "--", "gnulib"], env=git_env)
            actual = run([git, "-C", stage / "gnulib", "rev-parse", "HEAD"],
                         env=git_env, capture=True)
            if actual != gnulib:
                raise RuntimeError("gettext staged gnulib revision mismatch")
            env["GNULIB_SRCDIR"] = str(stage / "gnulib")
            run([config_shell, stage / "autogen.sh", "--runtime-only"],
                cwd=stage, env=env)
            runtime = stage / "gettext-runtime"
            obj = Path(tmp) / "build"
            obj.mkdir()
            run([config_shell, runtime / "configure", "--prefix=" + str(prefix),
                 "--libdir=" + str(prefix / "lib"), "--with-included-gettext",
                 "--enable-shared", "--disable-static", "--disable-libasprintf",
                 *(["--without-libiconv-prefix"] if not iconv_dir else
                   ["--with-libiconv-prefix=" + iconv_dir])],
                cwd=obj, env=env)
            # GNU Make does not use the environment's SHELL as its recipe shell.
            run([tools["make"], "SHELL=" + config_shell, "-C", "intl", "-j", jobs],
                cwd=obj, env=env)
            run([tools["make"], "SHELL=" + config_shell, "-C", "intl", "install"],
                cwd=obj, env=env)
            verify(prefix, cc, flags, arch, env, tools["lipo"], iconv_dir)
        marker.write_text(key + "\n", encoding="utf-8")
    return prefix


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    args = parser.parse_args()
    try:
        print(build(args.build_dir))
    except (OSError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f"error: pinned gettext runtime bootstrap failed: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
