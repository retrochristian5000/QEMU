#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

import importlib.util
import os
import shutil
import struct
import subprocess
import tempfile
import tracemalloc
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]


def require(text: str, needle: str, label: str) -> None:
    if needle not in text:
        raise SystemExit(f"error: missing {label}: {needle}")



def load_helper_module():
    path = ROOT / "scripts/ensure-bash.py"
    spec = importlib.util.spec_from_file_location("whp_ensure_bash", path)
    if spec is None or spec.loader is None:
        raise SystemExit("error: could not load ensure-bash.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_macos_arch_identity() -> None:
    helper = load_helper_module()
    cases = {
        "arm64": "aarch64-apple-darwin25.0.0",
        "arm64e": "arm64e-apple-darwin25.0.0",
        "x86_64": "x86_64-apple-darwin25.0.0",
    }
    for arch, expected in cases.items():
        actual = helper.macos_host_triplet(arch, "25.0.0")
        if actual != expected:
            raise SystemExit(
                f"error: Bash host triplet mismatch for {arch}: "
                f"{actual} != {expected}"
            )

    expected_flags = [
        "-arch", "arm64e",
        "-isysroot", "/tmp/MacOSX.sdk",
        "-mmacosx-version-min=15.0",
    ]
    actual_flags = helper.macos_compile_flags(
        "/tmp/MacOSX.sdk", "arm64e", "15.0"
    )
    if actual_flags != expected_flags:
        raise SystemExit(
            "error: arm64e Bash compiler flags lost architecture/SDK policy"
        )

    try:
        helper.macos_host_triplet("arm64ec", "25.0.0")
    except RuntimeError:
        pass
    else:
        raise SystemExit("error: unsupported Bash ABI was accepted")


def test_arm64e_macho_subtype() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp-bash-arm64e-header-") as tmp:
        binary = Path(tmp) / "bash"
        cases = (
            ("arm64e", 0xFEEDFACF, 0x0100000C, 2, True),
            ("arm64e with capability bits", 0xFEEDFACF, 0x0100000C, 0x80000002, True),
            ("arm64 fallback", 0xFEEDFACF, 0x0100000C, 0, False),
            ("x86_64", 0xFEEDFACF, 0x01000007, 3, False),
            ("fat header", 0xCAFEBABE, 0x0100000C, 2, False),
        )
        for label, magic, cpu_type, cpu_subtype, expected in cases:
            binary.write_bytes(struct.pack("<III", magic, cpu_type, cpu_subtype))
            if helper.mach_o_is_arm64e(binary) != expected:
                raise SystemExit(f"error: Bash Mach-O subtype check: {label}")
        binary.write_bytes(bytes((0xCF, 0xFA)))
        if helper.mach_o_is_arm64e(binary):
            raise SystemExit("error: truncated Bash Mach-O header was accepted")
        binary.unlink()
        if helper.mach_o_is_arm64e(binary):
            raise SystemExit("error: missing Bash Mach-O binary was accepted")


def test_pinned_source_copy_ignores_dirty_checkout() -> None:
    helper = load_helper_module()
    if not hasattr(helper, "copy_bash_source"):
        raise SystemExit("error: Bash bootstrap has no isolated source-copy helper")

    with tempfile.TemporaryDirectory(prefix="whp-bash-source-copy-") as tmp:
        root = Path(tmp)
        source = root / "bash"
        destination = root / "copy"
        source.mkdir()
        subprocess.run(["git", "init", "-q", str(source)], check=True)
        subprocess.run(
            ["git", "-C", str(source), "config", "user.email", "whp@example.invalid"],
            check=True,
        )
        subprocess.run(
            ["git", "-C", str(source), "config", "user.name", "WHP Test"],
            check=True,
        )
        tracked = source / "configure"
        tracked.write_text("committed\n", encoding="utf-8")
        # An incompressible-size source member exercises the peak memory
        # behavior of git archive without requiring an actual Bash checkout.
        payload = source / "large-source.dat"
        payload_size = 8 * 1024 * 1024
        payload.write_bytes(b"0123456789abcdef" * (payload_size // 16))
        subprocess.run(
            ["git", "-C", str(source), "add", "configure", "large-source.dat"],
            check=True,
        )
        subprocess.run(
            ["git", "-C", str(source), "commit", "-q", "-m", "fixture"],
            check=True,
        )
        revision = subprocess.run(
            ["git", "-C", str(source), "rev-parse", "HEAD"],
            check=True,
            text=True,
            stdout=subprocess.PIPE,
        ).stdout.strip()

        tracked.write_text("dirty working tree\n", encoding="utf-8")
        original = helper.SUBMODULE_DIR
        try:
            helper.SUBMODULE_DIR = source
            tracemalloc.start()
            try:
                # The legacy subprocess.run(stdout=PIPE) path retains the
                # entire tar archive in memory. A streaming extraction must
                # not call it and must keep peak allocations bounded.
                with mock.patch.object(
                    helper.subprocess, "run",
                    side_effect=AssertionError("git archive must be streamed"),
                ):
                    helper.copy_bash_source(revision, destination)
                _, peak = tracemalloc.get_traced_memory()
            finally:
                tracemalloc.stop()
            if peak >= payload_size // 2:
                raise SystemExit(
                    f"error: Bash source extraction buffered too much RAM: "
                    f"{peak} bytes for {payload_size} archive payload bytes"
                )
            if (destination / "large-source.dat").stat().st_size != payload_size:
                raise SystemExit("error: Bash archive streaming lost source bytes")

            # A failed git archive must never leave a half-extracted tree.
            failed_destination = root / "failed-copy"
            try:
                helper.copy_bash_source("0" * 40, failed_destination)
            except RuntimeError as exc:
                if "could not archive pinned Bash revision" not in str(exc):
                    raise
            else:
                raise SystemExit("error: invalid Bash archive revision accepted")
            if failed_destination.exists():
                raise SystemExit("error: failed Bash archive left source files")
        finally:
            helper.SUBMODULE_DIR = original

        copied = (destination / "configure").read_text(encoding="utf-8")
        if copied != "committed\n":
            raise SystemExit(
                "error: Bash source copy used dirty working-tree contents"
            )
        if tracked.read_text(encoding="utf-8") != "dirty working tree\n":
            raise SystemExit("error: Bash source copy modified the checkout")

def test_bash_jobs_and_lean_publication() -> None:
    helper = load_helper_module()
    with mock.patch.dict(os.environ, {"JOBS": ""}):
        with mock.patch.object(helper.os, "cpu_count", return_value=16):
            assert helper.bootstrap_job_limit() == 2
        with mock.patch.object(helper.os, "cpu_count", return_value=1):
            assert helper.bootstrap_job_limit() == 1
    with mock.patch.dict(os.environ, {"JOBS": "7"}):
        assert helper.bootstrap_job_limit() == 7
    for invalid in ("0", "-2", "+3", "1.5", "7 jobs", "2147483648"):
        with mock.patch.dict(os.environ, {"JOBS": invalid}):
            try:
                helper.bootstrap_job_limit()
            except RuntimeError:
                pass
            else:
                raise SystemExit(f"error: Bash accepted invalid JOBS={invalid!r}")

    with tempfile.TemporaryDirectory(prefix="whp-bash-publish-") as tmp:
        root = Path(tmp)
        prefix = root / "deps" / "bash"
        old_bin = prefix / "bin" / "bash"
        old_bin.parent.mkdir(parents=True)
        old_bin.write_bytes(b"old shell")
        new_bin = root / "new-bash"
        new_bin.write_bytes(b"new shell")
        new_bin.chmod(0o755)

        # A failed staging copy must not destroy the old usable installation.
        with mock.patch.object(helper.shutil, "copy2",
                               side_effect=OSError("simulated disk error")):
            try:
                helper.publish_bash(new_bin, prefix, "MARKER=new\\n")
            except OSError:
                pass
            else:
                raise SystemExit("error: Bash staging failure was not reported")
        if old_bin.read_bytes() != b"old shell":
            raise SystemExit("error: Bash publication destroyed prior installation")

        helper.publish_bash(new_bin, prefix, "MARKER=new\\n")
        if old_bin.read_bytes() != b"new shell" or not os.access(old_bin, os.X_OK):
            raise SystemExit("error: Bash publication lost the executable")
        if (prefix / ".whp-bash-bootstrap").read_text() != "MARKER=new\\n":
            raise SystemExit("error: Bash publication lost its cache marker")
        if list(prefix.parent.glob("bash.old.*")):
            raise SystemExit("error: Bash publication left a stale backup")


def test_invalid_cached_executables_and_seed_environment() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp-bash-invalid-cache-") as tmp:
        path = Path(tmp) / "bash"
        path.write_bytes(b"not an executable")
        assert not helper.bash_usable(path)
        path.chmod(0o755)
        assert not helper.bash_usable(path)
        path.write_bytes(b"#!/no/such/interpreter\n")
        assert not helper.bash_usable(path)
        with mock.patch.object(helper.subprocess, "run",
                               side_effect=subprocess.TimeoutExpired("bash", 15)):
            assert not helper.bash_usable(path)

    with mock.patch.dict(os.environ, {
        "WHP_BUILD_BASH": "/stale/bash",
        "WHP_BUILD_BASH_ADMITTED": "1",
        "CONFIG_SHELL": "/stale/bash",
        "SHELL": "/stale/bash",
        "BASH_ENV": "/stale/hook",
        "CC": "/stale/cc",
        "INSTALL": "/stale/install",
        "CFLAGS": "-target wrong",
        "PATH": os.defpath,
    }, clear=True):
        env = helper.bash_bootstrap_environment("native-cc")
        assert env["CONFIG_SHELL"] == "/bin/sh"
        assert env["SHELL"] == "/bin/sh"
        assert env["CC"] == "native-cc"
        assert env["PATH"] == os.defpath
        assert not {"WHP_BUILD_BASH", "WHP_BUILD_BASH_ADMITTED", "BASH_ENV", "INSTALL", "CFLAGS"} & set(env)


def test_independent_shell_selection() -> None:
    helper = load_helper_module()
    with tempfile.TemporaryDirectory(prefix="whp bash shell ") as tmp:
        source = Path(tmp)
        support = source / "support"
        support.mkdir()
        wrapper = support / "whp-bootstrap-shell.zsh"
        # The fork CI checks the real wrapper and generated Makefiles. This
        # isolated test exercises QEMU's selection, lifetime and path handling.
        wrapper.write_text('#!/bin/zsh -f\n'
                           'exec /bin/zsh --emulate sh -f "$@"\n')
        wrapper.chmod(0o755)
        hook = source / "hook"
        hook.write_text("exit 78\n")
        settings = {"WHP_BASH_BOOTSTRAP_SHELL": "zsh",
                    "CONFIG_SHELL": "/stale/bash", "SHELL": "/stale/bash",
                    "BASH_ENV": str(hook), "ENV": str(hook),
                    "ZDOTDIR": str(source)}
        if Path("/bin/zsh").is_file():
            with mock.patch.dict(os.environ, settings, clear=False):
                with helper.bash_configure_shell(source) as selected:
                    assert " " not in selected and Path(selected).is_symlink()
                    env = helper.bash_bootstrap_environment("cc", selected)
                    assert env["CONFIG_SHELL"] == env["SHELL"] == selected
                    assert not {"BASH_ENV", "ENV", "ZDOTDIR"} & set(env)
                    probe = subprocess.run(
                        [selected, "-c", 'words="a b"; set -- $words; '
                         'test "$#" = 2 && test -n "$ZSH_VERSION"'],
                        env=env, check=False)
                    assert probe.returncode == 0
                assert not Path(selected).exists()

        # Explicit selection must not silently retry sh after a missing Zsh.
        wrapper.unlink()
        with mock.patch.dict(os.environ, settings, clear=False):
            try:
                with helper.bash_configure_shell(source):
                    raise AssertionError("invalid Zsh was accepted")
            except RuntimeError as exc:
                assert "requested Zsh" in str(exc)
        with mock.patch.dict(os.environ, {"WHP_BASH_BOOTSTRAP_SHELL": "auto"}):
            with mock.patch.object(helper.platform, "system", return_value="Darwin"):
                with helper.bash_configure_shell(source) as selected:
                    assert selected == "/bin/sh"
        with mock.patch.dict(os.environ, {"WHP_BASH_BOOTSTRAP_SHELL": "sh"}):
            with helper.bash_configure_shell(source) as selected:
                assert selected == "/bin/sh"


def test_archive_seed_handoff() -> None:
    helper = load_helper_module()
    with (
        tempfile.TemporaryDirectory(prefix="whp-root-tools-") as tmp,
        mock.patch.dict(os.environ, {"AR": "target-ar", "RANLIB": "target-ranlib",
                                     "ARFLAGS": "t"}, clear=True),
    ):
        for role in ("AR", "RANLIB"):
            tool = Path(tmp) / ("native " + role.lower())
            tool.write_text("#!/bin/sh\nexit 0\n")
            tool.chmod(0o755)
            os.environ["WHP_ARCHIVE_ROOT_" + role] = str(tool)
            os.environ[role + "_FOR_BUILD"] = str(tool)
        env = helper.bash_bootstrap_environment("cc")
        assert "ARFLAGS" not in env
        marker = helper.bash_archive_marker()
        for role in ("AR", "RANLIB"):
            assert env[role] == os.environ[role + "_FOR_BUILD"]
            assert f"{role}={env[role]}|" in marker
        Path(env["AR"]).write_text("#!/bin/sh\nexit 1\n")
        assert helper.bash_archive_marker() != marker
        for override in ("", env["AR"]):
            os.environ["RANLIB_FOR_BUILD"] = override
            try:
                helper.bash_archive_marker()
            except RuntimeError as exc:
                assert "RANLIB" in str(exc)
            else:
                raise AssertionError("changed root indexer allowed cache reuse")


def test_native_archive_cache() -> None:
    helper = load_helper_module()
    with (
        tempfile.TemporaryDirectory(prefix="whp-bash-tools-") as tmp,
        mock.patch.object(helper, "compiler_version", return_value="fixture cc"),
        mock.patch.dict(os.environ, {"WHP_NATIVE_BINUTILS_EARLY": "0"}),
    ):
        def marker() -> str:
            return helper.marker_text("a" * 40, "cc", "", "", "", "")

        original = marker()
        os.environ.update(AR="target-ar", RANLIB="target-ranlib", ARFLAGS="t")
        assert marker() == original
        prefix = Path(tmp) / "native tools"
        (prefix / "bin").mkdir(parents=True)
        tools = [prefix / "bin" / name for name in ("ar", "ranlib")]
        for tool in tools:
            tool.write_text("#!/bin/sh\nexit 0\n")
            tool.chmod(0o755)
            os.environ[tool.name.upper() + "_FOR_BUILD"] = str(tool)
        os.environ.update(WHP_NATIVE_BINUTILS_EARLY="1", WHP_NATIVE_BINUTILS_ADMITTED="1",
                          WHP_NATIVE_BINUTILS_PREFIX=str(prefix))
        # An early CPython promotion supersedes the independent roots.
        os.environ.update(WHP_ARCHIVE_ROOT_AR="/old/ar", WHP_ARCHIVE_ROOT_RANLIB="/old/ranlib")
        env = helper.bash_bootstrap_environment("cc")
        assert [env["AR"], env["RANLIB"]] == list(map(str, tools))
        current = marker()
        assert current != original and marker() == current
        for tool in tools:
            tool.write_text("#!/bin/sh\nexit 1\n")
            changed = marker()
            assert changed != current
            current = changed
        tools[1].unlink()
        try:
            marker()
        except RuntimeError as exc:
            assert "RANLIB" in str(exc)
        else:
            raise AssertionError("missing managed ranlib allowed cache reuse")


def test_verified_cache_does_not_rebuild() -> None:
    helper = load_helper_module()
    native = shutil.which("bash")
    assert native, "a native Bash is required for this fixture"
    with tempfile.TemporaryDirectory(prefix="whp-bash-reuse-") as tmp:
        root = Path(tmp)
        prefix = root / "deps/bash"
        cached = prefix / "bin/bash"
        cached.parent.mkdir(parents=True)
        shutil.copy(native, cached)
        with (
            mock.patch.object(helper, "ensure_bash_source", return_value="a" * 40),
            mock.patch.object(helper, "select_c_compiler", return_value="cc"),
            mock.patch.object(helper, "command_path", return_value="make"),
            mock.patch.object(helper, "macos_settings", return_value=("", "", "")),
            mock.patch.object(helper, "compiler_version", return_value="fixture cc"),
            mock.patch.object(helper, "copy_bash_source",
                              side_effect=RuntimeError("rebuild attempted")) as copy,
        ):
            marker = helper.marker_text("a" * 40, "cc", "", "", "", "")
            (prefix / ".whp-bash-bootstrap").write_text(marker)
            assert helper.bootstrap(root) == cached
            copy.assert_not_called()
            cached.write_bytes(b"not an executable")
            try:
                helper.bootstrap(root)
            except RuntimeError as exc:
                assert str(exc) == "rebuild attempted"
            else:
                raise AssertionError("corrupt cached Bash did not request rebuilding")


def main() -> int:
    gitmodules = (ROOT / ".gitmodules").read_text(encoding="utf-8")
    config = (ROOT / "scripts/whp-config/config.py").read_text(encoding="utf-8")
    build = (ROOT / "build.sh").read_text(encoding="utf-8")
    build += (ROOT / "scripts/whp-build/host-tools.sh").read_text(encoding="utf-8")
    helper = (ROOT / "scripts/ensure-bash.py").read_text(encoding="utf-8")

    require(gitmodules, '[submodule "toolchains/bash"]', "Bash submodule")
    require(gitmodules, "path = toolchains/bash", "Bash submodule path")
    require(
        gitmodules,
        "url = https://github.com/retrochristian5000/bash.git",
        "WHP Bash fork URL",
    )
    require(gitmodules, "branch = master", "Bash fork branch")
    require(
        config,
        "Option('BOOTSTRAP_BASH', 'Host features', 'Bootstrap/use WHP Bash'",
        "Bash bootstrap menu policy",
    )
    require(config, "'BOOTSTRAP_BASH',", "Bash tri-state shell export")
    require(build, "BOOTSTRAP_BASH=", "Bash default policy")
    require(build, "scripts/ensure-bash.py", "Bash bootstrap hook")
    require(build, "WHP_BUILD_BASH_EXPLICIT", "explicit Bash override")
    require(helper, "toolchains/bash", "pinned Bash source")
    require(helper, "reconcile_submodule(ROOT, SUBMODULE_REL)",
            "non-rollback Bash submodule reconciliation")
    require(helper, 'BASH_BOOTSTRAP_SCHEMA = "5"', "Bash cache schema")
    require(helper, "def bootstrap_job_limit()", "Bash bounded build jobs")
    require(helper, 'run_logged([make, "-j", str(jobs)]', "Bash make job handoff")
    require(helper, "def publish_bash(", "atomic lean Bash publication")
    require(helper, "publish_bash(built_bash, prefix, marker)", "Bash publication wiring")
    if 'run_logged([make, "install"]' in helper:
        raise SystemExit("error: Bash bootstrap invokes full legacy make install")
    require(helper, "BASH_GIT_COMMIT=", "Bash cache revision identity")
    require(helper, "BASH_HOST_TRIPLET=", "Bash host triplet cache identity")
    require(helper, "BASH_ABI_VARIANT=", "Bash ABI cache identity")
    require(helper, 'env.pop("INSTALL", None)', "INSTALL namespace isolation")
    require(helper, '"--without-bash-malloc"', "system malloc profile")
    require(helper, '"--disable-nls"', "minimal Bash profile")
    for feature in ("array-variables", "cond-command", "cond-regexp",
                    "dparen-arithmetic", "arith-for-command", "process-substitution"):
        require(helper, f'"--enable-{feature}"', f"required Bash feature {feature}")
    for option in (
        "--disable-readline",
        "--disable-history",
        "--disable-bang-history",
        "--disable-progcomp",
        "--disable-alias",
        "--disable-directory-stack",
        "--disable-coprocesses",
        "--disable-net-redirections",
        "--disable-restricted",
        "--disable-debugger",
        "--disable-function-import",
    ):
        require(helper, f'"{option}"', f"Bash lean profile {option}")
    require(
        helper,
        "BASH_REQUIRED_FEATURE_PROBE",
        "Bash required-feature runtime probe",
    )
    require(
        helper,
        "process-substitution",
        "Bash process-substitution feature guard",
    )
    require(
        helper,
        "whp_probe_array=(one two)",
        "Bash indexed-array feature guard",
    )
    require(helper, "darwin_target_flags(sdkroot, arch, deployment)", "shared Bash compiler spec")
    require(helper, "def macos_arch_usable(", "macOS Bash ABI probe")
    require(helper, "def mach_o_is_arm64e(", "ARM64e binary subtype check")
    require(
        helper, 'arch != "arm64e" or mach_o_is_arm64e(bash_path)',
        "ARM64e cache executable guard",
    )
    require(helper, 'f"--build={host_triplet}"', "Bash build triplet routing")
    require(helper, 'f"--host={host_triplet}"', "Bash host triplet routing")
    require(helper, '"support" / "config.sub"', "Bash triplet canonicalization")
    require(helper, "bash_machtype(built_bash)", "built Bash MACHTYPE validation")
    require(helper, "bash_matches_host(bash_path, host_triplet)", "cached Bash MACHTYPE validation")
    require(helper, "def copy_bash_source(", "isolated Bash source copy")
    require(helper, 'source_copy = work_dir / "source"', "Bash source workspace")
    require(helper, 'configure = source_copy / "configure"', "isolated configure input")
    if "bundled Bash submodule has tracked changes; commit them" in helper:
        raise SystemExit(
            "error: Bash bootstrap still rejects dirty working trees before "
            "using the pinned committed source"
        )
    test_macos_arch_identity()
    test_arm64e_macho_subtype()
    test_pinned_source_copy_ignores_dirty_checkout()
    test_bash_jobs_and_lean_publication()
    test_invalid_cached_executables_and_seed_environment()
    test_independent_shell_selection()
    test_archive_seed_handoff()
    test_native_archive_cache()
    test_verified_cache_does_not_rebuild()
    print("WHP Bash bootstrap wiring: verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
