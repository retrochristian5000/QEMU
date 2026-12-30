#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify host signal numbers, cleanup, and native LLVM query/cache boundaries."""

from pathlib import Path
import shlex
import shutil
import signal
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HELPERS = ROOT / "scripts/whp-build/shell-functions.sh"
BOOTSTRAP = (ROOT / "scripts/bootstrap-native-clang.bash").read_text()
SOURCE = ". " + shlex.quote(str(HELPERS)) + "\n"
START = BOOTSTRAP.index("\nquery_target_triple()\n{") + 1
END = BOOTSTRAP.index("\n}\n", START) + 3
QUERY = BOOTSTRAP[START:END]
START = BOOTSTRAP.index('if [[ "$TOOLCHAIN_FORCE_REBUILD" == 0 ]] &&\n')
END = BOOTSTRAP.index("# Rebuild-only tools", START)
CACHE = BOOTSTRAP[START:END]

shells = [["/bin/sh"], ["/bin/bash"]]
if shutil.which("zsh"):
    shells.append([shutil.which("zsh"), "--emulate", "sh", "-f"])

names = ("SIGBUS", "SIGSYS", "SIGTRAP", "SIGEMT", "SIGKILL", "SIGTERM",
         "SIGPIPE", "SIGXCPU", "SIGXFSZ")
for shell in shells:
    for name in names:
        if not hasattr(signal, name):
            continue
        code = 128 + getattr(signal, name)
        r = subprocess.run([*shell, "-c", SOURCE + f"whp_wrapped_failure_signal {code}"],
                           capture_output=True, text=True)
        assert (r.returncode, r.stdout.strip()) == (0, name), (shell, code, r)
    for code in (0, 1, 126, 127, 128, 128 + signal.SIGUSR1):
        r = subprocess.run([*shell, "-c", SOURCE + f"whp_wrapped_failure_signal {code}"],
                           capture_output=True, text=True)
        assert r.returncode != 0 and not r.stdout, (shell, code, r)

with tempfile.TemporaryDirectory(prefix="whp-signal-") as tmp:
    root = Path(tmp)
    for shell in shells:
        for name in ("HUP", "INT", "QUIT", "TERM"):
            evidence = root / "cleanup"
            evidence.unlink(missing_ok=True)
            command = SOURCE + (
                'trap \'printf cleaned > "$1"\' 0\n'
                'whp_install_interrupt_traps\n'
                f'kill -s {name} "$$"\n'
                'printf continued\n'
            )
            r = subprocess.run([*shell, "-c", command, "probe", str(evidence)],
                               capture_output=True, text=True, timeout=5)
            assert r.returncode == 128 + getattr(signal, "SIG" + name), (shell, name, r)
            assert evidence.read_text() == "cleaned" and not r.stdout, (shell, r)

    driver = root / "clang"
    driver.touch()
    driver.chmod(0o755)
    for name in ("BUS", "SYS", "TRAP", "KILL", "TERM"):
        # A first query actually dies; a retry would return a plausible triple.
        driver.write_text("#!/bin/sh\nulimit -c 0\n"
                          'if [ "$1" = -print-target-triple ]; then\n'
                          f'    kill -s {name} "$$"\n'
                          'else printf "arm64-apple-darwin\\n"; fi\n')
        r = subprocess.run(["/bin/bash", "-c", SOURCE + QUERY + '\nquery_target_triple "$1"',
                            "probe", str(driver)], capture_output=True, text=True, timeout=5)
        code = 128 + getattr(signal, "SIG" + name)
        assert r.returncode == code and not r.stdout, (name, r)
        assert "possible wrapped SIG" + name in r.stderr, (name, r.stderr)
        # The real cache decision must not rebuild on an interrupted query.
        cache_probe = (SOURCE + QUERY + '\nTOOLCHAIN_FORCE_REBUILD=0\nTOOLCHAIN_DIR="$1"\n'
                       'native_llvm_installed_marker_matches() { return 0; }\n'
                       'usable() { query_target_triple "$1" || return $?; }\n'
                       + CACHE + '\nprintf rebuild\n')
        r = subprocess.run(["/bin/bash", "-c", cache_probe, "probe", str(driver)],
                           capture_output=True, text=True, timeout=5)
        assert r.returncode == code and not r.stdout, (name, r)
    # Test the actual archive smoke entry as well as the trap helper.
    # macOS has /usr/bin/true, not necessarily /bin/true. The dummy archiver
    # must be executable but must never be reached after a killed compiler.
    archive = root / "archive tool"
    archive.write_text("#!/bin/sh\nexit 93\n")
    archive.chmod(0o755)
    for shell in shells:
        for name in ("BUS", "KILL", "TERM"):
            driver.write_text(f"#!/bin/sh\nulimit -c 0\nkill -s {name} $$\n")
            r = subprocess.run(
                [*shell, "-c", SOURCE + 'whp_archive_toolchain_smoke "$1" "$2" "$2" "$3"',
                 "probe", str(driver), str(archive), str(root)],
                capture_output=True, text=True, timeout=5)
            assert r.returncode == 128 + getattr(signal, "SIG" + name), (shell, name, r)
            assert "possible wrapped SIG" + name in r.stderr, r
            assert not list(root.glob(".whp-ar-smoke.*")), (shell, name)
    driver.write_text("#!/bin/sh\n"
                      'if [ "$1" = -print-target-triple ]; then exit 1; fi\n'
                      'printf "arm64-apple-darwin\\n"\n')
    r = subprocess.run(["/bin/bash", "-c", SOURCE + QUERY + '\nquery_target_triple "$1"',
                        "probe", str(driver)], capture_output=True, text=True, timeout=5)
    assert r.returncode == 0 and r.stdout.strip() == "arm64-apple-darwin", r

print("Host signal mapping, cleanup, interrupted LLVM query and cache fallback: passed")
