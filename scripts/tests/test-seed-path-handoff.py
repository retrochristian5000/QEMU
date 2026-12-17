#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Seed paths must outlive the working directory that selected them."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]

with tempfile.TemporaryDirectory(prefix="whp seed handoff ") as tmp:
    origin = Path(tmp).resolve()
    tools = origin / "tools"
    build = origin / "build"
    tools.mkdir()
    build.mkdir()

    for name, args, input_text, expected in (
        ("git", ["--version"], None, "git version "),
        ("sed", ["s/seed/ready/"], "seed\n", "ready\n"),
    ):
        tool = shutil.which(name)
        assert tool, f"{name} is required for the seed handoff test"
        installed = tools / name
        installed.symlink_to(tool)
        # A bare name must select via PATH, not an executable with the
        # same name in the launcher's current directory.
        decoy = origin / name
        decoy.write_text("#!/bin/sh\nexit 1\n", encoding="utf-8")
        decoy.chmod(0o755)
        setting = f"WHP_{name.upper()}_SEED"
        for selected in (f"./tools/{name}", str(installed), name):
            env = {"PATH": f"tools{os.pathsep}{os.defpath}", setting: selected,
                   "WHP_HOST_KERNEL": "Linux"}
            result = subprocess.run(
                ["/bin/sh", str(ROOT / f"seeds/{name}.sh"), "--print-seed"],
                cwd=origin, env=env, text=True, capture_output=True,
                timeout=10,
            )
            assert result.returncode == 0, (name, selected, result.stderr)
            reported = result.stdout.rstrip("\n")
            assert reported == str(installed), (selected, reported)
            result = subprocess.run(
                [reported, *args], cwd=build, input=input_text, text=True,
                check=True, capture_output=True, timeout=10,
            )
            assert result.stdout.startswith(expected), (name, result.stdout)

        adapter_alias = tools / f"{name}-adapter"
        adapter_alias.symlink_to(ROOT / f"seeds/{name}.sh")
        result = subprocess.run(
            ["/bin/sh", str(ROOT / f"seeds/{name}.sh"), "--print-seed"],
            cwd=origin, env={"PATH": os.defpath, setting: str(adapter_alias)},
            text=True, capture_output=True, timeout=10,
        )
        assert result.returncode != 0 and not result.stdout, (name, result)

print("Git and sed seed handoffs: relative paths, absolute paths and PATH passed")
