#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Host pkg-config seed contract; no network or package manager required."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SEED = ROOT / "seeds/pkg-config.sh"
PKGCONF = ROOT / "seeds/pkgconf.sh"
PREPARE = ROOT / "scripts/whp-build/prepare-build.bash"


class PkgConfigSeedTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.bin = Path(self.temp.name)
        self.pkgconf = self.fake("pkgconf")
        self.pkgconfig = self.fake("pkg-config")

    def fake(self, name):
        path = self.bin / name
        about = '  --about) printf "pkgconf 2.2.0\\n" ;;\n' if name == "pkgconf" else ""
        path.write_text(
            '#!/bin/sh\n'
            'case "$1" in\n'
            '  --version) printf "2.2.0\\n" ;;\n'
            f"{about}"
            '  --libs) printf "%s\\n" "$0" ;;\n'
            '  *) exit 1 ;;\n'
            'esac\n',
            encoding="utf-8",
        )
        path.chmod(0o755)
        return path

    def run_seed(self, *args, seed=SEED, **variables):
        env = {"PATH": str(self.bin), "HOME": self.temp.name}
        env.update(variables)
        return subprocess.run(
            ["/bin/sh", str(seed), *args], env=env,
            text=True, capture_output=True, check=False,
        )

    def test_pkg_config_precedes_pkgconf(self):
        result = self.run_seed("--print-seed")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(self.pkgconfig))

    def test_pkgconf_fallback_when_pkg_config_absent(self):
        self.pkgconfig.unlink()
        result = self.run_seed("--print-seed")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(self.pkgconf))

    def test_explicit_build_machine_override(self):
        result = self.run_seed(
            "--print-seed", PKG_CONFIG_FOR_BUILD=str(self.pkgconf),
            PKG_CONFIG=str(self.pkgconfig),
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(self.pkgconf))

    def test_seed_override_is_authoritative(self):
        result = self.run_seed(
            "--libs", WHP_PKG_CONFIG_SEED=str(self.pkgconf),
            PKG_CONFIG_FOR_BUILD=str(self.pkgconfig),
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(self.pkgconf))

    def test_invalid_explicit_never_falls_back(self):
        result = self.run_seed(
            "--print-seed", PKG_CONFIG_FOR_BUILD=str(self.bin / "missing"),
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("PKG_CONFIG_FOR_BUILD", result.stderr)

    def test_self_reference_is_rejected(self):
        result = self.run_seed(
            "--print-seed", WHP_PKG_CONFIG_SEED=str(SEED),
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("WHP_PKG_CONFIG_SEED", result.stderr)

    def test_check_rejects_version_only_impostor(self):
        result = self.run_seed("--check", PATH=str(self.bin) + os.pathsep + os.defpath)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("metadata probe failed", result.stderr)

    def test_check_real_provider_with_contaminated_paths(self):
        import shutil
        real = shutil.which("pkg-config") or shutil.which("pkgconf")
        if not real:
            self.skipTest("no real pkg-config provider")
        result = self.run_seed(
            "--check", WHP_PKG_CONFIG_SEED=real,
            PATH=str(self.bin) + os.pathsep + os.defpath,
            PKG_CONFIG_LIBDIR="/missing-target-libdir",
            PKG_CONFIG_PATH="/missing-target-overlay",
            PKG_CONFIG_SYSROOT_DIR="/missing-target-sysroot",
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("metadata probe passed", result.stdout)

    def test_strict_pkgconf_ignores_compatibility_overrides(self):
        result = self.run_seed(
            "--print-seed", seed=PKGCONF,
            WHP_PKG_CONFIG_SEED=str(self.pkgconfig),
            PKG_CONFIG_FOR_BUILD=str(self.pkgconfig),
            PKG_CONFIG=str(self.pkgconfig),
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(self.pkgconf))
        result = self.run_seed("--print-seed", WHP_PKGCONF_SEED=str(self.pkgconf))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(self.pkgconfig))

    def test_strict_pkgconf_never_falls_back_to_pkg_config(self):
        self.pkgconf.unlink()
        result = self.run_seed("--print-seed", seed=PKGCONF)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("no usable pkgconf", result.stderr)
        self.assertEqual(result.stdout, "")

    def test_strict_pkgconf_checks_implementation_not_filename(self):
        alias = self.bin / "pkgconf-alias"
        alias.symlink_to(self.pkgconfig)
        result = self.run_seed("--print-seed", seed=PKGCONF, WHP_PKGCONF_SEED=str(alias))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("WHP_PKGCONF_SEED", result.stderr)

        alias.unlink()
        alias.symlink_to(self.pkgconf)
        result = self.run_seed("--libs", "example", seed=PKGCONF, WHP_PKGCONF_SEED=str(alias))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(alias))

    def test_strict_pkgconf_rejects_both_adapters(self):
        for adapter in (SEED, PKGCONF):
            with self.subTest(adapter=adapter):
                result = self.run_seed("--print-seed", seed=PKGCONF,
                                       WHP_PKGCONF_SEED=str(adapter))
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("WHP_PKGCONF_SEED", result.stderr)

    def test_strict_pkgconf_check_real_metadata(self):
        import shutil
        real = shutil.which("pkgconf")
        if not real:
            self.skipTest("no real pkgconf installed")
        result = self.run_seed(
            "--check", seed=PKGCONF, WHP_PKGCONF_SEED=real,
            PATH=str(self.bin) + os.pathsep + os.defpath,
            PKG_CONFIG_LIBDIR="/foreign/libdir",
            PKG_CONFIG_SYSROOT_DIR="/foreign/sysroot",
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("metadata probe passed", result.stdout)

    def test_configure_native_pkgconf_without_pkg_config(self):
        self.pkgconfig.unlink()
        source = (ROOT / "configure").read_text(encoding="utf-8")
        begin = source.index('pkg_config="${PKG_CONFIG-')
        end = source.index('if test ! -z "$cpu" ; then', begin)
        script = 'has() { command -v "$1" >/dev/null 2>&1; }\n' + source[begin:end]
        script += '\nprintf "%s\\n" "$pkg_config"'
        env = {
            "PATH": str(self.bin), "source_path": str(ROOT),
            "cross_compile": "no", "cross_prefix": "",
            "WHP_PKG_CONFIG_SEED": str(self.fake("build-only-pkgconf")),
            "PKG_CONFIG_FOR_BUILD": str(self.fake("other-native-pkgconf")),
        }
        def selected(**overrides):
            result = subprocess.run(
                ["/bin/sh", "-c", script],
                env={**env, **overrides}, text=True, capture_output=True, timeout=10,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            return result.stdout.strip()

        self.assertEqual(selected(), str(self.pkgconf))
        self.assertEqual(
            selected(cross_compile="yes", cross_prefix="aarch64-linux-gnu-"),
            "aarch64-linux-gnu-pkg-config",
        )
        self.assertEqual(selected(PKG_CONFIG="/explicit/host/pkg-config"),
                         "/explicit/host/pkg-config")

    def test_libisofs_and_host_seed_skip_unusable_default(self):
        self.pkgconfig.write_text("#!/bin/sh\nexit 1\n")
        env = {
            "PATH": str(self.bin), "HOME": self.temp.name,
            "WHP_PKG_CONFIG_SEED": str(self.fake("build-only-pkgconf")),
        }
        result = subprocess.run(
            [sys.executable, "-c",
             'import runpy,sys; print(runpy.run_path(sys.argv[1])["pkg_config"]())',
             str(ROOT / "scripts/ensure-libisofs.py")],
            env=env, text=True, capture_output=True, timeout=10,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(self.pkgconf))

    def test_macports_preserves_native_override_and_empty_path(self):
        prefix = self.bin / "macports"
        bindir = prefix / "bin"
        bindir.mkdir(parents=True)
        for name in ("port", "pkg-config"):
            tool = bindir / name
            tool.write_bytes(self.pkgconfig.read_bytes())
            tool.chmod(0o755)
        env = {
            "PATH": os.defpath, "HOME": self.temp.name,
            "SOURCE_DIR": str(ROOT), "HOST_OS": "Darwin",
            "DEVELOPER_DIR": "/fixture", "SDKROOT": "/fixture/sdk",
            "MACOS_SDK_VERSION": "1", "MACOS_ARCH_FLAGS": "0",
            "CC": "cc", "CXX": "c++", "OBJC": "cc",
            "CC_FOR_BUILD": "cc", "CXX_FOR_BUILD": "c++",
            "OBJC_FOR_BUILD": "cc", "STRIP_FOR_BUILD": "strip",
            "WHP_MACOS_DEPENDENCY_PROVIDER": "macports",
            "MACPORTS_PREFIX": str(prefix),
            "PKG_CONFIG_FOR_BUILD": str(self.pkgconf),
            "PKG_CONFIG_PATH_FOR_BUILD": "",
        }
        result = subprocess.run(
            ["/bin/bash", "-c",
             'source "$SOURCE_DIR/scripts/whp-build/prepare-build.bash" && '
             'whp_prepare_host_tools && '
             'printf "%s\\n" "$PKG_CONFIG" "$PKG_CONFIG_FOR_BUILD" '
             '"path=$PKG_CONFIG_PATH_FOR_BUILD"'],
            env=env, text=True, capture_output=True, check=False,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), [
            str(bindir / "pkg-config"), str(self.pkgconf), "path=",
        ])

    def test_configure_fingerprints_metadata_environment(self):
        source = (PREPARE.parent / "configure.bash").read_text(encoding="utf-8")
        for variable in ("PKG_CONFIG_SYSROOT_DIR", "PKG_CONFIG_LIBDIR",
                         "PKG_CONFIG_PATH_FOR_BUILD"):
            self.assertIn('"${' + variable + '-<unset>}"', source)

    def test_provider_selection_precedes_host_seed(self):
        source = PREPARE.read_text(encoding="utf-8")
        seed_call = '"$SEEDS_DIR/pkg-config.sh" --print-seed'
        self.assertIn(seed_call, source)
        self.assertLess(
            source.index('export WHP_MACOS_DEPENDENCY_PROVIDER'),
            source.index(seed_call),
        )
        self.assertIn('export PKG_CONFIG_FOR_BUILD', source)
        self.assertNotIn('PKG_CONFIG="$(/bin/sh', source)


if __name__ == "__main__":
    unittest.main()
