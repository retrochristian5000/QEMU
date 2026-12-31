#!/usr/bin/env python3
"""Exercise ABI admission for every cached firmware Binutils executable."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "scripts/bootstrap-powerpc-toolchain.bash").read_text()
body = source[source.index("binutils_tools=("):source.index("toolchain_is_usable()")]
with tempfile.TemporaryDirectory() as tmp:
    p = Path(tmp)
    (p / "bin").mkdir()
    (p / "i386-elf/bin").mkdir(parents=True)
    for tool in ("as", "ar", "ld", "nm", "objcopy", "objdump", "readelf", "strip", "ranlib"):
        t = p / "bin" / ("i386-elf-" + tool)
        t.write_text("#!/bin/sh\nexit 0\n")
        t.chmod(0o755)
        (p / "i386-elf/bin" / tool).symlink_to(t)
    harness = r'''
set -euo pipefail
TOOLCHAIN_TARGET=i386-elf
target_family=x86
toolchain_darwin_arch=arm64e
xcrun() {
    if [[ "$3" == *"$BAD_TOOL" && -n "$BAD_TOOL" ]]; then
        printf 'arm64\n'
    else
        printf 'arm64e\n'
    fi
}
''' + body + r'''
BAD_TOOL=not-a-tool
binutils_is_usable "$1"
for BAD_TOOL in as ar ld nm objcopy objdump readelf strip ranlib; do
    if binutils_is_usable "$1"; then exit 1; fi
done
toolchain_darwin_arch=arm64
binutils_is_usable "$1"
'''
    subprocess.run(["bash", "-c", harness, "fixture", str(p)], check=True)

launcher = (root / "build.sh").read_text()
early = launcher.index('whp_native_binutils_promote "$HOST_PYTHON"')
python = launcher.index('PYTHON=$(/bin/sh "$SOURCE_DIR/scripts/bootstrap-python.sh")')
host_tools = launcher.index('. "$SOURCE_DIR/scripts/whp-build/host-tools.sh"')
llvm = launcher.index('NATIVE_LLVM_DIR=$(whp_run_frontend_posix')
assert early < python < host_tools < llvm
assert 'whp_native_binutils_promote "$PYTHON"' not in launcher
tools = (root / "scripts/whp-build/host-tools.sh").read_text()
late = tools.index('whp_native_binutils_promote "$PYTHON"')
assert tools.index("export WHP_BUILD_BASH CONFIG_SHELL WHP_BUILD_BASH_ADMITTED") < late
assert late < tools.index("whp_prepare_bootstrap_zlib") < tools.index("scripts/ensure-perl.py")
assert launcher.index("unset WHP_NATIVE_BINUTILS_EARLY", llvm) > llvm
print("All nine firmware Binutils host ABI mismatches rejected; promotion order verified")
