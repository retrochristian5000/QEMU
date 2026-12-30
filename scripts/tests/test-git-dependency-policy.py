#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from __future__ import annotations

import configparser
from contextlib import ExitStack
import importlib.util
import pathlib
import sys
import tempfile
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]


def require(text: str, needle: str, label: str) -> None:
    if needle not in text:
        raise SystemExit(f"error: missing {label}: {needle}")



def verify_git_cache_recovery() -> None:
    """Exercise cache-before-build and failed-install rollback without network."""
    spec = importlib.util.spec_from_file_location(
        "whp_git_bootstrap_test", ROOT / "scripts/ensure-git.py"
    )
    assert spec is not None and spec.loader is not None
    if str(ROOT / "scripts") not in sys.path:
        sys.path.insert(0, str(ROOT / "scripts"))
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)

    # Distinguish a replaced compiler/linker even if its path and version
    # string have not changed. The exact absolute linker may contain spaces.
    with tempfile.TemporaryDirectory(prefix="whp-git-linker-") as temp:
        linker = pathlib.Path(temp) / "new ld64.lld"
        linker.write_text("#!/bin/sh\nexit 0\n")
        linker.chmod(0o700)
        before = helper.executable_identity(str(linker))
        with mock.patch.dict(helper.os.environ, {"WHP_GIT_NATIVE_LINKER": str(linker)}):
            assert helper.select_native_linker("arm64e") == str(linker)
            try:
                helper.select_native_linker("")
            except RuntimeError:
                pass
            else:
                raise AssertionError("Darwin linker was accepted on a non-Darwin lane")
        replacement = linker.with_suffix(".replacement")
        replacement.write_bytes(linker.read_bytes())
        replacement.chmod(0o700)
        replacement.replace(linker)
        assert before != helper.executable_identity(str(linker))
        with mock.patch.dict(helper.os.environ, {"WHP_GIT_NATIVE_LINKER": "ld64.lld"}):
            try:
                helper.select_native_linker("arm64e")
            except RuntimeError:
                pass
            else:
                raise AssertionError("relative linker path was accepted")
    print("Git linker selection and replaced-tool cache identity passed")

    # Model a previous Git installation still present in GIT_EXEC_PATH.
    # The managed core-only binary must not inherit its HTTPS helper.
    with tempfile.TemporaryDirectory(prefix="whp-git-exec-path-") as temp:
        root = pathlib.Path(temp)
        previous = root / "previous"
        prefix = root / "managed"
        own = prefix / "libexec/git-core"
        previous.mkdir()
        own.mkdir(parents=True)
        binary = prefix / "bin/git"
        binary.parent.mkdir()
        binary.write_text(
            '#!/bin/sh\ncase "$1" in\n'
            '--version) echo "git version 99.0" ;;\n'
            '--exec-path) printf "%s\n" "${GIT_EXEC_PATH:-$TEST_OWN_EXEC}" ;;\n'
            'esac\n'
        )
        binary.chmod(0o755)
        old_helper = previous / "git-remote-https"
        old_helper.write_text("#!/bin/sh\nexit 0\n")
        old_helper.chmod(0o755)
        with mock.patch.dict(helper.os.environ, {
            "GIT_EXEC_PATH": str(previous), "TEST_OWN_EXEC": str(own),
        }):
            assert not helper.has_https_transport(binary)
            transport = own / "git-remote-https"
            transport.symlink_to(old_helper)
            assert not helper.has_https_transport(binary)
            transport.unlink()
            transport.write_text("#!/bin/sh\nexit 0\n")
            assert not helper.has_https_transport(binary)
            transport.chmod(0o755)
            assert helper.has_https_transport(binary)
    print("Git HTTPS provider isolation: four cases passed")

    with tempfile.TemporaryDirectory(prefix="whp-git-cache-") as temp:
        build = pathlib.Path(temp).resolve()
        prefix = build / "deps/git"
        (prefix / "bin").mkdir(parents=True)
        binary = prefix / "bin/git"
        binary.write_text("previous Git\n", encoding="utf-8")
        marker = prefix / ".whp-git-bootstrap"
        marker.write_text("core-cache\n", encoding="utf-8")

        overrides = {
            "seed_git": mock.Mock(return_value="seed"),
            "ensure_source": mock.Mock(return_value=("revision", "sha1")),
            "select_macos_sdkroot": mock.Mock(return_value=""),
            "select_cc": mock.Mock(return_value="cc"),
            "select_bootstrap_cflags": mock.Mock(return_value=""),
            "select_bootstrap_ldflags": mock.Mock(return_value=""),
            "select_gnu_make": mock.Mock(return_value="make"),
            "curl_prefix": mock.Mock(return_value=""),
            "iconv_prefix": mock.Mock(return_value=("", "")),
            "zlib_prefix": mock.Mock(return_value=("", "")),
            "marker_text": mock.Mock(
                side_effect=lambda *args: args[5] + "-cache\n"
            ),
            "git_usable": mock.Mock(return_value=True),
            "smoke_local": mock.Mock(return_value=True),
            "has_https_transport": mock.Mock(return_value=False),
            "build_profile": mock.Mock(
                side_effect=AssertionError("cache hit must not rebuild Git")
            ),
        }
        with ExitStack() as patches:
            for name, replacement in overrides.items():
                patches.enter_context(mock.patch.object(helper, name, replacement))
            assert helper.bootstrap(build, "auto") == prefix
            overrides["build_profile"].assert_not_called()

        def install_fails(argv, **kwargs):
            if "install" in argv:
                raise RuntimeError("simulated Git install failure")

        with (
            mock.patch.object(helper, "copy_source"),
            mock.patch.object(helper, "validate_build_compiler"),
              mock.patch.object(helper, "probe_system"),
            mock.patch.object(helper, "run_logged", side_effect=install_fails),
            mock.patch.dict(helper.os.environ, {"JOBS": "1"}),
        ):
            try:
                helper.build_profile(
                    "seed", "revision", "sha1", "cc", "make", build,
                    "core", "", "", "", "", "", "", "replacement-cache\n",
                )
            except RuntimeError as exc:
                assert "simulated Git install failure" in str(exc)
            else:
                raise AssertionError("Git install failure was not reported")

        assert binary.read_text(encoding="utf-8") == "previous Git\n"
        assert marker.read_text(encoding="utf-8") == "core-cache\n"
        assert not (prefix.parent / ".whp-git-previous").exists()

        # An unusable cache marker is also a failed install. Restore the old
        # Git executable and its provenance, not just the executable itself.
        def install_replacement(argv, **kwargs):
            if "install" in argv:
                (prefix / "bin").mkdir(parents=True, exist_ok=True)
                (prefix / "bin/git").write_text(
                    "replacement Git\n", encoding="utf-8"
                )

        original_write = pathlib.Path.write_text

        def reject_new_marker(path, content, **kwargs):
            if path == marker:
                raise OSError("simulated cache marker failure")
            return original_write(path, content, **kwargs)

        with (
            mock.patch.object(helper, "copy_source"),
            mock.patch.object(helper, "validate_build_compiler"),
              mock.patch.object(helper, "probe_system"),
            mock.patch.object(helper, "run_logged", side_effect=install_replacement),
            mock.patch.object(helper, "git_usable", return_value=True),
            mock.patch.object(helper, "smoke_local", return_value=True),
            mock.patch.object(helper.pathlib.Path, "write_text", autospec=True,
                              side_effect=reject_new_marker),
        ):
            try:
                helper.build_profile(
                    "seed", "revision", "sha1", "cc", "make", build,
                    "core", "", "", "", "", "", "", "replacement-cache\n",
                )
            except OSError as exc:
                assert "simulated cache marker failure" in str(exc)
            else:
                raise AssertionError("Git marker write failure was not reported")

        assert binary.read_text(encoding="utf-8") == "previous Git\n"
        assert marker.read_text(encoding="utf-8") == "core-cache\n"
        assert not (prefix.parent / ".whp-git-previous").exists()

        # A concurrent bootstrap must not alter the active source or Git cache.
        with helper.git_bootstrap_lock(build):
            try:
                with helper.git_bootstrap_lock(build):
                    raise AssertionError("nested Git bootstrap acquired the lock")
            except RuntimeError as exc:
                assert "another WHP Git bootstrap" in str(exc)
        with helper.git_bootstrap_lock(build):
            pass

def verify_curl_config_preflight() -> None:
    """Reject unexpanded curl substitutions and enforce prefix provenance."""
    spec = importlib.util.spec_from_file_location(
        "whp_git_curl_test", ROOT / "scripts/ensure-git.py"
    )
    assert spec is not None and spec.loader is not None
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)

    with tempfile.TemporaryDirectory(prefix="whp-git-curl-") as tmp:
        prefix = pathlib.Path(tmp).resolve() / "curl prefix with spaces"
        selected = prefix / "bin" / "curl-config"
        selected.parent.mkdir(parents=True)
        selected.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        selected.chmod(0o755)

        values = {
            "--prefix": str(prefix),
            "--cflags": "@LIBCURL_PC_CFLAGS@",
            "--libs": "-lcurl",
            "--vernum": "080d00",
        }

        def invoke(argv, **_kwargs):
            assert argv[0] == str(selected), argv
            return values[argv[-1]]

        with mock.patch.object(helper, "run_text", side_effect=invoke):
            try:
                helper.curl_config_inputs(str(prefix))
            except RuntimeError as exc:
                assert "@LIBCURL_PC_CFLAGS@" in str(exc)
            else:
                raise AssertionError("unconfigured curl CFLAGS reached Git")

            values["--cflags"] = "-I/opt/curl/include"
            values["--libs"] = "@LIBCURL_PC_LIBS@"
            try:
                helper.curl_config_inputs(str(prefix))
            except RuntimeError as exc:
                assert "@LIBCURL_PC_LIBS@" in str(exc)
            else:
                raise AssertionError("unconfigured curl link flags reached Git")

            values["--libs"] = "-L/opt/curl/lib -lcurl"
            assert helper.curl_config_inputs(str(prefix)) == (
                str(selected), "-I/opt/curl/include",
                "-L/opt/curl/lib -lcurl", "080d00",
            )

            values["--vernum"] = "invalid"
            try:
                helper.curl_config_inputs(str(prefix))
            except RuntimeError as exc:
                assert "--vernum is malformed" in str(exc)
            else:
                raise AssertionError("malformed curl version accepted")

            values["--vernum"] = "080d00"
            values["--prefix"] = "@prefix@"
            try:
                helper.curl_config_inputs(str(prefix))
            except RuntimeError as exc:
                assert "curl-config.in on PATH" in str(exc)
            else:
                raise AssertionError("unconfigured curl producer accepted")

            values["--prefix"] = str(pathlib.Path(tmp).resolve() / "other")
            try:
                helper.curl_config_inputs(str(prefix))
            except RuntimeError as exc:
                assert "different prefix" in str(exc)
            else:
                raise AssertionError("mismatched curl producer accepted")

        # An explicit CURLDIR must not fall back to an unrelated PATH curl.
        missing = pathlib.Path(tmp).resolve() / "missing prefix"
        try:
            helper.curl_config_inputs(str(missing))
        except RuntimeError as exc:
            assert "requires curl-config" in str(exc)
        else:
            raise AssertionError("missing configured curl was ignored")

        # With no explicit override, a broken first PATH candidate must not
        # hide a later fully configured curl installation.
        bad = pathlib.Path(tmp).resolve() / "unconfigured"
        good = pathlib.Path(tmp).resolve() / "configured"
        for candidate in (bad, good):
            (candidate / "bin").mkdir(parents=True)
            (candidate / "include" / "curl").mkdir(parents=True)
            script = candidate / "bin" / "curl-config"
            script.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
            script.chmod(0o755)

        def candidate_output(argv, **_kwargs):
            candidate = pathlib.Path(argv[0]).parents[1].resolve()
            if argv[-1] == "--prefix":
                return str(candidate)
            if argv[-1] == "--cflags":
                return (
                    "@LIBCURL_PC_CFLAGS@" if candidate == bad.resolve()
                    else "-I/valid/include"
                )
            return {
                "--libs": "-lcurl",
                "--vernum": "080d00",
            }[argv[-1]]

        with mock.patch.object(helper, "run_text", side_effect=candidate_output):
            chosen = helper.discover_curl_prefix([
                str(bad / "bin" / "curl-config"),
                str(good / "bin" / "curl-config"),
            ])
        assert chosen == str(good.resolve())


def verify_darwin_architecture():
    import os
    import struct
    spec = importlib.util.spec_from_file_location(
        "whp_git_arm64e_test", ROOT / "scripts/ensure-git.py"
    )
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    with mock.patch.dict(os.environ, {"WHP_MACOS_ARCH": "arm64e",
                                     "MACOSX_DEPLOYMENT_TARGET": "15.0"}):
        arch, flags = helper.native_git_flags("/sdk")
        assert arch == "arm64e"
        assert flags == ["-arch", "arm64e", "-isysroot", "/sdk",
                         "-mmacosx-version-min=15.0"]
    with tempfile.TemporaryDirectory() as temp:
        binary = pathlib.Path(temp).resolve() / "git"
        for cpu, subtype, expect in ((0x0100000c, 0x80000002, "arm64e"),
                                     (0x0100000c, 0, "arm64"),
                                     (0x01000007, 3, "x86_64")):
            binary.write_bytes(struct.pack("<III", 0xfeedfacf, cpu, subtype))
            for arch in ("arm64e", "arm64", "x86_64"):
                assert helper.darwin_binary_matches(binary, arch) == (arch == expect)
        binary.write_bytes(b"not Mach-O")
        assert not helper.darwin_binary_matches(binary, "arm64e")
        # On the Apple CI runner check real compiler output, not just a
        # synthetic header. Loading arm64e executables is a separate OS policy.
        if sys.platform == "darwin":
            import subprocess
            source = pathlib.Path(temp).resolve() / "abi.c"
            source.write_text("int abi_probe(void) { return 0; }\n",
                              encoding="utf-8")
            subprocess.run(["clang", "-arch", "arm64e", "-c", str(source),
                            "-o", str(binary)], check=True)
            assert helper.darwin_binary_matches(binary, "arm64e")
        # Inspect the real Make invocation before starting a full build.
        sdk = pathlib.Path(temp).resolve() / "sdk"
        for name in ("usr/include/iconv.h", "usr/lib/libiconv.tbd"):
            fixture = sdk / name
            fixture.parent.mkdir(parents=True, exist_ok=True)
            fixture.write_text("fixture")
        with (mock.patch.object(helper, "copy_source"),
              mock.patch.object(helper, "validate_build_compiler"),
              mock.patch.object(helper, "probe_system"),
              mock.patch.object(helper, "run_logged",
                                side_effect=RuntimeError("stop after make")) as run):
            try:
                helper.build_profile("seed", "rev", "sha1", "cc", "make",
                                     pathlib.Path(temp).resolve(), "core", "", "", "",
                                     str(sdk), "-arch arm64e", "-Wl,-dead_strip",
                                     "identity", darwin_arch="arm64e")
            except RuntimeError as exc:
                assert str(exc) == "stop after make"
            else:
                raise AssertionError("missing Make invocation")
            argv = run.call_args.args[0]
            assert "DARWIN_ARCH=arm64e" in argv
            assert "CFLAGS_APPEND=-arch arm64e" in argv
            assert "LDFLAGS_APPEND=-Wl,-dead_strip" in argv
            assert "NO_RUST=YesPlease" in argv
    print("Git Darwin ABI selection, Make flags and Mach-O subtype checks passed")


def verify_gettext_late_profile():
    import os
    spec = importlib.util.spec_from_file_location(
        "whp_git_gettext_test", ROOT / "scripts/ensure-git.py")
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    with tempfile.TemporaryDirectory() as temp:
        path = pathlib.Path(temp).resolve()
        provider = path / "gettext"
        (provider / "include").mkdir(parents=True)
        (provider / "lib").mkdir()
        (provider / "include/libintl.h").write_text("header")
        (provider / "lib/libintl.dylib").write_text("library")
        # Darwin TMPDIR commonly uses /var rather than /private/var. The
        # provider returns canonical identity; exercise an alias explicitly.
        alias = path / "gettext-alias"
        alias.symlink_to(provider, target_is_directory=True)
        with (mock.patch.dict(os.environ, {"WHP_GIT_GETTEXT_PREFIX": str(alias)}),
              mock.patch.object(helper.platform, "system", return_value="Darwin")):
            prefix, digest = helper.gettext_prefix()
            assert prefix == str(provider)
            (provider / "lib/libintl.dylib").write_text("different")
            assert helper.gettext_prefix()[1] != digest
        with (mock.patch.object(helper, "copy_source"),
              mock.patch.object(helper, "validate_build_compiler"),
              mock.patch.object(helper, "probe_system"),
              mock.patch.object(helper, "run_logged",
                                side_effect=RuntimeError("stop after make")) as run):
            try:
                helper.build_profile("seed", "rev", "sha1", "cc", "make",
                                     path, "core", "", "", "", "/sdk", "", "",
                                     "identity", gettext_dir=str(provider))
            except RuntimeError as exc:
                assert str(exc) == "stop after make"
            else:
                raise AssertionError("missing Make invocation")
            argv = run.call_args.args[0]
            assert f"prefix={path / 'deps/git-gettext'}" in argv
            assert f"LIBINTL_PATH={provider}" in argv
            assert f"LIBINTL_LIB={provider / 'lib/libintl.dylib'}" in argv
            assert "NO_GETTEXT_CATALOGS=YesPlease" in argv
            assert "NO_GETTEXT=YesPlease" not in argv
        with (mock.patch.object(helper.shutil, "which", return_value="/usr/bin/otool"),
              mock.patch.object(helper, "run_text", side_effect=[
                  f"libintl:\n{provider / 'lib/libintl.dylib'}",
                  f"git:\n    {provider / 'lib/libintl.dylib'} (compatibility version 1.0.0)",
              ])):
            assert helper.gettext_link_usable(path / "git", str(provider))
    print("Git late gettext provider, separate prefix, exact link and identity passed")


def verify_iconv_provider():
    import os
    import bootstrap_iconv as iconv
    spec = importlib.util.spec_from_file_location(
        "whp_git_iconv_test", ROOT / "scripts/ensure-git.py")
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    with tempfile.TemporaryDirectory() as temp:
        path = pathlib.Path(temp).resolve()
        provider = path / "iconv"
        (provider / "include").mkdir(parents=True)
        (provider / "lib").mkdir()
        (provider / "include/iconv.h").write_text("header")
        library = provider / "lib/libiconv.dylib"
        library.write_text("library")
        alias = path / "iconv-alias"
        alias.symlink_to(provider, target_is_directory=True)
        with (mock.patch.dict(os.environ, {"WHP_ICONV_PREFIX": str(alias)}, clear=True),
              mock.patch.object(iconv.platform, "system", return_value="Darwin")):
            prefix, digest = iconv.provider()
            assert prefix == str(provider)
            assert helper.iconv_prefix() == (prefix, digest)
            library.write_text("updated library")
            assert iconv.provider()[1] != digest
            with mock.patch.dict(os.environ, {"WHP_GIT_ICONVDIR": str(path)}):
                try:
                    iconv.provider()
                except RuntimeError as exc:
                    assert "disagree" in str(exc)
                else:
                    raise AssertionError("conflicting providers accepted")
            library.unlink()
            try:
                iconv.provider()
            except RuntimeError as exc:
                assert "invalid GNU libiconv" in str(exc)
            else:
                raise AssertionError("missing provider library accepted")
            library.write_text("updated library")
        with (mock.patch.object(iconv.shutil, "which", return_value="/usr/bin/otool"),
              mock.patch.object(iconv.subprocess, "check_output", side_effect=[
                  f"libiconv:\n{library}\n",
                  f"git:\n    {library} (compatibility version 1.0.0)\n",
                  f"libiconv:\n{library}\n",
                  "git:\n    /usr/lib/libiconv.2.dylib (compatibility version 1.0.0)\n",
              ])):
            assert iconv.links_provider(path / "git", str(provider))
            assert not iconv.links_provider(path / "git", str(provider))
        with (mock.patch.object(helper, "copy_source"),
              mock.patch.object(helper, "validate_build_compiler"),
              mock.patch.object(helper, "probe_system"),
              mock.patch.object(helper, "run_logged",
                                side_effect=RuntimeError("stop after make")) as run):
            try:
                helper.build_profile("seed", "rev", "sha1", "cc", "make",
                                     path, "core", "", str(provider), "", "", "", "",
                                     "identity")
            except RuntimeError as exc:
                assert str(exc) == "stop after make"
            else:
                raise AssertionError("missing Make invocation")
            argv = run.call_args.args[0]
            assert f"ICONVDIR={provider}" in argv
            assert f"ICONV_LIB={library}" in argv
            assert "HAS_GOOD_LIBICONV=YesPlease" in argv
    print("Shared GNU libiconv selection, cache digest, exact link and mismatch rejection passed")


def verify_optional_system_iconv():
    import os
    import bootstrap_iconv as iconv
    spec = importlib.util.spec_from_file_location(
        "whp_git_system_iconv_test", ROOT / "scripts/ensure-git.py")
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    with (mock.patch.dict(os.environ, {}, clear=True),
          mock.patch.object(iconv.platform, "system", return_value="Darwin"),
          mock.patch.object(iconv.Path, "exists", return_value=False)):
        assert helper.iconv_prefix() == ("", "system")
    with (mock.patch.dict(os.environ, {"WHP_ICONV_PROVIDER": "system"}, clear=True),
          mock.patch.object(iconv.platform, "system", return_value="Darwin")):
        assert helper.iconv_prefix() == ("", "system")
        with mock.patch.dict(os.environ, {"WHP_ICONV_PREFIX": "/custom"}):
            try:
                iconv.provider()
            except RuntimeError as exc:
                assert "conflicts" in str(exc)
            else:
                raise AssertionError("system provider conflicts were ignored")
    with (mock.patch.object(iconv.shutil, "which", return_value="/usr/bin/otool"),
          mock.patch.object(iconv.subprocess, "check_output", side_effect=[
              "git:\n    /usr/lib/libiconv.2.dylib (compatibility version 1.0.0)\n",
              "git:\n    /opt/foreign/lib/libiconv.2.dylib (compatibility version 1.0.0)\n",
              "git:\n    /usr/lib/libSystem.B.dylib (compatibility version 1.0.0)\n",
          ])):
        assert iconv.links_system_provider("git")
        assert not iconv.links_system_provider("git")
        assert not iconv.links_system_provider("git")
    with tempfile.TemporaryDirectory() as temp:
        sdk = pathlib.Path(temp).resolve() / "sdk"
        header, stub = sdk / "usr/include/iconv.h", sdk / "usr/lib/libiconv.tbd"
        header.parent.mkdir(parents=True)
        stub.parent.mkdir(parents=True)
        header.write_text("SDK header")
        stub.write_text("SDK stub")
        with (mock.patch.object(helper, "copy_source"),
              mock.patch.object(helper, "validate_build_compiler"),
              mock.patch.object(helper, "probe_system") as probe,
              mock.patch.object(helper, "run_logged",
                                side_effect=RuntimeError("stop after make")) as run):
            try:
                helper.build_profile("seed", "rev", "sha1", "cc", "make",
                                     pathlib.Path(temp).resolve(), "core", "", "", "", str(sdk),
                                     "-arch arm64e", "", "identity", darwin_arch="arm64e")
            except RuntimeError as exc:
                assert str(exc) == "stop after make"
            else:
                raise AssertionError("missing Make invocation")
            probe.assert_called_once()
            args = run.call_args.args[0]
            assert "NEEDS_LIBICONV=YesPlease" in args
            assert "NEEDS_GOOD_LIBICONV=YesPlease" in args
            assert "HAS_GOOD_LIBICONV=" in args
            assert "USE_HOMEBREW_LIBICONV=" in args
            assert f"ICONV_LIB={stub}" in args and f"ICONVDIR={sdk / 'usr'}" in args
            assert "ICONV_LINK=" in args
            overlay = pathlib.Path(temp).resolve() / "bootstrap/git/iconv-include"
            assert (overlay / "iconv.h").samefile(header)
            assert f"ICONV_INCLUDEDIR={overlay}" in args
            assert not any(x.startswith("NO_ICONV=") for x in args)
    print("Optional GNU iconv, system provider, restart workaround and exact linkage passed")


def main() -> int:
    parser = configparser.ConfigParser()
    parser.read(ROOT / ".gitmodules", encoding="utf-8")
    section = 'submodule "toolchains/git"'
    if section not in parser:
        raise SystemExit("error: WHP Git fork is not registered")
    if parser[section].get("url") != "https://github.com/retrochristian5000/git-tools.git":
        raise SystemExit("error: toolchains/git does not point at the WHP Git fork")

    host_tools = (ROOT / "scripts/whp-build/host-tools.sh").read_text(
        encoding="utf-8"
    )
    require(host_tools, "BOOTSTRAP_GIT=", "Git bootstrap policy")
    build = (ROOT / "build.sh").read_text(encoding="utf-8")
    updater = (ROOT / "scripts/whp-build/update-source.sh").read_text(
        encoding="utf-8"
    )
    adapter = (ROOT / "seeds" / "git.sh").read_text(encoding="utf-8")
    require(build, 'WHP_GIT_SEED=$("$SEEDS_DIR/git.sh" --print-seed)',
            "early Git seed boundary")
    require(build, 'whp_select_seed_git || exit 1',
            "Git selection before updater")
    require(build, 'printf \'QEMU seed git:', "single seed diagnostic")
    python_bootstrap = (ROOT / "scripts/bootstrap-python.sh").read_text(
        encoding="utf-8")
    require(python_bootstrap, 'bootstrap_git=$WHP_GIT_SEED',
            "reuse selected Git seed for bundled Python")
    require(python_bootstrap, '"$SEEDS_DIR/git.sh" --print-seed',
            "standalone Python Git seed selection")
    require(python_bootstrap, 'whp_git_submodule_prepare "$SOURCE_DIR" "$PYTHON_SUBMODULE_PATH" "$bootstrap_git"',
            "Python gitlink reconciliation with seed Git")
    require(python_bootstrap, '"$bootstrap_git" -C "$SOURCE_DIR" ls-tree HEAD',
            "Python gitlink inspection with seed Git")
    if "require_tool git" in python_bootstrap or "git -C " in python_bootstrap:
        raise SystemExit("error: bundled Python bootstrap still assumes PATH Git")
    require(updater, 'WHP_UPDATE_GIT=${WHP_GIT_SEED:-git}',
            "parent updater selects the same Git seed")
    require(host_tools, 'WHP_GIT_SEED_SELECTED:-0',
            "managed stages reuse selected Git seed")
    if '"$SEEDS_DIR/git.sh" --print-seed' in host_tools:
        raise SystemExit("error: Git seed must not be reselected after source update")
    if "| grep -q '^git version '" in adapter:
        raise SystemExit("error: early Git seed still depends on late grep")
    require(host_tools, "whp_prepare_bootstrap_zlib", "pre-Git zlib phase")
    require(host_tools, "git-remote-https", "HTTPS promotion guard")
    require(host_tools, "WHP_GIT_LOCAL", "local Git fallback")
    require(host_tools, 'GIT="$WHP_GIT_SEED"',
            "explicit validated-seed fallback for DTC")
    require(host_tools, 'if [ -z "${GIT:-}" ]; then',
            "caller Git override preservation")


    helper = (ROOT / "scripts/ensure-git.py").read_text(encoding="utf-8")
    require(helper, 'SUBMODULE_REL = pathlib.Path("toolchains/git")', "Git pin")
    require(helper, 'SHA1_REL = pathlib.Path("sha1collisiondetection")', "SHA-1 pin")
    require(helper, '"NO_CURL=YesPlease"', "local transport boundary")
    if '"NO_ICONV=YesPlease"' in helper:
        raise SystemExit(
            "error: managed Git must not combine Darwin PRECOMPOSE_UNICODE with NO_ICONV"
        )
    require(helper, "iconv_prefix", "Darwin iconv dependency")
    require(helper, '"DC_SHA1_SUBMODULE=YesPlease"', "collision-detection source")
    require(helper, 'os.environ.get("WHP_GIT_ZLIB_PREFIX", "")', "managed zlib input")
    require(helper, 'variables.append(f"ZLIB_PATH={zlib_dir}")', "Git zlib link path")
    require(helper, 'variables.append(f"ZLIB_LIB=', "exact static Git zlib archive")
    require(helper, 'f"ZLIB_ID={zlib_id}\\n"', "Git zlib cache identity")
    require(helper, "has_https_transport", "managed transport probe")
    require(helper, 'GIT_BOOTSTRAP_SCHEMA = "13"', "Git native environment cache invalidation")
    require(helper, 'sdkroot = select_macos_sdkroot()', "Git native SDK resolution")
    require(helper, 'os.environ["SDKROOT"] = sdkroot', "CC seed SDK handoff")
    require(helper, 'env["SDKROOT"] = sdkroot', "Git Make SDK handoff")
    require(helper, "whp_apple_check_sdkroot", "selected Xcode/CLT SDK guard")
    require(helper, "validate_build_compiler(cc, env, work)",
            "Git C compiler header, link and execution preflight")
    require(helper, '"#include <unistd.h>\\n"', "missing POSIX header regression")
    require(helper, 'f"SDKROOT={sdkroot}', "SDK in Git cache identity")

    ledger = (ROOT / "docs/devel/whp-dependency-ledger.rst").read_text(encoding="utf-8")
    require(ledger, "Git bootstrap boundary", "Git circularity section")
    require(ledger, "seed Git", "seed Git root")
    require(ledger, "Git -> checkout Git", "self-cycle warning")

    prepare = (ROOT / "scripts/whp-build/prepare-sources.bash").read_text(
        encoding="utf-8"
    )
    require(
        prepare,
        'whp_git_submodule_prepare "$SOURCE_DIR" "$whp_module" "${GIT:-git}"',
        "promoted Git for submodule ancestry",
    )
    sync_calls = [line for line in prepare.splitlines() if "submodule sync --" in line]
    if len(sync_calls) < 4 or any(
        '"${GIT:-git}" -C "$SOURCE_DIR" submodule sync --' not in line
        for line in sync_calls
    ):
        raise SystemExit("error: firmware source sync bypasses promoted Git")
    verify_git_cache_recovery()
    verify_curl_config_preflight()
    verify_darwin_architecture()
    verify_gettext_late_profile()
    verify_iconv_provider()
    verify_optional_system_iconv()
    print("WHP Git dependency policy: verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
