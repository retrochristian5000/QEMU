#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Independent host seeds for GNU source-maintainer tools (not runtime libraries)."""
import argparse
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile

ROLES = {
    "autopoint": (r"autopoint \(GNU gettext(?:-tools)?\) ", (0, 19, 2), "gettext"),
    "gettext": (r"gettext \(GNU gettext(?:-runtime)?\) ", (0, 19, 2), "gettext"),
    "gperf": (r"GNU gperf ", (3, 1, 0), "gperf"),
}


def run(argv, *, cwd=None, data=None, errors=None):
    env = dict(os.environ, LC_ALL="C")
    # A maintainer tool is an independent executable, not a target library.
    try:
        p = subprocess.run(argv, cwd=cwd, input=data, env=env, text=True,
                           capture_output=True, timeout=30, check=False)
    except (OSError, subprocess.TimeoutExpired) as exc:
        if errors is not None:
            errors.append(f"{argv[0]}: {exc}")
        return None
    if p.returncode < 0:
        raise RuntimeError(f"seed probe interrupted by signal {-p.returncode}: {argv[0]}")
    if p.returncode:
        if errors is not None:
            detail = (p.stderr or p.stdout).strip()
            errors.append(f"{argv[0]} {argv[1]} (exit {p.returncode}): {detail[-500:]}")
        return None
    return p.stdout


def usable(role, candidate, autopoint_version, errors):
    if not Path(candidate).is_file() or not os.access(candidate, os.X_OK):
        return False
    prefix, minimum, _ = ROLES[role]
    banner = run([candidate, "--version"], errors=errors)
    if banner is None:
        return False
    if role == "autopoint":
        minimum = tuple(map(int, autopoint_version.split(".")))
        # GNU autopoint.in sets progname=$0; when invoked by its resolved
        # absolute path, the actual first line contains that full path.
        # Normalize only the exact invocation name (including spaces),
        # never arbitrary strings claiming to be GNU gettext.
        if banner.startswith(candidate + " "):
            banner = "autopoint" + banner[len(candidate):]
    match = re.match(prefix + r"(\d+)\.(\d+)(?:\.(\d+))?(?:\s|$)", banner or "")
    if not match or tuple(int(x or "0") for x in match.groups()) < minimum:
        errors.append(f"{candidate}: unsupported {role} version banner: {banner.splitlines()[0] if banner else '(empty)'}")
        return False
    if role == "gperf":
        result = run([candidate, "-L", "ANSI-C"], data="%%\nwhp_alpha\nwhp_beta\n%%\n", errors=errors)
        passed = bool(result and "in_word_set" in result and "whp_alpha" in result
                      and "whp_beta" in result)
        if not passed:
            errors.append(f"{candidate}: gperf did not generate the expected lookup")
        return passed
    if role == "gettext":
        passed = run([candidate, "-s", "whp-gettext-probe"], errors=errors) == "whp-gettext-probe\n"
        if not passed:
            errors.append(f"{candidate}: gettext output probe failed")
        return passed
    # A detached autopoint script can advertise a version but lack its
    # gettext archive/data. Prove it can stage the exact sed-era macros.
    with tempfile.TemporaryDirectory(prefix="whp-autopoint-") as d:
        root = Path(d)
        (root / "configure.ac").write_text(
            f"AC_INIT([whp-probe], [1])\nAM_GNU_GETTEXT_VERSION([{autopoint_version}])\n"
            "AM_GNU_GETTEXT([external])\nAC_OUTPUT\n", encoding="utf-8")
        result = run([candidate, "--force"], cwd=root, errors=errors)
        macro = root / "m4/gettext.m4"
        if result is None:
            return False
        if not macro.is_file() or not macro.stat().st_size:
            errors.append(f"{candidate}: autopoint did not stage m4/gettext.m4 for {autopoint_version}")
            return False
        return True


def select(role, autopoint_version):
    errors = []
    for name in ("WHP_" + role.upper() + "_SEED", role.upper()):
        requested = os.environ.get(name)
        if not requested:
            continue
        # Explicit values are executable paths or names, never shell commands.
        candidate = requested if "/" in requested else shutil.which(requested)
        if candidate and usable(role, os.path.abspath(candidate), autopoint_version, errors):
            return os.path.abspath(candidate)
        detail = "; ".join(errors) or "executable unavailable"
        raise RuntimeError(f"{name} does not select a usable GNU {role}: {requested}; {detail}")
    candidates = [os.path.join(entry or ".", role)
                  for entry in os.get_exec_path()]
    for candidate in dict.fromkeys(map(os.path.abspath, candidates)):
        if usable(role, candidate, autopoint_version, errors):
            return candidate
    if (platform.system() == "Darwin"
            and os.environ.get("WHP_MACOS_DEPENDENCY_PROVIDER", "auto")
            not in ("macports", "system")):
        shell = os.environ.get("WHP_BUILD_BASH") or os.environ.get("CONFIG_SHELL") or "/bin/sh"
        brew = Path(__file__).resolve().with_name("brew.sh")
        installed = run([shell, str(brew), "--formula-bin", ROLES[role][2], role], errors=errors)
        if installed and installed.strip():
            candidate = installed.strip()
            if os.path.isabs(candidate) and usable(role, candidate, autopoint_version, errors):
                return candidate
    version = autopoint_version if role == "autopoint" else ".".join(map(str, ROLES[role][1]))
    detail = "; ".join(errors[-5:]) or "no executable found on PATH or in the allowed provider"
    raise RuntimeError(f"GNU {role} >= {version} is required for maintainer sources: {detail}")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("role", choices=ROLES)
    p.add_argument("--print-seed", action="store_true", required=True)
    p.add_argument("--autopoint-version", choices=("0.19.2", "0.19.4"), default="0.19.2")
    args = p.parse_args()
    try:
        print(select(args.role, args.autopoint_version))
    except RuntimeError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
