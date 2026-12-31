#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the native SDK handoff before GNU Make configures itself."""

from __future__ import annotations

import importlib.util
import os
import struct
import pathlib
import shutil
import shlex
import sys
import tempfile
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]
MODULE = ROOT / "scripts" / "ensure-make.py"


def main() -> int:
    spec = importlib.util.spec_from_file_location("whp_ensure_make", MODULE)
    if spec is None or spec.loader is None:
        raise SystemExit("cannot load GNU Make bootstrap")
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)

    cc = shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
    if not cc:
        raise SystemExit("a native C compiler is required for the Make SDK test")

    with tempfile.TemporaryDirectory(prefix="whp-make-sdk-test-") as root:
        tmp = pathlib.Path(root).resolve()
        developer = tmp / "Developer"
        sdk = developer / "SDKs" / "MacOSX15.0.sdk"
        fakebin = tmp / "bin"
        for header in ("stdio.h", "stdlib.h", "unistd.h", "sys/types.h",
                       "TargetConditionals.h"):
            path = sdk / "usr/include" / header
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()
        fakebin.mkdir()
        xcrun = fakebin / "xcrun"
        xcrun.write_text(
            '#!/bin/sh\n'
            'if [ "$1:$2:$3" = "--sdk:macosx:--show-sdk-path" ]; then\n'
            '  printf "%s\\n" "$TEST_MAKE_SDK"\n'
            'else exit 1; fi\n',
            encoding="utf-8",
        )
        xcrun.chmod(0o755)

        env = {
            "DEVELOPER_DIR": str(developer),
            "SDKROOT": str(sdk),
            "TEST_MAKE_SDK": str(sdk),
            "WHP_XCRUN_SEED": str(xcrun),
            "PATH": str(fakebin) + os.pathsep + os.environ["PATH"],
        }
        with mock.patch.object(helper.platform, "system", return_value="Darwin"):
            with mock.patch.dict(os.environ, env):
                assert helper.select_macos_sdkroot() == str(sdk)

                # No inherited SDKROOT: discover one through the same
                # selected Apple developer root, not an unrelated SDK.
                os.environ["SDKROOT"] = ""
                assert helper.select_macos_sdkroot() == str(sdk)

                # Explicit iOS SDKs and foreign developer roots fail closed.
                foreign = tmp / "unselected" / "MacOSX15.0.sdk"
                foreign.mkdir(parents=True)
                os.environ["SDKROOT"] = str(foreign)
                try:
                    helper.select_macos_sdkroot()
                except RuntimeError as exc:
                    assert "outside the selected Apple developer directory" in str(exc)
                else:
                    raise AssertionError("accepted an unselected Apple SDK")

                ios = developer / "SDKs" / "iPhoneOS18.0.sdk"
                ios.mkdir(parents=True)
                os.environ["SDKROOT"] = str(ios)
                try:
                    helper.select_macos_sdkroot()
                except RuntimeError as exc:
                    assert "not a native macOS SDK" in str(exc)
                else:
                    raise AssertionError("accepted a foreign-platform Apple SDK")

        with mock.patch.object(helper.platform, "system", return_value="Linux"):
            assert helper.select_macos_sdkroot() == ""

        with mock.patch.dict(os.environ, {"WHP_MACOS_ARCH": "arm64e",
                                         "MACOSX_DEPLOYMENT_TARGET": "15.0"}):
            arch, deployment, flags = helper.native_make_cflags(str(sdk), "-O2")
            assert (arch, deployment) == ("arm64e", "15.0")
            assert shlex.split(flags) == [
                "-arch", "arm64e", "-isysroot", str(sdk),
                "-mmacosx-version-min=15.0", "-O2"]
            arch, deployment, flags = helper.native_make_cflags("/SDK space", "-O2")
            assert shlex.split(flags) == [
                "-arch", "arm64e", "-mmacosx-version-min=15.0", "-O2"]
        assert helper.native_make_cflags("", "-O2") == ("", "", "-O2")

        # The consumer must use the promoted sed, not WHP_SED_SEED.
        root_sed = shutil.which("sed")
        assert root_sed
        selected_sed = tmp / "new-sed"
        selected_sed.symlink_to(root_sed)
        with mock.patch.dict(os.environ, {"WHP_SED_SEED": root_sed, "SED": str(selected_sed)}):
            assert helper.select_make_sed() == str(selected_sed)
        # A broken explicit active tool must not silently fall back.
        with mock.patch.dict(os.environ, {"WHP_SED_SEED": root_sed, "SED": "/missing-active-sed"}):
            try:
                helper.select_make_sed()
            except RuntimeError:
                pass
            else:
                raise AssertionError("accepted broken active sed")

        # Replacing a producer at the same path must change the cache key.
        sed_fixture = tmp / "sed-content"
        m4_fixture = tmp / "m4-content"
        sed_fixture.write_bytes(b"first-sed")
        m4_fixture.write_bytes(b"first-m4")
        with mock.patch.object(helper, "first_line", return_value="version"), \
             mock.patch.object(helper, "shell_identity", return_value="shell"):
            def marker():
                return helper.generation_marker_text(
                    "revision", "automake", "aclocal", "autoconf", "autom4te",
                    "autoheader", "autoreconf", str(sed_fixture), "autopoint",
                    "/bin/sh", "1.16.5", "2.72", "", str(m4_fixture))
            initial = marker()
            sed_fixture.write_bytes(b"second-sed")
            after_sed = marker()
            assert initial != after_sed
            m4_fixture.write_bytes(b"second-m4")
            assert after_sed != marker()

        # Thin executable subtype checks apply to managed Make, not the seed.
        binary = tmp / "fake-make"
        expected = [(2, 2, True), (0x80000002, 2, True),
                    (0, 2, False), (2, 1, False)]
        with mock.patch.object(helper, "gnu_make_usable", return_value=True):
            for subtype, kind, good in expected:
                binary.write_bytes(struct.pack("<IIII", 0xFEEDFACF,
                                               0x0100000C, subtype, kind))
                assert helper.managed_make_usable(binary, "arm64e") == good
                assert helper.managed_make_usable(binary, "")
        # The preflight must reject an executable that runs but is plain arm64.
        def wrong_link(command, **kwargs):
            output = pathlib.Path(command[command.index("-o") + 1])
            output.write_bytes(struct.pack("<IIII", 0xFEEDFACF, 0x0100000C, 0, 2))
            return ""
        with mock.patch.object(helper, "run_text", side_effect=wrong_link):
            try:
                helper.validate_configure_compiler(cc, {}, tmp, "arm64e")
            except RuntimeError as exc:
                assert "not a thin arm64e" in str(exc)
            else:
                raise AssertionError("accepted a plain arm64 link for ARM64e")

        # Exercise a native link+run with the environment that configure
        # receives, then prove a failed compiler is not silently accepted.
        native_env = os.environ.copy()
        native_env["SDKROOT"] = (
            helper.select_macos_sdkroot() if sys.platform == "darwin"
            else str(sdk)
        )
        helper.validate_configure_compiler(cc, native_env, tmp)
        # Check the same admitted native tools as GNU sed: the archive and
        # indexer must survive PATH changes and be used for the real preflight.
        providers = tmp / "native archive tools"
        providers.mkdir()
        log = tmp / "tool-calls"
        for name in ("ar", "ranlib", "ld"):
            actual = shutil.which(name)
            assert actual
            wrapper = providers / name
            wrapper.write_text("#!/bin/sh\nprintf '%s\\n' " + name + " >> " +
                               shlex.quote(str(log)) + "\nexec " +
                               shlex.quote(actual) + ' "$@"\n')
            wrapper.chmod(0o755)
        admitted = dict(os.environ, AR="foreign", RANLIB="foreign", LD="foreign",
                        AR_FOR_BUILD=str(providers / "ar"),
                        RANLIB_FOR_BUILD=str(providers / "ranlib"),
                        LD_FOR_BUILD=str(providers / "ld"),
                        WHP_ARCHIVE_ROOT_AR=str(providers / "ar"),
                        WHP_ARCHIVE_ROOT_RANLIB=str(providers / "ranlib"))
        for key in ("WHP_NATIVE_BINUTILS_EARLY", "WHP_NATIVE_BINUTILS_ADMITTED"):
            admitted.pop(key, None)
        env = helper.make_bootstrap_environment(admitted)
        assert env["AR"] == admitted["AR_FOR_BUILD"]
        assert env["RANLIB"] == admitted["RANLIB_FOR_BUILD"]
        assert env["LD"] == admitted["LD_FOR_BUILD"]
        identity = helper.host_linker_identity(env)
        with (providers / "ar").open("a") as stream:
            stream.write("# replaced archive provider\n")
        assert helper.host_linker_identity(env) != identity
        env["LDFLAGS"] = helper.host_linker_flag(env, tmp / "link-bridge", "GNU Make")
        helper.validate_configure_compiler(cc, env, tmp)
        assert {"ar", "ranlib", "ld"} <= set(log.read_text().splitlines())
        env["AR"] = shutil.which("true")
        try:
            helper.validate_configure_compiler(cc, env, tmp)
        except RuntimeError:
            pass
        else:
            raise AssertionError("accepted an archive program that produced no archive")

        invalid_cc = shutil.which("false")
        if invalid_cc:
            try:
                helper.validate_configure_compiler(invalid_cc, native_env, tmp)
            except RuntimeError as exc:
                assert "configure host compiler cannot link/run" in str(exc)
                assert "SDKROOT=" in str(exc)
            else:
                raise AssertionError("accepted a compiler that cannot link")

    print("GNU Make SDK selection and configure compiler preflight: verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
