#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

import ast
import contextlib
import importlib.util
import io
import json
import os
import plistlib
import shutil
import stat
import subprocess
import sys
import tempfile
from pathlib import Path
from unittest import mock

# macOS reaches the temporary directory through a symlink (/var/folders is
# /private/var/folders) and reports working directories physically. Create
# temporary roots in their physical spelling so expected paths match.
tempfile.tempdir = os.path.realpath(tempfile.gettempdir())

ROOT = Path(__file__).resolve().parents[2]


def require(text: str, needle: str, label: str) -> None:
    if needle not in text:
        raise SystemExit(f"error: missing {label}: {needle}")



def load_helper_module():
    path = ROOT / "scripts/ensure-libisofs.py"
    spec = importlib.util.spec_from_file_location("whp_ensure_libisofs", path)
    if spec is None or spec.loader is None:
        raise SystemExit("error: could not load ensure-libisofs.py")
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
printf '%s\\n' "gm4: unrecognized option '--gnu'" >&2
exit 1
"""
    path.write_text(body, encoding="utf-8")
    path.chmod(path.stat().st_mode | stat.S_IXUSR)


def test_standalone_libtoolize_call() -> None:
    bootstrap = ROOT / "toolchains/libisofs/bootstrap"
    if not bootstrap.is_file():
        return
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        tools = root / "bin"
        tools.mkdir()

        def fake(name, body):
            path = tools / name
            path.write_text("#!/bin/sh\n" + body + "\n", encoding="utf-8")
            path.chmod(0o755)
            return str(path)

        for name in ("aclocal", "automake", "autoconf"):
            fake(name, f'printf "%s\\n" "{name} (GNU automake) 1.17"')
        failed_version = fake("failed-aclocal",
                              'printf "%s\\n" "aclocal (GNU automake) 1.17"; exit 9')
        foreign_version = fake("foreign-aclocal",
                               'printf "%s\\n" "aclocal (other suite) 1.17"')
        older_version = fake("older-aclocal",
                             'printf "%s\\n" "aclocal (GNU automake) 1.16"')
        poison_sed = 'printf "PATH sed was called\\n" >&2; exit 99'
        bad = fake("glibtoolize", 'printf "%s\\n" "GNU libtool"; exit 1')
        good = fake("libtoolize", '''
if [ "$1" = --version ]; then
    printf '%s\\n' 'libtoolize (GNU libtool) 2.5.4'
    exit 0
fi
[ "$1" = --copy ] && [ "$2" = --force ] || exit 2
[ -z "$LIBTOOL$_lt_pkgdatadir$LIBTOOLIZE_OPTIONS" ] || exit 3
printf '%s\\n' called > invoked
for f in libtool.m4 ltoptions.m4 ltsugar.m4 ltversion.m4 'lt~obsolete.m4' ltmain.sh
do
    printf '%s\\n' generated > "$f"
done
''')
        env = {"PATH": str(tools) + os.pathsep + os.defpath,
               "LIBTOOL": "foreign", "_lt_pkgdatadir": "foreign",
               "LIBTOOLIZE_OPTIONS": "foreign"}

        def run(**overrides):
            return subprocess.run(
                ["/bin/sh", str(bootstrap)], cwd=root, text=True,
                capture_output=True, env={**env, **overrides},
            )

        assert run().returncode == 0
        assert (root / "invoked").is_file()
        (root / "invoked").unlink()
        assert run(LIBTOOLIZE=bad).returncode != 0
        assert not (root / "invoked").exists()
        assert run(LIBTOOLIZE=good).returncode == 0
        (root / "invoked").unlink()

        for broken in (failed_version, foreign_version, older_version):
            rejected = run(ACLOCAL=broken, LIBTOOLIZE=good)
            assert rejected.returncode != 0, rejected.stdout
            assert not (root / "invoked").exists()
        fake("sed", poison_sed)
        result = run(LIBTOOLIZE=good)
        assert result.returncode == 0, result.stderr
        assert "PATH sed was called" not in result.stderr


def test_gnu_m4_selector() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp-libisofs-m4-") as tmp:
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
                        "error: invalid libisofs M4 diagnostic lost capability detail"
                    )
            else:
                raise SystemExit("error: libisofs accepted non-GNU M4")

            os.environ["M4"] = str(good)
            if helper.select_gnu_m4() != str(good):
                raise SystemExit("error: libisofs did not honor explicit GNU M4")
        finally:
            if old_m4 is None:
                os.environ.pop("M4", None)
            else:
                os.environ["M4"] = old_m4


def test_libtoolize_selector(helper) -> None:
    with tempfile.TemporaryDirectory() as tmp:
        candidate = Path(tmp) / "libtoolize"
        candidate.touch()
        candidate.chmod(0o755)
        with mock.patch.dict(
            os.environ, {"PATH": os.defpath, "LIBTOOLIZE": str(candidate)},
            clear=True,
        ):
            for banner in ("libtoolize (GNU libtool) 2.5.4", "Apple libtool"):
                candidate.write_text(
                    f"#!/bin/sh\nprintf '%s\\n' '{banner}'\n", encoding="utf-8",
                )
                try:
                    selected = helper.select_gnu_libtool(
                        "LIBTOOLIZE", ("glibtoolize", "libtoolize")
                    )
                except RuntimeError as exc:
                    assert banner == "Apple libtool", str(exc)
                    assert "requested GNU libtoolize is unusable" in str(exc)
                else:
                    assert banner.startswith("libtoolize (GNU libtool)")
                    assert selected == str(candidate)


def test_macos_workflow_schema(workflow: str, schema: str) -> None:
    for arch in ("arm64", "arm64e"):
        step = workflow.split(
            f"      - name: Bootstrap pinned libisofs as {arch}\n", 1
        )[1].split("\n      - name: ", 1)[0]
        commands = [
            line.strip() for line in step.splitlines()
            if line.strip().startswith("schema=")
            or ("grep " in line and "LIBISOFS_BOOTSTRAP_SCHEMA=" in line)
        ]
        assert len([line for line in commands if line.startswith("grep ")]) == 1
        with tempfile.TemporaryDirectory() as tmp:
            marker = Path(tmp) / "marker"
            for value, expected in ((schema, 0), ("stale", 1), (None, 1)):
                marker.write_text(
                    f"LIBISOFS_BOOTSTRAP_SCHEMA={value}\n" if value else "",
                    encoding="utf-8",
                )
                result = subprocess.run(
                    ["sh", "-ec", 'marker=$1\n' + "\n".join(commands),
                     "check-schema", str(marker)],
                    cwd=ROOT, capture_output=True, text=True,
                )
                assert result.returncode == expected, (
                    f"{arch}: schema {value!r} returned {result.returncode}, "
                    f"expected {expected}: {result.stderr}"
                )


def test_command_failure_diagnostics() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp-libisofs-error-") as tmp:
        cwd = Path(tmp)
        command = [
            sys.executable,
            "-c",
            "import sys; print('specific libisofs failure'); sys.exit(23)",
        ]
        try:
            helper.run_logged(
                command,
                stage="diagnostic contract test",
                cwd=cwd,
            )
        except RuntimeError as exc:
            message = str(exc)
            for needle in (
                "libisofs bootstrap stage 'diagnostic contract test' failed",
                "exit status: 23",
                f"cwd: {cwd}",
                "command:",
                "specific libisofs failure",
            ):
                if needle not in message:
                    raise SystemExit(
                        "error: libisofs command failure diagnostic lost "
                        f"{needle!r}: {message}"
                    )
        else:
            raise SystemExit(
                "error: failing libisofs command did not raise a diagnostic"
            )


def test_consumer_probe_materializes_source() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp-libisofs-probe-contract-") as tmp:
        root = Path(tmp)
        pkgconf = root / "pkg-config"
        pkgconf.write_text(
            """#!/bin/sh
case " $* " in
  *" --atleast-version=1.1.2 libisofs-1 "*) exit 0 ;;
  *" --cflags --libs libisofs-1 "*) exit 0 ;;
esac
printf '%s\n' "unexpected pkg-config arguments: $*" >&2
exit 31
""",
            encoding="utf-8",
        )
        pkgconf.chmod(pkgconf.stat().st_mode | stat.S_IXUSR)

        compiler = root / "cc"
        compiler.write_text(
            """#!/bin/sh
src=
out=
while [ "$#" -gt 0 ]; do
    case "$1" in
        *.c) src=$1 ;;
        -o)
            shift
            out=$1
            ;;
    esac
    shift
done
test -n "$src" && test -f "$src" || {
    printf '%s\n' 'probe source was not materialized' >&2
    exit 41
}
grep -Fq '#include <stdint.h>' "$src" || {
    printf '%s\n' 'probe source lost fixed-width integer types' >&2
    exit 44
}
grep -Fq 'iso_init()' "$src" || {
    printf '%s\n' 'probe source lost libisofs API call' >&2
    exit 42
}
test -n "$out" || exit 43
cat > "$out" <<'EOF'
#!/bin/sh
exit 0
EOF
chmod +x "$out"
""",
            encoding="utf-8",
        )
        compiler.chmod(compiler.stat().st_mode | stat.S_IXUSR)

        diagnostics: list[str] = []
        if not helper.libisofs_link_probe(
            str(compiler),
            str(pkgconf),
            static=True,
            diagnostics=diagnostics,
        ):
            raise SystemExit(
                "error: libisofs consumer probe contract failed: "
                + "\n\n".join(diagnostics)
            )
        if diagnostics:
            raise SystemExit(
                "error: successful libisofs probe retained failure diagnostics"
            )


def test_exact_managed_library_probe() -> None:
    helper = load_helper_module()
    library = Path("/managed/lib/libisofs.dylib")
    diagnostics = []
    with mock.patch.object(helper, "pkg_config_flags", return_value=["-I/managed/include", "-L/other/lib", "-lisofs"]), \
         mock.patch.object(helper, "verify_managed_header"), \
         mock.patch.object(helper, "run_text", return_value="") as run:
        assert helper.libisofs_link_probe("/cc", "/pkgconf", static=False,
                                         expected_library=library, diagnostics=diagnostics)
        command = run.call_args_list[1].args[0]
        assert str(library) in command
        assert "-lisofs" not in command
        assert not diagnostics
    with mock.patch.object(helper, "pkg_config_flags", return_value=["-I/other/include"]), \
         mock.patch.object(helper, "run_text", return_value="") as run:
        assert not helper.libisofs_link_probe("/cc", "/pkgconf", static=False,
                                             expected_library=library, diagnostics=diagnostics)
        assert run.call_count == 1
        assert "exactly once" in diagnostics[-1]


def test_managed_pkg_config_handoff() -> None:
    helper = load_helper_module()
    prefix = Path("/managed/libisofs")
    env = {"PKG_CONFIG_LIBDIR": str(prefix / "lib/pkgconfig")}
    values = {"prefix": str(prefix), "libdir": str(prefix / "lib"),
              "includedir": str(prefix / "include")}
    with mock.patch.object(helper, "pkg_config_variable",
                           side_effect=lambda tool, name, env: values[name]):
        helper.verify_managed_pkg_config("/pkgconf", prefix, env)
        values["includedir"] = "/foreign/include"
        try:
            helper.verify_managed_pkg_config("/pkgconf", prefix, env)
        except RuntimeError as exc:
            assert "includedir mismatch" in str(exc)
        else:
            raise SystemExit("error: foreign libisofs include directory admitted")


def test_real_libisofs_pkg_config_paths() -> None:
    helper = load_helper_module()
    pkgconf = shutil.which("pkg-config") or shutil.which("pkgconf")
    cc = shutil.which("cc")
    if not pkgconf or not cc:
        return
    with tempfile.TemporaryDirectory() as td:
        root = Path(td).resolve()
        prefix = root / "managed"
        pc_dir = prefix / "lib/pkgconfig"
        include = prefix / "include/libisofs"
        foreign = root / "foreign"
        for path in (pc_dir, include, foreign):
            path.mkdir(parents=True)
        for path in (include, foreign):
            (path / "libisofs.h").write_text("/* test header */\n")
        pc = pc_dir / "libisofs-1.pc"
        env = os.environ.copy()
        helper.isolate_dependency_flag_env(env)
        env.update(PKG_CONFIG_PATH=str(pc_dir), PKG_CONFIG_LIBDIR=str(pc_dir))

        def write_pc(include_flag, libdir="${prefix}/lib"):
            pc.write_text(
                f"prefix={prefix}\nlibdir={libdir}\nincludedir=${{prefix}}/include\n"
                "Name: libisofs\nDescription: pkg-config handoff fixture\nVersion: 1.5.9\n"
                f"Cflags: -I{include_flag}\nLibs: -L${{libdir}} -lisofs\n"
            )

        # This spelling resolves to the right on-disk directory, but
        # QEMU's Meson checks the reported path verbatim.
        alias = root / "alias"
        alias.symlink_to(prefix, target_is_directory=True)
        write_pc(include, f"{alias}/lib")
        try:
            helper.verify_managed_pkg_config(pkgconf, prefix, env)
        except RuntimeError as exc:
            assert "libdir mismatch" in str(exc)
        else:
            raise AssertionError("bootstrap admitted libdir that Meson rejects")

        # The variable can be correct while Cflags actually chooses a
        # different libisofs.h. Exercise pkg-config and the real compiler
        # preprocessor, while stubbing Darwin linking/execution on Linux.
        real_run = helper.run_text
        def run(command, **kwargs):
            if kwargs.get("stage") in ("compile and link libisofs consumer probe",
                                        "execute libisofs consumer probe"):
                return ""
            return real_run(command, **kwargs)

        library = prefix / "lib/libisofs.dylib"
        with mock.patch.object(helper, "run_text", side_effect=run):
            write_pc(foreign)
            helper.verify_managed_pkg_config(pkgconf, prefix, env)
            diagnostics = []
            assert not helper.libisofs_link_probe(
                cc, pkgconf, static=False, expected_library=library,
                env=env, diagnostics=diagnostics)
            assert str(foreign / "libisofs.h") in diagnostics[-1], diagnostics

            write_pc(include)
            assert helper.libisofs_link_probe(
                cc, pkgconf, static=False, expected_library=library, env=env)


def test_runtime_owner_lookup_requires_explicit_install_prefix() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        prefix = root / "opt" / "vinroot"
        build = prefix / "src/QEMU/build"
        prefix.mkdir(parents=True)
        record = prefix / ".whp-runtime-bootstrap.identity.json"
        with mock.patch.dict(os.environ, {"PREFIX": str(prefix), "DESTDIR": "",
                                         "WHP_BOOTSTRAP_RUNTIME_PREFIX": "0"}), \
             mock.patch.object(helper.platform, "system", return_value="Darwin"), \
             mock.patch.object(helper, "select_c_compiler", return_value="/fixture/cc"), \
             mock.patch.object(helper, "build_libisofs",
                               side_effect=lambda build, cc, dest, shared: dest) as build_mock:

            def run(*extra):
                out, errors = io.StringIO(), io.StringIO()
                with contextlib.redirect_stdout(out), contextlib.redirect_stderr(errors):
                    code = helper.main(["--build-dir", str(build), "--mode", "force", *extra])
                return code, out.getvalue().strip(), errors.getvalue()

            broken = b"\xffnot a UTF-8 identity\n"
            record.write_bytes(broken)
            code, chosen, error = run()
            assert (code, chosen, error) == (0, str(build / "deps/libisofs"), "")
            assert record.read_bytes() == broken
            assert not build_mock.call_args.args[-1]

            for stale in (b'{"build_root": "/previous/build"}\n', broken):
                record.write_bytes(stale)
                build_mock.reset_mock()
                code, chosen, error = run("--install-prefix", str(prefix))
                assert code == 1 and not chosen, error
                assert "managed runtime prefix identity mismatch" in error, error
                assert str(record) in error and str(build) in error, error
                assert "GLib cache" not in error, error
                assert record.read_bytes() == stale
                build_mock.assert_not_called()

            record.unlink()
            code, chosen, error = run("--install-prefix", str(prefix))
            assert code == 0 and chosen == str(prefix), error
            assert json.loads(record.read_text(encoding="utf-8")) == {"build_root": str(build)}
            assert build_mock.call_args.args[-1]
            assert run("--install-prefix", str(prefix))[0] == 0
            reformatted = json.dumps({"build_root": str(build)}, indent=2)
            record.write_text(reformatted, encoding="utf-8")
            code, chosen, error = run("--install-prefix", str(prefix))
            assert code == 0 and chosen == str(prefix), error
            assert record.read_text(encoding="utf-8") == reformatted

            duplicate = '{"build_root":"/other","build_root":' + json.dumps(str(build)) + '}'
            record.write_text(duplicate, encoding="utf-8")
            code, chosen, error = run("--install-prefix", str(prefix))
            assert code == 1 and "identity mismatch" in error
            assert record.read_text(encoding="utf-8") == duplicate


def test_libisofs_uses_selected_compiler_and_pkg_config() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        compiler = root / "selected clang"
        compiler.touch()
        compiler.chmod(0o755)
        pkgconf = root / "selected pkgconf"
        pkgconf.write_text("#!/bin/sh\nprintf '%s\\n' /selected/provider\n",
                           encoding="utf-8")
        pkgconf.chmod(0o755)
        with mock.patch.dict(os.environ, {
            "CC": f"sccache '{compiler}'",
            "PKG_CONFIG": str(pkgconf),
        }), mock.patch.object(helper, "macos_settings",
                             return_value=("/selected/SDK", "arm64e", "14.0")), \
             mock.patch.object(helper, "libisofs_link_probe", return_value=True) as link:
            cc = helper.select_c_compiler()
            assert cc == str(compiler)
            assert helper.system_libisofs_usable(cc)
            link.assert_called_once_with(
                str(compiler), str(pkgconf), static=False,
                compile_flags=["-arch", "arm64e", "-isysroot", "/selected/SDK",
                               "-mmacosx-version-min=14.0"],
            )


def test_pkg_config_overrides_survive_configure_chdir() -> None:
    pkgconf = shutil.which("pkg-config")
    if not pkgconf:
        return
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        launch = root / "launch"
        output = root / "out"
        tools = launch / "tool dir"
        search = launch / "pc symlink"
        metadata = launch / "metadata"
        defaults = launch / "defaults"
        for directory in (tools, metadata, defaults, output):
            directory.mkdir(parents=True, exist_ok=True)
        search.symlink_to(metadata, target_is_directory=True)
        (tools / "custom-pkg-config").symlink_to(pkgconf)
        for directory, name, version in (
            (metadata, "libisofs-1", "1.5.9"),
            (defaults, "libisofs-1", "1.2.3"),
            (defaults, "whp-fallback", "2.0"),
        ):
            (directory / (name + ".pc")).write_text(
                f"Name: {name}\nDescription: metadata fixture\nVersion: {version}\n",
                encoding="utf-8",
            )
        env = dict(os.environ, SOURCE_DIR=str(ROOT), HOST_OS="Darwin",
                   WHP_MACOS_DEPENDENCY_PROVIDER="system", MACOS_ARCH_FLAGS="0",
                   DEVELOPER_DIR="/developer", SDKROOT="/SDK", MACOS_SDK_VERSION="14",
                   CC="cc", CXX="c++", OBJC="cc", CC_FOR_BUILD="cc",
                   CXX_FOR_BUILD="c++", OBJC_FOR_BUILD="cc", STRIP_FOR_BUILD="strip",
                   PKG_CONFIG="./tool dir/custom-pkg-config", WHP_PKG_CONFIG_SEED=pkgconf,
                   PKG_CONFIG_PATH="pc symlink::/absolute/unchanged",
                   PKG_CONFIG_LIBDIR="defaults", BUILD_SEEDS_DIR=str(ROOT / "seeds"))
        configure = (ROOT / "configure").read_text(encoding="utf-8")
        quote_start = configure.index("  meson_quote() {")
        quote_end = configure.index("\n\n", quote_start)
        machine_start = configure.index('  echo "nm = [$(meson_quote $nm)]"')
        machine_end = configure.index('  echo "ranlib =', machine_start)
        script = r'''
source "$SOURCE_DIR/scripts/whp-build/prepare-build.bash"
whp_prepare_host_tools
[[ "$("$PKG_CONFIG" --modversion libisofs-1)" == 1.5.9 ]]
cd "$1"
[[ "$("$PKG_CONFIG" --modversion libisofs-1)" == 1.5.9 ]]
[[ "$("$PKG_CONFIG" --modversion whp-fallback)" == 2.0 ]]
[[ "$PKG_CONFIG_PATH" == "$2/pc symlink::/absolute/unchanged" ]]
[[ "$PKG_CONFIG_LIBDIR" == "$2/defaults" ]]
[[ "$PKG_CONFIG_FOR_BUILD" == "$WHP_PKG_CONFIG_SEED" ]]
export PKG_CONFIG_LIBDIR=
whp_prepare_host_tools
[[ ${PKG_CONFIG_LIBDIR+x} == x && -z "$PKG_CONFIG_LIBDIR" ]]
pkg_config="$PKG_CONFIG"
python="$3"
cross="./config-meson.cross.new"
nm=nm
''' + configure[quote_start:quote_end] + "\n" + configure[machine_start:machine_end]
        result = subprocess.run(
            ["bash", "-euc", script, "pkg-config-test", str(output), str(launch), sys.executable],
            cwd=launch, env=env, capture_output=True, text=True, timeout=10,
        )
        assert result.returncode == 0, f"pkg-config configure handoff: {result.stderr}"
        machine = (output / "config-meson.cross.new").read_text(encoding="utf-8")
        for key in ("pkgconfig", "pkg-config"):
            line = next(line for line in machine.splitlines() if line.startswith(key + " = "))
            command = ast.literal_eval(line.split("=", 1)[1].strip())
            assert command == [str(tools / "custom-pkg-config")], line


def test_libisofs_runs_after_platform_and_provider_selection() -> None:
    # Exercise the production preparation sequence and its libisofs stage.
    # Stub unrelated toolchain/configuration work, not the handoff.
    prepare = (ROOT / "scripts/whp-build/prepare-build.bash").read_text(encoding="utf-8")
    body = prepare[prepare.index("flag_string_has_lto()"):]
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        prefix = root / "managed"
        (prefix / "lib/pkgconfig").mkdir(parents=True)
        (prefix / "lib/pkgconfig/libisofs-1.pc").touch()
        provider = root / "ports/bin/pkgconf"
        helper = root / "scripts/ensure-libisofs.py"
        helper.parent.mkdir()
        helper.write_text(
            "import os, sys\n"
            "assert os.environ['WHP_MACOS_ARCH'] == 'arm64e'\n"
            "assert os.environ['MACOSX_DEPLOYMENT_TARGET'] == '14.0'\n"
            "assert os.environ['PKG_CONFIG'] == os.environ['TEST_PKG_CONFIG']\n"
            "assert os.environ['PKG_CONFIG_PATH'] == '/selected/ports/pkgconfig'\n"
            "assert os.environ['WHP_ZLIB_PREFIX'] == '/artifact/zlib'\n"
            "assert sys.argv[-2:] == ['--mode', 'force']\n"
            "print(os.environ['TEST_LIBISOFS_PREFIX'])\n",
            encoding="utf-8",
        )
        fixture = r'''
whp_prepare_host_identity() { HOST_OS=Darwin; }
whp_prepare_build_defaults() { :; }
whp_apply_requested_build_targets() { :; }
whp_prepare_host_tools() {
    export WHP_MACOS_ARCH=arm64e MACOSX_DEPLOYMENT_TARGET=14.0
    export PKG_CONFIG="$TEST_PKG_CONFIG" PKG_CONFIG_PATH=/selected/ports/pkgconfig
}
whp_prepare_build_tools() { :; }
whp_prepare_configure_args() {
    [[ "${WHP_LIBISOFS_PREFIX:-}" == "$TEST_LIBISOFS_PREFIX" ]]
    [[ "$PKG_CONFIG_PATH" == "$TEST_LIBISOFS_PREFIX/lib/pkgconfig:/selected/ports/pkgconfig" ]]
}
whp_prepare_build
'''
        env = dict(os.environ, SOURCE_DIR=str(root), BUILD_DIR=str(root / "build"),
                   PYTHON=sys.executable, WHP_ZLIB_PREFIX="/artifact/zlib",
                   TEST_PKG_CONFIG=str(provider), TEST_LIBISOFS_PREFIX=str(prefix),
                   BOOTSTRAP_LIBISOFS="1", WHP_SHELL_PROBE_ONLY="0",
                   WHP_PORTABLE_PROBE_ONLY="0")
        result = subprocess.run(["bash", "-euc", body + fixture], env=env,
                                capture_output=True, text=True, timeout=10)
        assert result.returncode == 0, f"libisofs phase handoff: {result.stderr}"


def test_launcher_drops_previous_private_pkg_config_path() -> None:
    pkgconf = shutil.which("pkg-config")
    if not pkgconf:
        return
    # Run the launcher's real environment handoff without building QEMU.
    build = (ROOT / "build.sh").read_text(encoding="utf-8")
    begin = build.index("# This prefix is an output of the current bootstrap")
    end = build.index('if [ "${WHP_SHELL_PROBE_ONLY:-0}" = 1 ]; then', begin)
    handoff = build[begin:end] + '\n"$1" --variable=prefix libisofs-1\n'
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        current = root / "new-build"
        previous = root / "other build/deps/libisofs"
        system = root / "system"
        shared = root / "shared-build/deps/libisofs"
        for prefix in (previous, system, shared):
            pc = prefix / "lib/pkgconfig/libisofs-1.pc"
            pc.parent.mkdir(parents=True)
            pc.write_text(f"prefix={prefix}\nName: libisofs\n"
                          "Description: libisofs fixture\nVersion: 1.5.9\n",
                          encoding="utf-8")
        (previous / ".whp-libisofs-bootstrap").write_text(
            "LIBISOFS_GIT_COMMIT=private\n", encoding="utf-8")
        (shared / ".whp-libisofs-bootstrap").write_text(
            f"INSTALL_PREFIX={shared}\nLIBISOFS_GIT_COMMIT=shared\n",
            encoding="utf-8")
        alias = root / "aliased build"
        alias.symlink_to(previous.parent.parent, target_is_directory=True)

        def selected(shell, inherited, first, runtime=""):
            env = dict(os.environ, BUILD_DIR=str(current), PYTHON=sys.executable,
                       WHP_LIBISOFS_PREFIX=str(inherited),
                       PREFIX=str(runtime),
                       WHP_BOOTSTRAP_RUNTIME_PREFIX="1" if runtime else "0",
                       WHP_RUNTIME_INSTALL_PREFIX="/legacy/elsewhere",
                       PKG_CONFIG_PATH=os.pathsep.join(
                           (str(first / "lib/pkgconfig"), str(system / "lib/pkgconfig"))))
            return subprocess.check_output(
                [shell, "-eu", "-c", handoff, "launcher", pkgconf],
                cwd=root, env=env, text=True,
            ).strip()

        for shell in ("sh", "bash"):
            assert selected(shell, previous, previous) == str(system), shell
            assert selected(shell, previous, alias / "deps/libisofs") == str(system), shell
            assert selected(shell, shared, shared) == str(shared), shell
            assert selected(shell, previous, previous, previous) == str(previous), shell


def test_libtoolize_data_handoff() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory() as tmp:
        prefix = Path(tmp)
        tool = prefix / "bin/libtoolize"
        macro = prefix / "share/aclocal/libtool.m4"
        aux = prefix / "share/libtool/build-aux/ltmain.sh"
        companions = [macro.parent / name for name in (
            "ltoptions.m4", "ltsugar.m4", "ltversion.m4", "lt~obsolete.m4",
            "ltargz.m4", "ltdl.m4",
        )]
        aux_companions = [aux.parent / name for name in ("config.guess", "config.sub", "install-sh")]
        for path in (tool, macro, aux, prefix / ".whp-libtool-bootstrap",
                     *companions, *aux_companions):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("initial")
        initial = helper.libtoolize_data_marker(str(tool))
        for path in (macro, *companions, *aux_companions):
            path.write_text("updated")
            assert helper.libtoolize_data_marker(str(tool)) != initial
            path.write_text("initial")
            assert helper.libtoolize_data_marker(str(tool)) == initial
        companions[0].write_text("")
        try:
            helper.libtoolize_data_marker(str(tool))
        except RuntimeError as exc:
            assert str(companions[0]) in str(exc)
        else:
            raise SystemExit("error: empty Libtool companion macro accepted")
        companions[0].write_text("initial")
        aux.unlink()
        try:
            helper.libtoolize_data_marker(str(tool))
        except RuntimeError as exc:
            assert str(aux) in str(exc)
        else:
            raise SystemExit("error: incomplete Libtool data handoff accepted")


def test_darwin_compiler_target_contract() -> None:
    helper = load_helper_module()
    env = {"CFLAGS": "-arch arm64e", "CPPFLAGS": ""}
    macros = ("#define __APPLE__ 1\n#define __arm64e__ 1\n"
              "#define __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ 270200\n")
    with mock.patch.object(helper.platform, "system", return_value="Darwin"), \
         mock.patch.object(helper, "run_text", return_value=macros) as query:
        helper.verify_darwin_compiler_target("/clang", "arm64e", "27.2", env)
        assert "-arch" in query.call_args.args[0]
        for arch, deployment in (("arm64", "27.2"), ("arm64e", "27.3")):
            try:
                helper.verify_darwin_compiler_target("/clang", arch, deployment, env)
            except RuntimeError as exc:
                assert "mismatch" in str(exc)
            else:
                raise SystemExit("error: wrong compiler ABI/deployment admitted")


def test_private_libisofs_cpu_tuning() -> None:
    helper = load_helper_module()
    def compile_probe(command, **_kwargs):
        Path(command[-1]).write_bytes(b"object")

    for arch in ("arm64", "arm64e"):
        flags = f"-O3 -arch {arch} -isysroot /SDK -mmacosx-version-min=27.2"
        env = {"CFLAGS": flags, "CPPFLAGS": "-D_DARWIN_C_SOURCE=1"}
        with mock.patch.object(helper, "run_text", side_effect=compile_probe) as probe:
            helper.apply_libisofs_cpu_tuning("/clang", arch, env)
            probe.assert_not_called()
            assert env["CFLAGS"] == flags
            env["WHP_LIBISOFS_MTUNE"] = "apple-a18-pro"
            helper.apply_libisofs_cpu_tuning("/clang", arch, env)
            command = probe.call_args.args[0]
            assert command[:-1] == [
                "/clang", *flags.split(), "-D_DARWIN_C_SOURCE=1",
                "-mtune=apple-a18-pro", "-Werror", "-x", "c", "-c",
                os.devnull, "-o",
            ]
            assert Path(command[-1]).name == "probe.o"
            assert env["CFLAGS"] == flags + " -mtune=apple-a18-pro"
            assert "WHP_LIBISOFS_MTUNE" not in env

        env = {"CFLAGS": flags, "CPPFLAGS": "", "WHP_LIBISOFS_MTUNE": "apple-a18-pro"}
        with mock.patch.object(helper, "run_text", side_effect=RuntimeError("unsupported")):
            try:
                helper.apply_libisofs_cpu_tuning("/old-clang", arch, env)
            except RuntimeError as exc:
                assert str(exc) == "unsupported"
                assert env["CFLAGS"] == flags
            else:
                raise AssertionError("unsupported CPU tuning was admitted")

    env = {"CFLAGS": "-O3", "CPPFLAGS": "", "WHP_LIBISOFS_MTUNE": "help"}
    with mock.patch.object(helper, "run_text", return_value="Available CPUs"):
        try:
            helper.apply_libisofs_cpu_tuning("/clang", "arm64", env)
        except RuntimeError as exc:
            assert "produced no object file" in str(exc)
            assert env["CFLAGS"] == "-O3"
        else:
            raise AssertionError("CPU listing was accepted as a successful compile")

    for cpu, arch in (("native", "arm64"), ("apple-a18-pro+sme2", "arm64"),
                      ("apple-a18-pro -mcpu=native", "arm64"),
                      ("apple-a18-pro", "x86_64")):
        with mock.patch.object(helper, "run_text") as probe:
            try:
                helper.apply_libisofs_cpu_tuning("/clang", arch, {"WHP_LIBISOFS_MTUNE": cpu})
            except RuntimeError as exc:
                assert "WHP_LIBISOFS_MTUNE" in str(exc)
                probe.assert_not_called()
            else:
                raise AssertionError(f"unexpected libisofs tuning accepted: {cpu} / {arch}")

    with mock.patch.dict(os.environ, {"WHP_LIBISOFS_MTUNE": "apple-a18-pro"}), \
         mock.patch.object(helper.platform, "system", return_value="Darwin"), \
         mock.patch.object(helper, "select_c_compiler") as compiler, \
         mock.patch.object(helper, "bootstrap") as bootstrap, \
         contextlib.redirect_stderr(io.StringIO()) as errors:
        assert helper.main(["--build-dir", "/build"]) == 1
        assert helper.main(["--build-dir", "/build", "--mode", "force",
                            "--install-prefix", "/shared"]) == 1
        assert "requires BOOTSTRAP_LIBISOFS=1" in errors.getvalue()
        assert "private build" in errors.getvalue()
        compiler.assert_not_called()
        bootstrap.assert_not_called()


def test_zlib_handoff_rejects_wrong_arch() -> None:
    helper = load_helper_module()
    with mock.patch.object(helper.platform, "system", return_value="Darwin"), \
         mock.patch.object(helper, "macho_library_architectures", return_value=("arm64",)):
        try:
            helper.verify_zlib_handoff("/clang", Path("/z/lib/libz.a"),
                                       Path("/z/include"), "arm64e", {})
        except RuntimeError as exc:
            assert "expected only arm64e, found arm64" in str(exc)
        else:
            raise SystemExit("error: ARM64 archive admitted for ARM64e libisofs")


def test_libisofs_triple_cache_boundary() -> None:
    helper = load_helper_module()
    env = {
        "CFLAGS": "-arch arm64e -isysroot /SDK -mmacosx-version-min=27.2",
        "CPPFLAGS": "-D_DARWIN_C_SOURCE=1",
        "SDKROOT": "/SDK",
        "WHP_MACOS_ARCH": "arm64e",
        "host_alias": "aarch64-unknown-linux-gnu",
        "build_alias": "x86_64-unknown-linux-gnu",
        "target_alias": "powerpc-elf",
        "CONFIG_SITE": "/foreign/config.site",
        "ac_cv_host": "aarch64-unknown-linux-gnu",
        "lt_cv_sys_global_symbol_pipe": "foreign",
        "LT_SYS_LIBRARY_PATH": "/foreign/runtime",
        "LT_MULTI_MODULE": "yes",
        "LT_CYGPATH": "/foreign/cygpath",
        "LTCC": "/foreign/cc",
        "LTCFLAGS": "-arch ppc",
        "LIBTOOL": "/foreign/libtool",
        "LIBTOOLIZE": "/foreign/libtoolize",
        "_lt_private_test": "foreign",
        "libisofs_cv_cc_arm64e": "no",
    }
    selected_flags = env["CFLAGS"], env["CPPFLAGS"]
    helper.isolate_dependency_flag_env(env)
    assert env == {"SDKROOT": "/SDK", "WHP_MACOS_ARCH": "arm64e"}
    env["CFLAGS"], env["CPPFLAGS"] = selected_flags
    with mock.patch.object(helper, "compiler_target_marker",
                           side_effect=["CC_TARGET_IDENTITY=arm64e-old\\n",
                                        "CC_TARGET_IDENTITY=arm64e-new\\n"]) as probe:
        first = helper.libisofs_target_marker("/native/clang", env)
        second = helper.libisofs_target_marker("/native/clang", env)
        assert first != second
        assert probe.call_args.args[2] == [
            "-arch", "arm64e", "-isysroot", "/SDK",
            "-mmacosx-version-min=27.2", "-D_DARWIN_C_SOURCE=1",
        ]
        assert probe.call_args.kwargs["env"] == env


def test_relative_tools_survive_out_of_tree_build() -> None:
    helper = load_helper_module()
    make = helper.select_gnu_make()
    with tempfile.TemporaryDirectory(prefix="whp-libisofs-tools-") as tmp:
        root = Path(tmp).resolve()
        (root / "tools").mkdir()
        build = root / "build"
        build.mkdir()
        launcher = root / "tools/make"
        launcher.symlink_to(make)
        sed = root / "tools/sed"
        sed.symlink_to(shutil.which("sed"))
        shell = root / "tools/sh"
        shell.symlink_to("/bin/sh")
        old_cwd = Path.cwd()
        try:
            os.chdir(root)
            with mock.patch.dict(os.environ, {
                "MAKE_CMD": "./tools/make",
                "AUTOCONF": "./tools/make",
                "CC": "./tools/make",
                "SED": "./tools/sed",
            }):
                tools = (
                    (helper.select_gnu_make(), launcher, ["--version"]),
                    (helper.resolve_autotool("AUTOCONF", "autoconf"),
                     launcher, ["--version"]),
                    (helper.select_c_compiler(), launcher, ["--version"]),
                    (helper.select_sed(), sed, ["-n", "1p"]),
                    (helper.resolve_shell("./tools/sh", "CONFIG_SHELL"),
                     shell, ["-c", "exit 0"]),
                )
        finally:
            os.chdir(old_cwd)
        for tool, expected, args in tools:
            assert Path(tool) == expected, tool
            subprocess.run([tool, *args], cwd=build, input="fixture\n",
                           check=True, capture_output=True, text=True)


def test_parent_make_paths_stay_out_of_libisofs() -> None:
    helper = load_helper_module()
    make = helper.select_gnu_make()
    with tempfile.TemporaryDirectory(prefix="whp-libisofs-make-path-") as tmp:
        root = Path(tmp)
        for name in ("source", "caller"):
            path = root / name / "origin"
            path.parent.mkdir()
            path.write_text(name + "\n", encoding="utf-8")
        (root / "Makefile").write_text(
            'srcdir := source\n'
            'VPATH := $(srcdir)\n'
            'all: origin\n'
            '\t@cat "$<"\n', encoding="utf-8",
        )
        (root / "caller.mk").write_text(
            "override srcdir := caller\n", encoding="utf-8",
        )
        for variable, value in (
            ("MAKEFLAGS", "srcdir=caller"),
            ("GNUMAKEFLAGS", "VPATH=caller"),
            ("MAKEFILES", "caller.mk"),
        ):
            env = {"PATH": os.defpath, variable: value}
            helper.isolate_autotools_utility_env(env)
            result = subprocess.run([make, "all"], cwd=root, env=env,
                                    check=True, capture_output=True, text=True)
            assert result.stdout.strip() == "source", (variable, result.stdout)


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
            "error: libisofs retained caller Autotools utility overrides: "
            + ", ".join(leaked)
        )
    for name in ("AR", "RANLIB", "NM", "STRIP", "SED"):
        if name not in env:
            raise SystemExit(
                f"error: libisofs utility isolation erased intentional {name}"
            )


def test_dependency_flag_isolation() -> None:
    helper = load_helper_module()
    env = {name: f"poison-{name}" for name in helper.DEPENDENCY_FLAG_ENV}
    env.update({
        "AR": "/managed/llvm-ar",
        "RANLIB": "/managed/llvm-ranlib",
        "NM": "/managed/llvm-nm",
        "STRIP": "/managed/llvm-strip",
        "LIPO": "/managed/llvm-lipo",
    })
    helper.isolate_dependency_flag_env(env)
    leaked = [name for name in helper.DEPENDENCY_FLAG_ENV if name in env]
    if leaked:
        raise SystemExit(
            "error: libisofs retained caller compiler/linker policy: "
            + ", ".join(leaked)
        )
    for name in ("AR", "RANLIB", "NM", "STRIP", "LIPO"):
        if name not in env:
            raise SystemExit(
                f"error: libisofs flag isolation erased intentional {name}"
            )

def test_c_standard_policy() -> None:
    helper = load_helper_module()
    if helper.LIBISOFS_C_STANDARD != "gnu11":
        raise SystemExit(
            "error: libisofs bootstrap must follow QEMU GNU C11 policy"
        )
    expected = ["-std=gnu11", "-Werror=strict-prototypes"]
    if helper.libisofs_c_policy_flags() != expected:
        raise SystemExit(
            "error: libisofs GNU C compiler policy flags drifted"
        )


def test_cpp_define_policy() -> None:
    helper = load_helper_module()
    expected_darwin = ["-D_DARWIN_C_SOURCE=1"]
    if helper.libisofs_cpp_policy_flags("Darwin") != expected_darwin:
        raise SystemExit(
            "error: libisofs Darwin preprocessor policy drifted"
        )
    if helper.libisofs_cpp_policy_flags("Linux") != []:
        raise SystemExit(
            "error: libisofs Darwin preprocessor policy leaked to Linux"
        )
    forbidden = (
        "LIBISOFS_DARWIN_ABI64",
        "LIBISOFS_ARM64E_ABI",
        "_FILE_OFFSET_BITS",
        "HAVE_",
    )
    joined = " ".join(expected_darwin)
    if any(name in joined for name in forbidden):
        raise SystemExit(
            "error: libisofs wrapper predefines an Autoconf probe result"
        )


def test_qemu_bootstrap_source_pruning() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp-libisofs-prune-") as tmp:
        source = Path(tmp)
        for directory in helper.QEMU_UNUSED_SOURCE_DIRS:
            path = source / directory
            path.mkdir(parents=True, exist_ok=True)
            (path / "unused").write_text("unused\n", encoding="utf-8")
        for filename in helper.QEMU_UNUSED_SOURCE_FILES:
            path = source / filename
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("unused\n", encoding="utf-8")

        for filename in ("configure", "Makefile.in", "configure.ac", "Makefile.am", "acinclude.m4"):
            (source / filename).write_text("keep\n", encoding="utf-8")
        (source / "libisofs").mkdir()
        (source / "libisofs/core.c").write_text("keep\n", encoding="utf-8")

        helper.prune_qemu_bootstrap_source(source)

        for directory in helper.QEMU_UNUSED_SOURCE_DIRS:
            if (source / directory).exists():
                raise SystemExit(
                    f"error: QEMU libisofs bootstrap retained {directory}"
                )
        for filename in helper.QEMU_UNUSED_SOURCE_FILES:
            if (source / filename).exists():
                raise SystemExit(
                    f"error: QEMU libisofs bootstrap retained {filename}"
                )
        for filename in ("configure", "Makefile.in", "configure.ac", "Makefile.am", "acinclude.m4"):
            if not (source / filename).is_file():
                raise SystemExit(
                    f"error: QEMU libisofs bootstrap pruned required {filename}"
                )
        if not (source / "libisofs/core.c").is_file():
            raise SystemExit("error: QEMU libisofs bootstrap pruned library source")

def test_private_install_surface_contract() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp-libisofs-install-") as tmp:
        prefix = Path(tmp)
        (prefix / "lib").mkdir()
        (prefix / "lib/libisofs.6.dylib").write_bytes(b"library")
        (prefix / "lib/libisofs.dylib").symlink_to("libisofs.6.dylib")
        (prefix / "include/libisofs").mkdir(parents=True)
        (prefix / "include/libisofs/libisofs.h").write_text(
            "/* header */\n", encoding="utf-8"
        )
        (prefix / "lib/pkgconfig").mkdir()
        (prefix / "lib/pkgconfig/libisofs-1.pc").write_text(
            "Version: 1.5.9\n", encoding="utf-8"
        )
        (prefix / "lib/libisofs.la").write_text("metadata\n", encoding="utf-8")
        helper.prune_private_install_metadata(prefix)
        if (prefix / "lib/libisofs.la").exists():
            raise SystemExit("error: private libisofs install retained .la metadata")
        helper.verify_private_install_surface(prefix)
        (prefix / "lib/libSDL3.dylib").write_bytes(b"shared fixture")
        helper.verify_private_install_surface(prefix.resolve(), shared_prefix=True)
        (prefix / "lib/libSDL3.dylib").unlink()
        stale = prefix / "lib/libisofs.a"
        stale.touch()
        try:
            helper.verify_private_install_surface(prefix)
        except RuntimeError:
            pass
        else:
            raise SystemExit("error: shared-only libisofs accepted a static archive")
        stale.unlink()

        (prefix / "share/doc/libisofs/doc/html").mkdir(parents=True)
        try:
            helper.verify_private_install_surface(prefix)
        except RuntimeError as exc:
            if "**/doc/html" not in str(exc):
                raise SystemExit(
                    "error: private-install rejection lost artifact detail"
                )
        else:
            raise SystemExit(
                "error: private libisofs install accepted documentation output"
            )

def test_macho_library_architecture_contract() -> None:
    helper = load_helper_module()
    archive = Path("/tmp/libisofs.dylib")
    with mock.patch.object(helper.platform, "system", return_value="Darwin"):
        with mock.patch.object(
            helper, "select_macho_lipo", return_value="/managed/llvm-lipo"
        ):
            with mock.patch.object(
                helper, "run_text", return_value="arm64e \n"
            ) as run_text_mock:
                helper.verify_macho_library_architecture(archive, "arm64e")
                run_text_mock.assert_called_once_with(
                    ["/managed/llvm-lipo", "-archs", str(archive)]
                )

            with mock.patch.object(
                helper, "run_text", return_value="arm64 arm64e \n"
            ):
                try:
                    helper.verify_macho_library_architecture(archive, "arm64e")
                except RuntimeError as exc:
                    if "expected only arm64e" not in str(exc):
                        raise SystemExit(
                            "error: mixed-architecture libisofs diagnostic lost ABI detail"
                        )
                else:
                    raise SystemExit(
                        "error: mixed-architecture libisofs archive was accepted"
                    )

            with mock.patch.object(
                helper, "run_text", return_value="arm64 \n"
            ):
                try:
                    helper.verify_macho_library_architecture(archive, "arm64e")
                except RuntimeError:
                    pass
                else:
                    raise SystemExit(
                        "error: arm64 archive was accepted for arm64e"
                    )

def test_macos_deployment_contract() -> None:
    helper = load_helper_module()
    base_env = {
        "SDKROOT": "/tmp/whp-fake-macos-sdk",
        "WHP_MACOS_ARCH": "arm64e",
        "MACOSX_DEPLOYMENT_TARGET": "10.15",
    }
    with mock.patch.object(helper.platform, "system", return_value="Darwin"), \
         mock.patch.object(helper, "select_native_sdk", return_value="/tmp/whp-fake-macos-sdk"):
        with mock.patch.dict(os.environ, base_env, clear=False):
            try:
                helper.macos_settings()
            except RuntimeError as exc:
                if ">= 11.0" not in str(exc):
                    raise SystemExit(
                        "error: invalid arm64e deployment diagnostic lost ABI detail"
                    )
            else:
                raise SystemExit(
                    "error: libisofs accepted pre-11.0 arm64e deployment target"
                )

        base_env["MACOSX_DEPLOYMENT_TARGET"] = "11.0"
        with mock.patch.dict(os.environ, base_env, clear=False):
            _, arch, deployment = helper.macos_settings()
            if arch != "arm64e" or deployment != "11.0":
                raise SystemExit(
                    "error: valid arm64e deployment target was not preserved"
                )

        base_env["MACOSX_DEPLOYMENT_TARGET"] = "11"
        with mock.patch.dict(os.environ, base_env, clear=False):
            _, arch, deployment = helper.macos_settings()
            if arch != "arm64e" or deployment != "11":
                raise SystemExit(
                    "error: major-only arm64e deployment target was rejected"
                )

def test_sdk_metadata_replacement_invalidates_cache() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp-libisofs-sdk-cache-") as tmp:
        root = Path(tmp)
        sdk = root / "Fixture SDK.sdk"
        sdk.mkdir()
        settings = sdk / "SDKSettings.json"
        settings.write_text('{"Version":"27.2","Fixture":"old"}\n', encoding="utf-8")
        os.utime(settings, (1000, 1000))
        prefix = root / "install"
        for relative, contents in (
            ("lib/libisofs.dylib", b"test library"),
            ("lib/pkgconfig/libisofs-1.pc", b"Version: 1.5.9\n"),
            ("include/libisofs/libisofs.h", b"test header"),
        ):
            path = prefix / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(contents)

        def marker():
            workspace = helper.workspace_marker_text(
                cc="clang", cc_id="clang fixture", sdkroot=str(sdk),
                arch="arm64e", deployment="27.2", config_shell="/bin/sh",
                libtoolize="", libtoolize_id="", automake="", aclocal="",
                automake_version="", autoconf="", autoconf_version="", m4="",
                m4_id="", sed="", cflags="", cppflags="", ldflags="",
            )
            return helper.marker_text("same-source", workspace)

        with mock.patch.dict(os.environ, {"MACOS_SDK_VERSION": "27.2"}), \
             mock.patch.object(helper.platform, "system", return_value="Darwin"), \
             mock.patch.object(helper, "shell_identity", return_value="/bin/sh"):
            original = marker()
            cache = prefix / ".whp-libisofs-bootstrap"
            cache.write_text(original, encoding="utf-8")
            assert helper.cache_valid(prefix, marker())
            settings.write_text('{"Version":"27.2","Fixture":"new"}\n', encoding="utf-8")
            os.utime(settings, (1000, 1000))
            assert not helper.cache_valid(prefix, marker())

            # A missing JSON target must not hide a usable plist fallback.
            fallback = sdk / "SDKSettings.plist"
            fallback.write_bytes(plistlib.dumps({"Version": "27.2", "Fixture": "old"}))
            settings.unlink()
            settings.symlink_to("not-present.json")
            fallback_marker = marker()
            assert fallback_marker != original
            fallback.write_bytes(plistlib.dumps({"Version": "27.2", "Fixture": "new"}))
            assert marker() != fallback_marker


def test_archive_cache_tracks_library_source() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp-libisofs-source-id-") as tmp:
        root = Path(tmp)
        source = root / "archive"
        lib = source / "libisofs"
        lib.mkdir(parents=True)
        (source / "configure.ac").write_text("# fixture\n", encoding="utf-8")
        code = lib / "ecma119.c"
        code.write_bytes(b"before")
        with mock.patch.object(helper, "SUBMODULE_DIR", source):
            original = helper.archive_source_signature()
            os.utime(code, (1000, 1000))
            assert helper.archive_source_signature() == original
            code.write_bytes(b"after!")
            os.utime(code, (1000, 1000))
            updated = helper.archive_source_signature()
            assert updated != original, "stale cache key after changing ecma119.c"
            code.unlink()
            assert helper.archive_source_signature() != updated

        work = root / "work"
        source_copy = work / "source"
        prefix = root / "prefix"
        source_copy.mkdir(parents=True)
        obj = work / "ecma119.o"
        obj.write_bytes(b"old object")
        old_marker = helper.marker_text(original, "unchanged tools\n")
        new_marker = helper.marker_text(updated, "unchanged tools\n")
        (work / ".whp-libisofs-workspace").write_text(old_marker, encoding="utf-8")
        assert not helper.prepare_workspace(
            work, prefix, source_copy, new_marker, incremental=True,
        )
        assert not obj.exists(), "a changed source identity kept stale objects"


def test_shared_prefix_install_permission_check() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        prefix = root / "install prefix"
        prefix.mkdir()

        # Fresh shared prefixes need not contain a precreated install tree.
        helper.validate_shared_install_directories(prefix)
        assert not list(prefix.iterdir()), "preflight created install directories"

        headers = prefix / "include/libisofs"
        headers.mkdir(parents=True)
        if getattr(os, 'geteuid', lambda: 0)() != 0:
            for directory in (headers, prefix / "lib"):
                directory.mkdir(parents=True, exist_ok=True)
                directory.chmod(0o555)
                try:
                    try:
                        helper.validate_shared_install_directories(prefix)
                    except RuntimeError as exc:
                        assert "cannot write managed libisofs install directory" in str(exc)
                        assert str(directory) in str(exc)
                        assert "WHP_BOOTSTRAP_RUNTIME_PREFIX" in str(exc)
                    else:
                        raise AssertionError(f"preflight accepted read-only directory {directory}")
                    assert stat.S_IMODE(directory.stat().st_mode) == 0o555
                finally:
                    directory.chmod(0o755)

        headers.rmdir()
        outside = root / "unrelated"
        outside.mkdir()
        headers.symlink_to(outside, target_is_directory=True)
        try:
            helper.validate_shared_install_directories(prefix)
        except RuntimeError as exc:
            assert "refusing symlinked libisofs install directory" in str(exc)
            assert str(headers) in str(exc)
        else:
            raise AssertionError("preflight accepted redirected header directory")
        assert not list(outside.iterdir())
        assert not list(prefix.rglob(".whp-libisofs-write-*"))

def test_cache_stamp_replaces_readonly_file_atomically() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        stamp = root / ".whp-libisofs-workspace"
        stamp.write_text("old cache\n")
        stamp.chmod(0o444)
        with stamp.open() as previous:
            helper.publish_cache_stamp(stamp, "validated cache\n")
            assert previous.read() == "old cache\n"
            assert stat.S_IMODE(os.fstat(previous.fileno()).st_mode) == 0o444
        assert stamp.read_text() == "validated cache\n"
        assert list(root.iterdir()) == [stamp]

        with mock.patch.object(Path, "replace", side_effect=PermissionError("rename denied")):
            try:
                helper.publish_cache_stamp(stamp, "do not publish\n")
            except PermissionError:
                pass
            else:
                raise AssertionError("cache stamp replacement swallowed a permission error")
        assert stamp.read_text() == "validated cache\n"
        assert list(root.iterdir()) == [stamp], "failed publish left a temporary stamp"

        link = root / ".whp-libisofs-bootstrap"
        link.symlink_to(stamp)
        try:
            helper.publish_cache_stamp(link, "do not follow\n")
        except RuntimeError as exc:
            assert "symlinked" in str(exc)
        else:
            raise AssertionError("symlinked stamp accepted")
        assert link.is_symlink()
        assert stamp.read_text() == "validated cache\n"


def test_incremental_workspace() -> None:
    helper = load_helper_module()
    if not hasattr(helper, "incremental_build_enabled"):
        raise SystemExit("error: libisofs bootstrap has no incremental policy parser")
    if not hasattr(helper, "prepare_workspace"):
        raise SystemExit("error: libisofs bootstrap has no reusable workspace planner")

    with mock.patch.dict(os.environ, {}, clear=False):
        os.environ.pop("WHP_INCREMENTAL_BUILD", None)
        if not helper.incremental_build_enabled():
            raise SystemExit("error: libisofs incremental builds must default on")
        for value in ("1", "y", "yes", "true", "on"):
            os.environ["WHP_INCREMENTAL_BUILD"] = value
            if not helper.incremental_build_enabled():
                raise SystemExit(f"error: incremental value {value!r} was rejected")
        for value in ("0", "n", "no", "false", "off"):
            os.environ["WHP_INCREMENTAL_BUILD"] = value
            if helper.incremental_build_enabled():
                raise SystemExit(f"error: clean-build value {value!r} was ignored")
        os.environ["WHP_INCREMENTAL_BUILD"] = "broken"
        try:
            helper.incremental_build_enabled()
        except RuntimeError:
            pass
        else:
            raise SystemExit("error: invalid WHP_INCREMENTAL_BUILD was accepted")

    with tempfile.TemporaryDirectory(prefix="whp-libisofs-incremental-") as tmp:
        root = Path(tmp)
        work = root / "bootstrap/libisofs"
        source = work / "source"
        objects = work / "build"
        prefix = root / "deps/libisofs"
        source.mkdir(parents=True)
        objects.mkdir(parents=True)
        prefix.mkdir(parents=True)
        (source / "old-source.c").write_text("old", encoding="utf-8")
        (objects / "keep.o").write_text("object", encoding="utf-8")
        (prefix / "keep.pc").write_text("installed", encoding="utf-8")
        (work / ".whp-libisofs-workspace").write_text(
            "identity\n", encoding="utf-8"
        )

        reused = helper.prepare_workspace(
            work, prefix, source, "identity\n", incremental=True
        )
        if not reused:
            raise SystemExit("error: compatible libisofs workspace was not reused")
        if not (objects / "keep.o").is_file():
            raise SystemExit("error: incremental libisofs rebuild deleted objects")
        if not (prefix / "keep.pc").is_file():
            raise SystemExit("error: incremental libisofs rebuild deleted prefix")
        if source.exists():
            raise SystemExit("error: incremental libisofs rebuild kept stale source copy")

        source.mkdir(parents=True)
        (source / "new-source.c").write_text("new", encoding="utf-8")
        reused = helper.prepare_workspace(
            work, prefix, source, "different\n", incremental=True
        )
        if reused:
            raise SystemExit("error: incompatible libisofs workspace was reused")
        if (objects / "keep.o").exists() or (prefix / "keep.pc").exists():
            raise SystemExit("error: incompatible libisofs objects were preserved")

        objects.mkdir(parents=True, exist_ok=True)
        prefix.mkdir(parents=True, exist_ok=True)
        source.mkdir(parents=True, exist_ok=True)
        (objects / "clean.o").write_text("object", encoding="utf-8")
        (prefix / "clean.pc").write_text("installed", encoding="utf-8")
        (work / ".whp-libisofs-workspace").write_text(
            "different\n", encoding="utf-8"
        )
        reused = helper.prepare_workspace(
            work, prefix, source, "different\n", incremental=False
        )
        if reused:
            raise SystemExit("error: WHP_INCREMENTAL_BUILD=0 reused libisofs state")
        if (objects / "clean.o").exists() or (prefix / "clean.pc").exists():
            raise SystemExit("error: clean libisofs rebuild preserved old state")

        prefix.mkdir(parents=True, exist_ok=True)
        unrelated = prefix / "libSDL3.dylib"
        unrelated.write_bytes(b"keep")
        helper.prepare_workspace(work, prefix, source, "new identity",
                                 incremental=False, shared_prefix=True)
        assert unrelated.read_bytes() == b"keep"

def main() -> int:
    helper_module = load_helper_module()
    gitmodules = (ROOT / ".gitmodules").read_text(encoding="utf-8")
    config = (ROOT / "scripts/whp-config/config.py").read_text(encoding="utf-8")
    build = (ROOT / "build.sh").read_text(encoding="utf-8")
    helper = (ROOT / "scripts/ensure-libisofs.py").read_text(encoding="utf-8")
    meson = (ROOT / "meson.build").read_text(encoding="utf-8")
    workflow = (
        ROOT / ".github/workflows/native-llvm-macos.yml"
    ).read_text(encoding="utf-8")
    libisofs_root = ROOT / "toolchains/libisofs"
    libisofs_util = (
        (libisofs_root / "libisofs/util.c").read_text(encoding="utf-8")
        if (libisofs_root / "libisofs/util.c").is_file() else ""
    )
    libisofs_data_source = (
        (libisofs_root / "libisofs/data_source.c").read_text(encoding="utf-8")
        if (libisofs_root / "libisofs/data_source.c").is_file() else ""
    )
    libisofs_fs_local = (
        (libisofs_root / "libisofs/fs_local.c").read_text(encoding="utf-8")
        if (libisofs_root / "libisofs/fs_local.c").is_file() else ""
    )
    libisofs_bootstrap = (
        (libisofs_root / "bootstrap").read_text(encoding="utf-8")
        if (libisofs_root / "bootstrap").is_file() else ""
    )
    libisofs_configure = (
        (libisofs_root / "configure.ac").read_text(encoding="utf-8")
        if (libisofs_root / "configure.ac").is_file() else ""
    )
    libisofs_acinclude = (
        (libisofs_root / "acinclude.m4").read_text(encoding="utf-8")
        if (libisofs_root / "acinclude.m4").is_file() else ""
    )
    libisofs_makefile = (
        (libisofs_root / "Makefile.am").read_text(encoding="utf-8")
        if (libisofs_root / "Makefile.am").is_file() else ""
    )
    automake_root = ROOT / "toolchains" / "automake"
    automake_data = (
        (automake_root / "lib/am/data.am").read_text(encoding="utf-8")
        if (automake_root / "lib/am/data.am").is_file() else ""
    )
    automake_ltlib = (
        (automake_root / "lib/am/ltlib.am").read_text(encoding="utf-8")
        if (automake_root / "lib/am/ltlib.am").is_file() else ""
    )
    automake_driver = (
        (automake_root / "bin/automake.in").read_text(encoding="utf-8")
        if (automake_root / "bin/automake.in").is_file() else ""
    )
    autoconf_c = (
        (ROOT / "toolchains/autoconf/lib/autoconf/c.m4").read_text(
            encoding="utf-8"
        )
        if (ROOT / "toolchains/autoconf/lib/autoconf/c.m4").is_file() else ""
    )
    libisofs_node_header = (
        (libisofs_root / "libisofs/node.h").read_text(encoding="utf-8")
        if (libisofs_root / "libisofs/node.h").is_file() else ""
    )
    libisofs_node_source = (
        (libisofs_root / "libisofs/node.c").read_text(encoding="utf-8")
        if (libisofs_root / "libisofs/node.c").is_file() else ""
    )

    require(
        gitmodules,
        '[submodule "toolchains/libisofs"]',
        "libisofs submodule declaration",
    )
    require(gitmodules, "path = toolchains/libisofs", "libisofs submodule path")
    require(
        gitmodules,
        "url = https://github.com/retrochristian5000/libisofs.git",
        "WHP libisofs fork URL",
    )
    require(gitmodules, "branch = master", "libisofs fork branch")

    require(
        config,
        "Option('BOOTSTRAP_LIBISOFS', 'Host features', "
        "'Bootstrap/use WHP libisofs', 'choice', 'auto', "
        "('auto', 'y', 'n'))",
        "menuconfig libisofs bootstrap policy",
    )
    require(config, "'BOOTSTRAP_LIBISOFS',", "libisofs tri-state export")

    require(
        build,
        "BOOTSTRAP_LIBISOFS=${BOOTSTRAP_LIBISOFS:-auto}",
        "libisofs bootstrap default",
    )
    prepare = (ROOT / "scripts/whp-build/prepare-build.bash").read_text(encoding="utf-8")
    require(prepare, "scripts/ensure-libisofs.py", "libisofs bootstrap hook")
    require(prepare, "LIBISOFS_BOOTSTRAP_MODE=force", "forced fork policy")
    assert "scripts/ensure-libisofs.py" not in build, "libisofs ran before Darwin setup"
    runner = (ROOT / "builder.bash").read_text(encoding="utf-8")
    assert runner.index('whp_prepare_build "$@"') < runner.index("whp_configure_build")
    require(build, "WHP_LIBISOFS_PREFIX", "private libisofs prefix")
    require(build, "PKG_CONFIG_PATH=", "libisofs pkg-config handoff")

    require(helper, 'toolchains/libisofs', "pinned libisofs source path")
    require(helper, "reconcile_submodule(ROOT, SUBMODULE_REL)",
            "non-rollback libisofs submodule reconciliation")
    require(helper, "LIBISOFS_GIT_COMMIT=", "libisofs cache revision identity")
    require(helper, 'PKG_NAME = "libisofs-1"', "pkg-config identity")
    require(
        helper,
        'LIBISOFS_C_STANDARD = "gnu11"',
        "libisofs GNU C standard",
    )
    require(
        helper,
        "def libisofs_c_policy_flags(",
        "shared libisofs GNU C compiler policy",
    )
    require(
        helper,
        'compile_flags = ["-O3", *libisofs_c_policy_flags()]',
        "libisofs GNU C build policy",
    )
    require(
        helper,
        "*libisofs_c_policy_flags(),",
        "libisofs GNU C probe policy",
    )
    if '"-std=gnu11",' in helper:
        raise SystemExit(
            "error: libisofs bootstrap still hard-codes GNU C11 outside "
            "the shared compiler policy"
        )
    require(helper, '"-Werror=strict-prototypes"', "strict prototype policy")
    require(
        helper,
        'platform.system() != "Darwin"',
        "physical Darwin bootstrap guard",
    )
    require(helper, "#include <sys/types.h>", "strict-prototype POSIX types")
    require(helper, "#include <time.h>", "strict-prototype time types")
    require(helper, '_Static_assert(sizeof(off_t) == 8', "Darwin off_t ABI guard")
    require(helper, '_Static_assert(sizeof(time_t) == 8', "Darwin time_t ABI guard")
    require(helper, '_Static_assert(sizeof(ino_t) == 8', "Darwin inode ABI guard")
    require(helper, 'sizeof(iso_node_xinfo_func) == sizeof(void *)', "function-pointer ABI guard")
    require(helper, '__has_feature(ptrauth_calls)', "arm64e consumer PAC guard")
    require(helper, '"--enable-shared"', "shared-only fork bootstrap")
    require(helper, '"--disable-static"', "no static fork bootstrap")
    require(helper, '"--disable-demo"', "library-only libisofs bootstrap")
    require(helper, '"--disable-docs"', "documentation-free libisofs bootstrap")
    require(helper, '"--disable-xattr"', "QEMU xattr probe disable")
    require(helper, '"--disable-lfa-flags"', "QEMU Linux attribute disable")
    require(helper, '"--disable-projid"', "QEMU project-id disable")
    require(helper, '"--disable-dir-rec-size-check"', "QEMU directory-size debug disable")
    require(helper, '"--disable-debug"', "QEMU release CFLAGS policy")
    require(helper, '"install-libLTLIBRARIES"', "library install target")
    require(helper, '"install-data"', "stable data install target")
    if '[make, "install"]' in helper:
        raise SystemExit("error: libisofs helper regressed to blanket make install")
    require(
        helper,
        '"--disable-versioned-libs"',
        "static build source-path isolation",
    )
    require(helper, '"--disable-libjte"', "minimal libisofs bootstrap")
    require(helper, '"-Wl,-fatal_warnings"', "Darwin deployment mismatch rejection")
    require(helper, "def select_config_shell(", "configuration shell selector")
    require(helper, 'env["CONFIG_SHELL"] = config_shell', "CONFIG_SHELL routing")
    require(helper, 'env["SHELL"] = config_shell', "make shell routing")
    require(helper, 'env.pop("LIBTOOL", None)', "project-local Libtool isolation")
    require(helper, 'local_libtool = object_dir / "libtool"', "local Libtool check")
    require(helper, '[config_shell, "bootstrap"]', "bootstrap interpreter")
    require(helper, "def libisofs_link_probe(", "consumer link probe")
    require(
        helper,
        'probe.write_text(source, encoding="utf-8")',
        "consumer probe source materialization",
    )
    require(helper, "def command_failure_detail(", "structured command diagnostics")
    require(
        helper,
        "stage=\"generate libisofs Autotools files\"",
        "Autotools generation stage diagnostic",
    )
    require(
        helper,
        "stage=\"configure private libisofs build\"",
        "configure stage diagnostic",
    )
    require(
        helper,
        "stage=\"compile private libisofs dylib\"",
        "compile stage diagnostic",
    )
    require(
        helper,
        "stage=\"install private libisofs artifacts\"",
        "install stage diagnostic",
    )
    require(
        helper,
        "bootstrapped libisofs failed post-install consumer validation:",
        "post-install probe diagnostic",
    )
    require(
        helper,
        'iso_set_local_charset((char *) "UTF-8", 0);',
        "minimum-version iconv link probe",
    )
    if "iso_conv_name_chars(" in helper:
        raise SystemExit(
            "error: libisofs link probe raises the declared >=1.1.2 API minimum"
        )
    require(helper, "def find_shared_library(", "shared library cache guard")
    require(helper, '"-lz" not in static_flags', "zlib static dependency check")
    require(
        helper,
        '"-lpthread" not in static_flags',
        "pthread static dependency check",
    )
    require(helper, "def select_automake_pair(", "GNU Automake pair selector")
    require(helper, "def select_autoconf(", "GNU Autoconf selector")
    require(
        helper,
        'raise RuntimeError("AUTOMAKE and ACLOCAL must be supplied as a pair")',
        "Automake/aclocal pair admission",
    )
    require(
        helper,
        "if automake_version != aclocal_version:",
        "Automake/aclocal version coherence",
    )
    require(
        helper,
        "GNU Autoconf 2.69 or newer is required by libisofs",
        "Autoconf minimum-version guard",
    )
    require(helper, 'env["AUTOMAKE"] = automake', "Automake bootstrap handoff")
    require(helper, 'env["ACLOCAL"] = aclocal', "aclocal bootstrap handoff")
    require(helper, 'env["AUTOCONF"] = autoconf', "Autoconf bootstrap handoff")
    require(helper, 'env["ACLOCAL_PATH"] = ""', "aclocal macro-path isolation")
    require(helper, 'f"AUTOMAKE_VERSION={automake_version}\\n"', "Automake cache identity")
    require(helper, 'f"AUTOCONF_VERSION={autoconf_version}\\n"', "Autoconf cache identity")
    require(helper, '"ACLOCAL_PATH=ISOLATED\\n"', "aclocal cache identity")
    require(helper, "def select_gnu_libtool(", "GNU Libtool selector")
    require(helper, "def select_gnu_m4(", "GNU M4 selector")
    require(helper, '"--gnu", "--version"', "GNU M4 capability probe")
    require(helper, 'env["M4"] = m4', "GNU M4 Autotools handoff")
    require(helper, 'f"M4={m4}\\n"', "GNU M4 workspace identity")
    test_libtoolize_selector(helper_module)
    if '("glibtool", "libtool")' in helper:
        raise SystemExit(
            "error: libisofs bootstrap still selects a global libtool driver"
        )
    require(
        helper,
        '("glibtoolize", "libtoolize")',
        "macOS GNU libtoolize preference",
    )
    require(
        helper,
        'env["LIBTOOLIZE"] = libtoolize',
        "explicit libtoolize bootstrap handoff",
    )
    if 'libtool_arg = f"LIBTOOL={libtool}"' in helper:
        raise SystemExit(
            "error: libisofs still overrides its generated project-local libtool"
        )
    require(
        helper,
        "AUTOTOOLS_UTILITY_ENV = (",
        "Autotools utility isolation set",
    )
    require(
        helper,
        "DEPENDENCY_FLAG_ENV = (",
        "dependency compiler/linker flag isolation set",
    )
    require(
        helper,
        "def isolate_dependency_flag_env(",
        "dependency compiler/linker flag isolation helper",
    )
    require(
        helper,
        "isolate_dependency_flag_env(env)",
        "dependency compiler/linker flag isolation application",
    )
    require(helper, '"CPATH",', "ambient include-path isolation")
    require(helper, '"LIBRARY_PATH",', "ambient library-path isolation")
    require(helper, '"DYLD_FALLBACK_LIBRARY_PATH",', "Darwin runtime-path isolation")
    require(helper, '"PKG_CONFIG_SYSROOT_DIR",', "pkg-config sysroot isolation")
    require(
        helper,
        'probe_env["PKG_CONFIG_PATH"] = pc_dir',
        "private pkg-config probe isolation",
    )
    require(helper, 'env["CFLAGS"] = " ".join(compile_flags)', "owned CFLAGS")
    require(helper, 'env["CPPFLAGS"] = " ".join(cpp_flags)', "owned CPPFLAGS")
    require(helper, 'WHP_ZLIB_PREFIX', "managed zlib handoff")
    require(helper, 'cpp_flags.append(f"-I{zlib_include}")', "managed zlib include path")
    require(helper, 'dependency_link_flags.append(f"-L{zlib_lib}")', "managed zlib library path")
    require(helper, 'link_flags=dependency_link_flags', "managed zlib link probe path")
    require(
        helper,
        'env["LDFLAGS"] = " ".join(dependency_link_flags)',
        "dependency-owned LDFLAGS",
    )
    require(helper, '"CXXFLAGS=UNUSED\\n"', "C++ flag non-participation marker")
    require(helper, '"LINKER_POLICY=COMPILER_DEFAULT\\n"', "linker policy marker")
    expected_install_targets = (
        "install-libLTLIBRARIES",
        "install-data",
    )
    if helper_module.LIBISOFS_INSTALL_TARGETS != expected_install_targets:
        raise SystemExit(
            "error: libisofs private install targets drifted: "
            + repr(helper_module.LIBISOFS_INSTALL_TARGETS)
        )
    # Inspect actual make targets, not comments describing rejected names.
    if "install-pkgconfigDATA" in helper_module.LIBISOFS_INSTALL_TARGETS:
        raise SystemExit(
            "error: libisofs helper calls nonexistent Automake "
            "install-pkgconfigDATA target"
        )
    require(
        helper,
        'f"INSTALL_TARGETS={shlex.join(LIBISOFS_INSTALL_TARGETS)}\\n"',
        "libisofs install-target workspace identity",
    )
    if "append_flags(" in helper:
        raise SystemExit("error: libisofs still appends QEMU caller flags")
    if "link_flags=architecture_flags" in helper:
        raise SystemExit("error: libisofs duplicates Darwin ABI flags at link")
    require(
        helper,
        "def isolate_autotools_utility_env(",
        "Autotools utility isolation helper",
    )
    require(
        helper,
        "isolate_autotools_utility_env(env)",
        "Autotools utility isolation application",
    )
    require(helper, 'env["SED"] = sed', "explicit sed handoff")
    require(helper, 'f"SED={sed}\\n"', "sed workspace identity")
    require(
        helper,
        '    "INSTALL",',
        "INSTALL command-variable isolation",
    )
    require(helper, "WHP_INCREMENTAL_BUILD", "incremental libisofs policy")
    require(helper, "def prepare_workspace(", "incremental workspace planner")
    require(helper, ".whp-libisofs-workspace", "workspace identity marker")
    require(helper, "verify_private_install_surface(prefix)", "cache install-surface admission")
    require(helper, "def verify_macho_library_architecture(", "Mach-O ABI verifier")
    require(helper, "def verify_macho_install_name(", "Mach-O install name verifier")
    require(helper, '"-archs", str(library)', "archive-safe llvm-lipo architecture query")
    if "\"-verify_arch\"" in helper:
        raise SystemExit("error: libisofs helper still uses llvm-lipo -verify_arch on archives")
    require(helper, 'deployment_version[0] < 11', "Apple-silicon deployment guard")

    if libisofs_bootstrap:
        if "uname -s" in libisofs_bootstrap:
            raise SystemExit(
                "error: libisofs bootstrap still spawns uname to choose libtoolize"
            )
        require(
            libisofs_bootstrap,
            "command -v glibtoolize",
            "glibtoolize capability-based selection",
        )
        require(libisofs_bootstrap, 'ACLOCAL=${ACLOCAL:-aclocal}', "explicit aclocal selection")
        require(libisofs_bootstrap, 'AUTOCONF=${AUTOCONF:-autoconf}', "explicit Autoconf selection")
        require(libisofs_bootstrap, 'AUTOMAKE=${AUTOMAKE:-automake}', "explicit Automake selection")
        require(libisofs_bootstrap, "ACLOCAL_PATH=", "aclocal macro-path isolation")
        require(libisofs_bootstrap, '"$ACLOCAL" -I . --force || exit 1',
                "selected aclocal regeneration and failure handling")
        require(libisofs_bootstrap, '"$AUTOCONF" --force || exit 1',
                "selected Autoconf regeneration and failure handling")
        require(libisofs_bootstrap, "selected libtoolize did not provide",
                "required local Libtool macro set")
        require(libisofs_bootstrap, '"$AUTOCONF"', "selected Autoconf invocation")
        require(libisofs_bootstrap, '"$AUTOMAKE" --foreign', "selected Automake invocation")
        if "\naclocal -I .\n" in libisofs_bootstrap:
            raise SystemExit("error: libisofs bootstrap still invokes bare aclocal")
        if "\nautoconf\n" in libisofs_bootstrap:
            raise SystemExit("error: libisofs bootstrap still invokes bare autoconf")
        if "\nautomake --foreign" in libisofs_bootstrap:
            raise SystemExit("error: libisofs bootstrap still invokes bare automake")
    if libisofs_configure:
        require(
            libisofs_configure,
            "LT_CURRENT_MINUS_AGE=$((LT_CURRENT - LT_AGE))",
            "shell-native Libtool version arithmetic",
        )
        require(
            libisofs_configure,
            "libisofs_cv_darwin_abi64",
            "64-bit Darwin ABI configure probe",
        )
        require(
            libisofs_configure,
            "sizeof(ino_t) == 8",
            "Darwin ino_t width configure guard",
        )
        require(
            libisofs_configure,
            "LIBISOFS_DARWIN_ABI64",
            "validated Darwin ABI define",
        )
        require(
            libisofs_configure,
            "AC_CHECK_HEADERS_ONCE([stdint.h inttypes.h stdlib.h])",
            "one-shot standard header probes",
        )
        require(
            libisofs_configure,
            "AC_ARG_ENABLE([demo],",
            "optional libisofs demo configure switch",
        )
        require(
            libisofs_configure,
            "AM_CONDITIONAL([BUILD_DEMO]",
            "libisofs demo Automake conditional",
        )
        require(
            libisofs_configure,
            "AC_ARG_ENABLE([docs],",
            "optional libisofs documentation configure switch",
        )
        require(
            libisofs_configure,
            "AM_CONDITIONAL([BUILD_DOCS]",
            "libisofs documentation Automake conditional",
        )
        require(
            libisofs_configure,
            'AS_IF([test "x$enable_docs" = xyes]',
            "conditional Doxygen configure output",
        )
        require(
            libisofs_configure,
            "libisofs_user_cflags_set != xyes",
            "caller-owned CFLAGS policy guard",
        )
        require(
            libisofs_configure,
            "CFLAGS=\"-DNDEBUG $CFLAGS\"",
            "release semantic define",
        )
        if "expr $LT_CURRENT - $LT_AGE" in libisofs_configure:
            raise SystemExit(
                "error: libisofs still uses external expr for version arithmetic"
            )
        for option in (
            "debug",
            "libacl",
            "xattr",
            "xattr-h-pref-attr",
            "lfa-flags",
            "projid",
            "zlib",
            "libjte",
            "dir-rec-size-check",
            "versioned-libs",
            "ldconfig-at-install",
        ):
            require(
                libisofs_configure,
                f"AS_HELP_STRING([--enable-{option}]",
                f"modern Autoconf help string for --enable-{option}",
            )
        if "[  --enable-" in libisofs_configure:
            raise SystemExit(
                "error: libisofs configure.ac regained hand-formatted option help"
            )
    if libisofs_acinclude:
        require(
            libisofs_acinclude,
            '${libdir%/lib}/libdata/pkgconfig',
            "shell-native FreeBSD pkg-config path rewrite",
        )
        if "printf '%s\\n' \"$libdir\" | \"$SED\"" in libisofs_acinclude:
            raise SystemExit(
                "error: libisofs still spawns sed for a simple /lib suffix rewrite"
            )
        for macro in (
            "LIBBURNIA_SET_FLAGS",
            "LIBISOFS_PREFER_LLVM_TOOLS",
            "LIBISOFS_TARGET_SHIZZLE",
            "LIBBURNIA_CHECK_ICONV",
            "LIBBURNIA_ASSERT_ICONV",
            "LIBISOFS_ASSERT_VERS_LIBS",
            "LIBBURNIA_SET_PKGCONFIG",
            "LIBBURNIA_TRY_TIMEZONE",
        ):
            require(
                libisofs_acinclude,
                f"AC_DEFUN_ONCE([{macro}]",
                f"one-shot M4 definition for {macro}",
            )
        require(
            libisofs_acinclude,
            "AC_REQUIRE([AC_PROG_CC])",
            "compiler prerequisite declaration",
        )
        require(
            libisofs_acinclude,
            "AC_REQUIRE([AC_CANONICAL_HOST])",
            "canonical-host prerequisite declaration",
        )
        if "AC_DEFUN_ONCE([TARGET_SHIZZLE]" in libisofs_acinclude:
            raise SystemExit(
                "error: generic TARGET_SHIZZLE M4 namespace returned"
            )
        if "[  --enable-" in libisofs_acinclude:
            raise SystemExit(
                "error: libisofs acinclude.m4 regained hand-formatted option help"
            )
    if libisofs_makefile:
        require(
            libisofs_makefile,
            "nodist_pkgconfig_DATA =",
            "generated pkg-config data declaration",
        )
        require(
            libisofs_makefile,
            "libisofs-1.pc",
            "libisofs pkg-config metadata",
        )
    if libisofs_makefile:
        require(
            libisofs_makefile,
            "if BUILD_DEMO",
            "conditional demo build graph",
        )
        require(
            libisofs_makefile,
            "if BUILD_DOCS",
            "conditional documentation build graph",
        )
        require(
            libisofs_makefile,
            "doc:\tdoc/html",
            "documentation target remains standalone-only",
        )
        require(
            libisofs_makefile,
            "noinst_PROGRAMS =",
            "conditional demo program declaration",
        )
        require(
            libisofs_makefile,
            "demo/demo",
            "conditional demo program target",
        )
        require(
            libisofs_makefile,
            "-$(RM) -r demo/.libs",
            "Automake cleanup utility",
        )
        require(
            libisofs_makefile,
            '$(MKDIR_P) "$(docdir)/html"',
            "Automake directory creation utility",
        )
        require(
            libisofs_makefile,
            '$(RM) -r "$(docdir)"',
            "Automake uninstall cleanup utility",
        )
        if "$(mkinstalldirs)" in libisofs_makefile:
            raise SystemExit(
                "error: libisofs still uses deprecated mkinstalldirs"
            )
    if libisofs_node_header:
        require(
            libisofs_node_header,
            "iso_node_xinfo_func process;",
            "typed xinfo function-pointer storage",
        )
    if libisofs_node_source:
        require(
            libisofs_node_source,
            "info->process = proc;",
            "typed xinfo function-pointer assignment",
        )
        require(
            libisofs_node_source,
            "pos->process == proc",
            "typed xinfo function-pointer comparison",
        )
    if automake_ltlib:
        require(
            automake_ltlib,
            "install-%DIR%LTLIBRARIES:",
            "Automake Libtool install target template",
        )
        require(
            automake_ltlib,
            "--mode=install $(INSTALL)",
            "Automake Libtool installer contract",
        )
    if automake_data:
        require(
            automake_data,
            "install-%DIR%%PRIMARY%:",
            "Automake data/header install target template",
        )
    if automake_driver:
        require(
            automake_driver,
            "'link' => '$(CCLD) $(AM_CFLAGS) $(CFLAGS) $(AM_LDFLAGS) $(LDFLAGS) -o $@'",
            "Automake C link carries CFLAGS",
        )
    if autoconf_c:
        require(
            autoconf_c,
            "char $2 (void);",
            "Autoconf AC_CHECK_LIB strict prototype",
        )
        require(
            autoconf_c,
            "char $1 (void);",
            "Autoconf AC_CHECK_FUNC strict prototype",
        )

    if libisofs_util:
        require(
            libisofs_util,
            "char *iso_local_make_abspath(const char *path)",
            "local path namespace anchor",
        )
        require(
            libisofs_util,
            "if (path[0] == '/' || path[0] == 0)",
            "absolute host-path preservation",
        )
    if libisofs_data_source:
        require(
            libisofs_data_source,
            "absolute_path = iso_local_make_abspath(path);",
            "data-source path anchoring",
        )
        require(
            libisofs_data_source,
            "data->path = absolute_path;",
            "anchored data-source path ownership",
        )
    if libisofs_fs_local:
        require(
            libisofs_fs_local,
            "absolute_path = iso_local_make_abspath(path);",
            "local-filesystem path anchoring",
        )
        require(
            libisofs_fs_local,
            "if (child == NULL)",
            "root dot-dot guard",
        )

    require(
        meson,
        "dependency('libisofs-1', version: '>=1.1.2'",
        "QEMU libisofs dependency contract",
    )
    require(
        meson,
        "name: 'libisofs consumer link'",
        "Meson consumer link probe",
    )
    configure = (ROOT / "configure").read_text(encoding="utf-8")
    stage = (ROOT / "scripts/whp-build/configure.bash").read_text(encoding="utf-8")
    require(configure, "-Dprefer_static=false -Ddefault_library=shared",
            "dynamic library default")
    require(configure, "-Dprefer_static=true -Ddefault_library=static",
            "explicit static mode")
    require(configure, "-Dwhp_libisofs_prefix=$whp_libisofs_prefix",
            "persisted libisofs provider")
    require(configure, ".whp-libisofs-provider", "provider transition marker")
    require(configure, "--clearcache", "Meson dependency cache refresh")
    require(stage, "WHP_LIBISOFS_BOOTSTRAP_ID=", "same-prefix rebuild identity")
    require(meson, "link_args: [libisofs_dylib]", "exact managed dylib link")
    require(meson, "static: get_option('prefer_static')", "explicit link preference")
    require(meson, "#include <sys/types.h>", "Meson libisofs POSIX types")
    require(meson, "#include <time.h>", "Meson libisofs time types")
    require(
        meson,
        "#include <stdint.h>\n    #include <time.h>\n    #include <libisofs.h>",
        "Meson libisofs fixed-width integer types",
    )
    require(
        meson,
        "libisofs consumer link failed (check iconv and pkg-config dependencies)",
        "forced dependency diagnostic",
    )

    test_macos_workflow_schema(workflow, helper_module.LIBISOFS_BOOTSTRAP_SCHEMA)
    require(workflow, "autoconf automake", "Autotools CI dependencies")
    require(workflow, "libtool", "libtool CI dependency")
    if "glib libisofs libslirp" in workflow:
        raise SystemExit(
            "error: native macOS CI still installs Homebrew libisofs instead "
            "of exercising the pinned WHP fork"
        )

    test_standalone_libtoolize_call()
    test_gnu_m4_selector()
    test_command_failure_diagnostics()
    test_consumer_probe_materializes_source()
    test_exact_managed_library_probe()
    test_managed_pkg_config_handoff()
    test_real_libisofs_pkg_config_paths()
    test_runtime_owner_lookup_requires_explicit_install_prefix()
    test_libisofs_uses_selected_compiler_and_pkg_config()
    test_pkg_config_overrides_survive_configure_chdir()
    test_libisofs_runs_after_platform_and_provider_selection()
    test_launcher_drops_previous_private_pkg_config_path()
    test_relative_tools_survive_out_of_tree_build()
    test_parent_make_paths_stay_out_of_libisofs()
    test_autotools_utility_isolation()
    test_dependency_flag_isolation()
    test_libisofs_triple_cache_boundary()
    test_darwin_compiler_target_contract()
    test_private_libisofs_cpu_tuning()
    test_zlib_handoff_rejects_wrong_arch()
    test_libtoolize_data_handoff()
    test_c_standard_policy()
    test_cpp_define_policy()
    test_qemu_bootstrap_source_pruning()
    test_private_install_surface_contract()
    test_macho_library_architecture_contract()
    test_macos_deployment_contract()
    test_sdk_metadata_replacement_invalidates_cache()
    test_archive_cache_tracks_library_source()
    test_shared_prefix_install_permission_check()
    test_cache_stamp_replaces_readonly_file_atomically()
    test_incremental_workspace()
    print("WHP libisofs bootstrap wiring: verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
