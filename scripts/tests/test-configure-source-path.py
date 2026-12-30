#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify the configure entry point finds its checkout from another directory."""

import os
from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
version = (ROOT / "VERSION").read_text().strip()

with tempfile.TemporaryDirectory(prefix="whp-configure-source-") as tmp:
    root = Path(tmp).resolve()
    build = root / "out"
    tools = root / "bin"
    build.mkdir()
    tools.mkdir()
    (tools / "configure").symlink_to(ROOT / "configure")
    (build / "configure").symlink_to("../bin/configure")

    for entry in (str(ROOT / "configure"), "./configure"):
        result = subprocess.run(
            ["/bin/sh", entry, "--version"], cwd=build,
            env={**os.environ, "CDPATH": str(tools)},
            text=True, capture_output=True, timeout=20,
        )
        assert result.returncode == 0, (entry, result.stdout, result.stderr)
        assert result.stdout.strip() == version, (entry, result.stdout)
        assert not (build / "build").exists(), "configured a nested build"
        assert not (build / "GNUmakefile").exists(), "treated output as source"

print("QEMU configure source path: direct and chained symlink entry passed")
