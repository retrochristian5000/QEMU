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
    path = Path(tmp).resolve()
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

    # Real compiler/linker reproduction: GNU's header remaps iconv to
    # libiconv, while the SDK-style library only exports iconv. A foreign
    # header before the selected directory causes an undefined symbol.
    source = path / "symbols.c"
    source.write_text("#include <iconv.h>\nint main(void) { return iconv() != 42; }\n")
    for family, other in (("iconv", "libiconv"), ("libiconv", "iconv")):
        selected_header = path / family / "iconv.h"
        wrong_header = path / other / "iconv.h"
        for symbol, header in ((family, selected_header), (other, wrong_header)):
            header.parent.mkdir(exist_ok=True)
            header.write_text(f"int {symbol}(void);\n#define iconv {symbol}\n")
        implementation = path / "implementation.c"
        implementation.write_text(f"int {family}(void) {{ return 42; }}\n")
        obj = path / "implementation.o"
        subprocess.run(["cc", "-c", str(implementation), "-o", str(obj)], check=True)
        wrong = ["-I" + str(wrong_header.parent), "-I" + str(selected_header.parent)]
        wrong_obj = path / "wrong.o"
        subprocess.run(["cc", *wrong, "-c", str(source), "-o", str(wrong_obj)], check=True)
        undefined = subprocess.check_output(["nm", "-u", str(wrong_obj)], text=True)
        assert any(line.split()[-1] in (other, "_" + other)
                   for line in undefined.splitlines() if line.split()), undefined
        # libc may provide iconv, so the reverse mismatch can silently
        # link with a different provider. Do not execute the wrong ABI.
        if platform.system() != "Darwin" and family == "iconv":
            result = subprocess.run(["cc", *wrong, str(source), str(obj), "-o", str(binary)],
                                    capture_output=True, text=True)
            assert result.returncode != 0 and other in result.stderr, result.stderr
        include = iconv.iconv_header_directory(selected_header, path / (family + "-binding"))
        assert iconv.iconv_header_directory(selected_header, include) == include
        subprocess.run(["cc", "-I" + str(include), *wrong, str(source), str(obj),
                        "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
    sdk = path / "sdk"
    header = sdk / "usr/include/iconv.h"
    stub = sdk / "usr/lib/libiconv.2.tbd"
    header.parent.mkdir(parents=True)
    stub.parent.mkdir(parents=True)
    header.touch()
    stub.touch()
    assert iconv.system_iconv_inputs(str(sdk)) == (header, stub)
    original = iconv.system_iconv_identity(str(sdk))
    stub.write_text("updated SDK exports")
    assert iconv.system_iconv_identity(str(sdk)) != original
    stub.unlink()
    try:
        iconv.system_iconv_inputs(str(sdk))
    except RuntimeError as exc:
        assert "linker input missing" in str(exc)
    else:
        raise AssertionError("missing SDK stub accepted")
    print("Real object symbol mismatches detected; both bound headers link and run")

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

        sdk = subprocess.check_output(["xcrun", "--sdk", "macosx", "--show-sdk-path"],
                                      text=True).strip()
        header, stub = iconv.system_iconv_inputs(sdk)
        include = iconv.iconv_header_directory(header, path / "native-sdk-include")
        poison = path / "foreign"
        poison.mkdir()
        (poison / "iconv.h").write_text("#error wrong GNU iconv header selected\n")
        (poison / "libiconv.dylib").write_text("not the SDK stub\n")
        source.write_text(iconv.SYSTEM_PROBE)
        for selected_arch in ([arch, "arm64e"] if arch == "arm64" else [arch]):
            subprocess.run(["cc", "-arch", selected_arch, "-isysroot", sdk,
                            "-I" + str(include), "-I" + str(poison), str(source),
                            "-L" + str(poison), str(stub), "-o", str(binary)], check=True)
            assert iconv._slice(binary, selected_arch) == selected_arch
            assert iconv.links_system_provider(binary, selected_arch)
            print(subprocess.check_output(["nm", "-u", str(binary)], text=True))
            if selected_arch == arch:
                subprocess.run([str(binary)], check=True)
            print(f"Actual SDK iconv symbols linked for {selected_arch}; foreign paths excluded")
