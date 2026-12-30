#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Validate restoration of QEMU-managed library metadata after macOS hygiene."""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

HYGIENE = Path(__file__).resolve().parents[1] / "macos-build-hygiene.bash"


class ManagedMetadataTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.build = Path(self.temp.name) / "build"
        self.build.mkdir()
        self.env = dict(os.environ, BUILD_DIR=str(self.build), WHP_HYGIENE=str(HYGIENE))

    def run_bash(self, command, **kwargs):
        return subprocess.run(
            ["bash", "-c", 'source "$WHP_HYGIENE"\n' + command],
            env=dict(self.env, **kwargs), text=True, capture_output=True,
            check=False,
        )

    def make_pkg(self, name, module, marker, libdir):
        prefix = self.build / "deps" / name
        pcdir = prefix / libdir / "pkgconfig"
        pcdir.mkdir(parents=True)
        (prefix / marker).touch()
        (pcdir / (module + ".pc")).touch()
        return prefix, pcdir

    def test_restores_lib_lib64_libdata_and_share_layouts(self):
        cases = [
            ("zlib-artifact", "zlib", ".whp-zlib-bootstrap", "libdata"),
            ("jack", "jack", ".whp-jack-bootstrap", "lib64"),
            ("sdl3", "sdl3", ".whp-sdl-bootstrap", "lib"),
            ("libisofs", "libisofs-1", ".whp-libisofs-bootstrap", "share"),
        ]
        cmds = ["unset PKG_CONFIG_PATH CMAKE_PREFIX_PATH"]
        pcdirs = []
        for name, module, marker, libdir in cases:
            prefix, pcdir = self.make_pkg(name, module, marker, libdir)
            pcdirs.append(str(pcdir))
            cmds.append(
                f'whp_restore_managed_pkg_config {name} {module} {marker} "{prefix}"'
            )
        cmds.append('printf "%s\n" "$PKG_CONFIG_PATH"')
        result = self.run_bash("\n".join(cmds))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip().split(":"), list(reversed(pcdirs)))
        self.assertIn("managed library metadata: jack", result.stderr)

    def test_managed_library_forwarders_include_share_pkgconfig(self):
        root = HYGIENE.parents[1]
        host = (root / "scripts/whp-build/host-libraries.sh").read_text(
            encoding="utf-8"
        )
        for name in ("ZLIB", "SDL", "JACK"):
            with self.subTest(library=name):
                self.assertIn(
                    f'"$WHP_{name}_PREFIX/share/pkgconfig"', host
                )
        self.assertIn(
            '"$WHP_LIBISOFS_PREFIX/share/pkgconfig"',
            (root / "scripts/whp-build/prepare-build.bash").read_text(encoding="utf-8"),
        )
        self.assertIn(
            '"$prefix/share/pkgconfig/sdl3.pc"',
            (root / ".github/workflows/sdl-bootstrap.yml").read_text(
                encoding="utf-8"
            ),
        )

    def test_rejects_external_and_incomplete_prefix(self):
        foreign = Path(self.temp.name) / "other"
        foreign.mkdir()
        bad = self.run_bash(
            'whp_restore_managed_pkg_config JACK jack .whp-jack-bootstrap "$FOREIGN"',
            FOREIGN=str(foreign),
        )
        self.assertNotEqual(bad.returncode, 0)
        self.assertIn("outside the QEMU build dependencies", bad.stderr)
        prefix = self.build / "deps" / "jack"
        prefix.mkdir(parents=True)
        missing = self.run_bash(
            'whp_restore_managed_pkg_config JACK jack .whp-jack-bootstrap "$PREFIX"',
            PREFIX=str(prefix),
        )
        self.assertIn("bootstrap marker is missing", missing.stderr)
        (prefix / ".whp-jack-bootstrap").touch()
        missing_pc = self.run_bash(
            'whp_restore_managed_pkg_config JACK jack .whp-jack-bootstrap "$PREFIX"',
            PREFIX=str(prefix),
        )
        self.assertIn("no jack.pc", missing_pc.stderr)

    def test_shared_runtime_checks_identity_before_restoring_paths(self):
        prefix = Path(self.temp.name).resolve() / "shared runtime"
        pcdir = prefix / "lib" / "pkgconfig"
        pcdir.mkdir(parents=True)
        owner = prefix / ".whp-runtime-bootstrap.identity.json"
        command = '''
unset PKG_CONFIG_PATH CMAKE_PREFIX_PATH
whp_restore_managed_pkg_config "$LIBRARY" "$MODULE" "$MARKER" "$PREFIX"
status=$?
printf '%s\\n%s\\n' "${PKG_CONFIG_PATH:-}" "${CMAKE_PREFIX_PATH:-}"
exit "$status"
'''
        alias = Path(self.temp.name) / "build alias"
        alias.symlink_to(self.build, target_is_directory=True)
        correct = json.dumps({"build_root": str(self.build.resolve())},
                             sort_keys=True) + "\n"
        for lib, module in (("libisofs", "libisofs-1"), ("sdl", "sdl3")):
            marker = f".whp-{lib}-bootstrap"
            (prefix / marker).touch()
            (pcdir / f"{module}.pc").touch()

            def restore():
                return self.run_bash(
                    command, LIBRARY=lib, MODULE=module, MARKER=marker,
                    PREFIX=str(prefix), BUILD_DIR=str(alias), PYTHON=sys.executable,
                    WHP_BOOTSTRAP_RUNTIME_PREFIX="1",
                    WHP_RUNTIME_INSTALL_PREFIX="/legacy/elsewhere",
                )

            for stale in (None, "", '{"build_root":', '{"build_root":"/other"}\n',
                          '{"build_root":null}\n', '[]\n'):
                with self.subTest(module=module, identity=stale):
                    owner.unlink(missing_ok=True)
                    if stale is not None:
                        owner.write_text(stale, encoding="utf-8")
                    result = restore()
                    self.assertNotEqual(result.returncode, 0, result.stderr)
                    self.assertIn("runtime prefix", result.stderr)
                    self.assertEqual(result.stdout, "\n\n")
            reformatted = json.dumps({"build_root": str(self.build.resolve())}, indent=2)
            for valid in (correct, reformatted):
                with self.subTest(module=module, valid=valid):
                    owner.write_text(valid, encoding="utf-8")
                    result = restore()
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(result.stdout.splitlines(), [str(pcdir), str(prefix)])
                    self.assertEqual(owner.read_text(encoding="utf-8"), valid)
            owner.unlink()

    def test_explicit_shared_prefix_under_deps_still_needs_identity(self):
        prefix, _ = self.make_pkg(
            "shared", "libisofs-1", ".whp-libisofs-bootstrap", "lib"
        )
        result = self.run_bash(
            'whp_restore_managed_pkg_config libisofs libisofs-1 .whp-libisofs-bootstrap "$PREFIX"',
            PREFIX=str(prefix), WHP_BOOTSTRAP_RUNTIME_PREFIX="1",
            WHP_RUNTIME_INSTALL_PREFIX="/legacy/elsewhere", PYTHON=sys.executable,
        )
        self.assertNotEqual(result.returncode, 0, result.stderr)
        self.assertIn("runtime prefix", result.stderr)

    def test_private_handoff_ignores_inherited_runtime_prefix(self):
        prefix, pcdir = self.make_pkg(
            "private", "libisofs-1", ".whp-libisofs-bootstrap", "lib"
        )
        (prefix / ".whp-runtime-bootstrap.identity.json").write_text(
            "foreign runtime marker\n", encoding="utf-8"
        )
        result = self.run_bash(
            'unset PKG_CONFIG_PATH; '
            'whp_restore_managed_pkg_config libisofs libisofs-1 .whp-libisofs-bootstrap "$PREFIX" && '
            'printf "%s\\n" "$PKG_CONFIG_PATH"',
            PREFIX=str(prefix), WHP_RUNTIME_INSTALL_PREFIX=str(prefix),
            WHP_BOOTSTRAP_RUNTIME_PREFIX="0", PYTHON="/python-must-not-be-called",
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), str(pcdir))

    def test_bootstrap_helpers_only_forward_explicit_shared_prefix(self):
        source = Path(self.temp.name) / "stub-source"
        scripts = source / "scripts"
        scripts.mkdir(parents=True)
        for name in ("libisofs", "sdl"):
            (scripts / f"ensure-{name}.py").write_text(
                'import sys\n'
                'print(next(s for s in sys.argv if s.startswith("--install-prefix=")), '
                'file=sys.stderr)\n', encoding="utf-8"
            )
        root = HYGIENE.parents[1]
        prepare = (root / "scripts/whp-build/prepare-build.bash").read_text(encoding="utf-8")
        a = prepare.index("whp_prepare_libisofs()")
        b = prepare.index("\nwhp_prepare_build()", a)
        command = prepare[a:b] + '''
source "$HOST_LIBRARIES"
whp_prepare_zlib_phase() { :; }
whp_optional_media_bootstrap_needed() { [[ "$1" == sdl ]]; }
whp_prepare_libisofs && whp_prepare_qemu_host_libraries
'''
        shared = str(Path(self.temp.name) / "shared install")
        for policy in ("0", "1"):
            with self.subTest(policy=policy):
                result = self.run_bash(
                    command, BOOTSTRAP_LIBISOFS="1", BOOTSTRAP_SDL="1", BOOTSTRAP_JACK="0",
                    HOST_OS="Darwin", SOURCE_DIR=str(source), PYTHON=sys.executable,
                    HOST_LIBRARIES=str(root / "scripts/whp-build/host-libraries.sh"),
                    WHP_BOOTSTRAP_RUNTIME_PREFIX=policy, PREFIX=shared,
                    WHP_RUNTIME_INSTALL_PREFIX="/legacy/elsewhere",
                    WHP_SHELL_PROBE_ONLY="0", WHP_PORTABLE_PROBE_ONLY="0",
                )
                self.assertEqual(result.returncode, 0, result.stderr)
                expected = shared if policy == "1" else ""
                self.assertEqual(result.stderr.splitlines(), [f"--install-prefix={expected}"] * 2)

    def test_runtime_link_paths_ignore_legacy_prefix_in_both_runners(self):
        root = HYGIENE.parents[1]
        artifact = root / "scripts/whp-build/artifact-policy.bash"
        portable = root / "scripts/whp-build/portable-build.py"
        shared = str(Path(self.temp.name).resolve() / "configured")
        private = str(self.build / "deps/sdl3")
        bash = '''
HOST_OS=Linux
QEMU_HOST_OPTIMIZATION=auto
configure_args=()
whp_strip_inherited_host_performance_overrides() { :; }
whp_prepare_host_cpu_tuning() { :; }
whp_apply_host_cpu_tuning() { :; }
source "$1"
printf '%s\\n' "${configure_args[@]}"
'''
        python = '''
import pathlib, runpy, sys
ns = runpy.run_path(sys.argv[1])
plan = ns["build_plan"]
plan.__globals__["USER_CONFIG"] = pathlib.Path(sys.argv[2])
print("\\n".join(plan(["qemu-system-ppc"])[2]))
'''
        for policy, sdl, legacy in (
            ("0", private, private),
            ("1", shared, private),
        ):
            env = dict(os.environ, PREFIX=shared, WHP_BOOTSTRAP_RUNTIME_PREFIX=policy,
                       WHP_RUNTIME_INSTALL_PREFIX=legacy, WHP_SDL_PREFIX=sdl,
                       BUILD_DIR=str(self.build), WHP_HOST_KERNEL="Linux",
                       WHP_HOST_ARCH="x86_64", QEMU_HOST_PGO="off")
            for cmd in (
                ["bash", "-ec", bash, "artifact", str(artifact)],
                [sys.executable, "-c", python, str(portable), shared + "/no-profile"],
            ):
                with self.subTest(policy=policy, runner=cmd[0]):
                    result = subprocess.run(cmd, env=env, capture_output=True,
                                            text=True, timeout=10)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    paths = [line for line in result.stdout.splitlines() if "-rpath," in line]
                    if policy == "1":
                        self.assertEqual(paths, [f"--extra-ldflags=-Wl,-rpath,{shared}/lib"])
                    else:
                        # The absolute fallback keeps an installed QEMU
                        # working while BUILD_DIR exists, as for GLib.
                        self.assertEqual(paths, [
                            "--extra-ldflags=-Wl,-rpath,$ORIGIN/deps/sdl3/lib",
                            "--extra-ldflags=-Wl,-rpath,$ORIGIN/../deps/sdl3/lib",
                            f"--extra-ldflags=-Wl,-rpath,{private}/lib",
                        ])

    def test_disabled_bootstraps_drop_inherited_managed_prefixes(self):
        root = HYGIENE.parents[1]
        prefix = str(Path(self.temp.name) / "old shared")
        explicit_zlib = "/independent/zlib"
        command = r'''
source "$HOST_LIBRARIES"
whp_normalize_auto_switch() { printf '%s\n' "$2"; }
whp_prepare_qemu_host_libraries || exit
whp_restore_managed_pkg_config zlib zlib .whp-zlib-bootstrap "${WHP_ZLIB_PREFIX:-}" || exit
whp_restore_managed_pkg_config SDL3 sdl3 .whp-sdl-bootstrap "${WHP_SDL_PREFIX:-}" || exit
whp_restore_managed_pkg_config JACK jack .whp-jack-bootstrap "${WHP_JACK_PREFIX:-}" || exit
[[ -z "${SDL3_ROOT:-}" ]]
[[ "$ZLIB_ROOT" == "$EXPECTED_ZLIB_ROOT" ]]
'''
        result = self.run_bash(
            command, HOST_LIBRARIES=str(root / "scripts/whp-build/host-libraries.sh"),
            WHP_HOST_OS="macos", BOOTSTRAP_ZLIB="0", BOOTSTRAP_SDL="0", BOOTSTRAP_JACK="0",
            WHP_BOOTSTRAP_RUNTIME_PREFIX="0", PREFIX=prefix,
            WHP_SDL_PREFIX=prefix, WHP_JACK_PREFIX=prefix, WHP_ZLIB_PREFIX=prefix,
            SDL3_ROOT=prefix, ZLIB_ROOT=explicit_zlib, EXPECTED_ZLIB_ROOT=explicit_zlib,
        )
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_nested_checkout_accepts_physical_private_deps_with_build_alias(self):
        prefix = Path(self.temp.name).resolve() / "opt/vinroot"
        checkout = prefix / "src/QEMU"
        build = checkout / "build/native"
        private = build / "deps/libisofs"
        pcdir = private / "lib/pkgconfig"
        pcdir.mkdir(parents=True)
        (private / ".whp-libisofs-bootstrap").touch()
        (pcdir / "libisofs-1.pc").touch()
        alias = prefix / "checkout alias"
        alias.symlink_to(checkout, target_is_directory=True)

        def restore(dep_prefix):
            return self.run_bash(
                'unset PKG_CONFIG_PATH; '
                'whp_restore_managed_pkg_config libisofs libisofs-1 .whp-libisofs-bootstrap "$DEP" && '
                'printf "%s\\n" "$PKG_CONFIG_PATH"',
                PREFIX=str(prefix), BUILD_DIR=str(alias / "build/native"),
                DEP=str(dep_prefix), WHP_BOOTSTRAP_RUNTIME_PREFIX="0",
                PYTHON="/python-must-not-read-shared-identity",
            )

        selected = restore(private)
        self.assertEqual(selected.returncode, 0, selected.stderr)
        self.assertEqual(selected.stdout.strip(), str(pcdir))

        # The final PREFIX itself is not a private dependency prefix.
        wrong = restore(prefix)
        self.assertNotEqual(wrong.returncode, 0, wrong.stderr)
        self.assertIn("outside the QEMU build dependencies", wrong.stderr)
        self.assertFalse((prefix / ".whp-runtime-bootstrap.identity.json").exists())

    def test_shared_metadata_uses_external_owner_record(self):
        root = Path(self.temp.name).resolve()
        prefix = root / "new shared install"
        state = root / ".whp-runtime-state" / prefix.name
        state.mkdir(parents=True)
        (state / ".whp-runtime-bootstrap.identity.json").write_text(
            json.dumps({"build_root": str(self.build.resolve())}), encoding="utf-8"
        )
        pcdir = prefix / "lib/pkgconfig"
        pcdir.mkdir(parents=True)
        (prefix / ".whp-libisofs-bootstrap").touch()
        (pcdir / "libisofs-1.pc").touch()
        result = self.run_bash(
            'whp_restore_managed_pkg_config libisofs libisofs-1 .whp-libisofs-bootstrap "$PREFIX"',
            PREFIX=str(prefix), WHP_BOOTSTRAP_RUNTIME_PREFIX="1", PYTHON=sys.executable,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(any(prefix.glob(".whp-runtime-*")))

    def test_empty_optional_prefix_is_noop(self):
        result = self.run_bash(
            'whp_restore_managed_pkg_config JACK jack .whp-jack-bootstrap ""'
        )
        self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == "__main__":
    unittest.main()
