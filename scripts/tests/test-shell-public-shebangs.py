#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Test Bash maintenance entrypoints without doing archive/release work."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
real_bash = shutil.which("bash")
assert real_bash
scripts = {
    "scripts/archive-source.sh": ([], 1),
    "scripts/extract-vsssdk-headers": ([], 1),
    "scripts/make-release": ([], 0),
    # The refresh helper has no help mode; test syntax and shebang only.
    "scripts/refresh-pxe-roms.sh": None,
}
with tempfile.TemporaryDirectory(prefix="whp-shell-entry-") as directory:
    temp = Path(directory)
    wrapper = temp / "bash"
    wrapper.write_text('#!/bin/sh\nprintf "%s\\n" "$@" > "$TRACE"\n'
                       'exec "$REAL_BASH" "$@"\n')
    wrapper.chmod(0o755)
    trace = temp / "trace"
    env = dict(os.environ, PATH=f"{temp}:{os.environ['PATH']}",
               TRACE=str(trace), REAL_BASH=real_bash)
    env.pop("BASH_ENV", None)
    env.pop("ENV", None)
    for name, probe in scripts.items():
        source = root / name
        assert source.read_text().splitlines()[0] == "#!/usr/bin/env bash", name
        subprocess.run([real_bash, "-n", str(source)], check=True)
        if probe is None:
            continue
        trace.unlink(missing_ok=True)
        args, status = probe
        result = subprocess.run([str(source), *args], env=env, cwd=temp,
                                capture_output=True, text=True, timeout=15)
        assert result.returncode == status, (name, result)
        assert trace.read_text().splitlines() == [str(source), *args], name
print("Public Bash maintenance entrypoints: passed")
