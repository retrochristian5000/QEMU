#!/usr/bin/env python3
"""Test fallback selection using real relocations and a simulated Mach-O driver."""
import os
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

def script(path, source):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("#!/bin/sh\n" + source)
    path.chmod(0o755)

with tempfile.TemporaryDirectory(prefix="whp-ld-fallback-") as td:
    temp = Path(td)
    if platform.system() == "Linux":
        cc, ld = shutil.which("cc"), shutil.which("ld")
        assert cc and ld
        # Only redirect the fixed system candidate to a disposable broken
        # executable. The actual adapter, compiler, -r and final link run.
        bad_system = temp / "broken-system"
        script(bad_system, "exit 1\n")
        root = temp / "checkout"
        seed = root / "seeds/ld.sh"
        seed.parent.mkdir(parents=True)
        seed.write_text((ROOT / "seeds/ld.sh").read_text().replace(
            "/usr/bin/ld", str(bad_system)))
        script(root / "seeds/cc.sh", 'exec "$TEST_CC" "$@"\n')
        first, second = temp / "first", temp / "second"
        script(first / "ld", "exit 1\n")
        second.mkdir()
        (second / "ld").symlink_to(ld)
        env = {**os.environ, "PATH": f"{first}:{second}:{os.defpath}",
               "TEST_CC": cc, "WHP_LD_SEED": "", "LD_FOR_BUILD": ""}
        run = subprocess.run(["/bin/sh", str(seed), "--print-ld"], env=env,
                             text=True, capture_output=True)
        assert run.returncode == 0 and run.stdout.strip() == str(second / "ld"), run
        run = subprocess.run(["/bin/sh", str(seed), "--print-ld"],
                             env={**env, "WHP_LD_SEED": str(first / "ld")},
                             text=True, capture_output=True)
        assert run.returncode != 0 and not run.stdout
        script(first / "ld", 'case "$1" in -r) kill -KILL "$$";; esac\nexit 1\n')
        run = subprocess.run(["/bin/sh", str(seed), "--print-ld"], env=env,
                             text=True, capture_output=True)
        assert run.returncode == 137 and not run.stdout, run

    driver, linker, lipo = temp / "clang", temp / "ld64.lld", temp / "lipo"
    script(linker, "exit 0\n")
    script(driver, '''
case " $* " in
    *" --ld-path=$TEST_LINKER "*) ;;
    *) exit 4 ;;
esac
while [ "$#" -gt 0 ]; do
    if [ "$1" = -o ]; then
        shift
        printf '#!/bin/sh\\nexit 0\\n' > "$1"
        chmod +x "$1"
        exit 0
    fi
    shift
done
exit 1
''')
    script(lipo, 'printf "  %s  \\n" "$TEST_SLICE"\n')
    env = {**os.environ, "CC": str(driver), "CXX": str(driver),
           "LIPO": str(lipo), "WHP_MACOS_ARCH": "arm64",
           "SDKROOT": str(temp), "MACOSX_DEPLOYMENT_TARGET": "15.0",
           "TEST_LINKER": str(linker)}
    shell = '. "$1"; whp_native_macho_link_probe lld "$2"'
    for slices, good in (("arm64", True), ("arm64e", False),
                         ("arm64 x86_64", False)):
        run = subprocess.run(["/bin/sh", "-c", shell, "fixture",
                              str(ROOT / "scripts/whp-build/native-macho-linker.sh"),
                              str(linker)], env={**env, "TEST_SLICE": slices},
                             capture_output=True, text=True)
        assert (run.returncode == 0) == good, run
print("Linker fallback, explicit failure, interruption and Mach-O ABI cases passed")
