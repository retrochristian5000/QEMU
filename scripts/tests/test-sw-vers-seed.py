#!/usr/bin/env python3
"""Hermetic sw_vers seed admission tests plus a real macOS smoke test."""
import os
from pathlib import Path
import platform
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SEED = ROOT / "seeds/sw_vers.sh"


def run(path, *args, **overrides):
    env = os.environ.copy()
    for key in ("WHP_SW_VERS_SEED", "WHP_MACOS_HOST_PRODUCT_VERSION",
                "WHP_MACOS_HOST_BUILD_VERSION"):
        env.pop(key, None)
    env.update(overrides)
    return subprocess.run(["/bin/sh", str(path), *args], env=env,
                          text=True, capture_output=True)


def executable(path, source):
    path.write_text(source, encoding="utf-8")
    path.chmod(0o755)


with tempfile.TemporaryDirectory(prefix="whp-sw-vers-") as tmp:
    tmp = Path(tmp)
    uname = tmp / "uname"
    reference = tmp / "sw_vers"
    adapter = tmp / "adapter"
    override = tmp / "override"
    executable(uname, "#!/bin/sh\necho Darwin\n")
    fixture = """#!/bin/sh
[ "$SYSTEM_VERSION_COMPAT" = 0 ] || exit 3
case "$1" in
    -productName) echo macOS ;;
    -productVersion) echo 27.3 ;;
    -buildVersion) echo 26C5047e ;;
    *) exit 1 ;;
esac
"""
    executable(reference, fixture)
    executable(override, fixture)
    # Patch only the absolute OS-tool locations in a temporary test copy.
    # Production does not expose a way to replace the trusted reference.
    executable(adapter, SEED.read_text().replace("/usr/bin/uname", str(uname))
               .replace("/usr/bin/sw_vers", str(reference)))
    assert run(adapter, "--print-seed").stdout.strip() == str(reference)
    assert run(adapter, "-productVersion", SYSTEM_VERSION_COMPAT="1").stdout.strip() == "27.3"
    assert run(adapter, "-buildVersion").stdout.strip() == "26C5047e"
    assert run(adapter, "--print-seed", WHP_SW_VERS_SEED=str(override)).stdout.strip() == str(override)
    assert run(adapter, "--print-seed", WHP_SW_VERS_SEED=str(adapter)).returncode != 0
    assert run(adapter, "--print-seed", WHP_SW_VERS_SEED=str(tmp / "missing")).returncode != 0
    for old, new in (("27.3", "10.16"), ("26C5047e", "26C5048a"),
                     ("macOS", "iOS")):
        executable(override, fixture.replace(old, new))
        assert run(adapter, "--print-seed", WHP_SW_VERS_SEED=str(override)).returncode != 0
    assert run(adapter, "-productVersion", WHP_MACOS_HOST_PRODUCT_VERSION="27.3",
               WHP_MACOS_HOST_BUILD_VERSION="26C5047e").returncode == 0
    assert run(adapter, "-productVersion", WHP_MACOS_HOST_PRODUCT_VERSION="27.3",
               WHP_MACOS_HOST_BUILD_VERSION="26C5048a").returncode != 0
    executable(reference, fixture.replace("27.3", "invalid"))
    assert run(adapter, "--check").returncode != 0
    executable(uname, "#!/bin/sh\necho Linux\n")
    assert run(adapter, "--check").returncode == 0
    assert run(adapter, "-productVersion").returncode != 0

if platform.system() == "Darwin":
    result = run(SEED, "--check")
    assert result.returncode == 0, result.stderr
    expected = subprocess.check_output(
        ["/usr/bin/sw_vers", "-productVersion"],
        env={**os.environ, "SYSTEM_VERSION_COMPAT": "0"}, text=True).strip()
    assert run(SEED, "-productVersion").stdout.strip() == expected
else:
    assert run(SEED, "--check").returncode == 0

print("WHP sw_vers seed: verified")
