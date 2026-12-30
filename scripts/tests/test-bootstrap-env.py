#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Regression test for target-environment bleed and bootstrap cache inputs."""

from __future__ import annotations

import importlib.util
import pathlib
import stat
import tempfile
from unittest import mock

ROOT = pathlib.Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location(
    "whp_bootstrap_env", ROOT / "scripts/bootstrap_env.py"
)
assert spec is not None and spec.loader is not None
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)

# Validate the actual shell before permitting it to parse configure scripts.
# A custom executable path is one argument, even with spaces.
import os
import shutil
import subprocess

with tempfile.TemporaryDirectory(prefix="whp config shell ") as td:
    root = pathlib.Path(td)
    hook = root / "startup"
    hook.write_text("exit 79\n")
    selected = root / "selected shell"
    selected.write_text(
        '#!/bin/bash\n'
        '[ -z "${BASH_ENV:-}${ENV:-}${ZDOTDIR:-}${POSIXLY_CORRECT:-}" ] || exit 88\n'
        'exec /bin/sh "$@"\n')
    selected.chmod(0o755)
    bad = root / "version-only"
    bad.write_text("#!/bin/sh\nexit 0\n")
    bad.chmod(0o755)
    source = dict(os.environ, WHP_BUILD_BASH=str(selected),
                  CONFIG_SHELL=str(bad), SHELL=str(bad),
                  BASH_ENV=str(hook), ENV=str(hook), ZDOTDIR=str(root),
                  POSIXLY_CORRECT="1", SHELLOPTS="posix", BASHOPTS="extglob")
    assert module.select_host_config_shell(source) == str(selected)
    clean = module.clean_host_environment(source)
    module.bind_host_config_shell(clean, str(selected))
    assert clean["CONFIG_SHELL"] == clean["SHELL"] == str(selected)
    assert not {"BASH_ENV", "ENV", "ZDOTDIR", "SHELLOPTS", "BASHOPTS",
                "POSIXLY_CORRECT"} & set(clean)
    # Real script invocation through the returned interpreter.
    fixture = root / "configure"
    fixture.write_text('words="one two"; set -- $words; test "$#" = 2\n')
    subprocess.run([str(selected), str(fixture)], env=clean, check=True)
    for key in ("WHP_BUILD_BASH", "CONFIG_SHELL"):
        for invalid in (str(bad), str(root / "missing"), "sh -x"):
            try:
                module.select_host_config_shell({"PATH": os.defpath, key: invalid})
            except RuntimeError as exc:
                assert key in str(exc)
            else:
                raise AssertionError("invalid explicit shell silently fell back")
    # Automatic lookup must not let /bin/sh or the first broken executable
    # hide the newer compatible shell deliberately placed on PATH.
    first, second = root / "old tools", root / "new tools"
    first.mkdir()
    second.mkdir()
    for directory, program in ((first, bad), (second, selected)):
        (directory / "bash").symlink_to(program)
    source = {"PATH": os.pathsep.join(map(str, (first, second))),
              "WHP_HOST_OS": "macos", "SHELL": str(bad)}
    # The fixture selected shell invokes /bin/sh explicitly; it works even
    # with a PATH that contains no other system executables.
    assert module.select_host_config_shell(source) == str(second / "bash")
    # Explicit bare override must still name the first PATH entry.
    try:
        module.select_host_config_shell(dict(source, CONFIG_SHELL="bash"))
    except RuntimeError:
        pass
    else:
        raise AssertionError("invalid explicit named shell fell back")
    # With no eligible PATH shell, system sh is an independent fallback.
    assert module.select_host_config_shell({"PATH": str(root / "absent"),
                                            "SHELL": str(bad)}) == "/bin/sh"
    zsh = shutil.which("zsh")
    if zsh:
        try:
            module.select_host_config_shell({"PATH": os.defpath,
                                             "CONFIG_SHELL": zsh})
        except RuntimeError:
            pass
        else:
            raise AssertionError("native Zsh accepted without POSIX emulation")
        wrapper = root / "zsh wrapper"
        wrapper.write_text(f'#!/bin/sh\nexec "{zsh}" --emulate sh -f "$@"\n')
        wrapper.chmod(0o755)
        assert module.select_host_config_shell(
            {"PATH": os.defpath, "CONFIG_SHELL": str(wrapper)}) == str(wrapper)

poison = {
    "PATH": "/usr/bin:/bin", "SDKROOT": "/selected/MacOSX.sdk",
    "DEVELOPER_DIR": "/selected/Developer", "CC_FOR_BUILD": "/selected/clang",
    "WHP_GREP_SEED": "/usr/bin/grep", "WHP_SED_SEED": "/usr/bin/sed",
    "WHP_HOST_OS": "macos", "WHP_HOST_ARCH": "arm64",
    "CC": "/target/cc", "CFLAGS": "-fdeliberately-invalid",
    "LDFLAGS": "-Wl,--bad", "MAKEFLAGS": "--bad",
    "MAKEOVERRIDES": "CC=/target/cc", "CONFIG_SITE": "/target/site",
    "ACLOCAL_PATH": "/target/m4", "PKG_CONFIG_SYSROOT_DIR": "/target/sysroot",
    "M4PATH": "/foreign/m4", "AC_MACRODIR": "/foreign/autoconf",
    "autom4te_perllibdir": "/foreign/autom4te/perl",
    "trailer_m4": "/foreign/trailer.m4", "AUTOM4TE_NO_FATAL": "",
    "AUTOMAKE_UNINSTALLED": "", "AUTOMAKE_LIBDIR": "/foreign/automake",
    "ACLOCAL_AUTOMAKE_DIR": "/foreign/aclocal",
    "LD_LIBRARY_PATH": "/target/lib", "DYLD_INSERT_LIBRARIES": "/target/lib",
    "ASAN_OPTIONS": "detect_leaks=0", "ac_cv_func_malloc_0_nonnull": "yes",
    "gl_cv_func_test": "poison", "make_cv_jobserver": "bad",
    "lt_cv_sys_max_cmd_len": "1",
    "HOST_CC": "/target/cc", "HOST_CFLAGS": "-I/target/headers",
    "HOST_CPPFLAGS": "-DWRONG=1", "HOSTCFLAGS": "-I/legacy/headers",
    "CFLAGS_FOR_BUILD": "-I/untrusted/host",
    "PERL5LIB": "/other/perl/lib", "PERLLIB": "/other/legacy/lib",
    "PERL5OPT": "-MUntrustedModule", "PERL5DB": "/other/db.pl",
    "PERL_LOCAL_LIB_ROOT": "/other/local",
    "PERL_MM_OPT": "INSTALL_BASE=/other/local",
    "PERL_MB_OPT": "--install_base /other/local",
    "CCC_OVERRIDE_OPTIONS": "^--target=powerpc-unknown-linux-gnu",
    "TARGET": "powerpc", "TARGET_TRIPLE": "powerpc-apple-darwin9",
    "TARGET_ARCH": "powerpc", "TARGET_CC": "/cross/cc",
    "CC_FOR_TARGET": "/cross/cc", "AR_FOR_TARGET": "/cross/ar",
    "CMAKE_TOOLCHAIN_FILE": "/foreign/target.cmake",
    "CMAKE_CXX_COMPILER_TARGET": "powerpc-apple-darwin9",
    "CMAKE_OSX_ARCHITECTURES": "ppc",
    "AR_FLAGS": "rcT", "LIBTOOLIZE_OPTIONS": "--force",
    "_lt_pkgdatadir": "/foreign/libtool",
    "LT_SYS_LIBRARY_PATH": "/foreign/runtime/lib",
    "LT_MULTI_MODULE": "yes", "LT_CYGPATH": "/foreign/cygpath",
    "LTCC": "/foreign/cc", "LTCFLAGS": "-arch ppc",
    "LT_OBJDIR": "/foreign/objects", "_lt_private_test": "foreign",
    "CC_LD": "/cross/ld", "CXX_LD": "/cross/ld",
    "OBJC_LD": "/cross/ld", "OBJCXX_LD": "/cross/ld", "FC_LD": "/cross/ld",
    "ARCHFLAGS": "-arch ppc", "ASFLAGS": "-m32", "ASMFLAGS": "-m32",
    "CROSS_COMPILE": "powerpc-",
    "CMAKE_OBJC_COMPILER_TARGET": "powerpc-apple-darwin9",
    "CMAKE_OBJCXX_COMPILER_TARGET": "powerpc-apple-darwin9",
    "CMAKE_ASM_COMPILER_EXTERNAL_TOOLCHAIN": "/cross",
    "CMAKE_APPLE_SILICON_PROCESSOR": "arm64",
    "CMAKE_LIBRARY_PATH": "/cross/lib", "CMAKE_INCLUDE_PATH": "/cross/include",
    "CARGO_BUILD_TARGET": "powerpc-apple-darwin9",
    "CARGO_TARGET_POWERPC_APPLE_DARWIN9_LINKER": "/cross/ld",
    "IPHONEOS_DEPLOYMENT_TARGET": "14.0",
    "PLATFORM_NAME": "iphoneos", "SDK_NAME": "iPhoneOS.sdk",
}
env = module.clean_host_environment(poison)
for key in ("PATH", "SDKROOT", "DEVELOPER_DIR", "CC_FOR_BUILD",
            "WHP_GREP_SEED", "WHP_SED_SEED", "WHP_HOST_OS", "WHP_HOST_ARCH"):
    assert env[key] == poison[key], key
for key in poison:
    if key not in ("PATH", "SDKROOT", "DEVELOPER_DIR", "CC_FOR_BUILD",
                   "WHP_GREP_SEED", "WHP_SED_SEED", "WHP_HOST_OS", "WHP_HOST_ARCH"):
        assert key not in env, key
assert poison["CC"] == "/target/cc"
# Some Autotools overrides are presence-sensitive, including empty values.
macro_overrides = (
    "M4PATH", "AC_MACRODIR", "autom4te_perllibdir", "trailer_m4",
    "AUTOM4TE_NO_FATAL", "AUTOMAKE_UNINSTALLED", "AUTOMAKE_LIBDIR",
    "ACLOCAL_AUTOMAKE_DIR",
)
explicit = {
    "PATH": "/native/bin:/usr/bin:/bin", "HOME": "/native/home",
    "WHP_M4_SEED": "/native/m4", "WHP_ACLOCAL_SEED": "/native/aclocal",
    "WHP_AUTOMAKE_SEED": "/native/automake",
    "BUILD_SEEDS_DIR": "/native/seeds",
    "PKG_CONFIG_FOR_BUILD": "/native/pkg-config",
    "ACLOCAL_CUSTOM_SETTING": "unrelated",
}
for value in ("", "/foreign/tool-data"):
    source = {**explicit, **dict.fromkeys(macro_overrides, value)}
    original = source.copy()
    assert module.clean_host_environment(source) == explicit
    assert source == original
assert module.clean_host_environment({
    "WHP_LIBTOOL_SEED": "/native/libtool",
    "WHP_LIBTOOLIZE_SEED": "/native/libtoolize",
    "LIBTOOLISH": "unrelated",
}) == {
    "WHP_LIBTOOL_SEED": "/native/libtool",
    "WHP_LIBTOOLIZE_SEED": "/native/libtoolize",
    "LIBTOOLISH": "unrelated",
}

with tempfile.TemporaryDirectory(prefix="whp-bootstrap-env-") as td:
    base = pathlib.Path(td)
    cc = base / "native-cc"
    cc.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
    cc.chmod(cc.stat().st_mode | stat.S_IXUSR)
    (base / "seeds").mkdir()
    adapter = base / "seeds" / "cc.sh"
    adapter.write_text(
        "#!/bin/sh\nprintf '%s\\n' '" + str(cc) + "'\n",
        encoding="utf-8",
    )
    adapter.chmod(adapter.stat().st_mode | stat.S_IXUSR)
    assert module.select_native_cc(base) == str(cc)
    adapter.write_text("#!/bin/sh\nprintf 'invalid\\n'\n", encoding="utf-8")
    try:
        module.select_native_cc(base)
    except RuntimeError as exc:
        assert "valid native bootstrap compiler" in str(exc)
    else:
        raise AssertionError("accepted invalid CC seed")

# A Darwin bootstrap must validate SDKROOT through the same selected
# Xcode/CLT helper; never assume cc.sh's test SDK is inherited by configure.
with tempfile.TemporaryDirectory(prefix="whp-bootstrap-sdk-") as td:
    base = pathlib.Path(td).resolve()
    helper = base / "scripts/whp-build/macos-developer-tools.sh"
    helper.parent.mkdir(parents=True)
    sdk = base / "MacOSX.sdk"
    sdk.mkdir()
    # The shared SDK validator requires real header paths, not just a
    # MacOSX.sdk directory. Keep this fixture aligned with shell probes.
    for header in ("stdio.h", "stdlib.h", "unistd.h",
                   "sys/types.h", "TargetConditionals.h"):
        target = sdk / "usr/include" / header
        target.parent.mkdir(parents=True, exist_ok=True)
        target.touch()
    helper.write_bytes(
        (ROOT / "scripts/whp-build/macos-developer-tools.sh").read_bytes()
    )
    xcrun = base / "xcrun"
    xcrun.write_text(
        '#!/bin/sh\nprintf "%s\\n" "$TEST_NATIVE_SDK"\n',
        encoding="utf-8",
    )
    xcrun.chmod(0o755)
    with mock.patch.object(module.platform, "system", return_value="Darwin"):
        with mock.patch.dict(
            module.os.environ,
            {
                "DEVELOPER_DIR": str(base),
                "PATH": str(base) + module.os.pathsep + module.os.environ["PATH"],
                "SDKROOT": str(sdk),
                "TEST_NATIVE_SDK": str(sdk),
            },
        ):
            assert module.select_native_sdk(base) == str(sdk)
            (sdk / "usr/include/unistd.h").unlink()
            try:
                module.select_native_sdk(base)
            except RuntimeError as exc:
                assert "unistd.h" in str(exc)
            else:
                raise AssertionError("accepted SDK with missing POSIX header")
            (sdk / "usr/include/unistd.h").touch()
            module.os.environ["SDKROOT"] = ""
            assert module.select_native_sdk(base) == str(sdk)
            module.os.environ["SDKROOT"] = str(base / "missing")
            try:
                module.select_native_sdk(base)
            except RuntimeError as exc:
                assert "selected macOS SDK" in str(exc)
            else:
                raise AssertionError("accepted nonexistent Darwin SDK")
    with mock.patch.object(module.platform, "system", return_value="Linux"):
        assert module.select_native_sdk(base) == ""

for filename in ("ensure-automake.py", "ensure-autoconf.py", "ensure-git.py"):
    source = (ROOT / "scripts" / filename).read_text(encoding="utf-8")
    assert "clean_host_environment(os.environ)" in source, filename
    assert 'env["CC"] = cc' in source, filename
    assert 'env["MAKE"] = make' in source, filename
for filename in ("ensure-automake.py", "ensure-autoconf.py"):
    source = (ROOT / "scripts" / filename).read_text(encoding="utf-8")
    assert "cc = select_native_cc(ROOT)" in source, filename
    assert "sdkroot = select_native_sdk(ROOT)" in source, filename
    assert 'os.environ["SDKROOT"] = sdkroot' in source, filename
    assert 'f"CONFIG_SHELL={config_shell}' in source, filename
    assert 'f"CC_FOR_BUILD={cc}' in source, filename
# Cache reuse must be sensitive to the actual native producer identity.
# Check both marker implementations rather than only searching their sources.
with mock.patch.dict(module.os.environ, {
    "SDKROOT": "/first/MacOSX.sdk",
    "MACOSX_DEPLOYMENT_TARGET": "15.0",
}):
    def helper(name):
        path = ROOT / "scripts" / name
        info = importlib.util.spec_from_file_location(name.replace("-", "_"), path)
        assert info is not None and info.loader is not None
        loaded = importlib.util.module_from_spec(info)
        info.loader.exec_module(loaded)
        return loaded

    automake = helper("ensure-automake.py")
    with (
        mock.patch.object(automake, "first_line", return_value="version"),
        mock.patch.object(automake, "perl_runtime_identity", return_value="archname=test"),
        mock.patch.object(automake, "tolerant_identity", return_value="seed"),
    ):
        args = ("revision", "seed", "perl", "autoconf", "autom4te",
                "make", "makeinfo", "/native/m4")
        first = automake.marker_text(*args, "/native/cc", "/bin/sh")
        assert "MAKEINFO=makeinfo:" in first
        assert "BUILD_DOCS=1\n" in first
        lean = automake.marker_text(*args[:-2], None, "/native/m4", "/native/cc", "/bin/sh")
        assert "BUILD_DOCS=0\nMAKEINFO=disabled\n" in lean
        assert lean != first
        assert "M4_PATH=/native/m4" in first
        assert "CC_FOR_BUILD=/native/cc" in first
        assert "SDKROOT=/first/MacOSX.sdk" in first
        assert automake.marker_text(*args, "/other/cc", "/bin/sh") != first
        # The documentation producer matters only when enabled.
        assert automake.marker_text(
            *args[:-2], "/other/makeinfo", "/native/m4", "/native/cc", "/bin/sh"
        ) != first
        # The GNU M4 producer is equally part of the cache identity.
        assert automake.marker_text(
            *args[:-1], "/other/m4", "/native/cc", "/bin/sh"
        ) != first
        assert automake.marker_text(*args, "/native/cc", "/other/sh") != first
        module.os.environ["SDKROOT"] = "/second/MacOSX.sdk"
        assert automake.marker_text(*args, "/native/cc", "/bin/sh") != first

    module.os.environ["SDKROOT"] = "/first/MacOSX.sdk"
    autoconf = helper("ensure-autoconf.py")
    with (
        mock.patch.object(autoconf, "first_line", return_value="version"),
        mock.patch.object(autoconf, "gnu_m4_version", return_value="GNU M4"),
    ):
        args = (
            "revision", "automake", "aclocal", "m4", "perl", "make",
            "seed", "/seed/awk", "/seed/grep", "/seed/ln",
        )
        first = autoconf.marker_text(*args, "/native/cc", "/bin/sh")
        assert "AWK=/seed/awk" in first
        assert "GREP=/seed/grep" in first
        assert "LN=/seed/ln" in first
        assert autoconf.marker_text(
            *args[:-3], "/managed/gawk", "/seed/grep", "/seed/ln",
            "/native/cc", "/bin/sh"
        ) != first
        assert autoconf.marker_text(
            *args[:-2], "/other/grep", "/seed/ln",
            "/native/cc", "/bin/sh"
        ) != first
        assert autoconf.marker_text(
            *args[:-1], "/other/ln", "/native/cc", "/bin/sh"
        ) != first
        assert "CC_FOR_BUILD=/native/cc" in first
        assert "SDKROOT=/first/MacOSX.sdk" in first
        assert autoconf.marker_text(*args, "/other/cc", "/bin/sh") != first
        assert autoconf.marker_text(*args, "/native/cc", "/other/sh") != first
        module.os.environ["SDKROOT"] = "/second/MacOSX.sdk"
        assert autoconf.marker_text(*args, "/native/cc", "/bin/sh") != first


# Common flags are deliberately narrow; repository flags never bleed into
# another submodule. A rejected compiler option must not break a valid build.
with tempfile.TemporaryDirectory(prefix="whp-bootstrap-flags-") as td:
    base = pathlib.Path(td)
    cc = base / "fake-native-cc"
    cc.write_text(
        "#!/bin/sh\n"
        "output=\n"
        "previous=\n"
        "syntax_only=0\n"
        "no_output=0\n"
        "for arg do\n"
        "    if [ \"$previous\" = -o ]; then\n"
        "        output=$arg; previous=; continue\n"
        "    fi\n"
        "    case \"$arg\" in\n"
        "        -o) previous=-o ;;\n"
        "        -fwhp-unsupported) exit 1 ;;\n"
        "        -fsyntax-only) syntax_only=1 ;;\n"
        "        -Wl,-z,now) no_output=1 ;;\n"
        "    esac\n"
        "done\n"
        "[ \"$syntax_only\" = 1 ] && exit 0\n"
        "[ \"$no_output\" = 1 ] && exit 0\n"
        "[ -n \"$output\" ] || exit 1\n"
        "printf '#!/bin/sh\\nexit 0\\n' > \"$output\"\n"
        "chmod +x \"$output\"\n"
        "exit 0\n",
        encoding="utf-8",
    )
    cc.chmod(cc.stat().st_mode | stat.S_IXUSR)
    source = {
        "PATH": "/usr/bin:/bin",
        "CFLAGS": "-fpoison-target",
        "WHP_BOOTSTRAP_COMMON_CFLAGS":
            "-O2 -g -pipe -march=native -flto -fsanitize=address",
        "WHP_BOOTSTRAP_AUTOMAKE_CFLAGS":
            "-Wextra -fwhp-unsupported -DPROJECT_AUTOMAKE=1",
        "WHP_BOOTSTRAP_GIT_CFLAGS": "-fno-omit-frame-pointer",
    }
    assert module.select_bootstrap_cflags("automake", str(cc), source) == (
        "-O2 -g -pipe -Wextra -DPROJECT_AUTOMAKE=1"
    )
    assert module.select_bootstrap_cflags("git", str(cc), source) == (
        "-O2 -g -pipe -fno-omit-frame-pointer"
    )
    assert module.select_bootstrap_cflags("sed", str(cc), source) == "-O2 -g -pipe"
    assert module.select_bootstrap_cflags("make", str(cc), {
        "CFLAGS": "-O3 -flto"
    }) == ""
    try:
        module.select_bootstrap_cflags("make", str(cc), {
            "WHP_BOOTSTRAP_COMMON_CFLAGS": "'unterminated"
        })
    except ValueError as exc:
        assert "invalid quoting" in str(exc)
    else:
        raise AssertionError("accepted malformed common flags")
    for bad in ("-target", "--sysroot=/sdk", "-isysroot",
                "-flto=thin", "-fsanitize=address", "-march=native",
                "-fsyntax-only", "-fexperimental-library",
                "-fexperimental-relative-c++-abi-vtables",
                "-fno-experimental-new-constant-interpreter",
                "-fexperimental-openacc-macro-override=202511",
                "-fexperimental-isel", "-fno-experimental-isel",
                "-fglobal-isel", "-fno-global-isel",
                "-fexperimental-modules-reduced-bmi",
                "-fmodules-reduced-bmi", "-fno-modules-reduced-bmi",
                "-fno-ptrauth-calls", "-fptrauth-calls",
                "-fno-ptrauth-intrinsics", "-fno-ptrauth-returns"):
        assert module.select_bootstrap_cflags("git", str(cc), {
            "WHP_BOOTSTRAP_GIT_CFLAGS": bad,
        }) == "", bad


    # Inherited LDFLAGS never reach native dependencies. Linker hardening is
    # admitted only from its own lane after a linked *runnable* smoke test.
    link_source = {
        "PATH": "/usr/bin:/bin",
        "LDFLAGS": "-Wl,-rpath,/untrusted -flto -static",
        "WHP_BOOTSTRAP_COMMON_LDFLAGS":
            "-pthread -Wl,-z,relro -flto -Wl,-rpath,/untrusted",
        "WHP_BOOTSTRAP_AUTOMAKE_LDFLAGS":
            "-Wl,-z,now -Wl,-dead_strip",
        "WHP_BOOTSTRAP_GIT_LDFLAGS": "-Wl,-z,noexecstack",
    }
    assert module.select_bootstrap_ldflags(
        "automake", str(cc), link_source, cflags="-O2"
    ) == "-pthread -Wl,-z,relro -Wl,-dead_strip"
    assert module.select_bootstrap_ldflags(
        "git", str(cc), link_source
    ) == "-pthread -Wl,-z,relro -Wl,-z,noexecstack"
    assert module.select_bootstrap_ldflags(
        "sed", str(cc), link_source
    ) == "-pthread -Wl,-z,relro"
    assert module.select_bootstrap_ldflags("make", str(cc), {
        "LDFLAGS": "-Wl,-z,now"
    }) == ""
    for forbidden in (
        "-static", "-shared", "-flto=thin", "-fsanitize=address",
        "-arch", "-target", "--sysroot=/x", "-L/tmp", "-lcrypto",
        "-Wl,-rpath,/tmp", "-Wl,-z,execstack", "-fuse-ld=lld",
        "-Wl,-z,now",
    ):
        # Last flag is whitelisted locally but our fake compiler deliberately
        # returns success without creating an executable; it must be rejected.
        assert module.select_bootstrap_ldflags("git", str(cc), {
            "WHP_BOOTSTRAP_GIT_LDFLAGS": forbidden
        }) == "", forbidden
    try:
        module.select_bootstrap_ldflags("make", str(cc), {
            "WHP_BOOTSTRAP_COMMON_LDFLAGS": "'unterminated"
        })
    except ValueError as exc:
        assert "invalid quoting" in str(exc)
    else:
        raise AssertionError("accepted malformed linker flags")

# A dead tool is not an unsupported option or an unavailable shell.
with tempfile.TemporaryDirectory(prefix="whp-interrupted-probe-") as td:
    root = pathlib.Path(td)
    tool = root / "tool"
    tool.touch()
    tool.chmod(0o755)
    for action, name in (("kill -KILL $$", "SIGKILL"),
                         ("kill -TERM $$", "SIGTERM"),
                         ("exit 137", "SIGKILL"),
                         ("exit 130", "SIGINT")):
        tool.write_text("#!/bin/sh\n" + action + "\n")
        for check in (
            lambda: module.select_host_config_shell(
                {"PATH": os.defpath, "CONFIG_SHELL": str(tool)}),
            lambda: module.select_bootstrap_cflags("git", str(tool),
                {"PATH": os.defpath, "WHP_BOOTSTRAP_COMMON_CFLAGS": "-O2"}),
            lambda: module.select_bootstrap_ldflags("git", str(tool),
                {"PATH": os.defpath, "WHP_BOOTSTRAP_COMMON_LDFLAGS": "-pthread"}),
        ):
            try:
                check()
            except RuntimeError as exc:
                assert name in str(exc), str(exc)
            else:
                raise AssertionError("interrupted probe accepted or ignored")
    # A successfully linked smoke executable itself can also be killed.
    tool.write_text(
        '#!/bin/sh\n'
        'while [ "$1" != -o ]; do shift; done; shift\n'
        'printf "#!/bin/sh\\nkill -TERM \\$\\$\\n" > "$1"\n'
        'chmod +x "$1"\n')
    try:
        module.select_bootstrap_ldflags("git", str(tool),
            {"PATH": os.defpath, "WHP_BOOTSTRAP_COMMON_LDFLAGS": "-pthread"})
    except RuntimeError as exc:
        assert "SIGTERM" in str(exc), str(exc)
    else:
        raise AssertionError("terminated native smoke executable ignored")

# Require all five native C bootstrap owners to use the same role selector.
for project in ("git", "automake", "autoconf", "make", "sed"):
    source = (ROOT / "scripts" / f"ensure-{project}.py").read_text(
        encoding="utf-8"
    )
    assert f'select_bootstrap_cflags("{project}", cc)' in source, project
    assert f'select_bootstrap_ldflags(\n        "{project}", cc,' in source, project
    assert 'BOOTSTRAP_CFLAGS={bootstrap_cflags}' in source, project
    assert 'BOOTSTRAP_LDFLAGS={bootstrap_ldflags}' in source, project

# Every script that imports bootstrap_env must find it from its own location,
# not from the interpreter's implicit script-directory entry (absent with
# -I, -P or PYTHONSAFEPATH) or the caller's working directory.
import os
import re
import subprocess
import sys

importers = sorted(
    path for path in (ROOT / "scripts").glob("ensure-*.py")
    if re.search(r"^(from bootstrap_env import|import bootstrap_env)",
                 path.read_text(encoding="utf-8"), re.M)
)
assert importers, "no bootstrap_env importers found"
with tempfile.TemporaryDirectory() as elsewhere:
    for path in importers:
        source = path.read_text(encoding="utf-8")
        first_import = re.search(r"^(from bootstrap_env import|import bootstrap_env)",
                                 source, re.M).start()
        assert "sys.path.insert(0, " in source[:first_import], (
            f"{path.name} imports bootstrap_env before adding scripts/ to sys.path")
        result = subprocess.run(
            [sys.executable, "-I", str(path), "--help"], cwd=elsewhere,
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True,
            timeout=60, check=False)
        assert "No module named 'bootstrap_env'" not in result.stderr, (
            f"{path.name} cannot find bootstrap_env: {result.stderr}")

    # A sibling helper is found next to the real script, not next to a
    # symlink that launched it.
    links = pathlib.Path(elsewhere) / "links"
    links.mkdir()
    for path in sorted((ROOT / "scripts").glob("ensure-*.py")):
        source = path.read_text(encoding="utf-8")
        if "bootstrap_env" not in source and "spec_from_file_location" not in source:
            continue
        # One directory per script, so no sibling symlink can stand in
        # for a helper that the script must find in scripts/.
        link = links / path.stem / path.name
        link.parent.mkdir()
        link.symlink_to(path)
        result = subprocess.run(
            [sys.executable, str(link), "--help"], cwd=elsewhere,
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True,
            timeout=60, check=False)
        assert "No such file or directory" not in result.stderr and \
            "No module named" not in result.stderr, (
            f"{path.name} launched through a symlink: {result.stderr}")
    for path in [ROOT / "scripts/bootstrap_env.py",
                 *sorted((ROOT / "scripts").glob("ensure-*.py"))]:
        source = path.read_text(encoding="utf-8")
        assert not re.search(r"Path\(__file__\)\.(with_name|parent)", source), (
            f"{path.name} locates a sibling without resolving __file__")

    # macOS hygiene is sourced, then its functions run later. A relative
    # BASH_SOURCE resolved at call time would follow any cd in between.
    hygiene_check = subprocess.run(
        ["bash", "--noprofile", "--norc", "-c",
         'source scripts/macos-build-hygiene.bash || exit 2\n'
         'cd "$ELSEWHERE" || exit 2\n'
         'whp_validate_runtime_prefix_owner /nonexistent/prefix'],
        cwd=ROOT, env={**os.environ, "ELSEWHERE": elsewhere,
                       "BUILD_DIR": elsewhere, "PYTHON": sys.executable},
        stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True,
        timeout=60, check=False)
    assert "can't open file" not in hygiene_check.stderr, hygiene_check.stderr

print("WHP native bootstrap environment and cache provenance: verified")

# Only the explicit user input can replace the repository seed directory.
with tempfile.TemporaryDirectory(prefix="whp-seed-directory-") as td:
    custom = pathlib.Path(td).resolve()
    with mock.patch.dict("os.environ", {"SEEDS_DIR": "/ignored", "WHP_SEED_DIR": "/ignored"}, clear=True):
        assert module.seed_directory(ROOT) == ROOT / "seeds"
    with mock.patch.dict("os.environ", {"BUILD_SEEDS_DIR": str(custom)}, clear=True):
        assert module.seed_directory(ROOT) == custom
    with mock.patch.dict("os.environ", {"BUILD_SEEDS_DIR": str(custom / "missing")}, clear=True):
        try:
            module.seed_directory(ROOT)
        except RuntimeError:
            pass
        else:
            raise AssertionError("invalid user seed directory accepted")



# ARM64e specs expand the selected SDK at invocation time, not at checkout.
for sdk, deployment in (("/old/MacOSX26.sdk", "26.0"),
                        ("/new path/MacOSX27.sdk", "27.2")):
    assert module.darwin_target_flags(sdk, "arm64e", deployment) == [
        "-arch", "arm64e", "-isysroot", sdk, "-mmacosx-version-min=" + deployment]
assert module.darwin_target_flags("", "arm64e", "") == []
assert module.darwin_target_flags("/SDK", "arm64", "15.0") == [
    "-arch", "arm64", "-isysroot", "/SDK", "-mmacosx-version-min=15.0"]
with mock.patch.object(module.pathlib.Path, "read_text", return_value='{"schema": 1}'):
    try:
        module.darwin_target_flags("/SDK", "arm64e", "27.2")
    except RuntimeError as exc:
        assert "invalid native ARM64e compiler specification" in str(exc)
    else:
        raise AssertionError("accepted incomplete ARM64e compiler spec")
