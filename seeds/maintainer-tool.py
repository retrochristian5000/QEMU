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


def run(argv, *, cwd=None, data=None):
    env = dict(os.environ, LC_ALL="C")
    # A maintainer tool is an independent executable, not a target library.
    try:
        p = subprocess.run(argv, cwd=cwd, input=data, env=env, text=True,
                           capture_output=True, timeout=30, check=False)
    except (OSError, subprocess.TimeoutExpired):
        return None
    if p.returncode < 0:
        raise RuntimeError(f"seed probe interrupted by signal {-p.returncode}: {argv[0]}")
    return p.stdout if p.returncode == 0 else None


def usable(role, candidate, autopoint_version):
    if not Path(candidate).is_file() or not os.access(candidate, os.X_OK):
        return False
    prefix, minimum, _ = ROLES[role]
    banner = run([candidate, "--version"])
    if role == "autopoint":
        minimum = tuple(map(int, autopoint_version.split(".")))
    match = re.match(prefix + r"(\d+)\.(\d+)(?:\.(\d+))?(?:\s|$)", banner or "")
    if not match or tuple(int(x or "0") for x in match.groups()) < minimum:
        return False
    if role == "gperf":
        result = run([candidate, "-L", "ANSI-C"], data="%%\nwhp_alpha\nwhp_beta\n%%\n")
        return bool(result and "in_word_set" in result and "whp_alpha" in result
                    and "whp_beta" in result)
    if role == "gettext":
        return run([candidate, "-s", "whp-gettext-probe"]) == "whp-gettext-probe\n"
    # A detached autopoint script can advertise a version but lack its
    # gettext archive/data. Prove it can stage the exact sed-era macros.
    with tempfile.TemporaryDirectory(prefix="whp-autopoint-") as d:
        root = Path(d)
        (root / "configure.ac").write_text(
            f"AC_INIT([whp-probe], [1])\nAM_GNU_GETTEXT_VERSION([{autopoint_version}])\n"
            "AM_GNU_GETTEXT([external])\nAC_OUTPUT\n", encoding="utf-8")
        return (run([candidate, "--force"], cwd=root) is not None
                and (root / "m4/gettext.m4").is_file()
                and (root / "m4/gettext.m4").stat().st_size > 0)


def select(role, autopoint_version):
    for name in ("WHP_" + role.upper() + "_SEED", role.upper()):
        requested = os.environ.get(name)
        if not requested:
            continue
        # Explicit values are executable paths or names, never shell commands.
        candidate = requested if "/" in requested else shutil.which(requested)
        if candidate and usable(role, os.path.abspath(candidate), autopoint_version):
            return os.path.abspath(candidate)
        raise RuntimeError(f"{name} does not select a usable GNU {role}: {requested}")
    candidates = [os.path.join(entry or ".", role)
                  for entry in os.get_exec_path()]
    for candidate in dict.fromkeys(map(os.path.abspath, candidates)):
        if usable(role, candidate, autopoint_version):
            return candidate
    if (platform.system() == "Darwin"
            and os.environ.get("WHP_MACOS_DEPENDENCY_PROVIDER", "auto")
            not in ("macports", "system")):
        shell = os.environ.get("WHP_BUILD_BASH") or os.environ.get("CONFIG_SHELL") or "/bin/sh"
        brew = Path(__file__).resolve().with_name("brew.sh")
        installed = run([shell, str(brew), "--formula-bin", ROLES[role][2], role])
        if installed and installed.strip():
            candidate = installed.strip()
            if os.path.isabs(candidate) and usable(role, candidate, autopoint_version):
                return candidate
    version = autopoint_version if role == "autopoint" else ".".join(map(str, ROLES[role][1]))
    raise RuntimeError(f"GNU {role} >= {version} is required for maintainer sources")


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
