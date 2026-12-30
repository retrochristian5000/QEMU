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


# A persisted lock naming a symlink to its own adapter used to exec forever.
# Verify the direct seed and literal-command bridge both reject it promptly.
with tempfile.TemporaryDirectory(prefix="whp locked aliases ") as tmp:
    directory = Path(tmp)
    for command in ("awk", "grep", "cp", "ln", "install"):
        for entry in (ROOT / f"seeds/{command}.sh",
                      ROOT / f"scripts/whp-build/seed-bin/{command}"):
            alias = directory / "alternate-name"
            alias.symlink_to(entry)
            env = {**os.environ, f"WHP_{command.upper()}_LOCKED": "1",
                   f"WHP_{command.upper()}_SEED": str(alias)}
            result = subprocess.run(["/bin/sh", str(entry), "--version"],
                                    env=env, text=True, capture_output=True,
                                    timeout=5)
            assert result.returncode != 0, (command, entry, result)
            assert "not an independent executable" in result.stderr, result.stderr
            alias.unlink()

# Exercise the real host-tools sed and Ninja handoff blocks without building
# dependencies, with a valid native root and distinct managed installation.
host_tools = (ROOT / "scripts/whp-build/host-tools.sh").read_text()
sed_start = host_tools.index("BOOTSTRAP_SED=$(whp_normalize_auto_switch")
sed_end = host_tools.index("BOOTSTRAP_MAKE=$(whp_normalize_auto_switch", sed_start)
ninja_start = host_tools.index("whp_ninja_command_usable()")
ninja_end = host_tools.index("# QEMU's normal Meson path", ninja_start)
with tempfile.TemporaryDirectory(prefix="whp active paths ") as tmp:
    directory = Path(tmp)
    tools = directory / "tools with spaces"
    tools.mkdir()
    native_sed = shutil.which("sed")
    assert native_sed
    root_sed = tools / "root-sed"
    root_sed.symlink_to(native_sed)
    managed_sed = tools / "managed-sed"
    managed_sed.write_text(
        '#!/bin/sh\nif [ "$1" = --version ]; then echo "sed (GNU sed) 99.0"; '
        'else exec "$TEST_NATIVE_SED" "$@"; fi\n'
    )
    managed_sed.chmod(0o755)
    bootstrap = tools / "bootstrap"
    bootstrap.write_text('#!/bin/sh\nprintf "%s\n" "$TEST_MANAGED_SED"\n')
    bootstrap.chmod(0o755)
    ninja = tools / "ninja"
    ninja.write_text('#!/bin/sh\nprintf "%s\n" 1.13.0\n')
    ninja.chmod(0o755)
    env = {**os.environ, "SOURCE_DIR": str(ROOT), "SEEDS_DIR": str(ROOT / "seeds"),
           "BUILD_DIR": str(directory), "TEST_NATIVE_SED": native_sed,
           "TEST_MANAGED_SED": str(managed_sed), "PYTHON": str(bootstrap),
           "WHP_SED_SEED": str(root_sed), "SED": str(root_sed),
           "WHP_GNU_SED_SEED": "/stale/gnu-sed",
           "WHP_SHELL_PROBE_ONLY": "0", "WHP_PORTABLE_PROBE_ONLY": "0"}
    shell = ('set -eu\n. "$SOURCE_DIR/scripts/whp-build/shell-functions.sh"\n'
             + host_tools[sed_start:sed_end]
             + '\nprintf "%s\n" "$SED" "$WHP_SED_SEED" "$WHP_GNU_SED_SEED"')
    for mode, expected in (
        ("0", [str(root_sed), str(root_sed), "/stale/gnu-sed"]),
        ("1", [str(managed_sed), str(root_sed), str(managed_sed)]),
    ):
        result = subprocess.run(["/bin/sh", "-c", shell], cwd=directory,
                                env={**env, "BOOTSTRAP_SED": mode},
                                capture_output=True, text=True, timeout=10)
        assert result.returncode == 0, result.stderr
        assert result.stdout.splitlines() == expected, result.stdout
    result = subprocess.run(
        ["/bin/sh", "-c", host_tools[ninja_start:ninja_end]
         + '\nwhp_ninja_command_usable "./tools with spaces/ninja" && cd / && "$NINJA_CMD" --version'],
        cwd=directory, env=env, capture_output=True, text=True, timeout=10,
    )
    assert result.returncode == 0 and result.stdout.strip() == "1.13.0", result

print("Locked aliases, GNU sed promotion and Ninja cwd handoffs passed")
