#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise slice-specific and relocatable Darwin libiconv linkage."""
import os
from pathlib import Path
import platform
import subprocess
import sys
import tempfile
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bootstrap_iconv as iconv


def fake_tools(lib, binary, available, install_name, paths, deps=None):
    """Return tool output for the actual requested architecture only."""
    def output(tool, args):
        if tool == "lipo":
            assert args == ["-archs", lib]
            return available
        assert tool == "otool"
        arg_arch, arch, flag, path = args
        assert arg_arch == "-arch"
        if flag == "-D":
            assert path == lib
            assert arch == ("arm64e" if "arm64e" in available.split() else "arm64")
            return f"{lib}:\n{install_name}\n"
        assert path == binary and arch == "arm64e"
        if flag == "-L":
            return f"{binary}:\n    {deps or install_name} (compatibility version 2.0.0, current version 2.1.0)\n"
        assert flag == "-l"
        return "\n".join(f"Load command {i}\n  cmd LC_RPATH\n  cmdsize 40\n  path {p} (offset 12)"
                         for i, p in enumerate(paths))
    return mock.patch.object(iconv, "_tool_output", side_effect=output)


with tempfile.TemporaryDirectory(prefix="whp-iconv-slices-") as tmp:
    path = Path(tmp)
    prefix = path / "selected"
    lib = prefix / "lib/libiconv.2.dylib"
    lib.parent.mkdir(parents=True)
    (prefix / "include").mkdir()
    (prefix / "include/iconv.h").write_text("header")
    lib.write_bytes(b"library")
    binary = path / "bin/git"
    binary.parent.mkdir()
    binary.touch()
    shadow = path / "shadow"
    shadow.mkdir()
    (shadow / lib.name).write_bytes(b"wrong library")
    assert iconv.library(str(prefix)) == lib
    with (mock.patch.dict(os.environ, {"WHP_ICONV_PREFIX": str(prefix)}, clear=True),
          mock.patch.object(iconv.platform, "system", return_value="Darwin")):
        selected, digest = iconv.provider()
        assert selected == str(prefix) and len(digest) == 64
    for slices in ("arm64 arm64e x86_64", "arm64 x86_64"):
        with fake_tools(lib, binary, slices, "@rpath/" + lib.name, [lib.parent]):
            assert iconv.provider_rpath_flags(str(prefix), "arm64e") == [
                "-Xlinker", "-rpath", "-Xlinker", str(lib.parent)]
            assert iconv.links_provider(binary, str(prefix), "arm64e")
    with fake_tools(lib, binary, "arm64e x86_64", "@rpath/" + lib.name,
                    [path / "missing", lib.parent]):
        assert iconv.links_provider(binary, str(prefix), "arm64e")
    with fake_tools(lib, binary, "arm64e", "@rpath/" + lib.name, [shadow, lib.parent]):
        assert not iconv.links_provider(binary, str(prefix), "arm64e")
    with fake_tools(lib, binary, "arm64e", "@rpath/" + lib.name,
                    ["@loader_path/../selected/lib"]):
        assert iconv.links_provider(binary, str(prefix), "arm64e")
    with fake_tools(lib, binary, "arm64e", "@loader_path/../selected/lib/" + lib.name, []):
        assert iconv.links_provider(binary, str(prefix), "arm64e")
    alias = path / "alias"
    alias.symlink_to(lib)
    with fake_tools(lib, binary, "arm64e", str(alias), []):
        assert iconv.links_provider(binary, str(prefix), "arm64e")
    with fake_tools(lib, binary, "arm64e", str(lib), [], deps=str(shadow / lib.name)):
        assert not iconv.links_provider(binary, str(prefix), "arm64e")
    with fake_tools(lib, binary, "x86_64", str(lib), []):
        try:
            iconv.links_provider(binary, str(prefix), "arm64e")
        except RuntimeError as exc:
            assert "architecture arm64e unavailable" in str(exc)
        else:
            raise AssertionError("x86-only dylib accepted for arm64e")
    intl = path / "gettext/libintl.dylib"
    intl.parent.mkdir()
    intl.touch()
    with (mock.patch.object(iconv, "_install_names", return_value={"@rpath/" + lib.name}),
          mock.patch.object(iconv, "_dependencies", return_value={"@rpath/" + lib.name}),
          mock.patch.object(iconv, "_rpaths", side_effect=lambda image, arch: (
              [str(lib.parent)] if image == binary else []))):
        assert not iconv.links_provider(intl, str(prefix), "arm64e")
        assert iconv.links_provider(intl, str(prefix), "arm64e", executable=binary)
    print("Versioned-only, universal and arm64e slice, rpath and shadowing checks passed")

    if platform.system() == "Darwin":
        arch = platform.machine()
        arch = "arm64" if arch == "aarch64" else arch
        lib_source, main = path / "lib.c", path / "main.c"
        lib_source.write_text("int whp_iconv_fixture(void) { return 42; }\n")
        main.write_text("int whp_iconv_fixture(void); int main(void) { return whp_iconv_fixture() != 42; }\n")
        flags = ["-arch", arch]
        subprocess.run(["cc", *flags, "-dynamiclib", str(lib_source),
                        "-Wl,-install_name,@rpath/" + lib.name, "-o", str(lib)], check=True)
        rpath = iconv.provider_rpath_flags(str(prefix), arch)
        subprocess.run(["cc", *flags, str(main), str(lib), *rpath,
                        "-o", str(binary)], check=True)
        assert iconv.links_provider(binary, str(prefix), arch)
        subprocess.run([str(binary)], check=True)
        print(f"Actual {arch} relocatable versioned dylib linked and ran")
        if arch == "arm64":
            # Inspect real distinct slices. Do not imply the runner enables
            # execution of arbitrary arm64e programs.
            arm = path / "arm64.dylib"
            e = path / "arm64e.dylib"
            lib.rename(arm)
            subprocess.run(["cc", "-arch", "arm64e", "-dynamiclib", str(lib_source),
                            "-Wl,-install_name," + str(lib), "-o", str(e)], check=True)
            subprocess.run(["lipo", "-create", str(arm), str(e), "-output", str(lib)], check=True)
            subprocess.run(["cc", "-arch", "arm64e", str(main), str(lib),
                            "-o", str(binary)], check=True)
            assert iconv.links_provider(binary, str(prefix), "arm64e")
            print("Actual arm64e consumer selected its own universal-library slice (not executed)")
