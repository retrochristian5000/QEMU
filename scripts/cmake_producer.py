#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Identify the CMake executable and module tree actually used by a consumer."""

from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from bootstrap_env import probe_timeout, require_uninterrupted_probe

# The executable alone is insufficient. CMake --version and -E capabilities
# may both exit successfully when essential installed modules are missing.
REQUIRED_MODULES = ("CMake.cmake", "CMakeDetermineSystem.cmake",
                    "CMakeDetermineCCompiler.cmake",
                    "CMakeDetermineCXXCompiler.cmake",
                    "CMakeNinjaFindMake.cmake", "FindPython3.cmake")


class CMakeProducerError(RuntimeError):
    """An ordinary unusable CMake installation, not an interrupted probe."""


def fingerprint(path: Path) -> str:
    with path.open("rb") as stream:
        digest = hashlib.sha256()
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def inspect_cmake(executable: str | Path, *, hash_files=False) -> dict:
    """Ask CMake itself, not PATH guesses, which executable and root it uses."""
    with tempfile.TemporaryDirectory(prefix="whp-cmake-producer-") as name:
        script = Path(name) / "identify.cmake"
        script.write_text(
            'message(STATUS "WHP_CMAKE_COMMAND=${CMAKE_COMMAND}")\n'
            'message(STATUS "WHP_CMAKE_ROOT=${CMAKE_ROOT}")\n'
            'message(STATUS "WHP_CMAKE_VERSION=${CMAKE_VERSION}")\n',
            encoding="utf-8",
        )
        try:
            result = subprocess.run([str(executable), "-P", str(script)],
                                    capture_output=True, text=True,
                                    timeout=probe_timeout(), check=False)
        except OSError as exc:
            raise CMakeProducerError(str(exc)) from exc
        # A killed or timed-out probe must not trigger an automatic rebuild.
        require_uninterrupted_probe(result, "CMake producer identity")
        if result.returncode:
            raise CMakeProducerError(result.stderr.strip() or
                                     f"CMake identity exited {result.returncode}")
    values = {}
    for line in result.stdout.splitlines():
        match = re.fullmatch(r"-- WHP_CMAKE_(COMMAND|ROOT|VERSION)=(.*)", line)
        if match:
            key, value = match.groups()
            if key in values:
                raise CMakeProducerError(f"duplicate CMake producer field {key}")
            values[key] = value
    if set(values) != {"COMMAND", "ROOT", "VERSION"}:
        raise CMakeProducerError("CMake did not report its executable, module root and version")
    command, root = Path(values["COMMAND"]), Path(values["ROOT"])
    if (not command.is_absolute() or not command.is_file()
            or not os.access(command, os.X_OK) or not root.is_absolute()):
        raise CMakeProducerError("CMake reported an invalid executable or module root")
    modules = [root / "Modules" / name for name in REQUIRED_MODULES]
    for module in modules:
        if not module.is_file():
            raise CMakeProducerError(f"CMake module is missing: {module}")
    identity = {"CMAKE_COMMAND": str(command), "CMAKE_ROOT": str(root),
                "version": values["VERSION"]}
    if hash_files:
        try:
            identity["sha256"] = fingerprint(command)
            identity["modules"] = {p.name: fingerprint(p) for p in modules}
        except OSError as exc:
            raise CMakeProducerError(f"cannot fingerprint CMake installation: {exc}") from exc
    return identity


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: cmake_producer.py <cmake executable>")
    try:
        print(json.dumps(inspect_cmake(sys.argv[1], hash_files=True), sort_keys=True))
    except (RuntimeError, OSError, subprocess.TimeoutExpired) as exc:
        sys.exit(f"error: CMake producer identity: {exc}")
