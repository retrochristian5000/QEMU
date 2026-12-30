#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Test sed's selected ABI through real binary headers and bootstrap gates."""
import importlib.util
from pathlib import Path
import struct
import tempfile
from unittest.mock import patch

root = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("ensure_sed", root/"scripts/ensure-sed.py")
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)

def header(path, subtype=2, cpu=0x100000c, kind=2):
    path.write_bytes(struct.pack("<IIII", 0xfeedfacf, cpu, subtype, kind) + bytes(16))

with tempfile.TemporaryDirectory() as d:
    work = Path(d)
    sed = work/"sed"
    for subtype, cpu, kind, arch, expected in [
        (2,0x100000c,2,"arm64e",True),
        (0x80000002,0x100000c,2,"arm64e",True),
        (0,0x100000c,2,"arm64e",False),
        (2,0x100000c,1,"arm64e",False),
        (2,0x1000007,2,"arm64e",False),
        (0,0x100000c,2,"arm64",True),
        (2,0x100000c,2,"arm64",False),
        (3,0x1000007,2,"x86_64",True),
    ]:
        header(sed,subtype,cpu,kind)
        with patch.object(mod,"gnu_sed_usable",return_value=True) as semantic:
            assert mod.managed_sed_usable(sed,arch)==expected
            assert semantic.called==expected
    sed.write_bytes(bytes.fromhex("cafebabe")+bytes(28))
    assert not mod.darwin_binary_matches(sed,"arm64e")
    sed.write_bytes(bytes.fromhex("cffaedfe0c0000010200000002000000"))
    assert not mod.darwin_binary_matches(sed,"arm64e")
    # A misleading compiler may return success while writing the wrong slice.
    for object_subtype,exe_subtype,expected in [(0,2,False),(2,0,False),(2,2,True)]:
        calls=[]
        def run(command, **kwargs):
            calls.append(command)
            if "-o" in command:
                output=Path(command[command.index("-o")+1])
                header(output,object_subtype if "-c" in command else exe_subtype,
                       kind=1 if "-c" in command else 2)
                return ""
            return "whp-sed-native-cc"
        with patch.object(mod,"run_text",side_effect=run):
            try:
                mod.validate_configure_compiler("clang",{"CFLAGS":"-arch arm64e",
                                                    "LDFLAGS":"-arch arm64e"},work,"arm64e")
                assert expected
                assert len(calls)==3
            except RuntimeError as exc:
                assert not expected and "Mach-O" in str(exc)
                assert len(calls)<3
    with patch.object(mod.platform,"release",return_value="25.0.0"), \
         patch.object(mod,"run_text",return_value="arm64e-apple-darwin25.0.0") as canonical:
        assert mod.configure_host_args(work,"sh","arm64e",{}) == [
            "--build=arm64e-apple-darwin25.0.0","--host=arm64e-apple-darwin25.0.0"]
        canonical.return_value="aarch64-apple-darwin25.0.0"
        try:
            mod.configure_host_args(work,"sh","arm64e",{})
        except RuntimeError as exc:
            assert "changed arm64e host" in str(exc)
        else:
            raise AssertionError("silently lost arm64e")
        assert mod.configure_host_args(work,"sh","arm64",{}) == []

with tempfile.TemporaryDirectory() as d:
    source = Path(d)
    files = ("bootstrap", "bootstrap.conf", "configure.ac", "Makefile.am",
             "m4/whp-arm64e.m4", "build-aux/whp-arm64e-macho.sh",
             "gnulib/gnulib-tool", "gnulib/build-aux/config.guess",
             "gnulib/build-aux/config.sub")
    for name in files:
        p = source/name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(name)
    with patch.object(mod,"SUBMODULE_DIR",source):
        for name in files[4:]:
            before = mod.archive_source_signature()
            (source/name).write_text(name+" updated")
            assert mod.archive_source_signature()!=before

print("GNU sed arm64e compiler, linker, cache and configure handoff policy: verified")
