#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the real POSIX Ninja command validator without invoking bootstraps."""

from __future__ import annotations

import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HOST_TOOLS = ROOT / "scripts/whp-build/host-tools.sh"


def check() -> None:
    text = HOST_TOOLS.read_text(encoding="utf-8")
    start = text.index("whp_ninja_command_usable()\n")
    end = text.index("\n# QEMU's normal Meson path", start)
    function = text[start:end]
    assert function.count("--version") == 1
    assert "command -v" in function
    assert 'if [ "$BOOTSTRAP_NINJA" = 1 ]; then' in text[end:]
    assert 'whp_ninja_command_usable "$NINJA_CMD"' in text[end:]
    host_probe = text.index('NINJA_CMD=$(command -v ninja', end)
    bundled_fallback = text.index(
        'if [ -z "${NINJA_CMD:-}" ] && [ "$BOOTSTRAP_NINJA" != 0 ]', end
    )
    retry_probe = text.index(
        'if [ -n "${NINJA_CMD:-}" ] &&\n'
        '       ! whp_ninja_command_usable "$NINJA_CMD"; then', host_probe
    )
    assert host_probe < retry_probe < bundled_fallback
    assert text.count('! whp_ninja_command_usable "$NINJA_CMD"') == 3

    with tempfile.TemporaryDirectory(prefix="whp-ninja-call-") as temp:
        directory = Path(temp)
        good = directory / "good-ninja"
        bad = directory / "bad-ninja"
        good.write_text("#!/bin/sh\n[ \"$1\" = --version ] || exit 33\nprintf '1.12.0\\n'\n")
        bad.write_text("#!/bin/sh\nexit 49\n")
        good.chmod(0o755)
        bad.chmod(0o755)
        env = os.environ.copy()
        env["PATH"] = str(directory) + os.pathsep + env.get("PATH", "")
        for candidate, success in (
            (str(good), True),
            ("good-ninja", True),
            (str(bad), False),
            (str(directory / "absent"), False),
            ("bad-ninja", False),
        ):
            script = function + '\nwhp_ninja_command_usable "$1" || exit 1\n'
            result = subprocess.run(
                ["/bin/sh", "-c", script, "sh", candidate],
                env=env, text=True, capture_output=True, check=False,
            )
            assert (result.returncode == 0) == success, (
                candidate, result.returncode, result.stderr
            )
            if success:
                script += 'printf "%s\\n" "$NINJA_CMD"\n'
                result = subprocess.run(
                    ["/bin/sh", "-c", script, "sh", candidate],
                    env=env, text=True, capture_output=True, check=False,
                )
                assert result.returncode == 0, result.stderr
                assert result.stdout.strip() == str(good), result.stdout

    # Ninja before 1.13.0 misreads depfile paths with & or quotes. The parser
    # must accept development suffixes and reject anything it cannot read.
    for version, current in (
        ("1.11.1", False), ("1.12.1", False), ("1.13.0", True), ("1.13", True),
        ("1.14.0.git", True), ("2.0.0", True), ("10.1", True), ("1.9.0", False),
        ("", False), ("ninja", False), ("1.x", False),
    ):
        result = subprocess.run(
            ["/bin/sh", "-c", function + '\nwhp_ninja_version="$1"\nwhp_ninja_version_current',
             "sh", version],
            text=True, capture_output=True, check=False,
        )
        assert (result.returncode == 0) == current, (version, result.stderr)

    # Auto prefers the pinned Ninja over an old host one while the pinned
    # bootstrap has not been tried; the gate must sit after the host probe
    # and before the bundled fallback, and must not reject explicit choices.
    gate = text.index('[ -n "${NINJA_CMD:-}" ] && ! whp_ninja_version_current; then', end)
    assert retry_probe < gate < bundled_fallback
    gate_body = text[gate:bundled_fallback]
    assert '[ "$WHP_NINJA_EXPLICIT" = 0 ]' in text[gate - 80:gate]
    assert '[ "$BOOTSTRAP_NINJA" = auto ] && [ "$WHP_BUNDLED_NINJA_TRIED" != 1 ]' in gate_body
    assert "NINJA_CMD=\n" in gate_body
    explicit = text[end:text.index("WHP_PREFER_BUNDLED_NINJA=0", end)]
    assert "whp_ninja_version_current" in explicit and "exit 1" not in explicit.split(
        "whp_ninja_version_current", 1)[1]

    # Run the real selection block with stubbed helpers.
    block = text[text.index("BOOTSTRAP_NINJA=$(whp_normalize_auto_switch"):
                 text.index("BOOTSTRAP_BASH=$(whp_normalize_auto_switch")]
    with tempfile.TemporaryDirectory(prefix="whp-ninja-select-") as temp:
        directory = Path(temp)

        def fake_ninja(name: str, version: str) -> Path:
            path = directory / name / "ninja"
            path.parent.mkdir()
            path.write_text(f"#!/bin/sh\nprintf '%s\\n' '{version}'\n")
            path.chmod(0o755)
            return path

        old_host = fake_ninja("old-host", "1.11.1")
        new_host = fake_ninja("new-host", "1.13.0")
        pinned = fake_ninja("pinned", "1.14.0.git")
        python = directory / "python"
        python.write_text(
            "#!/bin/sh\n"
            '[ "${PINNED_FAILS:-0}" = 1 ] && exit 1\n'
            f"printf '%s\\n' '{pinned}'\n"
        )
        python.chmod(0o755)
        stubs = (
            "whp_normalize_auto_switch() { case \"$2\" in y|1) echo 1;; n|0) echo 0;; *) echo auto;; esac; }\n"
            "whp_native_tool_prefix_find() { return 1; }\n"
            "whp_command_dir() { dirname \"$1\"; }\n"
            "whp_publish_tool_path() { :; }\n"
        )
        script = function + "\n" + stubs + block + 'printf "%s\n" "$NINJA"\n'

        def select(host: Path | None, **env_overrides: str) -> tuple[str, str]:
            env = {
                "PATH": (str(host.parent) + os.pathsep if host else "") + "/usr/bin:/bin",
                "PYTHON": str(python), "SOURCE_DIR": str(ROOT), "BUILD_DIR": temp,
                "WHP_HOST_OS": "linux", "WHP_NATIVE_TOOL_PREFIX": "",
            }
            env.update(env_overrides)
            result = subprocess.run(["/bin/sh", "-c", script], env=env,
                                    text=True, capture_output=True, check=False)
            assert result.returncode == 0, (env_overrides, result.stderr)
            return result.stdout.strip(), result.stderr

        chosen, note = select(old_host)
        assert chosen == str(pinned) and "older than 1.13.0" in note, (chosen, note)
        chosen, note = select(new_host)
        assert chosen == str(new_host) and "older than" not in note, (chosen, note)
        chosen, note = select(old_host, BOOTSTRAP_NINJA="n")
        assert chosen == str(old_host) and "warning: using Ninja 1.11.1" in note, (chosen, note)
        chosen, note = select(None, NINJA_CMD=str(old_host))
        assert chosen == str(old_host) and "warning: NINJA_CMD is Ninja 1.11.1" in note, (chosen, note)
        chosen, note = select(old_host, WHP_HOST_OS="macos", PINNED_FAILS="1")
        assert chosen == str(old_host) and "warning: using Ninja 1.11.1" in note, (chosen, note)

    print("Ninja bootstrap call contract: native command validation verified")


if __name__ == "__main__":
    check()
