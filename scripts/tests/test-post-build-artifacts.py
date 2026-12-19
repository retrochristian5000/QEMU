#!/usr/bin/env python3
"""Regression tests for the WHP post-build verifier's file handling."""
import json
import os
import pathlib
import struct
import subprocess
import tempfile
import unittest
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
POST_BUILD = ROOT / "scripts" / "whp-build" / "post-build.bash"


class PostBuildArtifactTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="whp post-build ")
        self.addCleanup(temporary.cleanup)
        self.source = pathlib.Path(temporary.name)
        self.build = self.source / "build with spaces"
        self.build.mkdir()
        emulator = self.build / "qemu-system-ppc"
        emulator.write_text(
            "#!/bin/sh\n"
            "case \"$1\" in\n"
            "    -machine) printf 'powermac3_1   Test PowerMac\\nmac99   Test Mac\\n' ;;\n"
            "    --version) printf 'QEMU emulator version test\\n' ;;\n"
            "    *) exit 2 ;;\n"
            "esac\n",
            encoding="utf-8",
        )
        emulator.chmod(0o755)

    def verify(self, env_overrides=None):
        env = {
            **os.environ,
            "SOURCE_DIR": str(self.source),
            "BUILD_DIR": str(self.build),
            "QEMU_TARGET_LIST": "ppc-softmmu",
        }
        if env_overrides:
            env.update(env_overrides)
        return subprocess.run(
            [
                "bash", "--noprofile", "--norc", "-c",
                'source "$1"; whp_verify_build_outputs qemu-system-ppc',
                "post-build-test", str(POST_BUILD),
            ],
            env=env, capture_output=True, text=True, check=False,
        )

    def test_emulator_in_path_containing_spaces(self):
        result = self.verify()
        self.assertEqual(result.returncode, 0, result.stderr)
        manifest = (self.build / ".whp-build-artifacts").read_text(
            encoding="utf-8"
        )
        self.assertIn(f"QEMU_SYSTEM_PPC={self.build}/qemu-system-ppc", manifest)
        self.assertIn("QEMU_SYSTEM_PPC_VERSION=QEMU emulator version test", manifest)
        self.assertIn("POWERMAC3_1_REGISTERED=yes", manifest)

    def test_failed_manifest_publication_removes_staging_file(self):
        fake_bin = self.source / "fake-bin"
        fake_bin.mkdir()
        fake_mv = fake_bin / "mv"
        fake_mv.write_text("#!/bin/sh\nexit 7\n", encoding="utf-8")
        fake_mv.chmod(0o755)
        result = self.verify({
            "PATH": str(fake_bin) + os.pathsep + os.environ.get("PATH", ""),
        })
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("failed to publish build artifact manifest", result.stderr)
        self.assertFalse(list(self.build.glob(".whp-build-artifacts.new.*")))
        self.assertFalse((self.build / ".whp-build-artifacts").exists())


class Arm64eArtifactTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="whp arm64e ")
        self.addCleanup(temporary.cleanup)
        self.root = pathlib.Path(temporary.name)
        self.build = self.root / "build with spaces"
        (self.build / "meson-info").mkdir(parents=True)
        self.log = self.root / "runner.log"
        self.runner = self.root / "ninja"
        self.runner.write_text('#!/bin/sh\nprintf "%s\\n" "$*" >> "$WHP_TEST_LOG"\n',
                               encoding="utf-8")
        self.runner.chmod(0o755)
        self.targets = []

    def output(self, name, kind, subtype, *, installed=True):
        path = self.build / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(struct.pack("<8I", 0xfeedfacf, 0x0100000c,
                                     subtype, 8 if kind == "shared module" else 2,
                                     0, 0, 0, 0))
        self.targets.append({"name": path.name, "type": kind, "filename": [str(path)],
                             "installed": installed, "build_by_default": True})
        return path

    def build_targets(self, *targets, arch="arm64e", install="0"):
        (self.build / "meson-info/intro-targets.json").write_text(
            json.dumps(self.targets), encoding="utf-8")
        return subprocess.run(
            ["bash", "--noprofile", "--norc", "-c",
             'source "$1"; shift; whp_build_targets "$@"',
             "abi-test", str(ROOT / "scripts/whp-build/build-targets.bash"), *targets],
            env={**os.environ, "SOURCE_DIR": str(ROOT), "BUILD_DIR": str(self.build),
                 "NINJA_CMD": str(self.runner), "JOBS": "2", "HOST_OS": "Darwin",
                 "WHP_MACOS_ARCH": arch, "WHP_TEST_LOG": str(self.log),
                 "RUN_TESTS": "0", "INSTALL_AFTER_BUILD": install},
            text=True, capture_output=True, check=False)

    def test_wrong_signed_emulator_blocks_install(self):
        self.output("qemu-system-ppc-unsigned", "executable", 0x80000002)
        self.output("qemu-system-ppc", "custom", 0, installed=False)
        result = self.build_targets("install")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("qemu-system-ppc: expected thin arm64e", result.stderr)
        self.assertNotIn("install", self.log.read_text(encoding="utf-8"))

    def test_unsigned_emulator_and_modules_are_checked(self):
        self.output("qemu-system-ppc-unsigned", "executable", 0)
        self.output("qemu-system-ppc", "custom", 0x80000002, installed=False)
        self.output("block-test.so", "shared module", 0)
        result = self.build_targets("all")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("qemu-system-ppc-unsigned: expected thin arm64e", result.stderr)
        self.assertIn("block-test.so: expected thin arm64e", result.stderr)

    def test_unsigned_output_does_not_substitute_for_named_signed_output(self):
        self.output("qemu-system-ppc-unsigned", "executable", 0x80000002)
        result = self.build_targets("qemu-system-ppc")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("requested emulator is absent", result.stderr)

    def test_named_target_ignores_unrelated_old_outputs(self):
        self.output("qemu-img", "executable", 0x80000002)
        self.output("qemu-system-old", "custom", 0, installed=False)
        result = self.build_targets("qemu-img")
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_wrong_utility_blocks_implicit_install_but_not_arm64(self):
        self.output("qemu-system-ppc", "custom", 0x80000002, installed=False)
        self.output("storage-daemon/qemu-storage-daemon", "executable", 0)
        rejected = self.build_targets("qemu-system-ppc", install="1")
        self.assertNotEqual(rejected.returncode, 0)
        self.assertIn("qemu-storage-daemon: expected thin arm64e", rejected.stderr)
        self.assertNotIn("install", self.log.read_text(encoding="utf-8"))
        allowed = self.build_targets("qemu-system-ppc", arch="arm64", install="1")
        self.assertEqual(allowed.returncode, 0, allowed.stderr)

    @unittest.skipUnless(sys.platform == "darwin", "requires the native Apple linker")
    def test_native_linked_arm64e_is_accepted_and_arm64_is_rejected(self):
        source = self.root / "payload.c"
        source.write_text("int main(void) { return 0; }\n", encoding="utf-8")
        executable = self.output("qemu-img", "executable", 0)
        for arch in ("arm64e", "arm64"):
            with self.subTest(arch=arch):
                subprocess.run(["xcrun", "--sdk", "macosx", "clang", "-arch", arch,
                                str(source), "-o", str(executable)], check=True)
                result = self.build_targets("qemu-img")
                if arch == "arm64e":
                    self.assertEqual(result.returncode, 0, result.stderr)
                else:
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn("expected thin arm64e Mach-O", result.stderr)

    def test_portable_macos_cannot_silently_ignore_arm64e(self):
        result = subprocess.run(
            [sys.executable, str(ROOT / "scripts/whp-build/portable-build.py"), "all"],
            env={**os.environ, "WHP_HOST_KERNEL": "Darwin", "WHP_MACOS_ARCH": "arm64e",
                 "WHP_USER_CONFIG": str(self.root / "unused-config"),
                 "WHP_PORTABLE_PROBE_ONLY": "1", "BUILD_DIR": str(self.build)},
            text=True, capture_output=True, check=False)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("arm64e requires the macOS Bash build runner", result.stderr)


if __name__ == "__main__":
    unittest.main()
