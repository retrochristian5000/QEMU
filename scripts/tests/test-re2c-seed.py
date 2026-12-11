#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check re2c admission, optional fallback and command forwarding."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SEED = ROOT / "seeds/re2c.sh"


def invoke(env, *args):
    return subprocess.run(["/bin/sh", str(SEED), *args], env=env,
                          text=True, capture_output=True, check=False)


with tempfile.TemporaryDirectory(prefix="whp-re2c-") as tmp:
    directory = Path(tmp) / "with spaces"
    directory.mkdir()
    executable = directory / "re2c"

    def fixture(version, status=0):
        executable.write_text(
            "#!/bin/sh\n"
            'case "$1" in\n'
            f'    -V) printf "%s\\n" "{version}"; exit {status} ;;\n'
            '    --whp-re2c-adapter-probe) exit 2 ;;\n'
            'esac\n'
            'printf "forwarded:%s\\n" "$*"\n', encoding="utf-8")
        executable.chmod(0o755)

    env = {**os.environ, "WHP_MACOS_DEPENDENCY_PROVIDER": "system"}
    for key in ("WHP_RE2C_SEED", "RE2C"):
        env.pop(key, None)
    for key in ("WHP_RE2C_SEED", "RE2C"):
        fixture("1503")
        selected = {**env, key: str(executable)}
        result = invoke(selected, "--print-re2c")
        assert result.returncode == 0, result.stderr
        assert result.stdout.strip() == str(executable)
        result = invoke(selected, "-o", "lexer.cc", "lexer.in.cc")
        assert result.returncode == 0 and result.stdout == "forwarded:-o lexer.cc lexer.in.cc\n"
        for version, status in (("1502", 0), ("unknown", 0), ("1503", 1)):
            fixture(version, status)
            result = invoke(selected, "--print-optional")
            assert result.returncode != 0 and key in result.stderr

    result = invoke({**env, "RE2C": ""}, "--print-optional")
    assert result.returncode == 0 and result.stdout == ""
    result = invoke({**env, "RE2C": ""}, "--print-seed")
    assert result.returncode != 0
    result = invoke({**env, "PATH": tmp}, "--print-optional")
    assert result.returncode == 0 and result.stdout == ""

    configure = ROOT / "toolchains/ninja-builder/configure.py"
    if configure.is_file():
        fixture("1503")
        build = Path(tmp) / "manifest"
        build.mkdir()
        command = [sys.executable, str(configure), "--platform=linux", "--host=linux"]
        for value in (str(executable), ""):
            result = subprocess.run(command, cwd=build, env={**env, "RE2C": value},
                                    text=True, capture_output=True)
            assert result.returncode == 0, result.stderr
            manifest = (build / "build.ninja").read_text().replace("$\n", "")
            if value:
                import shlex
                assert "command = " + shlex.quote(value) + " -b -i" in manifest
                assert "rule re2c" in manifest
            else:
                assert "rule re2c" not in manifest
        fixture("1503", 1)
        result = subprocess.run(command, cwd=build, env={**env, "RE2C": str(executable)},
                                text=True, capture_output=True)
        assert result.returncode != 0 and "RE2C must select" in result.stderr

print("re2c seed admission and optional fallback verified")
