#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build the pinned WHP GNU Automake as a host-side generator.

Automake's Git bootstrap is deliberately self-hosting: it creates temporary
aclocal/automake scripts from its own sources, so an installed Automake is not
needed. It consumes the selected sed seed plus Perl, Autoconf/autom4te,
and GNU Make. Documentation generation is opt-in; Texinfo is only needed
when building the manuals.
"""

from __future__ import annotations

import argparse
import hashlib
import io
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
from bootstrap_env import seed_directory
from bootstrap_env import probe_timeout
from bootstrap_env import reconcile_submodule
from bootstrap_env import (clean_host_environment, select_native_cc,
                           select_native_sdk, select_bootstrap_cflags,
                           select_bootstrap_ldflags)
SUBMODULE_REL = pathlib.Path("toolchains/automake")
SUBMODULE_DIR = ROOT / SUBMODULE_REL
SED_ADAPTER = seed_directory(ROOT) / "sed.sh"
AUTOMAKE_BOOTSTRAP_SCHEMA = "10"


def run_text(
    command: List[str],
    *,
    cwd: pathlib.Path | None = None,
    env: dict[str, str] | None = None,
    timeout: float | None = None,
) -> str:
    completed = subprocess.run(
        command,
        cwd=cwd,
        env=env,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=timeout,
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


def explicit_tool(env_name: str) -> str | None:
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


def perl_runtime_identity(perl: str) -> str:
    """Exercise native XS code and record the selected Perl configuration."""
    program = r"""
use strict;
use warnings;
use Config;
use Cwd ();
use POSIX ();
use Fcntl ();
my $cwd = Cwd::getcwd();
die "Cwd::getcwd failed" unless defined $cwd && length $cwd;
my @host = POSIX::uname();
die "POSIX::uname failed" unless @host;
my $flags = Fcntl::O_RDONLY();
if (defined $Config{useithreads} && $Config{useithreads} eq 'define') {
    require threads;
    require Thread::Queue;
    my $queue = Thread::Queue->new();
    my $thread = threads->create(sub { $queue->enqueue(42); });
    $thread->join();
    die "Perl thread queue failed" unless $queue->dequeue_nb() == 42;
}
for my $key (qw(version archname osname osvers useithreads
                usemultiplicity ptrsize ivsize byteorder)) {
    print "$key=", (defined $Config{$key} ? $Config{$key} : ""), "\n";
}
"""
    try:
        identity = run_text([perl, "-e", program],
                            env=clean_host_environment(os.environ), timeout=probe_timeout())
    except (RuntimeError, subprocess.TimeoutExpired) as exc:
        raise RuntimeError(f"Automake Perl native runtime probe failed: {exc}") from exc
    if not identity or "archname=" not in identity:
        raise RuntimeError(f"Automake Perl returned no architecture identity: {perl}")
    # Config archname is provenance, not proof of a Mach-O CPU subtype.
    return identity.replace("\n", ";")


def select_seed_perl() -> str:
    # A native Perl is required by source generation. Validate it once
    # through the same seed adapter instead of trusting a path-only probe.
    adapter = seed_directory(ROOT) / "perl.sh"
    if not adapter.is_file():
        raise RuntimeError(f"QEMU Perl seed is unavailable: {adapter}")
    completed = subprocess.run(
        ["/bin/sh", str(adapter), "--print-autotools-seed"],
        env=clean_host_environment(os.environ),
        text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
    )
    selected = completed.stdout.strip()
    if completed.returncode != 0 or not selected:
        raise RuntimeError(
            "Autotools bootstrap requires Perl with its runtime modules: "
            + (completed.stderr.strip() or "Perl >= 5.6 is unavailable")
        )
    return selected


def select_gnu_make() -> str:
    requested = explicit_tool("MAKE_CMD") or explicit_tool("MAKE")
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
            env=clean_host_environment(os.environ),
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            check=False,
        )
        if completed.returncode == 0 and "GNU Make" in completed.stdout:
            return path
    raise RuntimeError("GNU Make is required to bootstrap GNU Automake")



def documentation_enabled() -> bool:
    value = os.environ.get("WHP_AUTOMAKE_DOCS", "0")
    if value in ("0", "n"):
        return False
    if value in ("1", "y"):
        return True
    raise RuntimeError("WHP_AUTOMAKE_DOCS must be 0/1 or n/y")


def documentation_make_args(enabled: bool) -> list[str]:
    # Keep all normal script/data installation targets, including auxiliary
    # texinfo.tex. Empty only Automake's own documentation primaries.
    if enabled:
        return []
    return ["INFO_DEPS=", "info_TEXINFOS=", "man1_MANS=",
            "dist_doc_DATA=", "am__can_run_installinfo=false"]


def select_makeinfo() -> str:
    """Select an already installed GNU Texinfo converter through its seed.

    The POSIX seed owns executable admission, version identity and a real
    document conversion. Do not replicate its provider-selection logic here.
    Automake-specific overrides apply only to this consumer; generic
    WHP_MAKEINFO_SEED/MAKEINFO remain the seed's ordinary precedence.
    """
    adapter = seed_directory(ROOT) / "makeinfo.sh"
    if not adapter.is_file():
        raise RuntimeError(f"QEMU GNU Texinfo makeinfo seed is missing: {adapter}")
    env = clean_host_environment(os.environ)
    specialized = env.get("WHP_AUTOMAKE_MAKEINFO_SEED")
    if specialized:
        env["WHP_MAKEINFO_SEED"] = specialized
    completed = subprocess.run(
        ["/bin/sh", str(adapter), "--print-seed"],
        env=env, text=True, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, check=False,
    )
    selected = completed.stdout.strip()
    if completed.returncode != 0 or not selected:
        raise RuntimeError(
            "GNU Texinfo makeinfo is required for a Git-source "
            "Automake bootstrap: "
            + (completed.stderr.strip() or "no usable native makeinfo seed")
        )
    return selected

def select_gnu_m4() -> str:
    """Lock a GNU M4 root before the independent Autoconf seed runs.

    Delegate identity, minimum version, macro, trace and frozen-state
    admission to the GNU-specific seed. Do not treat generic m4 as GNU.
    """
    adapter = seed_directory(ROOT) / "gnum4.sh"
    if not adapter.is_file():
        raise RuntimeError(f"QEMU GNU M4 seed is missing: {adapter}")
    env = clean_host_environment(os.environ)
    # M4 is an intentional seed override, not a target compiler setting.
    if "M4" in os.environ:
        env["M4"] = os.environ["M4"]
    completed = subprocess.run(
        ["/bin/sh", str(adapter), "--print-seed"],
        env=env,
        text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
    )
    selected = completed.stdout.strip()
    if completed.returncode != 0 or not selected:
        raise RuntimeError(
            "Automake needs validated GNU M4 before its Autoconf seed: "
            + (completed.stderr.strip() or "no usable GNU M4 seed")
        )
    return selected


def select_seed_sed() -> str:
    if not SED_ADAPTER.is_file() or not os.access(SED_ADAPTER, os.X_OK):
        raise RuntimeError(f"QEMU sed seed adapter is unavailable: {SED_ADAPTER}")

    env = clean_host_environment(os.environ)
    requested = (
        os.environ.get("WHP_AUTOMAKE_SED_SEED")
        or os.environ.get("WHP_SED_SEED", "")
    )
    if requested:
        env["WHP_SED_SEED"] = requested
    completed = subprocess.run(
        [str(SED_ADAPTER), "--print-seed"],
        env=env,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    seed = completed.stdout.strip()
    if completed.returncode != 0 or not seed:
        detail = completed.stderr.strip()
        raise RuntimeError(
            "QEMU sed.sh could not resolve the Automake bootstrap seed"
            + (f": {detail}" if detail else "")
        )
    return seed


def first_line(command: List[str]) -> str:
    output = run_text(command, env=clean_host_environment(os.environ))
    return output.splitlines()[0] if output else ""


def tolerant_identity(command: List[str]) -> str:
    completed = subprocess.run(
        command,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    output = completed.stdout.strip()
    first = output.splitlines()[0] if output else "<no version output>"
    return f"exit={completed.returncode}: {first}"


def git_checkout_available() -> bool:
    return shutil.which("git") is not None and (ROOT / ".git").exists()



def archive_source_signature() -> str:
    candidates = (
        SUBMODULE_DIR / "bootstrap",
        SUBMODULE_DIR / "configure.ac",
        SUBMODULE_DIR / "Makefile.am",
        SUBMODULE_DIR / "bin" / "automake.in",
        SUBMODULE_DIR / "bin" / "aclocal.in",
    )
    for path in candidates:
        if not path.is_file():
            raise RuntimeError(
                f"bundled Automake source is unavailable: {SUBMODULE_DIR}"
            )
    # The archive fallback must cover the same source inputs as copy_source,
    # including M4 macros, Perl modules and Makefile fragments.
    digest = hashlib.sha256()
    for root, dirs, files in os.walk(SUBMODULE_DIR):
        directory = pathlib.Path(root)
        dirs[:] = sorted(name for name in dirs if name != ".git")
        for name in dirs:
            path = directory / name
            if path.is_symlink():
                raise RuntimeError(f"unsupported Automake archive directory symlink: {path}")
        for name in sorted(files):
            if name == ".git":
                continue
            path = directory / name
            if not path.is_file():
                raise RuntimeError(f"unsupported Automake archive input: {path}")
            digest.update(os.fsencode(path.relative_to(SUBMODULE_DIR)))
            digest.update(b"\0")
            digest.update(str(path.stat().st_mode & 0o777).encode("ascii"))
            digest.update(b"\0")
            content = hashlib.sha256()
            with path.open("rb") as stream:
                for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                    content.update(chunk)
            digest.update(content.digest())
    return "archive-" + digest.hexdigest()


def ensure_source() -> str:
    if not git_checkout_available():
        return archive_source_signature()

    revision = reconcile_submodule(ROOT, SUBMODULE_REL)

    dirty = run_text([
        "git", "-C", str(SUBMODULE_DIR), "status", "--porcelain",
        "--untracked-files=no",
    ])
    if dirty:
        raise RuntimeError(
            "Automake submodule has tracked changes; commit them in the "
            "Automake fork and update the QEMU gitlink"
        )
    return revision


def copy_source(revision: str, destination: pathlib.Path) -> None:
    shutil.rmtree(destination, ignore_errors=True)
    destination.parent.mkdir(parents=True, exist_ok=True)

    if git_checkout_available() and (SUBMODULE_DIR / ".git").exists():
        completed = subprocess.run(
            [
                "git", "-C", str(SUBMODULE_DIR),
                "archive", "--format=tar", revision,
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            check=False,
        )
        if completed.returncode != 0:
            detail = completed.stderr.decode("utf-8", errors="replace").strip()
            raise RuntimeError(
                f"could not archive Automake revision {revision}"
                + (f": {detail}" if detail else "")
            )
        destination.mkdir(parents=True, exist_ok=True)
        with tarfile.open(
            fileobj=io.BytesIO(completed.stdout), mode="r:"
        ) as archive:
            archive.extractall(destination)
    else:
        shutil.copytree(
            SUBMODULE_DIR,
            destination,
            ignore=shutil.ignore_patterns(".git"),
        )

    # Automake's bootstrap intentionally checks only that a .git directory is
    # present; its own comment explicitly permits this for non-checkout trees.
    (destination / ".git").mkdir(exist_ok=True)


def automake_pair_usable(prefix: pathlib.Path) -> bool:
    automake = prefix / "bin" / "automake"
    aclocal = prefix / "bin" / "aclocal"
    for path, marker in (
        (automake, "GNU automake"),
        (aclocal, "GNU automake"),
    ):
        if not path.is_file() or not os.access(path, os.X_OK):
            return False
        completed = subprocess.run(
            [str(path), "--version"],
            env=clean_host_environment(os.environ),
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            check=False,
        )
        if completed.returncode != 0 or marker not in completed.stdout:
            return False
    # --version does not load the installed macro files. A relocated or
    # incomplete share/aclocal-* directory must invalidate the managed cache
    # before downstream Autoconf invokes this aclocal.
    env = clean_host_environment(os.environ)
    # Test the candidate installation, not an older promoted pair.
    env.pop("WHP_AUTOMAKE_PREFIX", None)
    env["WHP_AUTOMAKE_SEED"] = str(automake)
    env["WHP_ACLOCAL_SEED"] = str(aclocal)
    checked = subprocess.run(
        ["/bin/sh", str(seed_directory(ROOT) / "automake.sh"), "--check-macros"],
        env=env, text=True, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, check=False,
    )
    if checked.returncode:
        print(
            "WHP Automake installed macro check failed: "
            + (checked.stderr.strip() or str(aclocal)),
            file=sys.stderr,
        )
        return False
    return True


def marker_text(
    revision: str,
    seed: str,
    perl: str,
    autoconf: str,
    autom4te: str,
    make: str,
    makeinfo: str | None,
    m4: str,
    cc: str,
    config_shell: str,
) -> str:
    doc_identity = (f"{makeinfo}: {first_line([makeinfo, '--version'])}"
                    if makeinfo is not None else "disabled")
    return (
        f"AUTOMAKE_BOOTSTRAP_SCHEMA={AUTOMAKE_BOOTSTRAP_SCHEMA}\n"
        f"AUTOMAKE_GIT_COMMIT={revision}\n"
        f"SEED_SED={seed}: {tolerant_identity([seed, '--version'])}\n"
        f"PERL={perl}: {first_line([perl, '--version'])}\n"
        f"PERL_RUNTIME={perl_runtime_identity(perl)}\n"
        f"HOST_SYSTEM={platform.system()}\n"
        f"HOST_MACHINE={platform.machine()}\n"
        f"AUTOCONF={autoconf}: {first_line([autoconf, '--version'])}\n"
        f"AUTOM4TE={autom4te}: {first_line([autom4te, '--version'])}\n"
        f"MAKE={make}: {first_line([make, '--version'])}\n"
        f"BUILD_DOCS={int(makeinfo is not None)}\n"
        f"MAKEINFO={doc_identity}\n"
        f"M4_PATH={m4}\n"
        f"M4_VERSION={first_line([m4, '--version'])}\n"
        f"CC_FOR_BUILD={cc}: {first_line([cc, '--version'])}\n"
        f"CONFIG_SHELL={config_shell}\n"
        f"SDKROOT={os.environ.get('SDKROOT', '')}\n"
        f"MACOSX_DEPLOYMENT_TARGET={os.environ.get('MACOSX_DEPLOYMENT_TARGET', '')}\n"
    )



def select_seed_autoconf_pair(build_root: pathlib.Path) -> tuple[str, str]:
    """Use one verified external Autoconf/autom4te seed to break the cycle.

    Automake's Git bootstrap invokes Autoconf; the managed Autoconf build
    itself needs Automake. Neither may select Autoconf output being built
    later in this same tree.
    """
    adapter = seed_directory(ROOT) / "autoconf.sh"
    if not adapter.is_file():
        raise RuntimeError(f"QEMU Autoconf seed adapter is unavailable: {adapter}")
    selected = []
    for flag in ("--print-seed", "--print-autom4te"):
        completed = subprocess.run(
            ["/bin/sh", str(adapter), flag], text=True,
            env=clean_host_environment(os.environ),
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
        )
        candidate = completed.stdout.strip()
        if completed.returncode or not candidate:
            raise RuntimeError(
                "Automake bootstrap requires an independent seed "
                "Autoconf/autom4te pair to break the source-bootstrap cycle: "
                + (completed.stderr.strip() or flag)
            )
        selected.append(candidate)
    managed_root = (build_root / "deps" / "autoconf").resolve()
    for variable, candidate in zip(("AUTOCONF", "AUTOM4TE"), selected):
        resolved = pathlib.Path(candidate).resolve()
        if resolved == managed_root or managed_root in resolved.parents:
            raise RuntimeError(
                f"{variable} points into managed Autoconf output ({candidate}); "
                "Automake bootstrap needs an independent seed Autoconf/autom4te "
                "pair to break the source-bootstrap cycle"
            )
    return selected[0], selected[1]


def restore_previous_install(prefix: pathlib.Path, backup: pathlib.Path) -> None:
    """Recover a previous Automake installation after a failed rebuild."""
    if not backup.exists():
        return
    if prefix.exists():
        shutil.rmtree(prefix)
    backup.rename(prefix)


def bootstrap(build_root: pathlib.Path) -> pathlib.Path:
    # Validate external maintainer tools before fetching/copying any sources.
    seed = select_seed_sed()
    perl = select_seed_perl()
    m4 = select_gnu_m4()
    autoconf, autom4te = select_seed_autoconf_pair(build_root)
    make = select_gnu_make()
    build_docs = documentation_enabled()
    makeinfo = select_makeinfo() if build_docs else None
    doc_args = documentation_make_args(build_docs)
    sdkroot = select_native_sdk(ROOT)
    if sdkroot:
        # cc.sh validates the same SDK; configure must receive it as well.
        os.environ["SDKROOT"] = sdkroot
    cc = select_native_cc(ROOT)
    bootstrap_cflags = select_bootstrap_cflags("automake", cc)
    bootstrap_ldflags = select_bootstrap_ldflags(
        "automake", cc, cflags=bootstrap_cflags
    )
    config_shell = explicit_tool("CONFIG_SHELL") or "/bin/sh"
    revision = ensure_source()

    prefix = build_root / "deps" / "automake"
    work = build_root / "bootstrap" / "automake"
    source = work / "source"
    objects = work / "build"
    marker_path = prefix / ".whp-automake-bootstrap"
    backup = build_root / "bootstrap" / "automake-previous-install"

    marker = marker_text(
        revision, seed, perl, autoconf, autom4te, make, makeinfo, m4, cc,
        config_shell
    )
    if bootstrap_cflags:
        marker += f"BOOTSTRAP_CFLAGS={bootstrap_cflags}\n"
    if bootstrap_ldflags:
        marker += f"BOOTSTRAP_LDFLAGS={bootstrap_ldflags}\n"
    # Resolve any interrupted installation swap before considering the cache.
    # Preserve a completed replacement only when its marker and tools pass.
    if backup.exists():
        if (
            marker_path.is_file()
            and marker_path.read_text(encoding="utf-8", errors="replace") == marker
            and automake_pair_usable(prefix)
        ):
            shutil.rmtree(backup)
            return prefix
        restore_previous_install(prefix, backup)

    if (
        marker_path.is_file()
        and marker_path.read_text(encoding="utf-8", errors="replace") == marker
        and automake_pair_usable(prefix)
    ):
        return prefix

    # Prepare input sources without disturbing a previous installed pair.
    shutil.rmtree(work, ignore_errors=True)
    prefix.parent.mkdir(parents=True, exist_ok=True)
    work.mkdir(parents=True, exist_ok=True)
    copy_source(revision, source)
    objects.mkdir(parents=True, exist_ok=True)

    seed_bin = work / "seed-bin"
    seed_bin.mkdir(parents=True, exist_ok=True)
    seed_link = seed_bin / "sed"
    try:
        seed_link.symlink_to(SED_ADAPTER)
    except OSError:
        shutil.copy2(SED_ADAPTER, seed_link)
        seed_link.chmod(seed_link.stat().st_mode | 0o111)

    # Autotools may call literal "m4" even with M4 set. Make both spellings
    # resolve to the same validated GNU provider inside this bootstrap.
    m4_link = seed_bin / "m4"
    try:
        m4_link.symlink_to(m4)
    except OSError:
        shutil.copy2(m4, m4_link)
        m4_link.chmod(m4_link.stat().st_mode | 0o111)

    env = clean_host_environment(os.environ)
    for key in ("AUTOMAKE", "ACLOCAL", "WHP_AUTOMAKE_SEED",
                "WHP_ACLOCAL_SEED", "WHP_AUTOMAKE_PREFIX"):
        env.pop(key, None)
    env["CC"] = cc
    if bootstrap_cflags:
        env["CFLAGS"] = bootstrap_cflags
    if bootstrap_ldflags:
        env["LDFLAGS"] = bootstrap_ldflags
    env["CC_FOR_BUILD"] = cc
    env["MAKE"] = make
    env["MAKE_CMD"] = make
    env["MAKEINFO"] = makeinfo if makeinfo is not None else "false"
    env["CONFIG_SHELL"] = config_shell
    env["SHELL"] = config_shell
    env["PERL"] = perl
    env["AUTOCONF"] = autoconf
    env["AUTOM4TE"] = autom4te
    env["M4"] = m4
    env["WHP_SED_SEED"] = seed
    env["SED"] = str(SED_ADAPTER)
    env["PATH"] = str(seed_bin) + os.pathsep + env.get("PATH", "")

    print(
        f"WHP Automake bootstrap: {revision} -> {prefix} "
        f"(Perl {perl}, GNU M4 {m4}, seed sed {seed}, "
        f"documentation={'enabled' if build_docs else 'disabled'})",
        file=sys.stderr,
    )
    # Installed Automake/Perl scripts embed the final prefix; a relocated
    # staging installation would leave broken references after renaming.
    if prefix.exists():
        prefix.rename(backup)
    try:
        run_logged(
            [config_shell, str(source / "bootstrap")],
            cwd=source,
            env=env,
        )
        configure = source / "configure"
        if not configure.is_file():
            raise RuntimeError("Automake bootstrap did not generate configure")

        run_logged(
            [config_shell, str(configure), f"--prefix={prefix}"],
            cwd=objects,
            env=env,
        )
        run_logged(
            [make, "-j", str(max(1, int(os.environ.get("JOBS", os.cpu_count() or 1)))), *doc_args],
            cwd=objects,
            env=env,
        )
        run_logged([make, "install", *doc_args], cwd=objects, env=env)

        if not automake_pair_usable(prefix):
            raise RuntimeError(
                f"bootstrapped Automake/aclocal pair is not usable: {prefix}"
            )
        marker_path.write_text(marker, encoding="utf-8")
    except (OSError, RuntimeError, subprocess.SubprocessError):
        if backup.exists():
            restore_previous_install(prefix, backup)
            print("WHP Automake: restored previous installation", file=sys.stderr)
        else:
            shutil.rmtree(prefix, ignore_errors=True)
        raise

    if backup.exists():
        shutil.rmtree(backup)
    return prefix


def main(argv: List[str]) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", required=True)
    args = parser.parse_args(argv)
    try:
        prefix = bootstrap(pathlib.Path(args.build_dir).expanduser().resolve())
    except (OSError, RuntimeError, subprocess.SubprocessError) as exc:
        print(f"error: WHP Automake bootstrap failed: {exc}", file=sys.stderr)
        return 1
    print(prefix)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
