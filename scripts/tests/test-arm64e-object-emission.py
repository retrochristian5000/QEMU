#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Audit Clang's emitted ARM64e Mach-O .o files before passing them to LLD."""

import argparse
from pathlib import Path
import re
import struct
import subprocess
import tempfile

ASM = """\
.text
.globl _whp_target
_whp_target:
 ret
.data
.p2align 3
.quad _whp_target@AUTH(ia,42,addr)
.quad _whp_target@AUTH(ib,513)
.quad _whp_target@AUTH(da,7,addr)
.quad _whp_target@AUTH(db,65535)
.quad _whp_target
"""
C = """\
typedef int (*callback_t)(int);
extern int whp_external(int);
callback_t whp_stored_callback = whp_external;
int whp_call(callback_t cb, int value) { return cb(value); }
"""
CPP = """\
struct WhpBase { virtual int run(int); virtual ~WhpBase(); };
int WhpBase::run(int n) { return n + 42; }
WhpBase::~WhpBase() {}
extern "C" int whp_virtual(WhpBase *p, int n) { return p->run(n); }
"""


def u32(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def run(argv):
    p = subprocess.run(argv, text=True, capture_output=True, check=False)
    if p.returncode:
        raise RuntimeError(f"{argv!r}: {p.stderr}")
    return p.stdout


def disassemble_symbol(objdump, path, symbol):
    # Whole-object PAC searches can pass because of unrelated functions.
    # Only examine the C++ virtual-dispatch entry point under test.
    output = run([objdump, "-d", "--disassemble-symbols=" + symbol,
                  str(path)]).lower()
    assert re.search(r"\b" + re.escape(symbol.lower()) + r"\s*>:", output), (
        f"{path.name}: llvm-objdump did not select {symbol}")
    return output


def parse_object(path, subtype):
    data = path.read_bytes()
    assert len(data) >= 32
    assert tuple(u32(data, k) for k in (0, 4, 8, 12)) == (
        0xFEEDFACF, 0x0100000C, subtype, 1), f"{path}: wrong Mach-O ABI"
    pos, end = 32, 32 + u32(data, 20)
    assert end <= len(data)
    sections = {}
    for _ in range(u32(data, 16)):
        assert pos + 8 <= end
        cmd, size = struct.unpack_from("<II", data, pos)
        assert size >= 8 and pos + size <= end
        if cmd == 0x19:  # LC_SEGMENT_64
            count = u32(data, pos + 64)
            assert pos + 72 + count * 80 <= pos + size
            for idx in range(count):
                sec = pos + 72 + 80 * idx
                name = data[sec:sec + 16].split(b"\0", 1)[0]
                seg = data[sec + 16:sec + 32].split(b"\0", 1)[0]
                file_off, rel_off, rel_count = (u32(data, sec + k)
                                                for k in (48, 56, 60))
                assert rel_off + rel_count * 8 <= len(data)
                relocs = {}
                for i in range(rel_count):
                    off, info = struct.unpack_from("<II", data, rel_off + i * 8)
                    relocs[off] = (info >> 28, (info >> 25) & 3,
                                    (info >> 24) & 1, (info >> 27) & 1)
                sections[(seg, name)] = (file_off, relocs)
        pos += size
    assert pos == end
    return data, sections


def emit(cc, target, source, output, *extra):
    run([cc, "-target", target, "-O0", "-c", str(source), "-o",
         str(output), *extra])
    return parse_object(output, 0x80000002 if target.startswith("arm64e-") else 0)


def emit_darwin_arch(cc, initial_target, selected_arch, source, output):
    # The native build supplies -arch, while external frontends may also
    # carry an initial -target. Confirm that the resulting object follows
    # the *effective* Darwin architecture, not the initial driver triple.
    run([cc, "-target", initial_target, "-arch", selected_arch,
         "-mmacosx-version-min=13.0", "-std=c++17", "-O2",
         "-c", str(source), "-o", str(output)])
    return parse_object(output, 0x80000002 if selected_arch == "arm64e" else 0)


def verify_apple_assembler(cc, root, cpu="apple-a18-pro"):
    """Check instruction words and ISA gates, not just the Mach-O subtype."""
    target = "arm64e-apple-macosx15.2"
    baseline = "add v0.4s, v1.4s, v2.4s\nretaa\n"
    baseline_words = (0x4EA28420, 0xD65F0BFF)
    sme2 = "add {z0.s-z1.s}, {z0.s-z1.s}, z0.s\n"
    sme2_word = 0xC1A0A300
    sve = "rdffr p0.b\n"  # Requires non-streaming SVE, not merely SME.
    sve_word = 0x2519F000
    cpu_flag = f"-mcpu={cpu}"
    tune_flag = f"-mtune={cpu}"

    def check(name, language, source, words, *flags):
        asm = root / (name + ".s")
        asm.write_text(".text\n" + source, encoding="utf-8")
        data, sections = emit(cc, target, asm, root / (name + ".o"),
                              "-x", language, *flags)
        offset, relocs = sections[(b"__TEXT", b"__text")]
        actual = struct.unpack_from(f"<{len(words)}I", data, offset)
        assert not relocs and actual == words, (
            f"{name}: expected {[hex(i) for i in words]}, got {[hex(i) for i in actual]}")

    def reject(name, source, feature, *flags):
        result = subprocess.run(
            [cc, "-target", target, *flags, "-x", "assembler", "-c", "-",
             "-o", str(root / (name + ".o"))],
            input=".text\n" + source, text=True, capture_output=True, check=False)
        diagnostic = rf"instruction requires: {re.escape(feature)}\b"
        assert result.returncode and re.search(diagnostic, result.stderr), (
            f"{name}: expected a {feature} diagnostic, got: {result.stderr}")

    # Use both Clang assembly paths; the encodings must not depend on CPP.
    for language in ("assembler", "assembler-with-cpp"):
        check(language, language, baseline + sme2, (*baseline_words, sme2_word),
              cpu_flag)
    check("tune-only", "assembler", baseline, baseline_words, "-march=armv8.3-a",
          tune_flag)
    reject("tune-only-sme2", sme2, "sme2", "-march=armv8.3-a", tune_flag)
    reject("apple-profile-sve", sve, "sve", cpu_flag)
    # Prove that the rejected instruction is valid under an ISA with SVE.
    check("generic-sve", "assembler", sve, (sve_word,), "-march=armv9.2-a",
          tune_flag)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--clang", required=True)
    ap.add_argument("--clangxx", required=True)
    ap.add_argument("--objdump", required=True)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory(prefix="whp-arm64e-objects-") as tmp:
        root = Path(tmp)
        verify_apple_assembler(args.clang, root)
        for name, source in (("auth.s", ASM), ("callback.c", C),
                             ("virtual.cc", CPP)):
            (root / name).write_text(source, encoding="utf-8")

        data, sections = emit(args.clang, "arm64e-apple-macosx13.0",
                              root / "auth.s", root / "auth.o")
        fileoff, relocs = sections[(b"__DATA", b"__data")]
        assert len(relocs) == 5
        expected = ((0, 42, 1), (1, 513, 0), (2, 7, 1), (3, 65535, 0))
        for i, (key, div, addr) in enumerate(expected):
            assert relocs[i * 8] == (11, 3, 0, 1)
            word = struct.unpack_from("<Q", data, fileoff + i * 8)[0]
            assert (word >> 63, (word >> 51) & 0xfff, word & 0xffffffff) == (1, 0, 0)
            assert (((word >> 49) & 3), ((word >> 32) & 65535),
                    ((word >> 48) & 1)) == (key, div, addr)
        assert relocs[32] == (0, 3, 0, 1)

        # Do not let plain arm64 inherit ARM64e pointer-signing relocations.
        # The rejected case proves we are running the corrected LLVM MC
        # object writer rather than merely a capable external assembler.
        rejected = subprocess.run(
            [args.clang, "-target", "arm64-apple-macosx13.0", "-c",
             str(root / "auth.s"), "-o", str(root / "invalid-arm64.o")],
            text=True, capture_output=True, check=False)
        assert rejected.returncode != 0, "plain arm64 accepted @AUTH"
        assert "authenticated pointer relocation requires arm64e Mach-O" in rejected.stderr, (
            f"unexpected rejection diagnostic: {rejected.stderr}")

        _, csec = emit(args.clang, "arm64e-apple-macosx13.0",
                       root / "callback.c", root / "callback-arm64e.o")
        assert [r[0] for r in csec[(b"__DATA", b"__data")][1].values()] == [11]
        e_dis = run([args.objdump, "-d", str(root / "callback-arm64e.o")]).lower()
        assert "blraa" in e_dis

        _, asec = emit(args.clang, "arm64-apple-macosx13.0",
                       root / "callback.c", root / "callback-arm64.o")
        assert [r[0] for r in asec[(b"__DATA", b"__data")][1].values()] == [0]
        a_dis = run([args.objdump, "-d", str(root / "callback-arm64.o")]).lower()
        assert "blr" in a_dis and "blraa" not in a_dis

        _, cppsec = emit(args.clangxx, "arm64e-apple-macosx13.0",
                         root / "virtual.cc", root / "virtual-arm64e.o",
                         "-std=c++17")
        count = sum(r[0] == 11 for (seg, name), (_, rels) in cppsec.items()
                    for r in rels.values() if name == b"__const")
        assert count >= 3, f"C++ vtable lost authenticated pointers: {count}"
        v_dis = disassemble_symbol(args.objdump, root / "virtual-arm64e.o",
                                   "_whp_virtual")
        assert "blraa" in v_dis

        # Native QEMU builds use -arch rather than just -target. Force an
        # initially ordinary ARM64 triple to ARM64e and then reverse it to
        # prove Clang++'s effective driver architecture becomes the Mach-O
        # CPU subtype. Both cases must retain their C++ call convention.
        _, arch_e_sections = emit_darwin_arch(
            args.clangxx, "arm64-apple-macosx13.0", "arm64e",
            root / "virtual.cc", root / "virtual-arch-arm64e.o")
        arch_e_count = sum(r[0] == 11
                           for (seg, name), (_, rels) in arch_e_sections.items()
                           for r in rels.values() if name == b"__const")
        assert arch_e_count >= 3, "Darwin -arch arm64e lost authenticated vtable"
        arch_e_dis = disassemble_symbol(
            args.objdump, root / "virtual-arch-arm64e.o", "_whp_virtual")
        assert any(x in arch_e_dis for x in ("blraa", "blrab", "braa", "brab"))

        emit_darwin_arch(args.clangxx, "arm64e-apple-macosx13.0", "arm64",
                         root / "virtual.cc", root / "virtual-arch-arm64.o")
        arch_a_dis = disassemble_symbol(
            args.objdump, root / "virtual-arch-arm64.o", "_whp_virtual")
        assert not any(x in arch_a_dis for x in (
            "blraa", "blrab", "braa", "brab")), (
            "Darwin -arch arm64 unexpectedly retained signed calls"
        )

        # An ARM64e subtype alone cannot guarantee PAC-call ABI conformance.
        # Clang++ deliberately permits -fno-ptrauth-calls; it produces the
        # same Mach-O subtype but unsigned BR/BLR virtual calls, which cannot
        # safely consume authenticated ARM64e vtables. Verify that both
        # unoptimized and release-like codegen expose this hazard.
        for opt in ("-O0", "-O2"):
            secure = root / ("virtual-pac-" + opt[1:] + ".o")
            insecure = root / ("virtual-unsigned-" + opt[1:] + ".o")
            emit(args.clangxx, "arm64e-apple-macosx13.0",
                 root / "virtual.cc", secure, "-std=c++17", opt)
            secure_dis = disassemble_symbol(args.objdump, secure,
                                            "_whp_virtual")
            assert any(x in secure_dis for x in ("blraa", "blrab", "braa", "brab")), (
                f"{opt}: Clang++ lost authenticated C++ virtual calls"
            )
            emit(args.clangxx, "arm64e-apple-macosx13.0",
                 root / "virtual.cc", insecure, "-std=c++17", opt,
                 "-fno-ptrauth-calls")
            unsafe_dis = disassemble_symbol(args.objdump, insecure,
                                            "_whp_virtual")
            assert not any(x in unsafe_dis for x in (
                "blraa", "blrab", "braa", "brab"
            )), f"{opt}: PAC opt-out did not disable signed virtual calls"
            assert re.search(r"\b(?:blr|br)\s+x[0-9]+\b", unsafe_dis), (
                f"{opt}: expected an unsigned branch from PAC opt-out"
            )
    print("ARM64e object emission: A18 Pro opcodes and ISA gates, -target/-arch "
          "subtype, PAC, signed/unsigned C++ virtual calls, C callbacks, ARM64 control passed")


if __name__ == "__main__":
    main()
