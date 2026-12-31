#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from pathlib import Path
import ast
import contextlib
import io
import subprocess
from unittest import mock
import importlib.util
import os
import stat
import shutil
import shlex
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def require(text: str, needle: str, label: str) -> None:
    if needle not in text:
        raise SystemExit(f"error: missing {label}: {needle}")


def test_early_libtoolize_seed() -> None:
    seed = ROOT / "seeds/libtoolize.sh"
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)

        def fake(name, body):
            path = root / name
            path.write_text("#!/bin/sh\n" + body + "\n", encoding="utf-8")
            path.chmod(0o755)
            return str(path)

        good = fake("glibtoolize", 'printf "%s\\n" "libtoolize (GNU libtool) 2.5.4"')
        bad = fake("libtoolize", 'printf "%s\\n" "Apple libtool"')
        failed = fake("failed", 'printf "%s\\n" "GNU libtool"; exit 1')
        fake("uname", 'printf "%s\\n" Darwin')

        def run(**overrides):
            return subprocess.run(
                ["/bin/sh", str(seed)], text=True, capture_output=True,
                env={"PATH": tmp, **overrides},
            )

        assert run().stdout.strip() == good
        assert run(LIBTOOLIZE=bad).returncode != 0
        assert run(LIBTOOLIZE=failed).returncode != 0
        assert run(LIBTOOLIZE=bad, WHP_LIBTOOLIZE_SEED=good).stdout.strip() == good
        fake("uname", 'printf "%s\\n" Linux')
        assert run().stdout.strip() == good

    for path in ("scripts/whp-build/python-libffi.sh",
                 "scripts/whp-build/gcc-host-math.bash"):
        source = (ROOT / path).read_text(encoding="utf-8")
        require(source, 'LIBTOOLIZE=$(/bin/sh "$SEEDS_DIR/libtoolize.sh")',
                "shared early Libtool generator")
        require(source, "unset LIBTOOL _lt_pkgdatadir LIBTOOLIZE_OPTIONS",
                "project-local Libtool generation")


def test_libtool_seed() -> None:
    seed = ROOT / "seeds/libtool.sh"
    toolize_seed = ROOT / "seeds/libtoolize.sh"
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)

        def fake(name, body):
            path = root / name
            path.write_text("#!/bin/sh\n" + body + "\n", encoding="utf-8")
            path.chmod(0o755)
            return str(path)

        tool = fake("glibtool", '''case "$1" in
    --version) printf '%s\\n' 'libtool (GNU libtool) 2.5.4 distro-suffix' ;;
    --whp-libtool-adapter-probe) exit 2 ;;
    *) printf '%s\\n' "$@" ;;
esac''')
        native = fake("libtool", 'printf "%s\\n" "Apple libtool"')
        toolize = fake("glibtoolize", 'printf "%s\\n" "libtoolize (GNU libtool) 2.5.4"')
        fake("uname", 'printf "%s\\n" Darwin')

        def run(*args, **env):
            return subprocess.run(["/bin/sh", str(seed), *args],
                                  env={"PATH": tmp, **env},
                                  text=True, capture_output=True)

        assert run("--print-seed").stdout.strip() == tool
        assert run("--print-libtoolize").stdout.strip() == toolize
        assert run("--print-seed", LIBTOOL=native).returncode != 0
        assert run("--print-seed", LIBTOOL=toolize).returncode != 0
        assert run("--print-libtoolize", LIBTOOLIZE=tool).returncode != 0
        assert run("--print-seed", LIBTOOL=native,
                   WHP_LIBTOOL_SEED=tool).stdout.strip() == tool
        # A native/LLVM tool with a GNU-looking filename earlier in PATH
        # must not hide a real GNU implementation in a later directory.
        wrong = root / "wrong libtool family"
        wrong.mkdir()
        for name in ("glibtool", "glibtoolize"):
            shim = wrong / name
            shim.write_text("#!/bin/sh\necho 'LLVM version 24.0.0'\n")
            shim.chmod(0o755)
        path = str(wrong) + os.pathsep + tmp
        assert run("--print-seed", PATH=path).stdout.strip() == tool
        assert run("--print-libtoolize", PATH=path).stdout.strip() == toolize
        assert run("--print-seed", PATH=path, WHP_LIBTOOL_SEED="glibtool").stdout.strip() == tool
        assert run("--print-seed", PATH=path, WHP_LIBTOOL_SEED=str(wrong / "glibtool")).returncode != 0
        helper = load_helper_module()
        assert helper.gnu_libtool_version(tool, "libtool").startswith("libtool (GNU libtool)")
        assert helper.gnu_libtool_version(toolize, "libtoolize").startswith("libtoolize (GNU libtool)")
        for swapped, role in ((tool, "libtoolize"), (toolize, "libtool")):
            try:
                helper.gnu_libtool_version(swapped, role)
            except RuntimeError:
                pass
            else:
                raise AssertionError("GNU driver and generator roles were blurred")
        alias = root / "tools with spaces"
        (root / "glibtool").rename(alias)
        result = run("--mode=link", "a b", WHP_LIBTOOL_SEED=str(alias))
        assert result.returncode == 0, result.stderr
        assert result.stdout.splitlines() == ["--mode=link", "a b"]
        # Executable aliases of either adapter must not be accepted as tools.
        for adapter in (seed, toolize_seed):
            copied = root / "copied-adapter"
            copied.write_bytes(adapter.read_bytes())
            copied.chmod(0o755)
            assert run("--print-seed", WHP_LIBTOOL_SEED=str(copied)).returncode != 0


def load_helper_module():
    path = ROOT / "scripts/ensure-libtool.py"
    spec = importlib.util.spec_from_file_location("whp_ensure_libtool", path)
    if spec is None or spec.loader is None:
        raise SystemExit("error: could not load ensure-libtool.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def write_fake_m4(path: Path, *, gnu: bool) -> None:
    if gnu:
        body = """#!/bin/sh
if [ "$1" = --gnu ] && [ "$2" = --version ]; then
    printf '%s\\n' 'm4 (GNU M4) 1.4.21'
    exit 0
fi
if [ "$1" = --gnu ] && [ "$2" = --fatal-warnings ]; then
    printf '%s\\n' abXcd ok 3 found word-7 ten
    exit 0
fi
if [ "$1" = --gnu ] && [ "$2" = --trace=T ]; then
    printf '%s\\n' 'm4trace:stdin:3: -1- T(<traced>)'
    exit 0
fi
if [ "$1" = --gnu ] && [ "$2" = -F ]; then
    exit 0
fi
exit 2
"""
    else:
        body = """#!/bin/sh
if [ "$1" = --gnu ]; then
    printf '%s\\n' "gm4: unrecognized option '--gnu'" >&2
    exit 1
fi
printf '%s\\n' 'Apple M4 compatibility tool'
"""
    path.write_text(body, encoding="utf-8")
    path.chmod(path.stat().st_mode | stat.S_IXUSR)


def test_gnu_m4_selector() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp-libtool-m4-") as tmp:
        root = Path(tmp)
        good = root / "good-m4"
        bad = root / "bad-m4"
        write_fake_m4(good, gnu=True)
        write_fake_m4(bad, gnu=False)

        old_m4 = os.environ.get("M4")
        try:
            os.environ["M4"] = str(bad)
            try:
                helper.select_gnu_m4()
            except RuntimeError as exc:
                if "GNU M4" not in str(exc):
                    raise SystemExit(
                        "error: invalid M4 diagnostic did not explain GNU capability failure"
                    )
            else:
                raise SystemExit("error: non-GNU M4 was accepted")

            os.environ["M4"] = str(good)
            if helper.select_gnu_m4() != str(good):
                raise SystemExit("error: explicit GNU M4 was not selected")
        finally:
            if old_m4 is None:
                os.environ.pop("M4", None)
            else:
                os.environ["M4"] = old_m4


def write_fake_compiler(path: Path, banner: str) -> None:
    path.write_text(
        "#!/bin/sh\n"
        "if [ \"$1\" = --version ]; then\n"
        f"    printf '%s\\n' {banner!r}\n"
        "    exit 0\n"
        "fi\n"
        "exit 0\n",
        encoding="utf-8",
    )
    path.chmod(path.stat().st_mode | stat.S_IXUSR)


def write_fake_tool(path: Path) -> None:
    path.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
    path.chmod(path.stat().st_mode | stat.S_IXUSR)


def test_archive_tool_selection_is_compiler_coherent() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp-libtool-ar-") as tmp:
        root = Path(tmp)
        clang = root / "clang"
        gcc = root / "gcc"
        llvm_ar = root / "llvm-ar"
        native_ar = root / "ar"
        write_fake_compiler(clang, "clang version 19.1.0")
        write_fake_compiler(gcc, "gcc (GCC) 14.2.0")
        write_fake_tool(llvm_ar)
        write_fake_tool(native_ar)

        saved = {
            name: os.environ.get(name)
            for name in ("AR", "NATIVE_LLVM_DIR", "WHP_SHARED_LLVM_DIR", "PATH")
        }
        try:
            os.environ.pop("AR", None)
            os.environ.pop("NATIVE_LLVM_DIR", None)
            os.environ.pop("WHP_SHARED_LLVM_DIR", None)
            os.environ["PATH"] = str(root)

            selected = helper.select_llvm_tool("AR", "llvm-ar", ("ar",), str(clang))
            if selected != str(llvm_ar):
                raise SystemExit(
                    f"error: Clang sibling llvm-ar was not preferred: {selected}"
                )

            # macOS may invoke the same toolchain through /var and
            # /private/var aliases. Preserve a sibling path under the
            # caller's alias, not the canonical path of Clang's binary.
            alias_dir = root / "aliased-llvm-bin"
            alias_dir.symlink_to(root, target_is_directory=True)
            aliased_cc = alias_dir / "clang"
            aliased_ar = alias_dir / "llvm-ar"
            selected = helper.select_llvm_tool(
                "AR", "llvm-ar", ("ar",), str(aliased_cc)
            )
            if selected != str(aliased_ar):
                raise SystemExit(
                    "error: Clang symlink alias selected a different "
                    f"llvm-ar path: {selected} != {aliased_ar}"
                )

            # Unqualified compiler names must resolve via PATH before
            # attempting the LLVM sibling policy, rather than treating a
            # nonexistent ./clang as the compiler's own directory.
            selected = helper.select_llvm_tool(
                "AR", "llvm-ar", ("ar",), "clang"
            )
            if selected != str(llvm_ar):
                raise SystemExit(
                    f"error: PATH-selected Clang lost sibling llvm-ar: {selected}"
                )

            selected = helper.select_llvm_tool("AR", "llvm-ar", ("ar",), str(gcc))
            if selected != str(native_ar):
                raise SystemExit(
                    "error: GCC incorrectly adopted unrelated llvm-ar: "
                    f"{selected}"
                )

            clang_only = root / "clang-only"
            tools_only = root / "tools-only"
            clang_only.mkdir()
            tools_only.mkdir()
            clang_no_sibling = clang_only / "clang"
            unrelated_llvm_ar = tools_only / "llvm-ar"
            fallback_ar = tools_only / "ar"
            write_fake_compiler(clang_no_sibling, "clang version 19.1.0")
            write_fake_tool(unrelated_llvm_ar)
            write_fake_tool(fallback_ar)
            os.environ["PATH"] = str(tools_only)

            selected = helper.select_llvm_tool(
                "AR", "llvm-ar", ("ar",), str(clang_no_sibling)
            )
            if selected != str(fallback_ar):
                raise SystemExit(
                    "error: Clang without a sibling archive tool adopted "
                    f"unrelated PATH llvm-ar: {selected}"
                )

            os.environ["PATH"] = str(root)

            os.environ["AR"] = str(native_ar)
            selected = helper.select_llvm_tool("AR", "llvm-ar", ("ar",), str(clang))
            if selected != str(native_ar):
                raise SystemExit(
                    f"error: explicit AR override was not authoritative: {selected}"
                )
        finally:
            for name, value in saved.items():
                if value is None:
                    os.environ.pop(name, None)
                else:
                    os.environ[name] = value


def test_serial_decision_isolation() -> None:
    source = ROOT / "toolchains/libtool/libtoolize.in"
    if not source.is_file():
        print("Libtool serial regression skipped: source not initialized")
        return
    text = source.read_text(encoding="utf-8")
    start = text.index("func_serial_update_check ()\n")
    end = text.index("\n}\n", start) + len("\n}\n")
    function = text[start:end]
    with tempfile.TemporaryDirectory() as tmp:
        destination = Path(tmp) / "dest.m4"
        destination.write_text("# serial 10 LT_INIT\n")
        fixture = function + r'''
debug_cmd=:
require_ac_ltdl_dir=:
require_ac_macro_dir=:
func_warning () { :; }
for previous in : false ''; do
    func_serial_update_check_result=$previous
    func_serial_update_check unversioned.m4 0 "$1" 10
    test "$func_serial_update_check_result" = false || exit 1
done
'''
        subprocess.run(["/bin/sh", "-c", fixture, "serial-test", str(destination)],
                       check=True)


def test_native_loader_guard() -> None:
    source = ROOT / "toolchains/libtool/m4/libtool.m4"
    if not source.is_file():
        print("Libtool native loader guard skipped: source not initialized")
        return
    text = source.read_text(encoding="utf-8")
    start = text.index("  lt_native_sysroot=\n")
    end = text.index("     test -f /etc/ld.so.conf; then\n", start)
    guard = text[start:end] + '     test -f "$fixture"; then\n'
    guard += "  echo read-native\nelse\n  echo skip-native\nfi\n"
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        fixture = root / "ld.so.conf"
        fixture.touch()
        cc = root / "cc"
        cc.write_text('#!/bin/sh\nprintf "%s\\n" "$MOCK_SYSROOT"\n')
        cc.chmod(0o755)
        native = "x86_64-pc-linux-gnu"
        env = {**os.environ, "fixture": str(fixture), "CC": str(cc),
               "CPPFLAGS": "", "CFLAGS": "", "LDFLAGS": "", "GCC": "yes",
               "build": native, "host": native, "lt_sysroot": "", "MOCK_SYSROOT": ""}
        for changes, expected in (
            ({}, "read-native"),
            ({"MOCK_SYSROOT": "/"}, "read-native"),
            ({"MOCK_SYSROOT": "/target"}, "skip-native"),
            ({"lt_sysroot": "/sdk"}, "skip-native"),
            ({"host": "aarch64-linux-gnu"}, "skip-native"),
            ({"build": "aarch64-apple-darwin"}, "skip-native"),
        ):
            result = subprocess.run(["/bin/sh", "-c", guard], env={**env, **changes},
                                    text=True, capture_output=True, check=True)
            assert result.stdout.strip() == expected, (changes, result.stdout)


def test_linker_platform_boundary() -> None:
    helper = load_helper_module()
    for system, expected in (("Linux", "ld.lld"), ("FreeBSD", "ld.lld"),
                             ("Darwin", "ld64.lld"), ("Windows", "ld"),
                             ("MSYS_NT-10.0", "ld"), ("CYGWIN_NT-10.0", "ld")):
        with mock.patch.object(helper.platform, "system", return_value=system), \
             mock.patch.object(helper, "explicit_tool", return_value=None), \
             mock.patch.object(helper, "llvm_roots", return_value=[]), \
             mock.patch.object(helper, "executable_path", side_effect=lambda name: name):
            assert helper.select_linker("cc", "x86_64") == expected


def test_install_layout() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory() as temp:
        prefix = Path(temp) / "prefix"
        files = ([prefix / "bin" / name for name in ("libtool", "libtoolize")]
                 + [prefix / "share/aclocal" / name
                    for name in helper.LIBTOOL_REQUIRED_MACROS]
                 + [prefix / "share/libtool/build-aux" / name
                    for name in helper.LIBTOOL_REQUIRED_AUX])
        for path in files:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("fixture")
            path.chmod(0o755)
        helper.verify_install_layout(prefix)
        for role in ("libtool", "libtoolize"):
            (prefix / "bin" / role).write_text(
                "#!/bin/sh\nprintf '%s\\n' '" + role + " (GNU libtool) 2.5.4'\n")
        marker = "fixture marker\n"
        (prefix / ".whp-libtool-bootstrap").write_text(marker)
        initial_digest = helper.install_data_digest(prefix)
        digest_path = prefix / ".whp-libtool-data-sha256"
        digest_path.write_text(initial_digest + "\n")
        assert helper.cache_valid(prefix, marker)
        modified = prefix / "share/aclocal/ltversion.m4"
        modified.write_text("changed without version bump")
        assert helper.install_data_digest(prefix) != initial_digest
        assert not helper.cache_valid(prefix, marker)
        modified.write_text("fixture")
        assert helper.install_data_digest(prefix) == initial_digest
        assert helper.cache_valid(prefix, marker)
        digest_path.write_bytes(b"\xff")
        assert not helper.cache_valid(prefix, marker)
        missing = prefix / "share/aclocal/libtool.m4"
        missing.unlink()
        try:
            helper.verify_install_layout(prefix)
        except RuntimeError as exc:
            assert str(missing) in str(exc)
        else:
            raise SystemExit("error: missing Libtool macro accepted")
        outside = Path(temp) / "foreign.m4"
        outside.write_text("foreign")
        missing.symlink_to(outside)
        try:
            helper.verify_install_layout(prefix)
        except RuntimeError as exc:
            assert "foreign file" in str(exc)
        else:
            raise SystemExit("error: foreign Libtool macro accepted")


def test_autotools_utility_isolation() -> None:
    helper = load_helper_module()
    env = {name: f"poison-{name}" for name in helper.AUTOTOOLS_UTILITY_ENV}
    env.update(
        {
            "AR": "/managed/llvm-ar",
            "RANLIB": "/managed/llvm-ranlib",
            "NM": "/managed/llvm-nm",
            "STRIP": "/managed/llvm-strip",
            "SED": "/managed/sed",
        }
    )
    helper.isolate_autotools_utility_env(env)
    leaked = [name for name in helper.AUTOTOOLS_UTILITY_ENV if name in env]
    if leaked:
        raise SystemExit(
            "error: Libtool retained caller Autotools utility overrides: "
            + ", ".join(leaked)
        )
    for name in ("AR", "RANLIB", "NM", "STRIP", "SED"):
        if name not in env:
            raise SystemExit(
                f"error: Libtool utility isolation erased intentional {name}"
            )


def test_fortran_environment_isolation() -> None:
    helper = load_helper_module()
    env = {name: f"/guest/fortran/{name}" for name in helper.TARGET_FORTRAN_ENV}
    env.update({
        "CC": "/native/clang",
        "CXX": "/native/clang++",
        "AR": "/native/llvm-ar",
        "MAKE": "/native/gmake",
        "PATH": "/native/bin",
    })
    helper.isolate_host_fortran_env(env)
    remaining = [name for name in helper.TARGET_FORTRAN_ENV if name in env]
    if remaining:
        raise SystemExit(
            "error: Libtool retained target Fortran configuration: "
            + ", ".join(remaining)
        )
    for name in ("CC", "CXX", "AR", "MAKE", "PATH"):
        if name not in env:
            raise SystemExit(
                f"error: Libtool Fortran isolation discarded native {name}"
            )


def test_host_libtool_selection() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp-libtool-pair-") as tmp:
        directory = Path(tmp) / "tools with spaces"
        directory.mkdir()
        tool, toolize = directory / "glibtool", directory / "glibtoolize"

        def fixture(path, version):
            path.write_text("#!/bin/sh\nprintf '%s\\n' '" + path.name +
                            " (GNU libtool) " + version + "'\n", encoding="utf-8")
            path.chmod(0o755)

        fixture(tool, "2.5.4 distro-one")
        fixture(toolize, "2.5.4 distro-two")
        selected = {"WHP_LIBTOOL_SEED": str(tool), "WHP_LIBTOOLIZE_SEED": str(toolize),
                    "CONFIG_SHELL": "/bin/sh"}
        with mock.patch.dict(os.environ, selected, clear=True):
            assert helper.system_libtool_pair() == (str(tool), str(toolize))
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                assert helper.main(["--build-dir", tmp, "--report-host-pair"]) == 0
            report = out.getvalue().rstrip("\n")
            assert report.splitlines() == ["host", str(tool), str(toolize)]
            with contextlib.redirect_stdout(io.StringIO()) as old:
                assert helper.main(["--build-dir", tmp]) == 0
            assert old.getvalue() == ""
            build = (ROOT / "build.sh").read_text(encoding="utf-8")
            start = build.index('    case "$WHP_LIBTOOL_PREFIX" in', build.index("--report-host-pair"))
            end = build.index("\n    esac", start) + len("\n    esac")
            shell = build[start:end] + """
[ -z "$WHP_LIBTOOL_PREFIX" ] || exit 1
/bin/sh -c 'printf "%s\\n" "$LIBTOOL" "$LIBTOOLIZE"'
"""
            result = subprocess.run(["/bin/sh", "-e", "-c", shell], text=True,
                                    env={**os.environ, "WHP_LIBTOOL_PREFIX": report},
                                    capture_output=True, check=True)
            assert result.stdout.splitlines() == [str(tool), str(toolize)]
            spec = importlib.util.spec_from_file_location(
                "whp_libisofs_pair_test", ROOT / "scripts/ensure-libisofs.py")
            consumer = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(consumer)
            with mock.patch.dict(os.environ, {"LIBTOOLIZE": str(toolize)}):
                assert consumer.select_gnu_libtool(
                    "LIBTOOLIZE", ("glibtoolize", "libtoolize")) == str(toolize)
            fixture(toolize, "2.4.7")
            try:
                helper.system_libtool_pair()
            except RuntimeError as exc:
                assert "versions do not match" in str(exc)
            else:
                raise AssertionError("accepted mismatched GNU Libtool pair")


def test_libtool_shell_selection() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp-libtool-shell-") as tmp:
        root = Path(tmp)
        bash = root / "selected bash"
        shutil.copy(shutil.which("bash"), bash)
        bad = root / "not-shell"
        bad.write_text("#!/bin/sh\nexit 0\n")
        bad.chmod(0o755)
        hook = root / "poison"
        hook.write_text("exit 79\n")
        base = {"PATH": os.defpath, "BASH_ENV": str(hook), "ENV": str(hook)}
        with mock.patch.dict(os.environ, dict(base, WHP_BUILD_BASH=str(bash)), clear=True):
            assert helper.select_config_shell() == str(bash)
        with mock.patch.dict(os.environ, dict(base, CONFIG_SHELL=str(bash)), clear=True):
            assert helper.select_config_shell() == str(bash)
        for setting in ("WHP_BUILD_BASH", "CONFIG_SHELL"):
            with mock.patch.dict(os.environ, dict(base, **{setting: str(bad)}), clear=True):
                try:
                    helper.select_config_shell()
                except RuntimeError:
                    pass
                else:
                    raise AssertionError("accepted exit-only Libtool shell")
        # Without an explicit shell, ask the shared seed, not the first PATH bash.
        with mock.patch.dict(os.environ, base, clear=True), \
             mock.patch.object(helper.subprocess, "run", wraps=subprocess.run) as run:
            assert helper.select_config_shell()
            assert any(str(ROOT / "seeds/bash.sh") in call.args[0]
                       for call in run.call_args_list)

        pair = [root / "libtool", root / "libtoolize"]
        for path in pair:
            path.write_text("#!/bin/sh\nprintf 'SHELL=/bin/sh\\n'\n")
            path.chmod(0o755)
        with mock.patch.dict(os.environ, base, clear=True), \
             mock.patch.object(helper.platform, "system", return_value="Darwin"), \
             mock.patch.object(helper, "select_config_shell", return_value=str(bash)), \
             mock.patch.object(helper, "system_libtool_pair", return_value=tuple(map(str, pair))), \
             mock.patch.object(helper, "bootstrap", return_value=root / "managed") as boot:
            assert helper.main(["--build-dir", tmp]) == 0
            boot.assert_called_once_with(root.resolve())
        assert not helper.host_pair_matches_shell(tuple(map(str, pair)), str(bash))


def test_managed_libtool_promotion() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp-libtool-promotion-") as tmp:
        root = Path(tmp)
        prefix = root / "deps/libtool"
        (prefix / "bin").mkdir(parents=True)
        marker = prefix / ".whp-libtool-bootstrap"
        marker.write_text("fixture\n", encoding="utf-8")
        host = root / "host"
        host.mkdir()

        def pair(directory):
            for role in ("libtool", "libtoolize"):
                path = directory / role
                path.write_text("#!/bin/sh\nprintf '%s\\n' '" + role +
                                " (GNU libtool) 2.5.4'\n", encoding="utf-8")
                path.chmod(0o755)

        pair(host)
        pair(prefix / "bin")
        env = {**os.environ, "WHP_LIBTOOL_SEED": str(host / "libtool"),
               "WHP_LIBTOOLIZE_SEED": str(host / "libtoolize"),
               "LIBTOOL": str(host / "libtool"),
               "LIBTOOLIZE": str(host / "libtoolize")}
        env.pop("WHP_LIBTOOL_PREFIX", None)
        # The cached installation must go through the real bootstrap entry
        # instead of being hidden by a usable host pair. Stub the expensive
        # validation/build operation, not the policy decision.
        with mock.patch.dict(os.environ, env, clear=True):
            with mock.patch.object(helper, "bootstrap", return_value=prefix) as boot, \
                 mock.patch.object(helper, "system_libtool_pair") as discover, \
                 contextlib.redirect_stdout(io.StringIO()) as out:
                assert helper.main(["--build-dir", tmp]) == 0
                assert out.getvalue().strip() == str(prefix)
                boot.assert_called_once_with(root.resolve())
                discover.assert_not_called()
            with mock.patch.object(helper, "bootstrap", side_effect=RuntimeError("invalid cache")), \
                 mock.patch.object(helper, "system_libtool_pair") as discover:
                assert helper.main(["--build-dir", tmp]) == 1
                discover.assert_not_called()

        # Test both actual adapters, including a sanitized child with only
        # the managed handoff and stale explicit seed variables.
        env["WHP_LIBTOOL_PREFIX"] = str(prefix)
        for role, adapter in (("libtool", "libtool.sh"), ("libtoolize", "libtoolize.sh")):
            cmd = ["/bin/sh", str(ROOT / "seeds" / adapter), "--print-seed"]
            result = subprocess.run(cmd, env=env, text=True, capture_output=True, check=True)
            assert result.stdout.strip() == str(prefix / "bin" / role)
        marker.unlink()
        result = subprocess.run(cmd, env=env, text=True, capture_output=True)
        assert result.returncode != 0
        assert "managed GNU libtoolize is unavailable" in result.stderr

    build = (ROOT / "build.sh").read_text(encoding="utf-8")
    start = build.index('    if [ -n "$WHP_LIBTOOL_PREFIX" ]; then')
    end = build.index("        # Reuse the exact host tools", start)
    handoff = build[start:end]
    require(handoff, "WHP_LIBTOOL_SEED=$LIBTOOL", "managed driver seed promotion")
    require(handoff, "WHP_LIBTOOLIZE_SEED=$LIBTOOLIZE", "managed generator seed promotion")
    require(handoff, "export WHP_LIBTOOL_SEED WHP_LIBTOOLIZE_SEED", "managed seed export")


def test_libtool_environment_boundary() -> None:
    helper = load_helper_module()
    env = {
        "LT_SYS_LIBRARY_PATH": "/foreign/runtime",
        "LT_MULTI_MODULE": "yes",
        "LT_CYGPATH": "/foreign/cygpath",
        "LTCC": "/foreign/cc",
        "LTCFLAGS": "-arch ppc",
        "_lt_pkgdatadir": "/foreign/libtool",
        "lt_cv_apple_cc_single_mod": "yes",
        "WHP_LIBTOOL_SEED": "/native/libtool",
        "SDKROOT": "/native/SDK",
    }
    assert helper.clean_host_environment(env) == {
        "WHP_LIBTOOL_SEED": "/native/libtool",
        "SDKROOT": "/native/SDK",
    }


def test_libtool_probe_cache_identity() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp-libtool-cache-") as tmp:
        root = Path(tmp)
        binary = root / "tool"
        alias = root / "llvm-ranlib"
        body = (
            "#!/bin/sh\n"
            'if test -n "${LT_SYS_LIBRARY_PATH+set}${LT_MULTI_MODULE+set}'
            '${_lt_pkgdatadir+set}${lt_cv_apple_cc_single_mod+set}'
            '${LTCC+set}${LTCFLAGS+set}"; then\n'
            '  echo "foreign configure state"; exit 2\n'
            'fi\n'
            "printf '%s\\n' 'tool (GNU libtool) 2.5.4'\n"
        )
        binary.write_text(body, encoding="utf-8")
        binary.chmod(0o755)
        alias.symlink_to(binary)
        foreign = {
            "LT_SYS_LIBRARY_PATH": "/foreign/lib",
            "LT_MULTI_MODULE": "yes",
            "_lt_pkgdatadir": "/foreign/data",
            "lt_cv_apple_cc_single_mod": "yes",
            "LTCC": "/foreign/cc",
            "LTCFLAGS": "-arch ppc",
        }
        args = ("revision", {}, str(binary), "", "", "", str(binary),
                {"RANLIB": str(alias)}, None)
        with mock.patch.dict(os.environ, foreign):
            assert helper.gnu_libtool_version(str(binary)) == "tool (GNU libtool) 2.5.4"
            assert helper.compiler_version(str(binary)) == "tool (GNU libtool) 2.5.4"
            assert helper.tool_identity(str(alias)) == str(alias) + "|tool (GNU libtool) 2.5.4"
            assert helper.shell_identity(str(binary)).endswith("|tool (GNU libtool) 2.5.4")
            marker = helper.marker_text(*args)
            assert "RANLIB=" + str(alias) + "|" in marker
            assert helper.marker_text(*args) == marker
            os.environ["LT_SYS_LIBRARY_PATH"] = "/another/foreign/lib"
            assert helper.marker_text(*args) == marker
            before = binary.stat()
            binary.write_text(body + "# rebuilt with the same version\n", encoding="utf-8")
            os.utime(binary, ns=(before.st_atime_ns, before.st_mtime_ns))
            assert helper.gnu_libtool_version(str(binary)) == "tool (GNU libtool) 2.5.4"
            assert helper.marker_text(*args) != marker


def test_gcc_math_libtool_macro_handoff() -> None:
    # Reproduce separate Automake and Libtool prefixes without downloading
    # either math project. Force aclocal's system macro directory to be empty.
    tools = {name: shutil.which(name) for name in
             ("autoreconf", "aclocal", "automake", "autoconf", "cc")}
    generator = shutil.which("glibtoolize") or shutil.which("libtoolize")
    make = shutil.which("gmake") or shutil.which("make")
    if not all(tools.values()) or not generator or not make:
        print("skip: GNU source generation tools unavailable")
        return
    if "GNU libtool" not in subprocess.check_output(
            [generator, "--version"], text=True):
        print("skip: GNU libtoolize unavailable")
        return
    helper = ROOT / "scripts/whp-build/gcc-host-math.bash"
    source = helper.read_text(encoding="utf-8")
    require(source, 'whp_gcc_math_stage_libtool "$work" || exit 1',
            "math Libtool macro staging")
    assert source.index('whp_gcc_math_stage_libtool "$work" || exit 1') < source.index(
        '/bin/sh ./autogen.sh --initial')
    with tempfile.TemporaryDirectory(prefix="whp-math-lt-") as tmp:
        root = Path(tmp)
        empty = root / "empty"
        empty.mkdir()
        env = dict(os.environ, LIBTOOLIZE=generator,
                   ACLOCAL=shlex.quote(tools["aclocal"]) +
                   " --system-acdir=" + shlex.quote(str(empty)))
        for key in ("ACLOCAL_PATH", "LIBTOOL", "_lt_pkgdatadir",
                    "LIBTOOLIZE_OPTIONS", "MAKEFLAGS", "MFLAGS",
                    "GNUMAKEFLAGS", "MAKEOVERRIDES", "MAKEFILES"):
            env.pop(key, None)
        for library, aux in (("mpfr", ""), ("mpc", "AC_CONFIG_AUX_DIR([build-aux])\n")):
            work = root / library
            (work / "m4").mkdir(parents=True)
            (work / "configure.ac").write_text(
                "AC_INIT([mathfixture],[1])\n" + aux +
                "AC_CONFIG_MACRO_DIRS([m4])\nAM_INIT_AUTOMAKE([foreign])\n"
                "AC_PROG_CC\nLT_INIT([win32-dll])\n"
                "AC_CONFIG_FILES([Makefile])\nAC_OUTPUT\n", encoding="utf-8")
            (work / "Makefile.am").write_text(
                "noinst_LTLIBRARIES = libfixture.la\n"
                "libfixture_la_SOURCES = fixture.c\n", encoding="utf-8")
            (work / "fixture.c").write_text(
                "int fixture(void) { return 0; }\n", encoding="utf-8")
            subprocess.run(["bash", "-eu", "-c",
                            'source "$1"; whp_gcc_math_stage_libtool "$2"',
                            "--", str(helper), str(work)], env=env, check=True)
            for cmd in ([tools["autoreconf"], "-fi"],
                        ["./configure", "--disable-shared"], [make, "-s"]):
                subprocess.run(cmd, cwd=work, env=env, check=True)
            assert (work / ".libs/libfixture.a").stat().st_size > 0
        broken = root / "broken"
        (broken / "m4").mkdir(parents=True)
        result = subprocess.run(
            ["bash", "-eu", "-c", 'source "$1"; whp_gcc_math_stage_libtool "$2"',
             "--", str(helper), str(broken)],
            env=dict(env, LIBTOOLIZE="/bin/true"), text=True, capture_output=True)
        assert result.returncode != 0
        assert "did not stage libtool.m4" in result.stderr


def main() -> int:
    test_gcc_math_libtool_macro_handoff()
    test_libtool_environment_boundary()
    test_libtool_probe_cache_identity()
    test_host_libtool_selection()
    test_libtool_shell_selection()
    test_managed_libtool_promotion()
    gitmodules = (ROOT / ".gitmodules").read_text(encoding="utf-8")
    config = (ROOT / "scripts/whp-config/config.py").read_text(encoding="utf-8")
    menu = (ROOT / "scripts/whp-config/menu-options.def").read_text(
        encoding="utf-8"
    )
    build = (ROOT / "build.sh").read_text(encoding="utf-8")
    helper_path = ROOT / "scripts/ensure-libtool.py"
    helper = helper_path.read_text(encoding="utf-8")
    ledger = (ROOT / "docs/devel/whp-dependency-ledger.rst").read_text(
        encoding="utf-8"
    )
    libtool_m4_path = ROOT / "toolchains/libtool/m4/libtool.m4"
    libtool_m4 = (
        libtool_m4_path.read_text(encoding="utf-8")
        if libtool_m4_path.is_file() else ""
    )
    libltdl_configure_path = ROOT / "toolchains/libtool/libltdl/configure.ac"
    libltdl_configure = (
        libltdl_configure_path.read_text(encoding="utf-8")
        if libltdl_configure_path.is_file() else ""
    )
    libtool_bootstrap_conf_path = ROOT / "toolchains/libtool/bootstrap.conf"
    libtool_bootstrap_conf = (
        libtool_bootstrap_conf_path.read_text(encoding="utf-8")
        if libtool_bootstrap_conf_path.is_file() else ""
    )
    libtool_early_test_path = ROOT / "toolchains/libtool/tests/early-libtool.at"
    libtool_early_test = (
        libtool_early_test_path.read_text(encoding="utf-8")
        if libtool_early_test_path.is_file() else ""
    )

    ast.parse(helper, filename=str(helper_path))

    require(
        gitmodules,
        '[submodule "toolchains/libtool"]',
        "Libtool submodule",
    )
    require(gitmodules, "path = toolchains/libtool", "Libtool submodule path")
    require(
        gitmodules,
        "url = https://github.com/retrochristian5000/libtool.git",
        "WHP Libtool fork URL",
    )
    require(gitmodules, "branch = master", "Libtool fork branch")

    option = (
        "Option('BOOTSTRAP_LIBTOOL', 'Host features', "
        "'Bootstrap/use WHP Libtool'"
    )
    require(config, option, "Libtool bootstrap menu policy")
    require(config, "'BOOTSTRAP_LIBTOOL',", "Libtool tri-state export")
    require(
        menu,
        "BOOTSTRAP_LIBTOOL|Host features|Bootstrap/use WHP Libtool|"
        "choice|auto|auto,y,n|",
        "Libtool menu definition",
    )

    require(build, "BOOTSTRAP_LIBTOOL=", "Libtool default policy")
    require(build, "scripts/ensure-libtool.py", "Libtool bootstrap hook")
    require(build, 'LIBTOOL="$WHP_LIBTOOL_PREFIX/bin/libtool"', "Libtool export")
    require(
        build,
        'LIBTOOLIZE="$WHP_LIBTOOL_PREFIX/bin/libtoolize"',
        "libtoolize export",
    )
    require(build, "ACLOCAL_PATH=", "Libtool aclocal macro path")
    require(
        build,
        'WHP_LIBTOOL_MARKER="$WHP_LIBTOOL_PREFIX/.whp-libtool-bootstrap"',
        "Libtool tool marker handoff",
    )
    require(build, "whp_libtool_marker_tool()", "Libtool marker tool reader")
    require(
        build,
        'whp_marker_required_tool "$WHP_LIBTOOL_MARKER" "$1"',
        "checked Libtool marker tool handoff",
    )
    require(
        build,
        'whp_marker_required_value "$WHP_LIBTOOL_MARKER" "$1"',
        "checked Libtool marker value handoff",
    )
    marker_reader = (ROOT / "scripts/whp-build/shell-functions.sh").read_text(
        encoding="utf-8"
    )
    require(marker_reader, "whp_marker_required_tool()", "tool marker reader")
    require(marker_reader, "whp_marker_required_value()", "value marker reader")
    require(
        marker_reader,
        'whp_marker_seen=$((whp_marker_seen + 1))',
        "Libtool marker duplicate rejection",
    )
    require(build, "AR=$(whp_libtool_marker_tool AR)", "Libtool AR handoff")
    require(build, "whp_libtool_marker_value()", "Libtool marker value reader")
    require(
        build,
        "ARFLAGS=$(whp_libtool_marker_value ARFLAGS)",
        "Libtool ARFLAGS handoff",
    )
    require(build, "AR_FLAGS=$ARFLAGS", "Libtool legacy AR_FLAGS synchronization")
    require(
        build,
        "RANLIB=$(whp_libtool_marker_tool RANLIB)",
        "Libtool ranlib handoff",
    )
    require(build, "NM=$(whp_libtool_marker_tool NM)", "Libtool nm handoff")
    require(
        build,
        "OBJDUMP=$(whp_libtool_marker_tool OBJDUMP)",
        "Libtool objdump handoff",
    )
    require(
        build,
        "STRIP=$(whp_libtool_marker_tool STRIP)",
        "Libtool strip handoff",
    )
    require(build, "whp_libtool_ld=$(whp_libtool_marker_tool LD)", "Libtool linker handoff")
    require(build,
            'if [ "$BOOTSTRAP_NATIVE_LLVM" != 1 ] || [ "$WHP_HOST_OS" != macos ]; then\n'
            '            LD=$whp_libtool_ld',
            "preserve selected native LLVM Darwin linker")
    require(
        build,
        "DSYMUTIL=$(whp_libtool_marker_tool DSYMUTIL)",
        "Libtool dsymutil handoff",
    )

    require(helper, "toolchains/libtool", "pinned Libtool source")
    require(helper, "NESTED_SUBMODULES", "nested Libtool source policy")
    require(helper, "gnulib", "pinned gnulib dependency")
    require(helper, "gl-mod/bootstrap", "pinned bootstrap dependency")
    require(helper, '"--no-git"', "offline pinned gnulib bootstrap")
    require(helper, '"--skip-po"', "translation download suppression")
    require(helper, 'env.pop(key, None)', "environment isolation")
    require(helper, '"LIBTOOL", "LIBTOOLIZE"', "self-host cycle guard")
    require(helper, 'LIBTOOL_BOOTSTRAP_SCHEMA = "17"', "cache schema")
    require(
        helper,
        'SUBMODULE_DIR / "bootstrap.conf"',
        "Libtool bootstrap policy cache signature",
    )
    require(
        helper,
        'SUBMODULE_DIR / "m4" / "libtool.m4"',
        "Libtool macro cache signature",
    )
    require(
        helper,
        'SUBMODULE_DIR / "libltdl" / "configure.ac"',
        "standalone libltdl cache signature",
    )
    require(
        helper,
        '"old_archive_cmds="',
        "generated Libtool archive configuration diagnostics",
    )
    require(helper, "def verify_archive_smoke(", "archive smoke test")
    require(helper, "def verify_darwin_link_smoke(", "Darwin callback link smoke")
    require(helper, "int (*volatile whp_callback)(void) = callback;", "authenticated pointer relocation fixture")
    require(helper, 'actual != [arch]', "strict Mach-O smoke architecture")
    require(helper, "clean_host_environment(os.environ)", "native configure cache boundary")
    require(helper, 'smoke_env["ARFLAGS"] = ""', "empty ARFLAGS smoke")
    require(helper, '"libwhp-ar-smoke.la"', "static archive smoke output")
    require(
        helper,
        "return os.path.abspath(path)",
        "LLVM multicall alias preservation",
    )
    if "pathlib.Path(path).resolve()" in helper:
        raise SystemExit(
            "error: Libtool tool selection still resolves LLVM multicall aliases"
        )
    require(helper, "def select_llvm_tool(", "LLVM host-tool selector")
    require(helper, "def compiler_is_llvm(", "compiler family archive guard")
    require(
        helper,
        "Do not search an unrelated global llvm-* executable here",
        "PATH-independent LLVM archive fallback",
    )
    require(helper, "def select_gnu_m4(", "GNU M4 capability selector")
    gnum4_seed = (ROOT / "seeds/gnum4.sh").read_text(encoding="utf-8")
    require(gnum4_seed, "--gnu", "GNU M4 capability probe")
    require(helper, '"M4": select_gnu_m4()', "GNU M4 bootstrap selection")
    require(helper, '"SED": select_sed()', "verified sed bootstrap selection")
    require(
        helper,
        "AUTOTOOLS_UTILITY_ENV = (",
        "Autotools utility isolation set",
    )
    require(
        helper,
        "isolate_autotools_utility_env(env)",
        "Autotools utility isolation application",
    )
    require(helper, "def select_arflags(", "archive flag selector")
    require(helper, 'return "cr"', "llvm-ar default archive flags")
    require(helper, '"ARFLAGS", "AR_FLAGS"', "archive flag environment isolation")
    require(helper, "def select_linker(", "LLVM linker selector")
    require(helper, '"llvm-ar"', "LLVM archiver preference")
    require(helper, '"llvm-ranlib"', "LLVM ranlib preference")
    require(helper, '"llvm-nm"', "LLVM nm preference")
    require(helper, '"llvm-objdump"', "LLVM objdump preference")
    require(helper, '"llvm-strip"', "LLVM strip preference")
    require(helper, '"llvm-dsymutil"', "LLVM dsymutil preference")
    require(helper, '"llvm-lipo"', "LLVM lipo preference")
    require(helper, '"llvm-otool"', "LLVM otool preference")
    require(
        helper,
        'arch == "arm64e"',
        "ARM64e linker exception",
    )
    if helper.find('requested = explicit_tool("LD")') < helper.find('arch == "arm64e"'):
        raise SystemExit(
            "error: inherited LD bypasses the arm64e Apple-linker exception"
        )
    require(
        helper,
        'elif system in ("Linux", "FreeBSD", "NetBSD", "OpenBSD", "DragonFly"):',
        "ELF linker preference restricted to supported hosts",
    )
    require(
        helper,
        '"OBJDUMP", "llvm-objdump", ("objdump", "false")',
        "optional objdump fallback",
    )
    if libtool_m4:
        require(libtool_m4, "[llvm-ar ar]", "Libtool macro LLVM ar preference")
        require(
            libtool_m4,
            "whether $AR accepts $AR_FLAGS to create an archive",
            "Libtool archiver flag validation",
        )
        require(
            libtool_m4,
            'ARFLAGS:-"\\@S|@lt_ar_flags"',
            "Libtool empty ARFLAGS fallback",
        )
        require(
            libtool_m4,
            "[llvm-ranlib ranlib]",
            "Libtool macro LLVM ranlib preference",
        )
        require(
            libtool_m4,
            "[llvm-strip strip]",
            "Libtool macro LLVM strip preference",
        )
        require(
            libtool_m4,
            "llvm-nm ${ac_tool_prefix}nm",
            "Libtool macro LLVM nm preference",
        )
        require(
            libtool_m4,
            "[llvm-objdump objdump]",
            "Libtool macro LLVM objdump preference",
        )
        require(
            libtool_m4,
            "[llvm-lipo lipo]",
            "Libtool macro LLVM lipo preference",
        )
        require(
            libtool_m4,
            "[llvm-dsymutil dsymutil]",
            "Libtool macro LLVM dsymutil preference",
        )
        require(
            libtool_m4,
            "[llvm-dlltool dlltool]",
            "Libtool macro LLVM dlltool preference",
        )
    require(helper, "CONFIG_SHELL=", "configuration shell cache identity")
    require(helper, "--disable-ltdl-install", "minimal Libtool profile")
    require(helper, "system_libtool_pair()", "host GNU Libtool auto path")
    require(helper, "GNU libtool", "GNU tool identity check")
    require(
        helper,
        '"generated Libtool shell diverged from bootstrap shell: "',
        "generated Libtool shell identity guard",
    )
    require(helper, "def select_config_shell(", "configuration shell selector")
    require(
        helper,
        'env["CONFIG_SHELL"] = config_shell',
        "Libtool CONFIG_SHELL routing",
    )
    require(helper, 'env["SHELL"] = config_shell', "Libtool make shell routing")
    require(
        helper,
        'SUBMODULE_DIR / "gnulib" / "build-aux" / "git-version-gen"',
        "pinned gnulib version helper",
    )
    require(
        helper,
        '"rev-list", "--count", revision',
        "Libtool archive macro serial reconstruction",
    )
    require(
        helper,
        '(destination / ".serial").write_text(',
        "Libtool archive .serial materialization",
    )
    require(
        helper,
        'config_shell, str(source_copy / "bootstrap"),',
        "Libtool bootstrap interpreter",
    )
    require(
        helper,
        'config_shell, str(configure),',
        "Libtool configure interpreter",
    )
    # A POSIX seed adapter may legitimately run under /bin/sh.  The two
    # run_logged calls asserted above are the interpreter boundaries that
    # must use the selected config_shell, not an arbitrary helper subprocess.

    early_shell = build.find('CONFIG_SHELL="$WHP_BUILD_BASH"')
    native_llvm_hook = build.find("scripts/bootstrap-native-clang.sh")
    libtool_hook = build.find("scripts/ensure-libtool.py")
    # The shell frontend exports the tools before handing off to the
    # builder, which now owns the libisofs bootstrap call.
    builder = (ROOT / "builder.bash").read_text(encoding="utf-8")
    prepare = (ROOT / "scripts/whp-build/prepare-build.bash").read_text(
        encoding="utf-8"
    )
    builder_handoff = build.find('whp_exec_posix "$SOURCE_DIR/builder.sh"')
    libisofs_body = prepare.split("whp_prepare_libisofs()\n", 1)[1].split(
        "\n}\n", 1
    )[0]
    assert "scripts/ensure-libisofs.py" in libisofs_body
    assert 'source "$BUILD_SYSTEM_DIR/prepare-build.bash"' in builder
    assert 'whp_prepare_build "$@"' in builder
    assert "whp_prepare_libisofs || return 1" in prepare
    llvm_tool_handoff = build.find("AR=$(whp_libtool_marker_tool AR)")
    if early_shell < 0 or libtool_hook < 0 or early_shell > libtool_hook:
        raise SystemExit(
            "error: CONFIG_SHELL is not published before Libtool bootstrap"
        )
    if native_llvm_hook < 0 or libtool_hook < 0 or native_llvm_hook > libtool_hook:
        raise SystemExit(
            "error: Libtool is bootstrapped before the native LLVM toolchain"
        )
    tool_export = build.find("export AR RANLIB NM OBJDUMP STRIP LD",
                             llvm_tool_handoff)
    if not 0 <= llvm_tool_handoff < tool_export < builder_handoff:
        raise SystemExit(
            "error: Libtool LLVM host tools are not exported before libisofs"
        )

    if libtool_bootstrap_conf:
        require(
            libtool_bootstrap_conf,
            "SHELL=$CONFIG_SHELL",
            "bootstrap shell synchronization",
        )
        require(
            libtool_bootstrap_conf,
            "export SHELL",
            "bootstrap shell export",
        )

    if libltdl_configure:
        require(
            libltdl_configure,
            'AR_FLAGS=cr',
            "standalone libltdl archive default",
        )
        require(
            libltdl_configure,
            'test -n "${ARFLAGS-}"',
            "standalone libltdl empty-flag handling",
        )

    if libtool_early_test:
        require(
            libtool_early_test,
            "ARFLAGS= $LIBTOOL --mode=link",
            "empty ARFLAGS archive regression test",
        )

    test_early_libtoolize_seed()
    test_libtool_seed()
    test_gnu_m4_selector()
    test_archive_tool_selection_is_compiler_coherent()
    test_autotools_utility_isolation()
    test_install_layout()
    test_serial_decision_isolation()
    test_native_loader_guard()
    test_linker_platform_boundary()
    test_fortran_environment_isolation()
    require(helper, "isolate_host_fortran_env(env)", "Libtool Fortran host boundary")

    require(ledger, "toolchains/libtool", "Libtool dependency ledger entry")
    require(ledger, "Libtool bootstrap", "Libtool dependency edge")

    print("WHP Libtool bootstrap wiring: verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
