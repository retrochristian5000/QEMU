#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build the pinned WHP GNU Make as a managed host tool."""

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

ROOT = pathlib.Path(__file__).resolve().parents[1]
if str(ROOT / "scripts") not in sys.path:
    sys.path.insert(0, str(ROOT / "scripts"))
from bootstrap_env import reconcile_submodule, seed_directory, clean_host_environment, clean_git_environment
from bootstrap_env import darwin_bootstrap_arch, darwin_target_flags
from bootstrap_env import select_bootstrap_cflags, select_bootstrap_ldflags
from bootstrap_env import bind_host_archive_tools, bind_host_linker
from bootstrap_env import host_linker_identity, host_linker_flag
SUBMODULE_REL = pathlib.Path("toolchains/make")
SUBMODULE_DIR = ROOT / SUBMODULE_REL
SED_ADAPTER = ROOT / "seeds" / "sed.sh"

MAKE_BOOTSTRAP_SCHEMA = "8"
GNULIB_COMMIT = "f2914281ad756640672cd4e85b9017d208765132"
GNULIB_URL = "https://github.com/retrochristian5000/gnulib.git"

MAKE_CONFIGURE_ARGS = (
    "--disable-dependency-tracking",
    "--disable-nls",
    "--without-guile",
)


def run_text(command, *, cwd=None, env=None):
    if pathlib.Path(command[0]).name == "git":
        env = clean_git_environment(os.environ if env is None else env)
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


def run_logged(command, *, cwd=None, env=None):
    if pathlib.Path(command[0]).name == "git":
        env = clean_git_environment(os.environ if env is None else env)
    completed = subprocess.run(
        command, cwd=cwd, env=env,
        stdout=sys.stderr, stderr=sys.stderr, check=False,
    )
    if completed.returncode != 0:
        raise RuntimeError(
            f"command failed with exit status {completed.returncode}: "
            + shlex.join(command)
        )


def executable(candidate):
    if not candidate:
        return None
    path = candidate if pathlib.Path(candidate).is_absolute() else shutil.which(candidate)
    if path and pathlib.Path(path).is_file() and os.access(path, os.X_OK):
        return os.path.abspath(path)
    return None


def explicit_tool(env_name):
    value = os.environ.get(env_name, "")
    if not value:
        return None
    argv = shlex.split(value)
    if len(argv) != 1:
        raise RuntimeError(f"{env_name} must name exactly one executable")
    path = executable(argv[0])
    if not path:
        raise RuntimeError(f"{env_name} is not executable: {argv[0]}")
    return path


def tool(name, env_name=None, aliases=()):
    requested = explicit_tool(env_name) if env_name else None
    if requested:
        return requested
    for candidate in (name, *aliases):
        path = executable(candidate)
        if path:
            return path
    raise RuntimeError(f"{name} is required to bootstrap GNU Make")


def first_line(command):
    output = run_text(command)
    return output.splitlines()[0] if output else ""


def gnu_make_usable(path):
    candidate = pathlib.Path(path)
    if not candidate.is_file() or not os.access(candidate, os.X_OK):
        return False
    completed = subprocess.run(
        [str(candidate), "--version"], text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False,
    )
    return completed.returncode == 0 and completed.stdout.startswith("GNU Make ")


def mach_o_is_arm64e(path):
    """Validate the executable's actual thin Mach-O ABI, not its version."""
    try:
        with pathlib.Path(path).open("rb") as binary:
            header = binary.read(16)
        magic, cpu, subtype, filetype = struct.unpack("<IIII", header)
        return (magic == 0xFEEDFACF and cpu == 0x0100000C
                and (subtype & 0x00FFFFFF) == 2 and filetype == 2)
    except (OSError, struct.error):
        return False


def managed_make_usable(path, arch=""):
    return ((arch != "arm64e" or mach_o_is_arm64e(path))
            and gnu_make_usable(path))


def select_seed_make():
    requested = explicit_tool("WHP_MAKE_SEED") or explicit_tool("MAKE_CMD") or explicit_tool("MAKE")
    candidates = [requested] if requested else [
        path for path in (executable("gmake"), executable("make")) if path
    ]
    for path in candidates:
        if gnu_make_usable(path):
            return path
    raise RuntimeError("a seed GNU Make is required before the managed GNU Make stage")


def numeric_version(value):
    return tuple(int(part) for part in value.split("."))


def version_at_least(actual, required):
    left = numeric_version(actual)
    right = numeric_version(required)
    width = max(len(left), len(right))
    return left + (0,) * (width - len(left)) >= right + (0,) * (width - len(right))


def bootstrap_required_version(name):
    text = (SUBMODULE_DIR / "bootstrap.conf").read_text(
        encoding="utf-8", errors="replace"
    )
    match = re.search(
        rf"(?m)^{re.escape(name)}[ \t]+([0-9]+(?:\.[0-9]+)+)[ \t]*$",
        text,
    )
    if not match:
        raise RuntimeError(
            f"GNU Make bootstrap.conf does not declare a {name} version"
        )
    return match.group(1)


def automake_version(path):
    line = first_line([path, "--version"])
    match = re.search(r"([0-9]+(?:\.[0-9]+)+)(?:[^0-9].*)?$", line)
    if "GNU automake" not in line or not match:
        raise RuntimeError(f"not a usable GNU Automake tool: {path}: {line}")
    return match.group(1)


def select_automake_pair(required_version):
    automake = explicit_tool("AUTOMAKE") or executable("automake")
    if not automake:
        raise RuntimeError("Automake is required to bootstrap GNU Make")

    suite_dir = pathlib.Path(automake).parent
    aclocal = (
        explicit_tool("ACLOCAL")
        or executable(str(suite_dir / "aclocal"))
        or executable("aclocal")
    )
    if not aclocal:
        raise RuntimeError("Automake/aclocal are required to bootstrap GNU Make")

    versions = {automake_version(path) for path in (automake, aclocal)}
    if len(versions) != 1:
        raise RuntimeError(
            "mixed GNU Automake tool pair: "
            f"{automake}={automake_version(automake)}, "
            f"{aclocal}={automake_version(aclocal)}"
        )
    actual = next(iter(versions))
    if not version_at_least(actual, required_version):
        raise RuntimeError(
            f"GNU Automake {required_version} or newer is required; found {actual}"
        )
    return automake, aclocal


def autoconf_version(path):
    line = first_line([path, "--version"])
    match = re.search(r"([0-9]+(?:\.[0-9]+)+)(?:[^0-9].*)?$", line)
    if "GNU Autoconf" not in line or not match:
        raise RuntimeError(f"not a usable GNU Autoconf tool: {path}: {line}")
    return match.group(1)


def select_autoconf_suite(required_version):
    adapter = seed_directory(ROOT) / "autom4te.sh"
    autoconf = run_text(["/bin/sh", str(adapter), "--print-autoconf"])
    autom4te = run_text(["/bin/sh", str(adapter), "--print-autom4te"])

    suite_dir = pathlib.Path(autoconf).parent

    def companion(name, env_name):
        requested = explicit_tool(env_name)
        if requested:
            return requested
        local = executable(str(suite_dir / name))
        return local or executable(name)

    autoheader = companion("autoheader", "AUTOHEADER")
    autoreconf = run_text(["/bin/sh", str(seed_directory(ROOT) / "autoreconf.sh"),
                           "--print-seed"], env={**os.environ,
                           "WHP_AUTOCONF_SEED": autoconf,
                           "WHP_AUTOM4TE_SEED": autom4te})
    if not autom4te or not autoheader or not autoreconf:
        raise RuntimeError(
            "Autoconf/autom4te/autoheader/autoreconf are required "
            "to bootstrap GNU Make"
        )

    suite = (autoconf, autom4te, autoheader, autoreconf)
    versions = {autoconf_version(path) for path in suite}
    if len(versions) != 1:
        detail = ", ".join(
            f"{path}={autoconf_version(path)}" for path in suite
        )
        raise RuntimeError(f"mixed GNU Autoconf tool suite: {detail}")

    actual = next(iter(versions))
    if not version_at_least(actual, required_version):
        raise RuntimeError(
            f"GNU Autoconf {required_version} or newer is required; found {actual}"
        )

    return autoconf, autom4te, autoheader, autoreconf


def shell_usable(path):
    completed = subprocess.run(
        [path, "-c", "exit 0"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    return completed.returncode == 0


def resolve_shell(requested, env_name):
    argv = shlex.split(requested)
    if len(argv) != 1:
        raise RuntimeError(f"{env_name} must name exactly one executable")
    path = executable(argv[0])
    if not path or not shell_usable(path):
        raise RuntimeError(f"{env_name} is not a usable shell: {argv[0]}")
    return path


def pkg_config_aclocal_dir(pkg_config, *, aclocal="", inherited=""):
    """Find the real pkg.m4 without assuming it lives beside pkg-config.

    pkg-config/pkgconf executables, their Autotools macros, and Automake may
    be installed by different providers. Limit discovery to the selected
    executable's prefixes, explicit ACLOCAL_PATH, and the selected aclocal's
    reported system macro directory. Never search arbitrary include paths
    or synthesize pkg.m4.
    """
    candidates = []

    def add(directory):
        if directory not in candidates:
            candidates.append(directory)

    for executable_path in (
        pathlib.Path(pkg_config),
        pathlib.Path(pkg_config).resolve(),
    ):
        add(executable_path.parent.parent / "share" / "aclocal")

    if inherited:
        for entry in inherited.split(os.pathsep):
            # validated_aclocal_path() subsequently enforces the complete
            # inherited path contract, including missing/relative entries.
            if entry:
                add(pathlib.Path(entry))

    if aclocal:
        # --print-ac-dir describes Automake's own macro search directory.
        # It is not necessarily adjacent to the pkg-config executable.
        try:
            reported = run_text([aclocal, "--print-ac-dir"])
        except RuntimeError:
            reported = ""
        if (reported and "\n" not in reported and "\r" not in reported
                and pathlib.Path(reported).is_absolute()):
            add(pathlib.Path(reported))

    for macro_dir in candidates:
        if (macro_dir / "pkg.m4").is_file():
            return str(macro_dir)

    checked = ", ".join(str(path / "pkg.m4") for path in candidates)
    raise RuntimeError(
        "pkg-config is installed but pkg.m4 is unavailable; checked: "
        + checked
    )


def validated_aclocal_path(pkg_dir: str, inherited: str) -> str:
    """Reject malformed macro paths before caching a generated source."""
    values = [pkg_dir]
    if inherited:
        values.extend(inherited.split(os.pathsep))
    for value in values:
        path = pathlib.Path(value)
        if (not value or "\n" in value or "\r" in value or
                not path.is_absolute() or not path.is_dir()):
            raise RuntimeError(
                f"GNU Make ACLOCAL_PATH contains invalid macro directory: {value!r}"
            )
    return os.pathsep.join(dict.fromkeys(values))


def select_config_shell():
    for env_name in ("WHP_BUILD_BASH", "CONFIG_SHELL"):
        requested = os.environ.get(env_name, "")
        if requested:
            return resolve_shell(requested, env_name)
    if pathlib.Path("/bin/sh").is_file() and shell_usable("/bin/sh"):
        return "/bin/sh"
    path = executable("sh")
    if path and shell_usable(path):
        return path
    raise RuntimeError("a usable configuration shell is required to bootstrap GNU Make")


def shell_identity(path):
    completed = subprocess.run(
        [path, "--version"],
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    first = completed.stdout.splitlines()[0] if completed.stdout else ""
    return f"{path}|{first}"


def select_make_provider(adapter, option, label):
    # The shared adapters validate actual capabilities and honor the
    # already-selected build-machine provider rather than rediscovering it.
    seed = run_text([str(adapter), option])
    if not seed or not pathlib.Path(seed).is_file() or not os.access(seed, os.X_OK):
        raise RuntimeError(f"QEMU could not resolve a usable {label} for GNU Make")
    return seed


def select_make_sed():
    return select_make_provider(SED_ADAPTER, "--print-sed", "sed")


def select_make_m4():
    return select_make_provider(ROOT / "seeds/gnum4.sh", "--print-seed", "GNU M4")


def select_make_pkg_config():
    return select_make_provider(ROOT / "seeds/pkg-config.sh", "--print-seed", "pkg-config")


def provider_digest(path):
    return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()


def select_macos_sdkroot():
    """Select an SDK bound to the active Xcode/CLT installation."""
    if platform.system() != "Darwin":
        return ""
    helper = ROOT / "scripts" / "whp-build" / "macos-developer-tools.sh"
    requested = os.environ.get("SDKROOT", "")
    script = (
        '. "$1" || exit 1; '
        'if [ -n "$2" ]; then '
        'whp_apple_check_sdkroot "$2" || exit 1; '
        'printf "%s\\n" "$2"; '
        'else whp_apple_find_sdk; fi'
    )
    sdkroot = run_text(["/bin/sh", "-c", script, "whp-make-sdk",
                        str(helper), requested])
    if not sdkroot or not pathlib.Path(sdkroot).is_dir():
        raise RuntimeError("selected macOS SDK is not available for GNU Make")
    return sdkroot


def native_make_cflags(sdkroot, admitted):
    if not sdkroot:
        return "", "", admitted
    arch, deployment = darwin_bootstrap_arch()
    flags = darwin_target_flags(sdkroot, arch, deployment)
    # SDKROOT is exported and validated separately. Avoid splitting a
    # whitespace-containing SDK path in Autoconf's shell flag variables.
    if any(ch.isspace() for ch in sdkroot):
        index = flags.index("-isysroot")
        del flags[index:index + 2]
    return arch, deployment, shlex.join([*flags, *shlex.split(admitted)])


def validate_configure_compiler(cc, env, work, arch=""):
    """Compile, link and execute with the exact sanitized configure env."""
    with tempfile.TemporaryDirectory(prefix="make-cc-probe-", dir=work) as tmp:
        directory = pathlib.Path(tmp)
        source = directory / "probe.c"
        output = directory / "probe"
        source.write_text("int main(void) { return 0; }\n", encoding="utf-8")
        try:
            cflags = shlex.split(env.get("CFLAGS", ""))
            ldflags = shlex.split(env.get("LDFLAGS", ""))
            if env.get("AR") and env.get("RANLIB"):
                # Match shell bootstrap: use a real referenced archive member
                # and the admitted indexer, not just an empty compiler probe.
                member = directory / "member.c"
                member.write_text("int make_probe(void) { return 42; }\n")
                obj = directory / "member.o"
                archive = directory / "libprobe.a"
                source.write_text("int make_probe(void); int main(void) { return make_probe() != 42; }\n")
                run_text([cc, *cflags, "-c", str(member), "-o", str(obj)],
                         cwd=directory, env=env)
                run_text([env["AR"], *shlex.split(env.get("ARFLAGS", "cr")), str(archive), str(obj)],
                         cwd=directory, env=env)
                run_text([env["RANLIB"], str(archive)], cwd=directory, env=env)
                run_text([cc, *cflags, *ldflags, str(source), str(archive), "-o", str(output)],
                         cwd=directory, env=env)
            else:
                run_text([cc, *cflags, str(source), "-o", str(output), *ldflags],
                         cwd=directory, env=env)
            if arch == "arm64e" and not mach_o_is_arm64e(output):
                raise RuntimeError("linked probe is not a thin arm64e Mach-O executable")
            run_text([str(output)], cwd=directory, env=env)
        except RuntimeError as exc:
            raise RuntimeError(
                "GNU Make configure host compiler cannot link/run a native "
                f"binary (CC={cc}, SDKROOT={env.get('SDKROOT', '')}): {exc}"
            ) from exc


def select_cc():
    requested = explicit_tool("CC_FOR_BUILD")
    if requested:
        return requested
    completed = subprocess.run(
        [str(ROOT / "seeds" / "cc.sh"), "--print-cc"], text=True,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
    )
    cc = completed.stdout.strip()
    if completed.returncode == 0 and cc:
        return cc
    raise RuntimeError("a native C compiler is required to bootstrap GNU Make")


def git_checkout_available():
    return shutil.which("git") is not None and (ROOT / ".git").exists()



def archive_source_signature():
    required = (
        "bootstrap", "bootstrap.conf", "configure.ac", "Makefile.am",
        "build.sh", "build.cfg.in", "scripts/verify-arm64e.sh",
        "gl/lib/concat-filename.c.diff", "gl/lib/findprog-in.c.diff",
    )
    digest = hashlib.sha256()
    for name in required:
        path = SUBMODULE_DIR / name
        if not path.is_file():
            raise RuntimeError(f"bundled GNU Make source is unavailable: {path}")
        digest.update(name.encode())
        digest.update(b"\0")
        digest.update(path.read_bytes())
        digest.update(b"\0")
    return "archive-" + digest.hexdigest()


def ensure_source():
    if not git_checkout_available():
        return archive_source_signature()
    revision = reconcile_submodule(ROOT, SUBMODULE_REL)

    dirty = run_text([
        "git", "-C", str(SUBMODULE_DIR), "status", "--porcelain",
        "--untracked-files=no",
    ])
    if dirty:
        raise RuntimeError("GNU Make submodule has tracked changes")
    return revision


def validate_autoconf_contract():
    """Reject obsolete Make-side M4 probes before source regeneration."""
    source = (SUBMODULE_DIR / "configure.ac").read_text(
        encoding="utf-8", errors="replace"
    )
    macros = (SUBMODULE_DIR / "gl/m4/acinclude.m4").read_text(
        encoding="utf-8", errors="replace"
    )
    required_autoconf = bootstrap_required_version("autoconf")
    required_automake = bootstrap_required_version("automake")
    if f"AC_PREREQ([{required_autoconf}])" not in source:
        raise RuntimeError(
            "GNU Make configure.ac Autoconf minimum does not match "
            f"bootstrap.conf ({required_autoconf})"
        )
    if f"AM_INIT_AUTOMAKE([{required_automake} " not in source:
        raise RuntimeError(
            "GNU Make configure.ac Automake minimum does not match "
            f"bootstrap.conf ({required_automake})"
        )
    if "AC_TRY_COMPILE(" in macros or "AC_FD_MSG" in macros:
        raise RuntimeError(
            "GNU Make macro source still uses obsolete Autoconf probes"
        )
    if ("AC_COMPILE_IFELSE(" not in macros
        or "AC_MSG_RESULT([$cf_cv_netlibs])" not in macros):
        raise RuntimeError(
            "GNU Make is missing the compatible replacement Autoconf macros"
        )


def validate_modern_c_prototypes():
    getenv_prototype = "extern char *getenv (const char *);"
    stale_getenv = "extern char *getenv ();"
    for relpath in ("gl/lib/fnmatch.c", "src/getopt.c"):
        path = SUBMODULE_DIR / relpath
        text = path.read_text(encoding="utf-8", errors="replace")
        if stale_getenv in text or getenv_prototype not in text:
            raise RuntimeError(
                f"GNU Make {relpath} has a stale getenv declaration; "
                "modern C requires getenv(const char *)"
            )

    getopt_header = (SUBMODULE_DIR / "src/getopt.h").read_text(
        encoding="utf-8", errors="replace"
    )
    getopt_prototype = (
        "extern int getopt (int argc, char *const *argv, "
        "const char *shortopts);"
    )
    stale_getopt_block = (
        "#else /* not __GNU_LIBRARY__ */\n"
        "extern int getopt ();\n"
        "#endif /* __GNU_LIBRARY__ */"
    )
    if stale_getopt_block in getopt_header or getopt_prototype not in getopt_header:
        raise RuntimeError(
            "GNU Make src/getopt.h has a stale getopt declaration; "
            "modern C must not reinterpret getopt() as getopt(void)"
        )


def copy_source(revision, destination):
    shutil.rmtree(destination, ignore_errors=True)
    destination.parent.mkdir(parents=True, exist_ok=True)
    if git_checkout_available() and (SUBMODULE_DIR / ".git").exists():
        completed = subprocess.run(
            ["git", "-C", str(SUBMODULE_DIR), "archive", "--format=tar", revision],
            env=clean_git_environment(os.environ),
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
        )
        if completed.returncode != 0:
            raise RuntimeError("could not archive pinned GNU Make source")
        destination.mkdir(parents=True, exist_ok=True)
        with tarfile.open(fileobj=io.BytesIO(completed.stdout), mode="r:") as archive:
            archive.extractall(destination)
    else:
        shutil.copytree(SUBMODULE_DIR, destination, ignore=shutil.ignore_patterns(".git"))


def verify_gnulib_pin(source):
    # The fork's standalone bootstrap and QEMU must import the same source.
    # Never silently rewrite a different revision in the consumer.
    lines = (source / "bootstrap.conf").read_text(encoding="utf-8").splitlines()
    revisions = [line for line in lines if line.startswith("GNULIB_REVISION=")]
    if revisions != ["GNULIB_REVISION=" + GNULIB_COMMIT]:
        raise RuntimeError("GNU Make's gnulib pin differs from QEMU's audited revision")


def gnulib_cache_usable(path, git):
    if not (path / ".git").exists() or not (path / "gnulib-tool").is_file():
        return False
    try:
        head = run_text([git, "-C", str(path), "rev-parse", "HEAD"])
        dirty = run_text([
            git, "-C", str(path), "status", "--porcelain",
            "--untracked-files=no",
        ])
    except RuntimeError:
        return False
    return head == GNULIB_COMMIT and not dirty


def ensure_gnulib_cache(build_root, git):
    cache = build_root / "cache" / "gnulib" / GNULIB_COMMIT
    if gnulib_cache_usable(cache, git):
        print(f"WHP GNU Make gnulib cache: reused {cache}", file=sys.stderr)
        return cache

    cache.parent.mkdir(parents=True, exist_ok=True)
    staging = cache.parent / f".{GNULIB_COMMIT}.new.{os.getpid()}"
    shutil.rmtree(staging, ignore_errors=True)

    try:
        run_logged([git, "init", str(staging)])
        run_logged([git, "-C", str(staging), "remote", "add", "origin", GNULIB_URL])

        fetched = subprocess.run(
            [git, "-C", str(staging), "fetch", "--depth", "1",
             "origin", GNULIB_COMMIT],
            env=clean_git_environment(os.environ),
            stdout=sys.stderr,
            stderr=sys.stderr,
            check=False,
        )
        if fetched.returncode == 0:
            run_logged([
                git, "-C", str(staging), "checkout", "--detach", "FETCH_HEAD",
            ])
        else:
            # Some Git servers do not allow a shallow fetch by raw commit.
            # Fall back to the remote history only when that capability is
            # unavailable, then detach at the exact pinned commit.
            run_logged([git, "-C", str(staging), "fetch", "origin"])
            run_logged([
                git, "-C", str(staging), "checkout", "--detach", GNULIB_COMMIT,
            ])

        if not gnulib_cache_usable(staging, git):
            raise RuntimeError(
                f"downloaded gnulib cache is not pinned at {GNULIB_COMMIT}"
            )

        # Another bootstrap may have populated the same immutable cache while
        # this process was fetching. Prefer a valid existing copy.
        if gnulib_cache_usable(cache, git):
            shutil.rmtree(staging, ignore_errors=True)
            print(f"WHP GNU Make gnulib cache: reused {cache}", file=sys.stderr)
            return cache

        shutil.rmtree(cache, ignore_errors=True)
        os.replace(staging, cache)
    except BaseException:
        shutil.rmtree(staging, ignore_errors=True)
        raise

    print(f"WHP GNU Make gnulib cache: populated {cache}", file=sys.stderr)
    return cache


def generation_marker_text(
    revision, automake, aclocal, autoconf, autom4te, autoheader, autoreconf,
    sed, autopoint, config_shell, required_automake, required_autoconf,
    aclocal_path, m4,
):
    return (
        "MAKE_GENERATED_SCHEMA=3\n"
        f"MAKE_GIT_COMMIT={revision}\n"
        f"GNULIB_COMMIT={GNULIB_COMMIT}\n"
        f"REQUIRED_AUTOMAKE={required_automake}\n"
        f"REQUIRED_AUTOCONF={required_autoconf}\n"
        f"HOST_SYSTEM={platform.system()}\n"
        f"AUTOMAKE={automake}: {first_line([automake, '--version'])}\n"
        f"ACLOCAL={aclocal}: {first_line([aclocal, '--version'])}\n"
        f"AUTOCONF={autoconf}: {first_line([autoconf, '--version'])}\n"
        f"AUTOM4TE={autom4te}: {first_line([autom4te, '--version'])}\n"
        f"AUTOHEADER={autoheader}: {first_line([autoheader, '--version'])}\n"
        f"AUTORECONF={autoreconf}: {first_line([autoreconf, '--version'])}\n"
        f"CONFIG_SHELL={shell_identity(config_shell)}\n"
        f"SED={sed}\nSED_SHA256={provider_digest(sed)}\n"
        f"M4={m4}\nM4_SHA256={provider_digest(m4)}\n"
        f"AUTOPOINT={autopoint}: {first_line([autopoint, '--version'])}\n"
        f"ACLOCAL_PATH={aclocal_path}\n"
    )


def generated_source_usable(path, marker):
    marker_path = path / ".whp-make-generated"
    if not marker_path.is_file():
        return False
    if marker_path.read_text(encoding="utf-8", errors="replace") != marker:
        return False
    required = (
        path / "configure",
        path / "Makefile.in",
        path / "lib" / "Makefile.in",
        path / "build.cfg.in",
        path / "src" / "config.h.in",
        path / "build.sh",
        path / "scripts" / "verify-arm64e.sh",
        # GNU Make uses AM_GNU_GETTEXT in configure.ac. Autopoint must
        # have staged the macro, or this cache cannot be safely reused.
        path / "m4" / "gettext.m4",
    )
    return all(item.is_file() for item in required)


def ensure_generated_source(
    build_root, revision, gnulib_source, env, config_shell, marker
):
    cache = build_root / "cache" / "make-generated"
    if generated_source_usable(cache, marker):
        print(
            f"WHP GNU Make generated source cache: reused {cache}",
            file=sys.stderr,
        )
        return cache

    cache.parent.mkdir(parents=True, exist_ok=True)
    staging = cache.parent / f".make-generated.new.{os.getpid()}"
    old_cache = cache.parent / f".make-generated.old.{os.getpid()}"
    shutil.rmtree(staging, ignore_errors=True)
    shutil.rmtree(old_cache, ignore_errors=True)

    try:
        copy_source(revision, staging)
        verify_gnulib_pin(staging)

        generation_env = env.copy()
        for key in ("MAKE", "MAKE_CMD", "CC", "PKG_CONFIG"):
            generation_env.pop(key, None)

        run_logged(
            [
                config_shell, str(staging / "bootstrap"),
                "--gen", "--no-git", "--skip-po", "--force",
                "--no-bootstrap-sync",
            ],
            cwd=staging,
            env=generation_env,
        )
        if not (staging / "configure").is_file():
            raise RuntimeError(
                "GNU Make bootstrap did not generate configure"
            )

        (staging / ".whp-make-generated").write_text(
            marker, encoding="utf-8"
        )
        if not generated_source_usable(staging, marker):
            raise RuntimeError(
                "GNU Make generated source cache failed validation"
            )

        if generated_source_usable(cache, marker):
            shutil.rmtree(staging, ignore_errors=True)
            print(
                f"WHP GNU Make generated source cache: reused {cache}",
                file=sys.stderr,
            )
            return cache

        if cache.exists():
            os.replace(cache, old_cache)
        try:
            os.replace(staging, cache)
        except BaseException:
            if old_cache.exists() and not cache.exists():
                os.replace(old_cache, cache)
            raise
        shutil.rmtree(old_cache, ignore_errors=True)
    except BaseException:
        shutil.rmtree(staging, ignore_errors=True)
        raise

    print(
        f"WHP GNU Make generated source cache: populated {cache}",
        file=sys.stderr,
    )
    return cache


def marker_text(revision, seed_make, automake, aclocal, autoconf, autom4te,
                autoheader, autoreconf, cc, sed, git, autopoint, pkg_config,
                config_shell, required_automake, required_autoconf,
                aclocal_path, sdkroot, m4):
    return (
        f"MAKE_BOOTSTRAP_SCHEMA={MAKE_BOOTSTRAP_SCHEMA}\n"
        f"MAKE_GIT_COMMIT={revision}\n"
        f"GNULIB_COMMIT={GNULIB_COMMIT}\n"
        f"REQUIRED_AUTOMAKE={required_automake}\n"
        f"REQUIRED_AUTOCONF={required_autoconf}\n"
        f"HOST_SYSTEM={platform.system()}\n"
        f"HOST_MACHINE={platform.machine()}\n"
        f"SDKROOT={sdkroot}\n"
        f"SEED_MAKE={seed_make}: {first_line([seed_make, '--version'])}\n"
        f"AUTOMAKE={automake}: {first_line([automake, '--version'])}\n"
        f"ACLOCAL={aclocal}: {first_line([aclocal, '--version'])}\n"
        f"AUTOCONF={autoconf}: {first_line([autoconf, '--version'])}\n"
        f"AUTOM4TE={autom4te}: {first_line([autom4te, '--version'])}\n"
        f"AUTOHEADER={autoheader}: {first_line([autoheader, '--version'])}\n"
        f"AUTORECONF={autoreconf}: {first_line([autoreconf, '--version'])}\n"
        f"CONFIG_SHELL={shell_identity(config_shell)}\n"
        f"CC={cc}: {first_line([cc, '--version'])}\n"
        f"SED={sed}\nSED_SHA256={provider_digest(sed)}\n"
        f"M4={m4}\nM4_SHA256={provider_digest(m4)}\n"
        f"GIT={git}: {first_line([git, '--version'])}\n"
        f"AUTOPOINT={autopoint}: {first_line([autopoint, '--version'])}\n"
        f"PKG_CONFIG={pkg_config}: {first_line([pkg_config, '--version'])}\n"
        f"ACLOCAL_PATH={aclocal_path}\n"
        f"CONFIGURE_ARGS={shlex.join(MAKE_CONFIGURE_ARGS)}\n"
        "PROFILE=tool-only-no-nls-no-guile\n"
    )


@contextmanager
def make_bootstrap_lock(build_root):
    """Keep concurrent Make bootstraps from replacing the same prefix/work."""
    import fcntl  # The QEMU POSIX bootstrap runs on Linux and macOS.

    directory = build_root / "deps"
    directory.mkdir(parents=True, exist_ok=True)
    lock = directory / ".whp-make.lock"
    descriptor = os.open(
        lock, os.O_RDWR | os.O_CREAT | getattr(os, "O_NOFOLLOW", 0), 0o600
    )
    try:
        try:
            fcntl.flock(descriptor, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError as exc:
            raise RuntimeError(
                f"another WHP GNU Make bootstrap is using {build_root}; "
                "the existing installation was not modified"
            ) from exc
        yield
    finally:
        os.close(descriptor)


def recover_make_install(prefix):
    """Restore an interrupted publication before inspecting the Make cache."""
    previous = prefix.with_name(".whp-make-previous")
    if prefix.is_symlink() or previous.is_symlink():
        raise RuntimeError(f"refusing symlinked GNU Make install/recovery: {prefix}")
    if previous.exists():
        if prefix.exists() or not previous.is_dir():
            raise RuntimeError(
                f"GNU Make has an ambiguous previous installation: {previous}; "
                "refusing to delete or overwrite either directory"
            )
        previous.rename(prefix)


def publish_make_install(prefix, built, marker, arch=""):
    """Stage and validate Make before replacing any existing installation."""
    previous = prefix.with_name(".whp-make-previous")
    if prefix.is_symlink() or previous.exists() or previous.is_symlink():
        raise RuntimeError(f"GNU Make prefix/recovery is not safe: {prefix}")
    if prefix.exists() and not prefix.is_dir():
        raise RuntimeError(f"GNU Make install is not a directory: {prefix}")

    prefix.parent.mkdir(parents=True, exist_ok=True)
    staged = pathlib.Path(tempfile.mkdtemp(
        prefix=".whp-make-stage-", dir=prefix.parent
    ))
    try:
        bindir = staged / "bin"
        bindir.mkdir()
        installed = bindir / "make"
        shutil.copy2(built, installed)
        installed.chmod(installed.stat().st_mode | 0o111)
        gmake = bindir / "gmake"
        try:
            gmake.symlink_to("make")
        except OSError:
            shutil.copy2(installed, gmake)
            gmake.chmod(gmake.stat().st_mode | 0o111)

        (staged / ".whp-make-bootstrap").write_text(
            marker, encoding="utf-8"
        )
        if not managed_make_usable(installed, arch) or not managed_make_usable(gmake, arch):
            raise RuntimeError("staged GNU Make binaries failed validation")

        if prefix.exists():
            prefix.rename(previous)
        try:
            staged.rename(prefix)
        except BaseException:
            if previous.exists():
                previous.rename(prefix)
            raise
        if previous.exists():
            shutil.rmtree(previous)
    finally:
        if staged.exists():
            shutil.rmtree(staged)


def bootstrap(build_root):
    with make_bootstrap_lock(build_root):
        recover_make_install(build_root / "deps" / "make")
        with tempfile.TemporaryDirectory(prefix="whp-make-ld-") as bridge:
            return _bootstrap_locked(build_root, pathlib.Path(bridge))


def make_bootstrap_environment(source):
    env = clean_host_environment(source)
    # Guile and nested Gnulib source choices are explicitly owned by Make.
    for key in ("GUILE_CFLAGS", "GUILE_LIBS", "GNULIB_SRCDIR", "GNULIB_URL"):
        env.pop(key, None)
    bind_host_archive_tools(source, env, "GNU Make")
    bind_host_linker(source, env, "GNU Make")
    return env


def _bootstrap_locked(build_root, bridge):
    revision = ensure_source()
    validate_autoconf_contract()
    validate_modern_c_prototypes()
    required_automake = bootstrap_required_version("automake")
    required_autoconf = bootstrap_required_version("autoconf")
    seed_make = select_seed_make()
    automake, aclocal = select_automake_pair(required_automake)
    autoconf, autom4te, autoheader, autoreconf = select_autoconf_suite(
        required_autoconf
    )
    sdkroot = select_macos_sdkroot()
    if sdkroot:
        # Reuse the exact SDK for the cc.sh probe, configure, and build.sh.
        os.environ["SDKROOT"] = sdkroot
    cc = select_cc()
    bootstrap_cflags = select_bootstrap_cflags("make", cc)
    arch, deployment, bootstrap_cflags = native_make_cflags(
        sdkroot, bootstrap_cflags
    )
    bootstrap_ldflags = select_bootstrap_ldflags(
        "make", cc, cflags=bootstrap_cflags
    )
    sed = select_make_sed()
    m4 = select_make_m4()
    git = tool("git")
    autopoint = run_text([sys.executable, str(seed_directory(ROOT) / "maintainer-tool.py"),
                          "autopoint", "--autopoint-version", "0.19.4", "--print-seed"])
    pkg_config = select_make_pkg_config()
    inherited_aclocal_path = os.environ.get("ACLOCAL_PATH", "")
    pkg_aclocal_dir = pkg_config_aclocal_dir(
        pkg_config, aclocal=aclocal, inherited=inherited_aclocal_path
    )
    aclocal_path = validated_aclocal_path(
        pkg_aclocal_dir, inherited_aclocal_path
    )
    config_shell = select_config_shell()

    prefix = build_root / "deps" / "make"
    work = build_root / "bootstrap" / "make"
    source = work / "source"
    objects = work / "build"
    marker_path = prefix / ".whp-make-bootstrap"
    marker = marker_text(
        revision, seed_make, automake, aclocal, autoconf, autom4te,
        autoheader, autoreconf, cc, sed, git, autopoint, pkg_config,
        config_shell, required_automake, required_autoconf, aclocal_path,
        sdkroot, m4,
    )
    env = make_bootstrap_environment(os.environ)
    marker += host_linker_identity(env)
    if arch:
        marker += f"MACOS_ARCH={arch}\nMACOS_DEPLOYMENT={deployment}\n"
    if bootstrap_cflags:
        marker += f"BOOTSTRAP_CFLAGS={bootstrap_cflags}\n"
    if bootstrap_ldflags:
        marker += f"BOOTSTRAP_LDFLAGS={bootstrap_ldflags}\n"
    if marker_path.is_file() and marker_path.read_text(encoding="utf-8") == marker and managed_make_usable(prefix / "bin" / "make", arch) and managed_make_usable(prefix / "bin" / "gmake", arch):
        return prefix

    # The old managed Make remains available throughout source preparation,
    # configuration and compilation; only publication changes the prefix.
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True, exist_ok=True)
    gnulib_source = ensure_gnulib_cache(build_root, git)
    objects.mkdir(parents=True, exist_ok=True)

    seed_bin = work / "seed-bin"
    seed_bin.mkdir(parents=True, exist_ok=True)
    seed_sed = seed_bin / "sed"
    for target, provider in ((seed_sed, sed), (seed_bin / "m4", m4)):
        try:
            target.symlink_to(provider)
        except OSError:
            shutil.copy2(provider, target)
            target.chmod(target.stat().st_mode | 0o111)

    linker_flag = host_linker_flag(env, bridge, "GNU Make")

    autopoint_launcher = seed_bin / "autopoint"
    autopoint_launcher.write_text(f'#!/bin/sh\nexec {shlex.quote(autopoint)} "$@"\n', encoding="utf-8")
    autopoint_launcher.chmod(0o755)

    env.update({
        "MAKE": seed_make,
        "MAKE_CMD": seed_make,
        "CC": cc,
        "CC_FOR_BUILD": cc,
        "AUTOMAKE": automake,
        "ACLOCAL": aclocal,
        "AUTOCONF": autoconf,
        "AUTOM4TE": autom4te,
        "AUTOHEADER": autoheader,
        "AUTORECONF": autoreconf,
        "AUTOPOINT": "autopoint",
        "PKG_CONFIG": pkg_config,
        "SED": sed,
        "M4": m4,
        "GNULIB_URL": GNULIB_URL,
        "GNULIB_SRCDIR": str(gnulib_source),
        "CONFIG_SHELL": config_shell,
        "SHELL": config_shell,
        "MAKEINFO": "true",
        "ACLOCAL_PATH": aclocal_path,
    })
    if sdkroot:
        env["SDKROOT"] = sdkroot
    if bootstrap_cflags:
        env["CFLAGS"] = bootstrap_cflags
    if bootstrap_ldflags or linker_flag:
        env["LDFLAGS"] = " ".join(flag for flag in (bootstrap_ldflags, linker_flag) if flag)
    env["PATH"] = os.pathsep.join([
        str(seed_bin),
        str(pathlib.Path(automake).parent),
        str(pathlib.Path(autoconf).parent),
        str(pathlib.Path(pkg_config).parent),
        env.get("PATH", ""),
    ])

    validate_configure_compiler(cc, env, work, arch)

    generation_marker = generation_marker_text(
        revision, automake, aclocal, autoconf, autom4te, autoheader,
        autoreconf, sed, autopoint, config_shell, required_automake,
        required_autoconf, aclocal_path, m4,
    )
    generated_source = ensure_generated_source(
        build_root, revision, gnulib_source, env, config_shell,
        generation_marker,
    )
    shutil.copytree(
        generated_source,
        source,
        ignore=shutil.ignore_patterns(".whp-make-generated"),
    )

    print(
        f"WHP GNU Make bootstrap: {revision} -> {prefix} "
        f"(seed {seed_make}, gnulib {GNULIB_COMMIT})",
        file=sys.stderr,
    )
    configure = source / "configure"
    run_logged(
        [config_shell, str(configure), f"--prefix={prefix}", *MAKE_CONFIGURE_ARGS],
        cwd=objects, env=env,
    )

    configured_outputs = (
        objects / "build.cfg",
        objects / "config.status",
        objects / "Makefile",
        objects / "lib" / "Makefile",
        objects / "src" / "config.h",
        objects / "build.sh",
    )
    missing = [str(path) for path in configured_outputs if not path.is_file()]
    if missing:
        raise RuntimeError(
            "GNU Make configure did not produce required bootstrap files: "
            + ", ".join(missing)
        )

    # configure.ac deliberately AC_CONFIG_LINKS build.sh into the build tree.
    # Consume that configured entry rather than bypassing config.status by
    # reaching back into the staged source tree.
    configured_build = objects / "build.sh"
    run_logged([config_shell, str(configured_build)], cwd=objects, env=env)

    built = objects / "make"
    if not managed_make_usable(built, arch):
        raise RuntimeError(f"GNU Make build.sh did not produce a usable {arch or 'native'} binary")

    publish_make_install(prefix, built, marker, arch)
    return prefix


def main(argv):
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", required=True)
    args = parser.parse_args(argv)
    try:
        prefix = bootstrap(pathlib.Path(args.build_dir).expanduser().resolve())
    except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
        print(f"error: WHP GNU Make bootstrap failed: {exc}", file=sys.stderr)
        return 1
    print(prefix)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
