#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check real CMake relocation and the LLVM configure cache contract."""
import importlib.util
import json
import os
import re
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
from cmake_producer import inspect_cmake, CMakeProducerError

spec = importlib.util.spec_from_file_location(
    "whp_cmake_bootstrap", ROOT / "scripts/ensure-cmake.py")
bootstrap_cmake = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bootstrap_cmake)
bootstrap = (ROOT / "scripts/bootstrap-native-clang.bash").read_text()
guard = bootstrap.split("# WHP_NATIVE_LLVM_CMAKE_CACHE_GUARD_BEGIN\n", 1)[1].split(
    "# WHP_NATIVE_LLVM_CMAKE_CACHE_GUARD_END", 1)[0]
CMAKE = shutil.which("cmake")
NINJA = shutil.which("ninja")


@unittest.skipUnless(CMAKE and NINJA, "requires CMake and Ninja")
class CMakeProducerTests(unittest.TestCase):
    def check_cache(self, build, identity):
        env = dict(os.environ, LLVM_BUILD_DIR=str(build), llvm_python=sys.executable,
                   cmake_producer_identity=json.dumps(identity))
        return subprocess.run(["bash", "-eu", "-c", "cmake_args=()\n" + guard +
                               "\nnative_llvm_cmake_cache_clean"], env=env,
                              capture_output=True, text=True)

    def test_actual_cmake_and_module_root_are_proven(self):
        identity = inspect_cmake(CMAKE, hash_files=True)
        self.assertTrue(bootstrap_cmake.usable(Path(CMAKE)))
        self.assertRegex(identity["sha256"], r"^[0-9a-f]{64}$")
        self.assertTrue(identity["modules"])
        with tempfile.TemporaryDirectory(prefix="whp-cmake-stale-") as tmp:
            root = Path(tmp)
            # A version/capabilities-only producer can masquerade as CMake but
            # cannot prove an actual script-mode module root.
            fake = root / "fake cmake"
            fake.write_text('#!/bin/sh\ncase "$1" in\n'
                            '--version) echo "cmake version 4.5.2";;\n'
                            '-E) echo \'{"generators":[{"name":"Ninja"}]}\';;\n'
                            '*) exit 0;;\nesac\n')
            fake.chmod(0o755)
            self.assertFalse(bootstrap_cmake.usable(fake))
            with self.assertRaises(CMakeProducerError):
                inspect_cmake(fake)

    def test_cache_rejects_stale_command_root_and_duplicates(self):
        identity = inspect_cmake(CMAKE, hash_files=True)
        with tempfile.TemporaryDirectory(prefix="whp-cmake-graph-") as tmp:
            source = Path(tmp) / "source"
            source.mkdir()
            build = Path(tmp) / "build graph"
            (source / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.20)\nproject(cache NONE)\n")
            configure = [CMAKE, "-S", str(source), "-B", str(build), "-G", "Ninja",
                         f"-DCMAKE_MAKE_PROGRAM={NINJA}"]
            subprocess.run(configure, check=True, capture_output=True)
            cache = build / "CMakeCache.txt"
            original = cache.read_text()
            self.assertEqual(self.check_cache(build, identity).returncode, 0)
            for key in ("CMAKE_COMMAND", "CMAKE_ROOT"):
                stale = re.sub(rf"^{key}:INTERNAL=.*$", f"{key}:INTERNAL=/old/cmake",
                               original, flags=re.MULTILINE)
                cache.write_text(stale)
                self.assertNotEqual(self.check_cache(build, identity).returncode, 0)
                subprocess.run(configure, check=True, capture_output=True)
                self.assertEqual(self.check_cache(build, identity).returncode, 0)
                cache.write_text(original + f"\n{key}:INTERNAL={identity[key]}\n")
                self.assertNotEqual(self.check_cache(build, identity).returncode, 0)
                cache.write_text(original)

    @unittest.skipUnless(sys.platform.startswith("linux"),
                         "standalone executable relocation fixture uses Linux")
    def test_orphan_and_relocated_cmake_detected(self):
        identity = inspect_cmake(CMAKE, hash_files=True)
        with tempfile.TemporaryDirectory(prefix="whp-cmake-relocation-") as tmp:
            root = Path(tmp)
            old = root / "old cmake"
            new = root / "new cmake"
            for prefix in (old, new):
                (prefix / "bin").mkdir(parents=True)
                shutil.copy2(identity["CMAKE_COMMAND"], prefix / "bin/cmake")
            old_cmake, new_cmake = (p / "bin/cmake" for p in (old, new))
            # A real executable whose installed module directory disappeared.
            if subprocess.run([str(old_cmake), "--version"],
                              capture_output=True).returncode != 0:
                self.skipTest("CMake executable needs other relative libraries")
            self.assertFalse(bootstrap_cmake.usable(old_cmake))
            for prefix in (old, new):
                (prefix / "share").mkdir()
                (prefix / "share" / Path(identity["CMAKE_ROOT"]).name).symlink_to(
                    identity["CMAKE_ROOT"], target_is_directory=True)
            old_identity = inspect_cmake(old_cmake, hash_files=True)
            new_identity = inspect_cmake(new_cmake, hash_files=True)
            self.assertNotEqual(old_identity["CMAKE_COMMAND"], new_identity["CMAKE_COMMAND"])
            self.assertEqual(old_identity["sha256"], new_identity["sha256"])
            source, build = root / "src", root / "build"
            source.mkdir()
            (source / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.20)\nproject(cache C)\n"
                "add_library(sample STATIC sample.c)\n")
            (source / "sample.c").write_text("int answer(void) { return 42; }\n")
            args = ["-S", str(source), "-B", str(build), "-G", "Ninja",
                    f"-DCMAKE_MAKE_PROGRAM={NINJA}"]
            subprocess.run([str(old_cmake), *args], check=True, capture_output=True)
            subprocess.run([str(old_cmake), "--build", str(build)], check=True,
                           capture_output=True)
            obj = next(build.rglob("sample.c.o"))
            mtime = obj.stat().st_mtime_ns
            old_cmake.unlink()
            self.assertNotEqual(self.check_cache(build, new_identity).returncode, 0)
            subprocess.run([str(new_cmake), *args], check=True, capture_output=True)
            self.assertEqual(self.check_cache(build, new_identity).returncode, 0)
            result = subprocess.run([str(new_cmake), "--build", str(build)], check=True,
                                    capture_output=True, text=True)
            # CMake embeds its path in archive recipes, so a relink is valid;
            # the compiler object must remain reusable.
            self.assertNotIn("Building C object", result.stdout)
            self.assertEqual(obj.stat().st_mtime_ns, mtime)
            followup = subprocess.run([str(new_cmake), "--build", str(build)], check=True,
                                      capture_output=True, text=True)
            self.assertIn("no work to do", followup.stdout)
            # An in-place, same-version executable replacement must update the
            # producer key even if CMake's banner remains exactly identical.
            with new_cmake.open("ab") as stream:
                stream.write(b"whp fixture")
            replaced = inspect_cmake(new_cmake, hash_files=True)
            self.assertEqual(replaced["version"], new_identity["version"])
            self.assertNotEqual(replaced["sha256"], new_identity["sha256"])


if __name__ == "__main__":
    unittest.main()
