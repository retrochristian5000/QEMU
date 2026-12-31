#!/usr/bin/env python3
"""Run the real handoff functions with a disposable native producer fixture."""
from pathlib import Path
import os
import importlib.util
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
from bootstrap_env import clean_host_environment

with tempfile.TemporaryDirectory() as tmp:
    p = Path(tmp).resolve()
    (p / "scripts").mkdir()
    (p / "seeds").mkdir()
    (p / "managed/bin").mkdir(parents=True)
    (p / "root/bin").mkdir(parents=True)
    bash = shutil.which("bash")
    assert bash
    for name in ("ar", "ranlib"):
        for directory in (p / "managed/bin", p / "root/bin"):
            tool = directory / name
            tool.write_text("#!/bin/sh\nexit 0\n")
            tool.chmod(0o755)
        seed = p / "seeds" / (name + ".sh")
        seed.write_text('#!/bin/sh\nprintf "%s\\n" "${WHP_' + name.upper() + '_SEED:-${' + name.upper() +'_FOR_BUILD}}"\n')
    (p / "seeds/bash.sh").write_text('#!/bin/sh\nprintf "%s\\n" "$TEST_BASH"\n')
    producer = p / "scripts/bootstrap-native-binutils.bash"
    producer.write_text(r'''
set -eu
test "$AR_FOR_BUILD" = "$SOURCE_DIR/root/bin/ar"
test "$RANLIB_FOR_BUILD" = "$SOURCE_DIR/root/bin/ranlib"
test "$PYTHON" = "$TEST_PYTHON"
printf 'built\n' >> "$SOURCE_DIR/calls"
printf '%s\n' "$SOURCE_DIR/managed"
''')
    fixture = r'''
set -eu
SOURCE_DIR=$1; SEEDS_DIR=$1/seeds
export SOURCE_DIR
WHP_BUILD_BASH_ADMITTED=0
. "$2/scripts/whp-build/archive-seed-session.sh"
. "$2/scripts/whp-build/native-binutils-handoff.sh"
AR_FOR_BUILD=$SOURCE_DIR/root/bin/ar
RANLIB_FOR_BUILD=$SOURCE_DIR/root/bin/ranlib
WHP_ARCHIVE_ROOT_AR=$AR_FOR_BUILD
WHP_ARCHIVE_ROOT_RANLIB=$RANLIB_FOR_BUILD
WHP_ARCHIVE_ROOT_AUTOMATIC=1
export AR_FOR_BUILD RANLIB_FOR_BUILD
AR=target-ar; RANLIB=target-ranlib
orig_path=$PATH
# The producer sees independent roots; target settings remain isolated.
whp_native_binutils_promote "$TEST_PYTHON"
test "$AR_FOR_BUILD" = "$SOURCE_DIR/managed/bin/ar"
test "$RANLIB_FOR_BUILD" = "$SOURCE_DIR/managed/bin/ranlib"
test "$AR" = target-ar && test "$RANLIB" = target-ranlib
test "$PATH" = "$orig_path"
# Early CPython and later host-tools boundaries share one promotion.
whp_native_binutils_promote "$TEST_PYTHON"
test "$(cat "$SOURCE_DIR/calls")" = built
# Re-entry restores the independent root, never the managed producer itself.
whp_archive_session_begin
test "$AR_FOR_BUILD" = "$SOURCE_DIR/root/bin/ar"
test "$RANLIB_FOR_BUILD" = "$SOURCE_DIR/root/bin/ranlib"
test "${WHP_NATIVE_BINUTILS_ADMITTED:-0}" = 0
# After Bash selection the independent seed may no longer be available.
rm "$SEEDS_DIR/bash.sh"
WHP_BUILD_BASH_ADMITTED=1
WHP_BUILD_BASH="$SOURCE_DIR/missing"
if whp_native_binutils_promote "$TEST_PYTHON"; then exit 1; fi
test "$(cat "$SOURCE_DIR/calls")" = built
WHP_BUILD_BASH="$TEST_BASH"
whp_native_binutils_promote "$TEST_PYTHON"
test "$(wc -l < "$SOURCE_DIR/calls")" -eq 2
# Fail closed if one tool disappeared; do not reselect a different provider.
rm "$SOURCE_DIR/managed/bin/ar"
if whp_native_binutils_promote "$TEST_PYTHON"; then exit 1; fi
'''
    env = dict(os.environ, TEST_BASH=bash, TEST_PYTHON=sys.executable)
    for k in ("WHP_AR_SEED", "WHP_RANLIB_SEED", "WHP_GNU_AR_SEED", "WHP_LLVM_AR_SEED",
              "WHP_LLVM_RANLIB_SEED", "WHP_NATIVE_LLVM_ARCHIVE_PROVIDER"):
        env.pop(k, None)
    subprocess.run(["/bin/sh", "-c", fixture, "fixture", str(p), str(ROOT)], env=env, check=True)
    ar = p / "managed/bin/ar"
    ar.write_text("#!/bin/sh\nexit 0\n")
    ar.chmod(0o755)
    native = {
        "AR": "foreign-ar", "RANLIB": "foreign-ranlib",
        "AR_FOR_TARGET": "elf-ar",
        "AR_FOR_BUILD": str(ar), "RANLIB_FOR_BUILD": str(p / "managed/bin/ranlib"),
        "WHP_NATIVE_BINUTILS_PREFIX": str(p / "managed"),
        "WHP_NATIVE_BINUTILS_ADMITTED": "1", "WHP_NATIVE_BINUTILS_EARLY": "1",
    }
    restored = clean_host_environment(native)
    assert restored["AR"] == native["AR_FOR_BUILD"]
    assert restored["RANLIB"] == native["RANLIB_FOR_BUILD"]
    assert "AR_FOR_TARGET" not in restored
    spec = importlib.util.spec_from_file_location("ensure_cmake", ROOT / "scripts/ensure-cmake.py")
    cmake = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(cmake)
    assert cmake.managed_archive_cmake_args(restored) == [
        "-DCMAKE_AR:FILEPATH=" + native["AR_FOR_BUILD"],
        "-DCMAKE_RANLIB:FILEPATH=" + native["RANLIB_FOR_BUILD"],
    ]
    stale = dict(native, AR_FOR_BUILD="/missing/ar")
    try:
        clean_host_environment(stale)
    except RuntimeError:
        pass
    else:
        raise AssertionError("mismatched managed archive path accepted")
    finished = dict(native)
    finished.pop("WHP_NATIVE_BINUTILS_EARLY")
    finished = clean_host_environment(finished)
    assert "AR" not in finished and "RANLIB" not in finished
    assert cmake.managed_archive_cmake_args(finished) == []
print("Native Binutils producer, early consumption, re-entry and artifact isolation passed")
