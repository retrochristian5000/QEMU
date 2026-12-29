#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Managed Gawk bootstrap policy and root-seed regression checks."""

import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts/ensure-gawk.py"
spec = importlib.util.spec_from_file_location("whp_ensure_gawk", SCRIPT)
assert spec and spec.loader
gawk = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gawk)


def check():
    modules = (ROOT / ".gitmodules").read_text(encoding="utf-8")
    assert '[submodule "toolchains/gawk"]' in modules
    assert "https://github.com/retrochristian5000/gawk.git" in modules
    tree = subprocess.run(
        ["git", "-C", str(ROOT), "ls-tree", "HEAD", "--", "toolchains/gawk"],
        text=True, capture_output=True, check=False,
    )
    assert tree.returncode == 0 and tree.stdout.startswith("160000 commit "), (
        "managed Gawk must have a pinned Git submodule commit"
    )
    src = SCRIPT.read_text(encoding="utf-8")
    assert 'reconcile_submodule(ROOT, REL)' in src
    assert 'stage_source(revision, source)' in src
    assert 'validate_managed_gawk(built)' in src
    assert 'validate_managed_gawk(executable)' in src
    assert '"SOURCE_REVISION="' in src

    host = (ROOT / "scripts/whp-build/host-tools.sh").read_text()
    # The pinned Gawk source carries generated inputs; it must not use a
    # managed Autoconf that is still waiting to be built.
    assert host.index("BOOTSTRAP_AUTOMAKE=$(whp_normalize_auto_switch") < host.index("BOOTSTRAP_GAWK=$(whp_normalize_auto_switch")
    assert host.index("BOOTSTRAP_GAWK=$(whp_normalize_auto_switch") < host.index("BOOTSTRAP_AUTOCONF=$(whp_normalize_auto_switch")
    assert host.index("BOOTSTRAP_AUTOCONF=$(whp_normalize_auto_switch") < host.index("BOOTSTRAP_MAKE=$(whp_normalize_auto_switch")
    assert 'for required in ("configure", "Makefile.in", "awkgram.c",' in src
    assert 'command([config_shell, str(source / "configure"),' in src
    assert "autoreconf" not in src and "autom4te" not in src
    assert 'WHP_AWK_SEED=$WHP_GAWK_CMD' in host
    assert 'WHP_AWK_LOCKED=1' in host
    assert 'WHP_GAWK_SEED=$WHP_GAWK_CMD' in host
    assert 'GAWK=$WHP_GAWK_CMD' in host
    assert 'WHP_GAWK_LOCKED=1' in host
    assert 'export WHP_GAWK_SEED GAWK WHP_GAWK_LOCKED' in host
    assert "BOOTSTRAP_GAWK=1 requires" in host
    # General-purpose AWK no longer prefers GNU before native AWK.
    awk_seed = (ROOT / "seeds/awk.sh").read_text(encoding="utf-8")
    assert "for candidate in /usr/bin/awk /bin/awk nawk mawk awk gawk; do" in awk_seed
    gawk_seed = (ROOT / "seeds/gawk.sh").read_text(encoding="utf-8")
    for token in ("WHP_GAWK_SEED", "GAWK", "WHP_GAWK_LOCKED",
                  "GNU Awk ", "asorti(", "gensub("):
        assert token in gawk_seed, token
    config = (ROOT / "scripts/whp-config/config.py").read_text()
    assert "Option('BOOTSTRAP_GAWK', 'Host features'" in config
    assert "'BOOTSTRAP_GAWK'," in config
    build = (ROOT / "build.sh").read_text()
    assert 'WHP_AWK_BOOTSTRAP_SEED=$WHP_AWK_SEED' in build
    assert 'export WHP_AWK_BOOTSTRAP_SEED WHP_AWK_SEED' in build

    # Semantic rather than banner-only testing: any non-AWK executable fails.
    with tempfile.TemporaryDirectory(prefix="whp-gawk-policy-") as directory:
        fake = Path(directory) / "gawk"
        fake.write_text("#!/bin/sh\nprintf '%s\\n' 'GNU Awk 99.99'\n")
        fake.chmod(0o755)
        assert not gawk.validate_awk(fake)
        assert not gawk.validate_managed_gawk(fake)
        native = shutil.which("awk")
        if native:
            assert gawk.validate_awk(Path(native))
            # POSIX-compatible but non-GNU AWK is acceptable as a root seed,
            # not as a substitute for the pinned managed Gawk build.
            version = subprocess.run(
                [native, "--version"], capture_output=True, text=True,
                check=False,
            )
            if version.returncode or not version.stdout.startswith("GNU Awk "):
                assert not gawk.validate_managed_gawk(Path(native))

    # Prove the builder recovers the *root* seed after $AWK has been promoted.
    original = shutil.which("awk")
    if original:
        env = {
            "WHP_AWK_BOOTSTRAP_SEED": original,
            "WHP_AWK_SEED": "/not-yet-built/deps/gawk/bin/gawk",
            "AWK": "/not-yet-built/deps/gawk/bin/gawk",
        }
        with mock.patch.dict(os.environ, env, clear=False):
            assert gawk.seed_awk() == original

    # Drive the actual bootstrap's configure step through a selected
    # executable, replacing only the expensive compiler/Make operations.
    with tempfile.TemporaryDirectory(prefix="whp-gawk-shell-") as directory:
        base = Path(directory)
        trace = base / "trace"
        shell = base / "selected-shell"
        shell.write_text('#!/bin/sh\nprintf "%s\\n" "$1" >> "$TRACE"\n'
                         'exec /bin/sh "$@"\n')
        shell.chmod(0o755)
        make = base / "native-make"
        make.write_text('#!/bin/sh\n'
                        'if [ "$1" = --version ]; then printf "GNU Make 4.4\\n"; exit; fi\n'
                        'if [ "$3" = gawk ]; then touch "$2/gawk"; fi\n')
        make.chmod(0o755)

        def stage(_revision, destination):
            destination.mkdir(parents=True)
            for filename in ("Makefile.in", "awkgram.c", "command.c",
                             "support/Makefile.in"):
                path = destination / filename
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
            (destination / "configure").write_text(
                '#!/bin/sh\n'
                '[ "$CONFIG_SHELL" = "$WHP_BUILD_BASH" ] || exit 81\n'
                '[ "$SHELL" = "$CONFIG_SHELL" ] || exit 82\n')

        env = dict(os.environ, WHP_BUILD_BASH=str(shell), TRACE=str(trace),
                   CONFIG_SHELL="/wrong/sh", SHELL="/wrong/sh",
                   MAKE_CMD=str(make))
        with (
            mock.patch.dict(os.environ, env, clear=True),
            mock.patch.object(gawk, "seed_awk", return_value="/usr/bin/awk"),
            mock.patch.object(gawk, "reconcile_submodule", return_value="a" * 40),
            mock.patch.object(gawk, "select_native_cc", return_value="/usr/bin/cc"),
            mock.patch.object(gawk, "select_native_sdk", return_value=""),
            mock.patch.object(gawk, "select_bootstrap_cflags", return_value=""),
            mock.patch.object(gawk, "select_bootstrap_ldflags", return_value=""),
            mock.patch.object(gawk, "stage_source", side_effect=stage),
            mock.patch.object(gawk, "validate_managed_gawk", return_value=True),
        ):
            installed = gawk.bootstrap(base / "build")
        assert installed.is_file()
        assert trace.read_text().splitlines() == [
            "-c", str(base / "build/bootstrap/gawk/source/configure")]

    # These checks exercise shell selection without claiming to compile Gawk.
    print("Pinned Gawk root seed and promotion contracts: verified")


if __name__ == "__main__":
    check()
