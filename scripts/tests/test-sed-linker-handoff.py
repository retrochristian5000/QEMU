#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify archive/linker provider handoff and preflight using real tools."""
import importlib.util
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("ensure_sed", root / "scripts/ensure-sed.py")
sed = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sed)
with tempfile.TemporaryDirectory() as tmp:
    p = Path(tmp)
    # A fake foreign PATH entry cannot replace the admitted build pair.
    provider = p / "native tools"
    provider.mkdir()
    cc = shutil.which("cc")
    assert cc
    for name in ("ar", "ranlib", "ld"):
        actual = shutil.which(name)
        assert actual
        tool = provider / name
        tool.write_text("#!/bin/sh\nprintf '%s\\n' " + name + " >> " +
                        shlex.quote(str(p / "calls")) + "\nexec " +
                        shlex.quote(actual) + ' "$@"\n')
        tool.chmod(0o755)
    source = dict(os.environ, AR="foreign-ar", RANLIB="foreign-ranlib", LD="foreign-ld",
                  AR_FOR_BUILD=str(provider / "ar"), RANLIB_FOR_BUILD=str(provider / "ranlib"),
                  WHP_ARCHIVE_ROOT_AR=str(provider / "ar"), WHP_ARCHIVE_ROOT_RANLIB=str(provider / "ranlib"),
                  LD_FOR_BUILD=str(provider / "ld"), ARFLAGS="foreign")
    for name in ("WHP_NATIVE_BINUTILS_EARLY", "WHP_NATIVE_BINUTILS_ADMITTED"):
        source.pop(name, None)
    env = sed.sed_bootstrap_environment(source, cc, "make", "/seed/sed", "m4",
                                        "/bin/sh", "autopoint", "")
    assert env["AR"] == source["AR_FOR_BUILD"] and env["RANLIB"] == source["RANLIB_FOR_BUILD"]
    assert env["LD"] == source["LD_FOR_BUILD"] and env["ARFLAGS"] == "cr"
    before = sed.sed_linker_identity(env)
    with (provider / "ar").open("a") as f:
        f.write("# changed binary identity\n")
    assert sed.sed_linker_identity(env) != before
    # Tool aliases preserve argv[0] and prevent whitespace splitting.
    env["LDFLAGS"] = sed.selected_linker_flag(env, p / "bridge")
    sed.validate_configure_compiler(cc, env, p / "work")
    assert {"ar", "ranlib", "ld"} <= set((p / "calls").read_text().splitlines())
    for name in ("AR", "RANLIB", "LD"):
        assert " " not in env[name]
    # Missing archive member/index must fail *before* any cached installation
    # can be deleted by the bootstrap.
    env["AR"] = shutil.which("true")
    try:
        sed.validate_configure_compiler(cc, env, p / "work")
    except RuntimeError as exc:
        assert "configure compiler cannot compile/link/run" in str(exc)
    else:
        raise AssertionError("exit-zero archiver without archive accepted")
    # Managed pair wins over the independent root but still fails closed.
    managed = p / "managed"
    (managed / "bin").mkdir(parents=True)
    for name in ("ar", "ranlib"):
        (managed / "bin" / name).symlink_to(provider / name)
    promoted = dict(source, WHP_NATIVE_BINUTILS_EARLY="1", WHP_NATIVE_BINUTILS_ADMITTED="1",
                    WHP_NATIVE_BINUTILS_PREFIX=str(managed),
                    AR_FOR_BUILD=str(managed / "bin/ar"), RANLIB_FOR_BUILD=str(managed / "bin/ranlib"))
    result = sed.sed_bootstrap_environment(promoted, cc, "make", "sed", "m4", "/bin/sh", "autopoint", "")
    assert result["AR"] == promoted["AR_FOR_BUILD"]
    (managed / "bin/ranlib").unlink()
    try:
        sed.sed_bootstrap_environment(promoted, cc, "make", "sed", "m4", "/bin/sh", "autopoint", "")
    except RuntimeError:
        pass
    else:
        raise AssertionError("missing promoted ranlib accepted")
print("GNU sed root/managed archive and selected linker handoff, preflight and cache identity passed")
