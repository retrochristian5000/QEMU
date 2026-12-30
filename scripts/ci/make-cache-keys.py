#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exact source-cache identities for the GNU Make CI lane."""

import ast
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def digest(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True).encode()).hexdigest()


def output(*argv):
    return subprocess.check_output(argv, cwd=ROOT, text=True,
                                   stderr=subprocess.STDOUT).strip()


def main():
    helper = ROOT / "scripts/ensure-make.py"
    constants = {}
    for node in ast.parse(helper.read_text(encoding="utf-8")).body:
        if isinstance(node, ast.Assign):
            for target in node.targets:
                if isinstance(target, ast.Name) and target.id in (
                        "GNULIB_COMMIT", "GNULIB_URL"):
                    constants[target.id] = ast.literal_eval(node.value)
    pin = constants["GNULIB_COMMIT"]
    if not re.fullmatch(r"[a-f0-9]{40}", pin):
        raise ValueError("expected an exact gnulib commit")
    gnulib = digest(constants)

    # Source generation embeds paths and depends on the host tools. The
    # bootstrap itself still compares its complete marker after restoration.
    inputs = {
        "gnulib": gnulib,
        "pins": {name: output("git", "rev-parse", "HEAD:toolchains/" + name)
                 for name in ("make", "autoconf", "automake", "sed")},
        "files": {
            name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest()
            for name in ("scripts/ensure-make.py", "scripts/ensure-autoconf.py",
                         "scripts/ensure-automake.py", "scripts/ensure-sed.py",
                         "scripts/bootstrap_env.py",
                         "seeds/sed.sh", "seeds/gnum4.sh", "seeds/pkg-config.sh",
                         "scripts/ci/make-cache-keys.py")
        },
        "environment": {name: os.environ.get(name, "") for name in (
            "ImageOS", "ImageVersion", "RUNNER_TEMP", "SDKROOT",
            "PATH", "ACLOCAL_PATH", "DEVELOPER_DIR", "SED", "M4",
            "WHP_SED_SEED", "WHP_GNUM4_SEED", "WHP_PKG_CONFIG_SEED")},
        "tools": {},
    }
    if not inputs["environment"]["ImageVersion"]:
        # Unknown runner image: do not reuse generated source across runs.
        inputs["run"] = os.environ["GITHUB_RUN_ID"]
    for name in ("automake", "aclocal", "autoconf", "autom4te",
                 "autoheader", "autoreconf", "autopoint", "perl"):
        path = shutil.which(name)
        if not path:
            raise RuntimeError("missing source-generation tool: " + name)
        inputs["tools"][name] = [path, output(path, "--version")]
    for name, adapter, option in (
        ("sed", "sed.sh", "--print-sed"),
        ("m4", "gnum4.sh", "--print-seed"),
        ("pkg-config", "pkg-config.sh", "--print-seed"),
    ):
        path = output("/bin/sh", str(ROOT / "seeds" / adapter), option)
        inputs["tools"][name] = [path, hashlib.sha256(Path(path).read_bytes()).hexdigest()]
    inputs["tools"]["sh"] = hashlib.sha256(Path("/bin/sh").read_bytes()).hexdigest()
    print("gnulib_commit=" + pin)
    print("gnulib=" + gnulib)
    print("generated=" + digest(inputs))


if __name__ == "__main__":
    main()
