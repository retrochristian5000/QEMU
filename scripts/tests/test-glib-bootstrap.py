#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Unit checks for the GLib bootstrap without downloading or building GLib."""
import argparse
import errno
import importlib.util
import json
import signal
import shutil
import subprocess
import sys
from pathlib import Path
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location(
    "ensure_glib", ROOT / "scripts/ensure-glib.py")
glib = importlib.util.module_from_spec(spec)
spec.loader.exec_module(glib)


class BootstrapTest(unittest.TestCase):
    def test_dependency_root_layout(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            build, prefix = root / "build", root / "install"
            self.assertEqual(glib.dependency_root(build), build / "deps")
            self.assertEqual(glib.dependency_location_identity(build, build / "deps", ""), {})
            with mock.patch.dict(glib.os.environ, {"DESTDIR": ""}):
                selected = glib.dependency_root(build, str(prefix))
                self.assertEqual(selected, prefix)
                self.assertTrue(glib.selected_glib_prefix(selected, prefix, str(prefix)))
                self.assertFalse(glib.selected_glib_prefix(selected, prefix / "other", str(prefix)))
                self.assertFalse(prefix.exists())
                self.assertNotEqual(
                    glib.dependency_location_identity(build, selected, str(prefix)),
                    glib.dependency_location_identity(root / "other", selected, str(prefix)))
                for invalid in ("relative", "/"):
                    with self.assertRaises(RuntimeError):
                        glib.dependency_root(build, invalid)
                prefix.symlink_to(build, target_is_directory=True)
                with self.assertRaises(RuntimeError):
                    glib.dependency_root(build, str(prefix))
            with mock.patch.dict(glib.os.environ, {"DESTDIR": str(root / "stage")}):
                with self.assertRaises(RuntimeError):
                    glib.dependency_root(build, str(root / "final"))

    def test_shared_prefix_ownership(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            prefix = root / "install"
            work = root / "work"
            with glib.dependency_install_lock(work, prefix, root, str(prefix)):
                pc = prefix / "lib/pkgconfig/glib-2.0.pc"
                pc.parent.mkdir(parents=True)
                pc.write_text("unmanaged")
                with self.assertRaisesRegex(RuntimeError, "unmanaged provider"):
                    glib.claim_runtime_provider(prefix, "glib", glib.MODULES)
                pc.unlink()
                glib.claim_runtime_provider(prefix, "glib", glib.MODULES)
                pc.write_text("managed")
                glib.claim_runtime_provider(prefix, "glib", glib.MODULES)
                with self.assertRaisesRegex(RuntimeError, "already being prepared"):
                    with glib.dependency_install_lock(root / "other", prefix, root, str(prefix)):
                        pass
            with self.assertRaisesRegex(RuntimeError, "identity mismatch"):
                with glib.dependency_install_lock(work, prefix, root / "different", str(prefix)):
                    pass

    def test_existing_provider_claim_rejects_redirected_metadata(self):
        from bootstrap_env import runtime_prefix_context

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            build = root / "build"
            prefix = root / "install"
            original = root / "foreign.pc"
            original.write_text("keep foreign metadata\n")

            for provider, module in (("glib", "glib-2.0"), ("libisofs", "libisofs-1")):
                with self.subTest(provider=provider):
                    work = build / "bootstrap" / provider
                    def acquire():
                        return runtime_prefix_context(
                            build, work, str(prefix), provider, (module,))
                    with acquire():
                        pc = prefix / "lib/pkgconfig" / (module + ".pc")
                        pc.parent.mkdir(parents=True, exist_ok=True)
                        pc.write_text("existing managed metadata\n")
                    with acquire():
                        self.assertTrue(pc.is_file())
                    pc.unlink()

                    for entry in ("symlink", "dangling symlink", "hard link", "directory", "fifo"):
                        with self.subTest(entry=entry):
                            if entry == "symlink":
                                pc.symlink_to(original)
                            elif entry == "dangling symlink":
                                pc.symlink_to(root / "missing.pc")
                            elif entry == "hard link":
                                glib.os.link(original, pc)
                            elif entry == "directory":
                                pc.mkdir()
                            else:
                                glib.os.mkfifo(pc)
                            try:
                                with self.assertRaisesRegex(
                                    RuntimeError, r"unsafe managed pkg-config entry"
                                ) as failure:
                                    with acquire():
                                        self.fail("redirected metadata admitted after ownership claim")
                                self.assertIn(str(pc), str(failure.exception))
                                self.assertEqual(original.read_text(), "keep foreign metadata\n")
                            finally:
                                if entry == "directory":
                                    pc.rmdir()
                                else:
                                    pc.unlink()

    def test_new_shared_prefix_keeps_ownership_outside_install(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            prefix = root / "install"
            state = root / ".whp-runtime-state" / prefix.name
            record = state / ".whp-runtime-bootstrap.identity.json"
            claim = state / ".whp-runtime-libisofs.identity.json"
            lock = state / ".whp-runtime-bootstrap.lock"
            build, other = root / "build", root / "other"
            build.mkdir()
            other.mkdir()
            with glib.dependency_install_lock(build / "work", prefix, build, str(prefix)):
                glib.claim_runtime_provider(prefix, "libisofs", ("libisofs-1",))
                self.assertTrue(lock.is_file())
                self.assertEqual(json.loads(record.read_text()), {"build_root": str(build)})
                self.assertEqual(json.loads(claim.read_text()), {"provider": "libisofs"})
                self.assertEqual(list(prefix.iterdir()), [])
                with self.assertRaisesRegex(RuntimeError, "already being prepared"):
                    with glib.dependency_install_lock(other / "work", prefix, other, str(prefix)):
                        self.fail("another build acquired the shared lock")
            with self.assertRaisesRegex(RuntimeError, "identity mismatch"):
                with glib.dependency_install_lock(other / "work", prefix, other, str(prefix)):
                    self.fail("another build claimed the prefix")
            with glib.dependency_install_lock(build / "work", prefix, build, str(prefix)):
                glib.claim_runtime_provider(prefix, "libisofs", ("libisofs-1",))
            self.assertEqual(list(prefix.iterdir()), [])

            # Do not switch to a second lock if an old checkout has started
            # writing legacy state to the same prefix.
            (prefix / ".whp-runtime-bootstrap.lock").touch()
            with self.assertRaisesRegex(RuntimeError, "both legacy and external"):
                with glib.dependency_install_lock(build / "work", prefix, build, str(prefix)):
                    self.fail("ambiguous shared state was accepted")

    def test_existing_runtime_prefix_preserves_legacy_records(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            prefix, build = root / "install", root / "build"
            prefix.mkdir()
            build.mkdir()
            owner = prefix / ".whp-runtime-bootstrap.identity.json"
            claim = prefix / ".whp-runtime-libisofs.identity.json"
            original = json.dumps({"build_root": str(build)}, indent=2)
            owner.write_text(original, encoding="utf-8")
            claim.write_text(json.dumps({"provider": "libisofs"}) + "\n", encoding="utf-8")
            with glib.dependency_install_lock(build / "work", prefix, build, str(prefix)):
                glib.claim_runtime_provider(prefix, "libisofs", ("libisofs-1",))
            self.assertEqual(owner.read_text(encoding="utf-8"), original)
            self.assertTrue(claim.is_file())
            self.assertFalse((root / ".whp-runtime-state").exists())

            owner.unlink()
            with self.assertRaisesRegex(RuntimeError, "missing managed runtime prefix identity"):
                with glib.dependency_install_lock(build / "work", prefix, build, str(prefix)):
                    self.fail("existing provider was silently reclaimed")
            self.assertFalse(owner.exists())

    def test_writable_prefix_can_fall_back_when_parent_is_not_writable(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            parent = root / "opt"
            prefix, build = parent / "vinroot", root / "build"
            prefix.mkdir(parents=True)
            build.mkdir()
            external = parent / ".whp-runtime-state" / prefix.name
            mkdir = Path.mkdir

            def deny_sibling(path, *args, **kwargs):
                if path == external:
                    raise PermissionError(errno.EACCES, "Permission denied", str(path))
                return mkdir(path, *args, **kwargs)

            with mock.patch.object(Path, "mkdir", new=deny_sibling):
                with glib.dependency_install_lock(build / "work", prefix, build, str(prefix)):
                    glib.claim_runtime_provider(prefix, "libisofs", ("libisofs-1",))
            self.assertFalse(external.exists())
            self.assertTrue((prefix / ".whp-runtime-bootstrap.lock").is_file())
            self.assertEqual(json.loads(
                (prefix / ".whp-runtime-bootstrap.identity.json").read_text()
            ), {"build_root": str(build)})
            self.assertTrue((prefix / ".whp-runtime-libisofs.identity.json").is_file())

            # If permissions later improve, the prefix still uses the same lock.
            with glib.dependency_install_lock(build / "work", prefix, build, str(prefix)):
                glib.claim_runtime_provider(prefix, "libisofs", ("libisofs-1",))
            self.assertFalse(external.exists())

    def test_runtime_state_failure_does_not_bypass_existing_external_state(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            prefix, build = root / "install", root / "build"
            prefix.mkdir()
            build.mkdir()
            external = root / ".whp-runtime-state" / prefix.name
            external.mkdir(parents=True)
            mkdir = Path.mkdir

            def deny_sibling(path, *args, **kwargs):
                if path == external:
                    raise PermissionError(errno.EACCES, "Permission denied", str(path))
                return mkdir(path, *args, **kwargs)

            with mock.patch.object(Path, "mkdir", new=deny_sibling):
                with self.assertRaisesRegex(RuntimeError, "cannot create shared runtime state"):
                    with glib.dependency_install_lock(build / "work", prefix, build, str(prefix)):
                        self.fail("an existing state directory must not be bypassed")
            self.assertFalse((prefix / ".whp-runtime-bootstrap.lock").exists())

    def test_runtime_state_diagnostics_preserve_filesystem_error(self):
        for code, message, permission_hint in (
            (errno.EACCES, "Permission denied", True),
            (errno.EROFS, "Read-only file system", True),
            (errno.ENOSPC, "No space left on device", False),
            (errno.EIO, "Input/output error", False),
        ):
            with self.subTest(code=code), tempfile.TemporaryDirectory() as directory:
                root = Path(directory).resolve()
                prefix, build = root / "install", root / "build"
                prefix.mkdir()
                build.mkdir()
                external = root / ".whp-runtime-state" / prefix.name
                # Existing state must never be bypassed, even on a
                # permission or read-only-filesystem error.
                external.mkdir(parents=True)
                mkdir = Path.mkdir

                def fail_state(path, *args, **kwargs):
                    if path == external:
                        raise OSError(code, message, str(external.parent))
                    return mkdir(path, *args, **kwargs)

                with mock.patch.object(Path, "mkdir", new=fail_state):
                    with self.assertRaises(RuntimeError) as caught:
                        with glib.dependency_install_lock(
                            build / "work", prefix, build, str(prefix)
                        ):
                            self.fail("failed state directory must not be bypassed")
                diagnostic = str(caught.exception)
                self.assertIn(str(external), diagnostic)
                self.assertIn(
                    f"{external.parent}: {message} ({errno.errorcode[code]})",
                    diagnostic,
                )
                self.assertEqual(
                    "disable WHP_BOOTSTRAP_RUNTIME_PREFIX" in diagnostic,
                    permission_hint,
                )
                self.assertFalse((prefix / ".whp-runtime-bootstrap.lock").exists())

    def test_signal_diagnostics(self):
        direct = subprocess.CalledProcessError(-signal.SIGSEGV,
                                               ["clang", "file name.c"])
        self.assertTrue(glib.is_signal_failure(direct))
        self.assertIn("signal 11 (SIGSEGV)", glib.describe_failure(direct))
        self.assertIn("'file name.c'", glib.describe_failure(direct))
        wrapped = subprocess.CalledProcessError(128 + signal.SIGSEGV,
                                                ["sccache", "clang"])
        self.assertTrue(glib.is_signal_failure(wrapped))
        self.assertIn("possible wrapped SIGSEGV", glib.describe_failure(wrapped))
        ordinary = subprocess.CalledProcessError(1, ["cc"])
        self.assertFalse(glib.is_signal_failure(ordinary))
        self.assertIn("status 1", glib.describe_failure(ordinary))
        # Apple silicon crashes arrive as SIGBUS (10 on macOS, 7 on Linux),
        # SIGTRAP or SIGABRT as often as SIGSEGV.
        for signum in (signal.SIGBUS, signal.SIGTRAP, signal.SIGABRT):
            with self.subTest(signal=signum.name):
                wrapped = subprocess.CalledProcessError(128 + signum,
                                                        ["sccache", "clang"])
                self.assertTrue(glib.is_signal_failure(wrapped))
                self.assertIn(f"possible wrapped {signum.name}",
                              glib.describe_failure(wrapped))
        killed = subprocess.CalledProcessError(128 + signal.SIGKILL, ["cc"])
        self.assertTrue(glib.is_signal_failure(killed))
        self.assertIn("possible wrapped SIGKILL", glib.describe_failure(killed))

    def test_auto_probe_signal_does_not_fall_back(self):
        args = argparse.Namespace(mode="auto", cc="cc", ar="ar",
                                  pkg_config="pkg-config", cflags="", ldflags="",
                                  consumer_cflags="", consumer_ldflags="")
        for code in (-signal.SIGSEGV, 128 + signal.SIGSEGV,
                     128 + signal.SIGBUS, 128 + signal.SIGTRAP,
                     -signal.SIGKILL, 128 + signal.SIGKILL,
                     128 + signal.SIGTERM, 128 + signal.SIGINT):
            with self.subTest(code=code), \
                 mock.patch.dict(glib.os.environ, {"WHP_GLIB_TESTS": "0"}), \
                 mock.patch.object(glib.platform, "system", return_value="Darwin"), \
                 mock.patch.object(glib, "command", side_effect=lambda v: [v]), \
                 mock.patch.object(glib, "probe", side_effect=
                                   subprocess.CalledProcessError(code, ["cc"])), \
                 mock.patch.object(glib, "pinned_source") as pinned:
                with self.assertRaises(subprocess.CalledProcessError):
                    glib.bootstrap(args)
                pinned.assert_not_called()

    def test_tool_identity_does_not_hide_signal(self):
        with tempfile.TemporaryDirectory() as directory:
            tool = Path(directory) / "clang"
            tool.touch()
            with mock.patch.object(glib, "run", side_effect=
                                   subprocess.CalledProcessError(-signal.SIGSEGV,
                                                                 [str(tool)])):
                with self.assertRaises(subprocess.CalledProcessError):
                    glib.tool_identity([str(tool)])

    def test_apple_ar_without_version_option(self):
        import subprocess
        with tempfile.TemporaryDirectory() as directory:
            tool = Path(directory) / "ar"
            tool.touch()
            with mock.patch.object(glib, "run", side_effect=
                                   subprocess.CalledProcessError(1, [str(tool)])):
                result = glib.tool_identity([str(tool)])
            self.assertEqual(result["path"], str(tool.resolve()))
            self.assertEqual(result["version"], "")

    def test_wrapped_compiler_identity_changes_when_compiler_changes(self):
        with tempfile.TemporaryDirectory() as directory:
            launcher = Path(directory) / "sccache"
            compiler = Path(directory) / "clang"
            launcher.touch()
            compiler.write_text("old")
            compiler.chmod(0o700)
            with mock.patch.object(glib, "run", return_value="clang version 24"):
                first = glib.tool_identity([str(launcher), str(compiler)])
                compiler.write_text("new compiler")
                second = glib.tool_identity([str(launcher), str(compiler)])
            self.assertEqual(first["path"], second["path"])
            self.assertNotEqual(first["compiler"], second["compiler"])

    def test_cache_identity_persists_and_rejects_mismatch(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory) / "cache-key"
            record = work.parent / (work.name + ".identity.json")
            glib.record_cache_identity(work, "first")
            self.assertEqual(record.read_text(), "first")
            self.assertFalse(work.exists())
            glib.record_cache_identity(work, "first")
            with self.assertRaisesRegex(RuntimeError, "identity mismatch"):
                glib.record_cache_identity(work, "second")
            self.assertEqual(record.read_text(), "first")

    def test_glib_sccache_modes_are_scoped(self):
        keys = ("SCCACHE_RECACHE", "SCCACHE_NO_CACHE")
        cases = (
            ("inherit", ("old", "old")),
            ("normal", (None, None)),
            ("recache", ("1", None)),
            ("no-cache", (None, "1")),
            ("bypass", (None, None)),
        )
        for mode, expected in cases:
            with self.subTest(mode=mode), mock.patch.dict(
                    glib.os.environ, dict.fromkeys(keys, "old"), clear=True):
                with glib.glib_sccache_environment(mode):
                    self.assertEqual(tuple(glib.os.environ.get(k) for k in keys),
                                     expected)
                self.assertEqual(tuple(glib.os.environ.get(k) for k in keys),
                                 ("old", "old"))
        with mock.patch.dict(glib.os.environ, {}, clear=True):
            with self.assertRaisesRegex(RuntimeError, "WHP_GLIB_SCCACHE_MODE"):
                with glib.glib_sccache_environment("invalid"):
                    self.fail("invalid cache mode accepted")
            with self.assertRaisesRegex(ValueError, "test failure"):
                with glib.glib_sccache_environment("recache"):
                    raise ValueError("test failure")
            self.assertNotIn("SCCACHE_RECACHE", glib.os.environ)

    def test_glib_sccache_bypass_preserves_compiler_arguments(self):
        wrapped = ["/opt/bin/sccache", "/opt/bin/clang", "-arch", "arm64"]
        with mock.patch.object(glib.shutil, "which",
                               return_value="/opt/bin/clang"):
            self.assertEqual(glib.glib_c_compiler(wrapped, "bypass"),
                             wrapped[1:])
        self.assertEqual(glib.glib_c_compiler(wrapped, "no-cache"), wrapped)
        with self.assertRaisesRegex(RuntimeError, "requires sccache"):
            glib.glib_c_compiler(["clang"], "recache")
        with self.assertRaisesRegex(RuntimeError, "lacks its C compiler"):
            glib.glib_c_compiler(["sccache"], "bypass")

    def test_glib_driver_flag_conflicts(self):
        for flags, ldflags in (
            (["-arch", "arm64", "-arch", "arm64e"], []),
            (["-isysroot", "/SDK1"], ["-isysroot", "/SDK2"]),
            (["-mmacosx-version-min=27.2"], ["-mmacosx-version-min=27.3"]),
            (["-mtune=apple-a18-pro", "-mtune=generic"], []),
            (["-O2", "-O3"], []),
        ):
            with self.subTest(flags=flags, ldflags=ldflags):
                with self.assertRaisesRegex(RuntimeError, "conflicting"):
                    glib.glib_build_flags(["clang"], flags, ldflags, "inherit")

    def test_glib_driver_flags_preserve_order_and_operands(self):
        flags = ["-arch", "arm64", "-I", "/one", "-arch", "arm64",
                 "-Xclang", "-O2", "-Wpedantic", "-Wno-pedantic",
                 "-fno-strict-aliasing", "-O3", "-I", "/two"]
        result, option = glib.glib_build_flags(["clang"], flags, [], "inherit")
        self.assertEqual(option, "3")
        self.assertEqual(result, ["-arch", "arm64", "-I", "/one",
                                  "-Xclang", "-O2", "-Wpedantic",
                                  "-Wno-pedantic", "-fno-strict-aliasing",
                                  "-I", "/two"])
        self.assertEqual(glib.glib_build_flags(["clang"], ["-Oz"], [], "inherit"),
                         (["-Oz"], "plain"))
        self.assertEqual(glib.glib_build_flags(["clang"], [], [], "inherit"),
                         ([], None))

    def test_glib_optimization_override(self):
        self.assertEqual(glib.glib_build_flags(
            ["clang"], ["-O3", "-mtune=apple-a18-pro"], [], "0"),
            (["-mtune=apple-a18-pro"], "0"))
        with self.assertRaisesRegex(RuntimeError, "conflicts"):
            glib.glib_build_flags(["clang", "-O3"], [], [], "0")
        with self.assertRaisesRegex(RuntimeError, "WHP_GLIB_OPTIMIZATION"):
            glib.glib_build_flags(["clang"], [], [], "invalid")

    def test_native_array(self):
        self.assertEqual(glib.machine_array(["cc", "-arch", "arm64e"]),
                         "['cc', '-arch', 'arm64e']")
        with self.assertRaises(RuntimeError):
            glib.machine_array(["bad\nflag"])

    def test_private_pc_path_preserves_system_search(self):
        with mock.patch.dict(glib.os.environ, {"PKG_CONFIG_PATH": "/system"}):
            self.assertEqual(glib.pc_environment(Path("/private"))[
                "PKG_CONFIG_PATH"], "/private/lib/pkgconfig:/system")
            self.assertEqual(glib.os.environ["PKG_CONFIG_PATH"], "/system")

    def test_wrong_package_origin_fails_before_compilation(self):
        with mock.patch.object(glib, "run", side_effect=["", "/system/pkgconfig"]):
            with self.assertRaisesRegex(RuntimeError, "selected from"):
                glib.probe(["pkg-config"], ["cc"], [], [], Path("/private"))

    def test_managed_probe_rejects_stale_pc_prefix_even_with_valid_flags(self):
        pkg_config = shutil.which("pkg-config")
        if not pkg_config:
            self.skipTest("pkg-config is not installed")
        with tempfile.TemporaryDirectory(prefix="glib-pc-") as directory:
            prefix = Path(directory).resolve()
            pc_dir = prefix / "lib/pkgconfig"
            pc_dir.mkdir(parents=True)
            headers = (
                "include/glib-2.0/glib.h", "include/glib-2.0/glib-object.h",
                "include/glib-2.0/gio/gio.h", "include/glib-2.0/gmodule.h",
                "lib/glib-2.0/include/glibconfig.h",
            )
            for module in glib.MODULES:
                declared = prefix / "old-install" if module == "gio-2.0" else prefix
                (pc_dir / f"{module}.pc").write_text(
                    f"prefix={declared}\nName: {module}\nDescription: Fixture\n"
                    f"Version: 2.88.0\nCflags: -I'{prefix}/include/glib-2.0'\n"
                    f"Libs: -L'{prefix}/lib' -lglib-2.0\n",
                    encoding="utf-8",
                )

            pkg_run = glib.run
            compiler_calls = []
            def command(argv, **kwargs):
                if argv[0] == pkg_config:
                    return pkg_run(argv, **kwargs)
                compiler_calls.append(argv)
                if "-M" in argv:
                    return "whp-glib-probe: " + " ".join(
                        str(prefix / header).replace(" ", "\\ ")
                        for header in headers
                    )
                if argv[0] == "cc":
                    return ""
                return "\n".join(str(prefix / "lib" / f"lib{idx}.so")
                                 for idx in range(4))

            with mock.patch.object(glib, "run", side_effect=command):
                with self.assertRaisesRegex(RuntimeError, r"gio-2.0 pkg-config prefix"):
                    glib.probe([pkg_config], ["cc"], [], [], prefix)
                self.assertEqual(compiler_calls, [])
                pc = pc_dir / "gio-2.0.pc"
                pc.write_text(pc.read_text().replace(
                    f"prefix={prefix}/old-install", f"prefix={prefix}"))
                glib.probe([pkg_config], ["cc"], [], [], prefix)
                self.assertTrue(compiler_calls)

    def test_explicit_glib_flags_rejected(self):
        for flags in (
            ["-I/opt/homebrew/include/glib-2.0"],
            ["-isystem", "/opt/homebrew/opt/glib/include"],
            ["-L/opt/homebrew/Cellar/glib/2.88/lib"],
            ["-lglib-2.0"],
            ["-Wl,-lglib-2.0"],
            ["-l:libglib-2.0.so"],
            ["-Wl,-rpath,/opt/homebrew/opt/glib/lib"],
            ["/usr/lib/libgobject-2.0.so.0"],
        ):
            with self.subTest(flags=flags):
                with self.assertRaisesRegex(RuntimeError, "conflicts"):
                    glib.validate_managed_flags(flags, "test flags")
        glib.validate_managed_flags(
            ["-arch", "arm64e", "-O2", "-I/opt/homebrew/include",
             "-L/opt/homebrew/lib", "-lffi", "-lz", "-flto=thin"],
            "test flags",
        )

    def test_header_origin_rejects_same_version_foreign_headers(self):
        with tempfile.TemporaryDirectory(prefix="glib test ") as directory:
            prefix = Path(directory)
            include = prefix / "include/glib-2.0"
            headers = {
                "glib.h": include / "glib.h",
                "glibconfig.h": prefix / "lib/glib-2.0/include/glibconfig.h",
                "glib-object.h": include / "glib-object.h",
                "gio.h": include / "gio/gio.h",
                "gmodule.h": include / "gmodule.h",
            }

            def deps(paths):
                return "whp-glib-probe: " + " ".join(
                    str(path).replace(" ", "\\ ") for path in paths
                )

            glib.verify_header_origin(deps(headers.values()), prefix)
            for name in headers:
                with self.subTest(header=name), self.assertRaisesRegex(
                    RuntimeError, f"header {name}",
                ):
                    mixed = {**headers, name: Path("/external") / name}
                    glib.verify_header_origin(deps(mixed.values()), prefix)
            with self.assertRaisesRegex(RuntimeError, "header glibconfig.h"):
                glib.verify_header_origin(
                    deps(path for name, path in headers.items()
                         if name != "glibconfig.h"), prefix,
                )

            # Identical filenames are not proof of ownership if the selected
            # installation's header is a symlink to another provider.
            headers["gio.h"].parent.mkdir(parents=True)
            with tempfile.TemporaryDirectory() as outside:
                foreign = Path(outside) / "gio.h"
                foreign.touch()
                headers["gio.h"].symlink_to(foreign)
                with self.assertRaisesRegex(RuntimeError, "header gio.h"):
                    glib.verify_header_origin(deps(headers.values()), prefix)

    def test_managed_probe_rejects_wrong_headers_before_linking(self):
        prefix = Path("/private")
        def command(argv, **kwargs):
            if argv[0] == "pkg-config":
                if argv[1] == "--exists":
                    return ""
                if argv[1] == "--variable=pcfiledir":
                    return "/private/lib/pkgconfig"
                if argv[1] == "--variable=prefix":
                    return "/private"
                if argv[1] == "--cflags":
                    return "-I/private/include/glib-2.0"
                if argv[1] == "--libs":
                    return "-L/private/lib -lglib-2.0"
            if argv[0] == "cc" and "-M" in argv:
                self.assertLess(argv.index("-I/external"),
                                argv.index("-I/private/include/glib-2.0"))
                return ("whp-glib-probe: /external/glib.h "
                        "/private/lib/glib-2.0/include/glibconfig.h")
            self.fail(f"unexpected command before header rejection: {argv}")

        with mock.patch.object(glib, "run", side_effect=command):
            with self.assertRaisesRegex(RuntimeError, "header glib.h"):
                glib.probe(["pkg-config"], ["cc"], ["-I/external"], [], prefix)

    def test_consumer_flags_are_forwarded(self):
        configure = (ROOT / "configure").read_text(encoding="utf-8")
        self.assertIn('--consumer-cflags="$EXTRA_CFLAGS"', configure)
        self.assertIn('--consumer-ldflags="$EXTRA_LDFLAGS"', configure)
        stage = (ROOT / "scripts/whp-build/configure.bash").read_text(
            encoding="utf-8")
        self.assertIn("WHP_GLIB_SCCACHE_MODE=%s", stage)

    def test_dependency_version_contract(self):
        self.assertEqual(glib.INPUTS,
                         ("libffi >= 3.4.8", "libpcre2-8 >= 10.42", "zlib"))

    def test_missing_pkg_config_provider_is_deferred(self):
        def pkg_config(argv, **kwargs):
            if argv[-1] == "libffi >= 3.4.8":
                raise subprocess.CalledProcessError(1, argv)
            return {"--exists": "", "--modversion": "1.2.3",
                    "--cflags": "-I/host/include -lprovider",
                    "--variable=pcfiledir": "/host/lib/pkgconfig",
                    "--variable=libdir": "/host/lib",
                    "--variable=includedir": "/host/include"}[argv[1]]

        with mock.patch.object(glib, "run", side_effect=pkg_config):
            inputs = glib.dependency_inputs(["pkg-config"])
        self.assertEqual(inputs[0], {
            "requirement": "libffi >= 3.4.8", "pkg_config": "unavailable",
        })
        self.assertEqual(inputs[1]["version"], "1.2.3")
        self.assertEqual(inputs[2]["pcfiledir"], "/host/lib/pkgconfig")

    def test_glib_dependency_switch_invalidates_outer_configure(self):
        pc = shutil.which("pkg-config") or shutil.which("pkgconf")
        if not pc:
            self.skipTest("pkg-config or pkgconf is required")
        stage = (ROOT / "scripts/whp-build/configure.bash").read_text(encoding="utf-8")
        # Exercise the same shell helper that contributes to the configure stamp.
        self.assertIn('WHP_GLIB_DEPENDENCY_INPUTS=', stage)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            library = root / "lib/libpcre2-8.a"
            metadata = root / "lib/pkgconfig/libpcre2-8.pc"
            header = root / "pcre2/include/pcre2.h"
            metadata.parent.mkdir(parents=True)
            header.parent.mkdir(parents=True)

            def read_identity():
                env = {**glib.os.environ, "SOURCE_DIR": str(ROOT), "PYTHON": sys.executable,
                       "PKG_CONFIG": pc, "PKG_CONFIG_LIBDIR": str(metadata.parent),
                       "PKG_CONFIG_PATH": "", "PKG_CONFIG_SYSROOT_DIR": ""}
                output = subprocess.check_output(
                    ["bash", "-ec", '. "$1"; whp_configure_glib_dependency_identity',
                     "glib-inputs", str(ROOT / "scripts/whp-build/configure.bash")],
                    env=env, text=True)
                return json.loads(output)

            missing = read_identity()
            self.assertNotIn("version", missing[1])
            metadata.write_text(
                f"prefix={root}\nlibdir=${{prefix}}/lib\n"
                "Name: PCRE2 fixture\nDescription: GLib dependency test\n"
                "Version: 10.49\nLibs: -L${libdir} -lpcre2-8\n"
                "Cflags: -I${prefix}/pcre2/include\n",
                encoding="utf-8")
            header.write_text("#define PCRE2_HEADER_FIXTURE 1\n", encoding="utf-8")
            library.write_bytes(b"original fixture")
            before = read_identity()
            self.assertEqual(before[1]["version"], "10.49")
            self.assertEqual(before, read_identity())
            # Replace the archive without changing package version, flags,
            # path, size, or its recorded mtime.
            previous = library.stat()
            replacement = library.with_suffix(".new")
            replacement.write_bytes(b"modified fixture")
            glib.os.utime(replacement, ns=(previous.st_atime_ns, previous.st_mtime_ns))
            replacement.replace(library)
            self.assertEqual(library.stat().st_size, previous.st_size)
            after_archive = read_identity()
            self.assertNotEqual(before, after_archive)

            # A header-only upgrade is also a new build input, even when
            # its size and mtime are preserved by the package manager.
            previous = header.stat()
            replacement = header.with_suffix(".new")
            replacement.write_text("#define PCRE2_HEADER_FIXTURE 2\n", encoding="utf-8")
            glib.os.utime(replacement, ns=(previous.st_atime_ns, previous.st_mtime_ns))
            replacement.replace(header)
            self.assertEqual(header.stat().st_size, previous.st_size)
            self.assertEqual(header.stat().st_mtime_ns, previous.st_mtime_ns)
            changed = read_identity()
            self.assertNotEqual(after_archive, changed)
            self.assertEqual(changed, read_identity())
            self.assertIn(str(header), changed[1]["files"])
            metadata.unlink()
            self.assertEqual(missing, read_identity())

    def test_pkg_config_execution_error_is_not_missing_dependency(self):
        with mock.patch.object(glib, "run", side_effect=
                               subprocess.CalledProcessError(2, ["pkg-config"])):
            with self.assertRaises(subprocess.CalledProcessError):
                glib.dependency_inputs(["pkg-config"])

    def test_managed_profile_excludes_optional_instrumentation(self):
        for option in ("sysprof", "libelf", "oss_fuzz"):
            self.assertIn(f"-D{option}=disabled", glib.MESON_PROFILE)
        for option in ("selinux", "libmount", "xattr", "file_monitor_backend"):
            self.assertFalse(any(arg.startswith(f"-D{option}=")
                                 for arg in glib.MESON_PROFILE))

    def test_artifact_zlib_must_precede_system_provider(self):
        glib.verify_artifact_zlib(
            [{"requirement": "zlib", "pcfiledir": "/private/zlib/lib/pkgconfig"}],
            "/private/zlib",
        )
        for provider in ("/system/lib/pkgconfig", "/private/zlib-other/lib/pkgconfig", None):
            with self.subTest(provider=provider):
                with self.assertRaisesRegex(RuntimeError, "selected artifact zlib"):
                    glib.verify_artifact_zlib(
                        [{"requirement": "zlib", "pcfiledir": provider}],
                        "/private/zlib",
                    )
        glib.verify_artifact_zlib([], "")

    def test_cache_lock_excludes_other_writers(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory) / "identity"
            lock = work.parent / (work.name + ".lock")
            with glib.cache_lock(work):
                with self.assertRaisesRegex(RuntimeError, "already being prepared"):
                    with glib.cache_lock(work):
                        self.fail("second writer acquired the same cache")
                with glib.cache_lock(work.parent / "other-identity"):
                    pass
            self.assertTrue(lock.is_file())
            with glib.cache_lock(work):
                pass

    def test_cache_lock_refuses_symlinks(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory) / "identity"
            target = work.parent / "target"
            target.write_text("unchanged")
            (work.parent / (work.name + ".lock")).symlink_to(target)
            with self.assertRaises(OSError):
                with glib.cache_lock(work):
                    self.fail("symlinked lock accepted")
            self.assertEqual(target.read_text(), "unchanged")

    def test_translation_catalog_opt_in(self):
        with mock.patch.object(glib.shutil, "which") as which:
            self.assertEqual(glib.translation_catalog_profile({}),
                             ("-Dtranslation_catalogs=false", {}))
            self.assertEqual(glib.translation_catalog_profile(
                {"WHP_TRANSLATION_CATALOGS": "0"}), ("-Dtranslation_catalogs=false", {}))
            with self.assertRaisesRegex(RuntimeError, "must be 0 or 1"):
                glib.translation_catalog_profile({"WHP_TRANSLATION_CATALOGS": "bad"})
            which.assert_not_called()
            which.return_value = None
            with self.assertRaisesRegex(RuntimeError, "requires native GNU msgfmt"):
                glib.translation_catalog_profile({"WHP_TRANSLATION_CATALOGS": "1"})
        with tempfile.TemporaryDirectory() as directory:
            tool = Path(directory) / "msgfmt"
            tool.write_text("fixture", encoding="utf-8")
            env = {"WHP_TRANSLATION_CATALOGS": "1", "PATH": directory}
            with mock.patch.object(glib.shutil, "which", return_value=str(tool)), \
                 mock.patch.object(glib, "run", return_value="msgfmt (GNU gettext-tools) 1.0"):
                flag, identity = glib.translation_catalog_profile(env)
                self.assertEqual(flag, "-Dtranslation_catalogs=true")
                self.assertEqual(identity["path"], str(tool.resolve()))
                self.assertEqual(identity["size"], 7)
            with mock.patch.object(glib.shutil, "which", return_value=str(tool)), \
                 mock.patch.object(glib, "run", return_value="unrelated tool"):
                with self.assertRaisesRegex(RuntimeError, "requires GNU msgfmt"):
                    glib.translation_catalog_profile(env)

    def test_gettext_provider_selection(self):
        with tempfile.TemporaryDirectory(prefix="gettext fixture ") as directory:
            prefix = Path(directory) / "Cellar/gettext/1.0"
            (prefix / "include").mkdir(parents=True)
            (prefix / "lib").mkdir()
            (prefix / "include/libintl.h").write_text("header")
            library = prefix / "lib/libintl.dylib"
            library.write_text("library")
            with mock.patch.object(glib.platform, "system", return_value="Darwin"), \
                 mock.patch.dict(glib.os.environ, {
                     "WHP_MACOS_DEPENDENCY_PROVIDER": "homebrew",
                     "WHP_HOMEBREW_BREW": "/selected/brew",
                 }, clear=True), \
                 mock.patch.object(glib, "command", return_value=["/selected/brew"]), \
                 mock.patch.object(glib, "run", return_value=str(prefix)) as run:
                identity = glib.gettext_provider()
                self.assertEqual(identity["prefix"], str(prefix.resolve()))
                run.assert_called_once_with(["/selected/brew", "--prefix", "gettext"])
                library.write_text("updated library")
                self.assertNotEqual(glib.gettext_provider(), identity)
                library.unlink()
                with self.assertRaisesRegex(RuntimeError, "incomplete gettext"):
                    glib.gettext_provider()
                run.return_value = str(prefix / "missing")
                self.assertEqual(glib.gettext_provider(), {})
            with mock.patch.object(glib.platform, "system", return_value="Darwin"), \
                 mock.patch.dict(glib.os.environ, {
                     "WHP_MACOS_DEPENDENCY_PROVIDER": "system",
                 }, clear=True), mock.patch.object(glib, "run") as run:
                self.assertEqual(glib.gettext_provider(), {})
                run.assert_not_called()
            library.write_text("library")
            with mock.patch.object(glib.platform, "system", return_value="Darwin"), \
                 mock.patch.dict(glib.os.environ, {
                     "WHP_GLIB_GETTEXT_PREFIX": str(prefix),
                 }, clear=True), mock.patch.object(glib, "run") as run:
                self.assertEqual(glib.gettext_provider()["prefix"], str(prefix.resolve()))
                run.assert_not_called()

    def test_darwin_objc_inherits_native_driver_and_flags(self):
        cc = ["/tools/clang", "-arch", "arm64", "-isysroot", "/SDK"]
        flags = ["-mmacosx-version-min=13.0", "-Wall"]
        with mock.patch.object(glib.platform, "system", return_value="Darwin"), \
             mock.patch.dict(glib.os.environ, {}, clear=True):
            self.assertEqual(glib.darwin_objc(cc, flags, []), (cc, flags))
        with mock.patch.object(glib.platform, "system", return_value="Darwin"), \
             mock.patch.dict(glib.os.environ, {"OBJC": "/other/clang",
                                               "OBJCFLAGS": "-g"}, clear=True), \
             mock.patch.object(glib, "command", side_effect=lambda v: [v]):
            objc, objcflags = glib.darwin_objc(cc, flags, [])
            self.assertEqual(objc, ["/other/clang"])
            self.assertIn("-arch", objcflags)
            self.assertIn("arm64", objcflags)
            self.assertIn("/SDK", objcflags)
            self.assertIn("-g", objcflags)
            with mock.patch.dict(glib.os.environ, {"OBJCFLAGS": "-arch x86_64"}):
                with self.assertRaisesRegex(RuntimeError, "Objective-C -arch"):
                    glib.darwin_objc(cc, flags, [])
        with mock.patch.object(glib.platform, "system", return_value="Linux"):
            self.assertEqual(glib.darwin_objc(cc, flags, []), (None, []))

    def test_darwin_objc_does_not_inherit_c_language_selectors(self):
        cc = ["/tools/clang", "-arch", "arm64", "-isysroot", "/SDK",
              "-xc", "-std=gnu17"]
        flags = ["-x", "c", "-ansi", "-Xclang", "-std=c99",
                 "-I", "/include path", "-DHELLO=1", "-O2"]
        shared = ["-Xclang", "-std=c99", "-I", "/include path",
                  "-DHELLO=1", "-O2"]
        with mock.patch.object(glib.platform, "system", return_value="Darwin"), \
             mock.patch.dict(glib.os.environ, {"OBJCFLAGS": "-std=gnu11"},
                             clear=True):
            objc, objcflags = glib.darwin_objc(cc, flags, [])
            self.assertEqual(objc, cc[:5])
            self.assertEqual(objcflags, shared + ["-std=gnu11"])
            with mock.patch.dict(glib.os.environ, {
                "OBJC": "/other/clang -x objective-c",
                "OBJCFLAGS": "-fobjc-arc",
            }, clear=True), mock.patch.object(glib, "command",
                                              side_effect=glib.shlex.split):
                objc, objcflags = glib.darwin_objc(cc, flags, [])
                self.assertEqual(objc, ["/other/clang", "-x", "objective-c"])
                self.assertEqual(objcflags[:4],
                                 ["-isysroot", "/SDK", "-arch", "arm64"])
                self.assertEqual(objcflags[4:], shared + ["-fobjc-arc"])

    def test_bypass_unwraps_explicit_objc_and_cxx_for_meson(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            args = argparse.Namespace(
                build_dir=str(root), install_prefix="", mode="1",
                allow_source_init=True, allow_download=False,
                cc="sccache clang -arch arm64", ar="ar", pkg_config="pkg-config",
                meson="meson", ninja="ninja", cflags="", ldflags="",
                consumer_cflags="", consumer_ldflags="",
            )
            with mock.patch.dict(glib.os.environ, {
                    "WHP_GLIB_SCCACHE_MODE": "bypass",
                    "OBJC": "sccache clang -isysroot /SDK",
                    "CXX": "sccache clang++ -stdlib=libc++",
                    "CXXFLAGS": "-g",
            }, clear=True), \
                 mock.patch.object(glib.platform, "system", return_value="Darwin"), \
                 mock.patch.object(glib.shutil, "which",
                                   side_effect=lambda name: f"/tools/{Path(name).name}"), \
                 mock.patch.object(glib, "compiler_target_identity", return_value={}), \
                 mock.patch.object(glib, "tool_identity", side_effect=lambda v: v), \
                 mock.patch.object(glib, "pinned_source", return_value=(root, "a" * 40)), \
                 mock.patch.object(glib, "dependency_inputs", return_value=[]), \
                 mock.patch.object(glib, "gettext_provider", return_value={}), \
                 mock.patch.object(glib, "probe"), \
                 mock.patch.object(glib, "run", return_value="") as run:
                glib.bootstrap(args)
                setup = run.call_args_list[0]
                argv = setup.args[0]
                native = Path(argv[argv.index("--native-file") + 1]).read_text()
                self.assertIn("c = ['/tools/clang', '-arch', 'arm64']", native)
                self.assertIn("objc = ['/tools/clang', '-isysroot', '/SDK']", native)
                self.assertIn("objc_args = ['-arch', 'arm64']", native)
                self.assertIn("cpp = ['/tools/clang++', '-stdlib=libc++']", native)
                self.assertNotIn("sccache", native)
                self.assertNotIn("CXX", setup.kwargs["env"])
                self.assertEqual(setup.kwargs["env"]["CXXFLAGS"], "-g")
                self.assertEqual(glib.os.environ["CXX"],
                                 "sccache clang++ -stdlib=libc++")

    def test_staged_zlib_replacement_invalidates_glib(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            zlib = root / "zlib"
            pc = zlib / "lib/pkgconfig/zlib.pc"
            archive = zlib / "lib/libz.a"
            for path in (pc, archive, zlib / "include/zlib.h",
                         zlib / "include/zconf.h"):
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b"fixture")
            args = argparse.Namespace(
                mode="1", build_dir=str(root), install_prefix="", allow_source_init=True,
                allow_download=False, cc="cc", ar="ar", pkg_config="pkg-config",
                meson="meson", ninja="ninja", cflags="", ldflags="",
                consumer_cflags="", consumer_ldflags="",
            )
            inputs = [{"requirement": "zlib", "pcfiledir": str(pc.parent),
                       "version": "1.3.1", "flags": "-lz"}]
            with mock.patch.dict(glib.os.environ, {"WHP_GLIB_TESTS": "0",
                                                  "WHP_ZLIB_PREFIX": str(zlib)}), \
                 mock.patch.object(glib.platform, "system", return_value="Darwin"), \
                 mock.patch.object(glib, "command", side_effect=lambda v: [v]), \
                 mock.patch.object(glib, "tool_identity", side_effect=lambda v: v), \
                 mock.patch.object(glib, "pinned_source", return_value=(root, "a" * 40)), \
                 mock.patch.object(glib, "dependency_inputs", return_value=inputs), \
                 mock.patch.object(glib, "gettext_provider", return_value={}), \
                 mock.patch.object(glib, "probe"), \
                 mock.patch.object(glib, "run", return_value=""):
                glib.os.utime(archive, (1000, 1000))
                old = glib.bootstrap(args)
                self.assertEqual(glib.bootstrap(args), old)

                stage = (ROOT / "scripts/whp-build/configure.bash").read_text()
                start = '        if [[ -n "${WHP_ZLIB_PREFIX:-}" ]]; then\n'
                fragment = start + stage.split(start, 1)[1].split(
                    "        fi\n", 1)[0] + "        fi\n"

                def configure_identity():
                    line = subprocess.check_output(
                        ["bash", "-ec", fragment], text=True,
                        env={**glib.os.environ, "SOURCE_DIR": str(ROOT),
                             "PYTHON": sys.executable},
                    )
                    self.assertTrue(line.startswith("WHP_GLIB_ZLIB_IDENTITY="))
                    return json.loads(line.split("=", 1)[1])

                before = configure_identity()
                marker = json.loads((old / ".whp-glib-bootstrap").read_text())
                self.assertEqual(before, marker["artifact_zlib"])
                archive.write_bytes(b"changed")
                glib.os.utime(archive, (1000, 1000))
                self.assertNotEqual(glib.bootstrap(args), old)
                self.assertNotEqual(configure_identity(), before)

    def test_glib_source_build_rejects_lto_leaking_from_toolchain(self):
        base = dict(
            mode="1", cc="clang", ar="ar", pkg_config="pkg-config",
            cflags="", ldflags="", consumer_cflags="", consumer_ldflags="",
        )
        cases = [
            ({"cc": "clang -flto=thin"}, {}, "C compiler command"),
            ({"cflags": "-Wall -flto=full"}, {}, "CFLAGS/CPPFLAGS"),
            ({}, {"CPPFLAGS": "-flto"}, "CFLAGS/CPPFLAGS"),
            ({"ldflags": "-Wl,-cache_path_lto,/cache"}, {}, "LDFLAGS"),
            ({"ldflags": "-Xlinker --thinlto-jobs=8"}, {}, "LDFLAGS"),
            ({}, {"CXX": "clang++ -flto=thin"}, "CXX"),
            ({}, {"CXXFLAGS": "-fno-lto"}, "CXXFLAGS"),
            ({}, {"OBJC": "clang -flto=thin"}, "Objective-C compiler command"),
            ({}, {"OBJCFLAGS": "-flto=thin"}, "Objective-C flags"),
            ({}, {"OBJCXX": "clang++ -flto=thin"}, "OBJCXX"),
            ({}, {"OBJCXXFLAGS": "-flto=thin"}, "OBJCXXFLAGS"),
        ]
        for overrides, environment, label in cases:
            with self.subTest(label=label), \
                 mock.patch.dict(glib.os.environ, environment, clear=True), \
                 mock.patch.object(glib.platform, "system", return_value="Darwin"), \
                 mock.patch.object(glib, "command", side_effect=glib.shlex.split), \
                 mock.patch.object(glib, "pinned_source") as source, \
                 self.assertRaisesRegex(RuntimeError, f"{label} contains LTO"):
                try:
                    glib.bootstrap(argparse.Namespace(**(base | overrides)))
                finally:
                    source.assert_not_called()

    def test_glib_source_build_rejects_external_pch(self):
        base = dict(
            mode="1", cc="clang", ar="ar", pkg_config="pkg-config",
            cflags="", ldflags="", consumer_cflags="", consumer_ldflags="",
        )
        cases = [
            ({"cc": "sccache clang -include-pch /qemu/c.pch"}, {}, "C compiler command"),
            ({"cflags": "-include-pch '/qemu/c header.pch'"}, {}, "CFLAGS/CPPFLAGS"),
            ({}, {"CPPFLAGS": "-Xclang -include-pch -Xclang /qemu/c.pch"}, "CFLAGS/CPPFLAGS"),
            ({"ldflags": "-include-pch /qemu/c.pch"}, {}, "LDFLAGS"),
            ({}, {"CXX": "clang++ -fpch-preprocess"}, "CXX"),
            ({}, {"CXXFLAGS": "-include /qemu/cxx.gch"}, "CXXFLAGS"),
            ({}, {"OBJC": "clang -include-pch /qemu/objc.pch"}, "Objective-C compiler command"),
            ({}, {"OBJCFLAGS": "-include-pch=/qemu/objc.pch"}, "Objective-C flags"),
            ({}, {"OBJCXX": "clang++ -Xclang=-emit-pch"}, "OBJCXX"),
            ({}, {"OBJCXXFLAGS": "-include-pch /qemu/objcxx.pch"}, "OBJCXXFLAGS"),
        ]
        for overrides, environment, label in cases:
            with self.subTest(label=label), \
                 mock.patch.dict(glib.os.environ, environment, clear=True), \
                 mock.patch.object(glib.platform, "system", return_value="Darwin"), \
                 mock.patch.object(glib, "command", side_effect=glib.shlex.split), \
                 mock.patch.object(glib, "pinned_source") as source, \
                 self.assertRaisesRegex(RuntimeError, f"{label} contains PCH"):
                try:
                    glib.bootstrap(argparse.Namespace(**(base | overrides)))
                finally:
                    source.assert_not_called()

    def test_glib_pch_guard_keeps_text_headers_and_driver_selectors(self):
        glib.reject_glib_pch_flags(
            ["-arch", "arm64e", "-isysroot", "/sdk", "-std=gnu11",
             "-include", "/qemu/config.h", "-D", "FLAG=-include-pch",
             "-Xpreprocessor", "-DNAME=pch"],
            "test flags")

    def test_glib_lto_guard_preserves_isa_and_unrelated_arguments(self):
        glib.reject_glib_lto_flags(
            ["-arch", "arm64e", "-mtune=apple-a18-pro", "-march=armv8.3-a",
             "-D", "TEST=-flto=thin", "-I", "/opt/lto/include",
             "-Wl,-rpath,/opt/lto/lib", "-Xlinker", "-dead_strip"],
            "test flags")

    def test_arm64e_glib_requires_correct_probe_and_meson_targets(self):
        arguments = argparse.Namespace(mode="1", cc="cc", ar="ar",
                                       pkg_config="pkg-config", cflags="", ldflags="",
                                       consumer_cflags="", consumer_ldflags="",
                                       meson="meson", ninja="ninja",
                                       allow_source_init=False)
        with mock.patch.object(glib.platform, "system", return_value="Darwin"), \
             mock.patch.dict(glib.os.environ, {"WHP_MACOS_ARCH": "arm64e"}, clear=True), \
             mock.patch.object(glib, "command", side_effect=lambda v: [v]):
            self.assertIn("#ifndef __arm64e__", glib.probe_source())

            def capture_profile(args, source, revision, manifest, prefix, work,
                                cc, ar, pc, meson, ninja, cflags, ldflags,
                                consumer_cflags, consumer_ldflags, profile,
                                run_tests, objc, objc_flags, *, cxx=None):
                self.assertIn("-Dwhp_require_arm64e=true", profile)
                return prefix

            with tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                arguments.build_dir = directory
                arguments.install_prefix = ""
                with mock.patch.object(glib, "pinned_source", return_value=(root, "a" * 40)), \
                     mock.patch.object(glib, "tool_identity", side_effect=lambda v: v), \
                     mock.patch.object(glib, "compiler_target_identity", return_value={}), \
                     mock.patch.object(glib, "dependency_inputs", return_value=[]), \
                     mock.patch.object(glib, "prepare_cache", side_effect=capture_profile) as prepared:
                    glib.bootstrap(arguments)
                    prepared.assert_called_once()

            with mock.patch.dict(glib.os.environ, {"WHP_MACOS_ARCH": "arm64"}):
                self.assertEqual(glib.probe_source(), glib.PROBE)

    def test_wrap_mode_and_cache_reuse(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            args = argparse.Namespace(
                mode="1", build_dir=str(root), install_prefix="", allow_source_init=True,
                allow_download=True, cc="cc", ar="ar", pkg_config="pkg-config",
                meson="meson", ninja="ninja", cflags="", ldflags="",
                consumer_cflags="", consumer_ldflags="",
            )
            inputs = [{"requirement": "zlib", "pkg_config": "unavailable"}]
            with mock.patch.dict(glib.os.environ, {"WHP_GLIB_TESTS": "0",
                                                  "WHP_ZLIB_PREFIX": ""}), \
                 mock.patch.object(glib.platform, "system", return_value="Darwin"), \
                 mock.patch.object(glib, "command", side_effect=lambda v: [v]), \
                 mock.patch.object(glib, "tool_identity", side_effect=lambda v: v), \
                 mock.patch.object(glib, "pinned_source", return_value=(root, "a" * 40)), \
                 mock.patch.object(glib, "dependency_inputs", return_value=inputs), \
                 mock.patch.object(glib, "gettext_provider", return_value={}), \
                 mock.patch.object(glib, "probe"), \
                 mock.patch.object(glib, "run", return_value="") as run:
                prefix = glib.bootstrap(args)
                setup = run.call_args_list[0].args[0]
                self.assertIn("--wrap-mode=default", setup)
                marker = prefix / ".whp-glib-bootstrap"
                identity = json.loads(marker.read_text())
                self.assertEqual(identity["inputs"], inputs)
                self.assertEqual(identity["schema"], 11)
                self.assertEqual(identity["gettext"], {})
                self.assertEqual(identity["python"]["version"], glib.sys.version)
                native = Path(setup[setup.index("--native-file") + 1])
                self.assertIn("python = " + glib.machine_array([glib.sys.executable]),
                              native.read_text(encoding="utf-8"))
                self.assertIn([glib.sys.executable], identity["tools"])
                self.assertIn("objc = ['cc']", native.read_text(encoding="utf-8"))
                self.assertIn("objc_args = []", native.read_text(encoding="utf-8"))
                self.assertIn("objc_link_args = []", native.read_text(encoding="utf-8"))
                with mock.patch.dict(glib.os.environ, {"OBJCFLAGS": "-g"}):
                    run.reset_mock()
                    objc_prefix = glib.bootstrap(args)
                    self.assertNotEqual(objc_prefix, prefix)
                    objc_setup = run.call_args_list[0].args[0]
                    objc_native = Path(objc_setup[objc_setup.index("--native-file") + 1])
                    self.assertIn("objc_args = ['-g']", objc_native.read_text())
                self.assertEqual(
                    native.with_suffix(".identity.json").read_text(),
                    marker.read_text())
                with mock.patch.object(glib, "gettext_provider",
                                       return_value={"prefix": "/selected/gettext"}):
                    run.reset_mock()
                    gettext_prefix = glib.bootstrap(args)
                    self.assertNotEqual(gettext_prefix, prefix)
                    self.assertIn("-Dwhp_gettext_prefix=/selected/gettext",
                                  run.call_args_list[0].args[0])
                run.reset_mock()
                args.consumer_cflags = "-I/opt/homebrew/include/glib-2.0"
                with self.assertRaisesRegex(RuntimeError, "conflicts"):
                    glib.bootstrap(args)
                args.consumer_cflags = ""
                self.assertEqual(identity["profile"], list(glib.MESON_PROFILE))
                with mock.patch.dict(glib.os.environ, {"WHP_GLIB_OPTIMIZATION": "2"}):
                    run.reset_mock()
                    optimized = glib.bootstrap(args)
                self.assertNotEqual(optimized, prefix)
                optimized_identity = json.loads(
                    (optimized / ".whp-glib-bootstrap").read_text())
                self.assertIn("-Doptimization=2", optimized_identity["profile"])
                for option in identity["profile"]:
                    self.assertIn(option, setup)
                args.allow_download = False
                args.allow_source_init = False
                run.reset_mock()
                self.assertEqual(glib.bootstrap(args), prefix)
                run.assert_not_called()
                args.consumer_cflags = "-Wall -flto=thin"
                args.consumer_ldflags = "-Wl,-dead_strip -Wl,-cache_path_lto,/qemu/cache"
                with mock.patch.object(glib, "probe") as probe:
                    self.assertEqual(glib.bootstrap(args), prefix)
                    self.assertEqual(probe.call_args.args[2], ["-Wall", "-flto=thin"])
                    self.assertEqual(probe.call_args.args[3],
                                     ["-Wl,-dead_strip", "-Wl,-cache_path_lto,/qemu/cache"])
                    self.assertNotIn("-flto", native.read_text())
                run.assert_not_called()
                args.consumer_cflags = ""
                args.consumer_ldflags = ""
                for code in (-signal.SIGSEGV, -signal.SIGKILL,
                             128 + signal.SIGKILL, 128 + signal.SIGTERM):
                    with self.subTest(cached_probe_status=code), \
                         mock.patch.object(glib, "probe", side_effect=
                                           subprocess.CalledProcessError(code, ["probe"])):
                        with self.assertRaises(subprocess.CalledProcessError):
                            glib.bootstrap(args)
                    self.assertTrue(marker.is_file())
                    run.assert_not_called()
                with mock.patch.dict(glib.os.environ, {"WHP_GLIB_TESTS": "1"}):
                    tested_prefix = glib.bootstrap(args)
                self.assertNotEqual(tested_prefix, prefix)
                tested_identity = json.loads(
                    (tested_prefix / ".whp-glib-bootstrap").read_text())
                self.assertIn("-Dtests=true", tested_identity["profile"])
                calls = [call.args[0] for call in run.call_args_list]
                test_call = next(call for call in calls if call[:2] ==
                                 ["meson", "test"])
                self.assertEqual(test_call[-6:],
                                 ["atomic", "thread", "convert", "regex",
                                  "closure", "signals"])
                self.assertLess(calls.index(test_call),
                                next(i for i, call in enumerate(calls)
                                     if call[:2] == ["meson", "install"]))
                run.reset_mock()
                # Invalidate only the fixture's completion marker to force a
                # new setup with downloads disabled.
                marker.unlink()
                self.assertEqual(glib.bootstrap(args), prefix)
                self.assertIn("--wrap-mode=nodownload",
                              run.call_args_list[0].args[0])

    def test_clang_verbose_flag_reaches_managed_glib(self):
        configure = (ROOT / "configure").read_text(encoding="utf-8")
        stage = (ROOT / "scripts/whp-build/configure.bash").read_text(
            encoding="utf-8")
        self.assertIn("WHP_CLANG_VERBOSE must be 0 or 1", configure)
        self.assertIn('CFLAGS="${CFLAGS:+$CFLAGS }-v"', configure)
        self.assertIn('CXXFLAGS="${CXXFLAGS:+$CXXFLAGS }-v"', configure)
        self.assertLess(configure.index('CFLAGS="${CFLAGS:+$CFLAGS }-v"'),
                        configure.index('c_args = [$(meson_quote'))
        self.assertLess(configure.index('CFLAGS="${CFLAGS:+$CFLAGS }-v"'),
                        configure.index('--cflags="$CFLAGS $CPU_CFLAGS"'))
        self.assertIn("WHP_CLANG_VERBOSE=%s", stage)
        self.assertEqual(glib.glib_build_flags(["clang"], ["-v"], [], "inherit"),
                         (["-v"], None))

    def test_configure_forwards_download_permission(self):
        configure = (ROOT / "configure").read_text(encoding="utf-8")
        block = configure.split("    whp_glib_init=\n", 1)[1]
        block = "    whp_glib_init=\n" + block.split("    whp_glib_prefix=", 1)[0]
        for policy, expected in (
            ("enabled", "--allow-source-init --allow-download"),
            ("disabled", ""),
        ):
            result = subprocess.run(
                ["/bin/sh", "-c", block +
                 'printf "%s %s\\n" "$whp_glib_init" "$whp_glib_download"'],
                env={**glib.os.environ, "download": policy},
                text=True, capture_output=True, check=True,
            )
            self.assertEqual(result.stdout.strip(), expected)

    def test_missing_source_offline_does_not_initialize(self):
        with tempfile.TemporaryDirectory() as directory:
            parent = Path(directory)
            with mock.patch.object(glib, "run", return_value=
                                   "160000 commit abc toolchains/glib") as run:
                with self.assertRaisesRegex(RuntimeError, "initialize pinned"):
                    glib.pinned_source(parent, "toolchains/glib", ["git"], False)
                self.assertEqual(run.call_count, 1)

    def test_wrong_revision_never_resets(self):
        with tempfile.TemporaryDirectory() as directory:
            parent = Path(directory)
            target = parent / "toolchains/glib"
            (target / ".git").mkdir(parents=True)
            with mock.patch.object(glib, "run", side_effect=[
                    "160000 commit abc toolchains/glib", str(target), "def"
            ]) as run:
                with self.assertRaisesRegex(RuntimeError, "differs from"):
                    glib.pinned_source(parent, "toolchains/glib", ["git"], True)
                self.assertEqual(run.call_count, 3)


if __name__ == "__main__":
    unittest.main()
