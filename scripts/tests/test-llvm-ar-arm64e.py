#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check LLVM ar/ranlib ARM64e Mach-O member integrity and Darwin archive index.

Portable cross-compile tests need no Apple SDK; --sdkroot adds an Apple-ld link
smoke proving actual archive member extraction and the final Mach-O subtype.
"""
import argparse
from collections import Counter
from pathlib import Path
import struct
import subprocess
import tempfile

CPU_ARM64 = 0x0100000c
SUBTYPE_ARM64E_ABI0 = 0x80000002
SUBTYPE_ARM64E_MACOS_EXEC_ABI1 = 0x81000002


def run(args):
    p = subprocess.run(args, capture_output=True, text=True, check=False)
    if p.returncode:
        raise RuntimeError(f"{args!r}: {p.stderr}")
    return p.stdout


class ArchiveProbeError(ValueError):
    """Archive admission failed independently of Python optimization."""


def require(condition, message):
    if not condition:
        raise ArchiveProbeError(message)


def member_matches(actual, expected):
    # Darwin ar includes alignment padding in the member's recorded size.
    # Never strip arbitrary bytes from the object or ignore ABI differences.
    padding = (-len(expected)) % 8
    return actual == expected or actual == expected + b"\n" * padding


def check_macos_executable(data):
    # ld64 marks macOS main executables with PAC ABI version 1. This
    # differs from ABI 0 in relocatable objects, dylibs and bundles.
    require(len(data) >= 32, "truncated linked Mach-O executable header")
    magic, cpu, subtype, filetype = struct.unpack_from("<4I", data)
    require((magic, cpu, subtype, filetype) == (
        0xfeedfacf, CPU_ARM64, SUBTYPE_ARM64E_MACOS_EXEC_ABI1, 2
    ), f"wrong linked macOS ARM64e executable header: magic={magic:#010x} "
       f"cpu={cpu:#010x} subtype={subtype:#010x} type={filetype:#x}; "
       f"expected ARM64e MH_EXECUTE subtype {SUBTYPE_ARM64E_MACOS_EXEC_ABI1:#010x}")


def exports(data):
    require(len(data) >= 32, "truncated Mach-O member")
    magic, cpu, subtype, filetype, ncmds, cmdsize = struct.unpack_from("<6I", data)
    require((magic, cpu, subtype, filetype) == (
        0xfeedfacf, CPU_ARM64, SUBTYPE_ARM64E_ABI0, 1
    ), f"wrong ARM64e ABI header: cpu={cpu:#x} subtype={subtype:#x} type={filetype}")
    require(32 + cmdsize <= len(data), "truncated load commands")
    pos = 32
    symtab = None
    for _ in range(ncmds):
        require(pos + 8 <= 32 + cmdsize, "truncated load command header")
        cmd, size = struct.unpack_from("<II", data, pos)
        require(size >= 8 and pos + size <= 32 + cmdsize, "invalid load command size")
        if cmd == 2:  # LC_SYMTAB
            require(size >= 24 and symtab is None, "invalid or duplicate LC_SYMTAB")
            symtab = struct.unpack_from("<4I", data, pos + 8)
        pos += size
    require(pos == 32 + cmdsize and symtab is not None, "missing or malformed LC_SYMTAB")
    symoff, nsyms, stroff, strsize = symtab
    require(symoff + nsyms * 16 <= len(data) and stroff + strsize <= len(data),
            "truncated Mach-O symbol or string table")
    result = []
    for i in range(nsyms):
        strx, flags, _, _, _ = struct.unpack_from("<IBBHQ", data, symoff + i * 16)
        if flags & 0xe0 or not flags & 1 or (flags & 0xe) == 0:
            continue
        require(strx < strsize, "invalid Mach-O symbol name offset")
        end = data.find(b"\0", stroff + strx, stroff + strsize)
        require(end >= 0, "unterminated Mach-O symbol name")
        result.append(data[stroff + strx:end].decode("utf-8"))
    return result


def nm_exports(nm, path, arch=None):
    # Explicit architecture selection is essential on a universal binary:
    # the host-default slice may not be the QEMU target ABI.
    # Without --export-symbols, archive-member headings contaminate the
    # just-symbols output, including on universal Mach-O archive slices.
    command = [nm, "--defined-only", "--extern-only",
               "--export-symbols", "--format=just-symbols"]
    if arch is not None:
        command.append("--arch=" + arch)
    names = run([*command, str(path)])
    return Counter(names.splitlines())


def check_nm(nm, archive, expected_objects):
    # The Mach-O parser checks the index's per-member offsets; llvm-nm is
    # an independent verification of the public exported-symbol inventory.
    expected = Counter()
    for object_path in expected_objects:
        object_symbols = Counter(exports(object_path.read_bytes()))
        assert nm_exports(nm, object_path) == object_symbols, (
            f"llvm-nm disagrees with Mach-O exports: {object_path.name}")
        expected.update(object_symbols)
    assert nm_exports(nm, archive) == expected, (
        f"llvm-nm archive symbols differ from object exports: {archive.name}")


def members(data):
    require(data.startswith(b"!<arch>\n"), "not a regular BSD/Darwin archive")
    pos = 8
    out = []
    while pos < len(data):
        require(pos + 60 <= len(data), "truncated ar header")
        hdr = data[pos:pos + 60]
        require(hdr[58:60] == bytes((96, 10)), "invalid ar header terminator")
        raw = hdr[:16].decode("ascii").strip()
        size = int(hdr[48:58].decode("ascii").strip())
        require(0 <= size <= len(data) - pos - 60, "invalid or truncated ar member size")
        body = data[pos + 60:pos + 60 + size]
        if raw.startswith("#1/"):
            name_len = int(raw[3:])
            require(0 <= name_len <= size, "invalid BSD member name length")
            name = body[:name_len].rstrip(b"\0").decode("utf-8")
            body = body[name_len:]
        else:
            name = raw.rstrip("/")
        out.append((pos, name, body))
        pos += 60 + size + size % 2
    require(pos == len(data), "trailing/incomplete archive data")
    return out


def audit(data, exact_bytes=None, complete_index=True):
    entries = members(data)
    indexes = [body for _, name, body in entries
               if name in ("__.SYMDEF", "__.SYMDEF SORTED")]
    require(len(indexes) == 1, "expected exactly one Darwin BSD ranlib index")
    index = indexes[0]
    require(len(index) >= 8, "truncated Darwin ranlib index")
    count = struct.unpack_from("<I", index)[0]
    require(count % 8 == 0 and 8 + count <= len(index), "invalid ranlib record table")
    names_len = struct.unpack_from("<I", index, 4 + count)[0]
    names_off = 8 + count
    require(names_off + names_len <= len(index), "truncated ranlib names")
    objects = {offset: (name, data) for offset, name, data in entries
               if not name.startswith("__.SYMDEF")}
    require(bool(objects), "empty object archive")
    if exact_bytes is not None:
        require(Counter(name for name, _ in objects.values()) ==
                Counter(exact_bytes.keys()), "archive member inventory differs from inputs")
    declared = Counter()
    for offset, (name, body) in objects.items():
        if exact_bytes is not None:
            require(member_matches(body, exact_bytes[name]),
                    f"{name}: object bytes mutated by ar")
        for sym in exports(body):
            declared[(sym, offset)] += 1
    indexed = Counter()
    for i in range(count // 8):
        strx, off = struct.unpack_from("<II", index, 4 + i * 8)
        require(off in objects, "ranlib points outside an object member")
        require(strx < names_len, "invalid ranlib symbol name offset")
        last = index.find(b"\0", names_off + strx, names_off + names_len)
        require(last >= 0, "unterminated ranlib symbol")
        indexed[(index[names_off + strx:last].decode("utf-8"), off)] += 1
    require(bool(indexed), "Darwin ranlib has no indexed exports")
    require(not indexed - declared, f"stale/wrong ranlib symbols: {indexed-declared}")
    if complete_index:
        require(declared == indexed, f"missing ranlib symbols: {declared-indexed}")
    return entries


def bootstrap_probe(args):
    """Admit the selected archive pair for ARM64e, not default arm64."""
    if not (args.clang and args.ar and args.ranlib):
        raise ValueError("bootstrap probe requires clang, ar and ranlib")
    flags = ["-target", "arm64e-apple-macosx" + args.deployment_target]
    if args.sdkroot:
        flags += ["-arch", "arm64e", "-isysroot", args.sdkroot,
                  "-mmacosx-version-min=" + args.deployment_target]
    with tempfile.TemporaryDirectory(prefix="whp-arm64e-bootstrap-ar-") as tmp:
        root = Path(tmp)
        first, second = root / "first.o", root / "second.o"
        src = root / "first.c"
        src.write_text("int first(void) { return 3; }\n"
                       "int (*pointer)(void) = first;\n")
        other = root / "second.c"
        other.write_text("int second(void) { return 5; }\n")
        for source, obj in ((src, first), (other, second)):
            run([args.clang, *flags, "-c", str(source), "-o", str(obj)])
            exports(obj.read_bytes())
        lib = root / "libprobe.a"
        run([args.ar, "rcS", str(lib), str(first), str(second)])
        require(not any(name.startswith("__.SYMDEF") for _, name, _ in
                        members(lib.read_bytes())), "rcS did not omit the index")
        run([args.ranlib, str(lib)])
        raw = {obj.name: obj.read_bytes() for obj in (first, second)}
        audit(lib.read_bytes(), raw)
        src.write_text("int first(void) { return 7; }\n"
                       "int (*pointer)(void) = first;\n"
                       "int replacement(void) { return 1; }\n")
        run([args.clang, *flags, "-c", str(src), "-o", str(first)])
        run([args.ar, "r", str(lib), str(first)])
        run([args.ranlib, str(lib)])
        raw[first.name] = first.read_bytes()
        audit(lib.read_bytes(), raw)
        for obj in (first, second):
            extracted = subprocess.check_output([args.ar, "p", str(lib), obj.name])
            require(member_matches(extracted, raw[obj.name]),
                    f"{obj.name}: archive extraction changed member bytes")
        if args.sdkroot:
            main = root / "main.c"
            main.write_text("extern int (*pointer)(void);\n"
                            "int second(void); int replacement(void);\n"
                            "int main(void) { return pointer() + second() + replacement() != 13; }\n")
            exe = root / "probe"
            run([args.clang, *flags, str(main), str(lib), "-o", str(exe)])
            check_macos_executable(exe.read_bytes()[:32])
            if not args.link_only:
                run([str(exe)])
    outcome = ("; native link passed (execution not requested)" if args.link_only
               else "; native link/run passed") if args.sdkroot else "; cross objects only"
    print("ARM64e bootstrap archive pair: indexed members and replacement verified" + outcome)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--clang")
    ap.add_argument("--ar")
    ap.add_argument("--ranlib")
    ap.add_argument("--nm")
    ap.add_argument("--lipo")
    ap.add_argument("--objdump")
    ap.add_argument("--sdkroot")
    ap.add_argument("--deployment-target", default="13.0")
    ap.add_argument("--audit-archive", type=Path)
    ap.add_argument("--bootstrap-probe", action="store_true")
    ap.add_argument("--link-only", action="store_true", help="inspect linked arm64e output without executing it")
    args = ap.parse_args()
    if args.bootstrap_probe:
        bootstrap_probe(args)
        return
    if args.audit_archive:
        entries = audit(args.audit_archive.read_bytes())
        print(f"ARM64e Darwin archive: {len(entries)-1} Mach-O members indexed")
        return
    assert args.clang and args.ar and args.ranlib
    if args.lipo:
        assert args.nm, "--lipo requires --nm for per-slice export validation"
    if args.sdkroot:
        assert args.objdump, "--objdump is required for final link validation"
    with tempfile.TemporaryDirectory(prefix="whp-arm64e-ar-") as tmp:
        root = Path(tmp)
        objs = []
        for name, key, diversity in (("first", "ia", 42),
                                     ("second", "db", 65535)):
            src = root / (name + ".s")
            src.write_text(
                ".text\n.globl _whp_ar_" + name + "\n_whp_ar_" + name +
                ":\n ret\n.data\n.p2align 3\n.quad _whp_ar_" + name +
                f"@AUTH({key},{diversity},addr)\n", encoding="utf-8")
            obj = root / (name + ".o")
            run([args.clang, "-target", "arm64e-apple-macosx13.0",
                 "-c", str(src), "-o", str(obj)])
            objs.append(obj)
        raw = {p.name: p.read_bytes() for p in objs}
        originals = (root / "one.a", root / "two.a")
        for lib in originals:
            # Keep llvm-ar from building the index itself: llvm-ranlib must
            # construct the symbol table tested by audit() and the linker.
            run([args.ar, "--format=darwin", "rcS", str(lib),
                 *map(str, objs)])
            # Check the test fixture itself: a missing index must fail before
            # ranlib repairs it, or the indexer would not actually be tested.
            try:
                audit(lib.read_bytes(), raw)
            except ArchiveProbeError as error:
                assert "expected exactly one Darwin BSD ranlib index" in str(error), str(error)
            else:
                raise AssertionError("llvm-ar unexpectedly indexed rcS archive")
            run([args.ranlib, str(lib)])
            audit(lib.read_bytes(), raw)
            if args.nm:
                check_nm(args.nm, lib, objs)
        assert originals[0].read_bytes() == originals[1].read_bytes(), (
            "Darwin archive creation was nondeterministic")

        # Updating a member must refresh symbol offsets and names.
        src = root / "first.s"
        src.write_text(src.read_text().replace("_whp_ar_first",
                                                "_whp_ar_first_new"))
        run([args.clang, "-target", "arm64e-apple-macosx13.0",
             "-c", str(src), "-o", str(objs[0])])
        run([args.ar, "r", str(originals[1]), str(objs[0])])
        run([args.ranlib, str(originals[1])])
        updated = dict(raw)
        updated[objs[0].name] = objs[0].read_bytes()
        audit(originals[1].read_bytes(), updated)
        if args.nm:
            check_nm(args.nm, originals[1], objs)
        assert b"_whp_ar_first_new" in originals[1].read_bytes()
        assert b"_whp_ar_first\0" not in originals[1].read_bytes(), (
            "stale symbol survived archive member replacement")

        # Generic ar allows mixing CPUs; the ABI checker must reject it.
        plain = root / "plain.s"
        plain.write_text(".text\n.globl _whp_plain\n_whp_plain:\n ret\n")
        obj = root / "plain.o"
        run([args.clang, "-target", "arm64-apple-macosx13.0", "-c",
             str(plain), "-o", str(obj)])
        mixed = root / "mixed.a"
        run([args.ar, "--format=darwin", "rcS", str(mixed),
             str(objs[0]), str(obj)])
        run([args.ranlib, str(mixed)])
        try:
            audit(mixed.read_bytes())
        except ArchiveProbeError as error:
            assert "wrong ARM64e ABI header" in str(error), str(error)
        else:
            raise AssertionError("mixed ARM64/ARM64e archive passed ABI audit")

        # A universal Darwin .a is a FAT container of two complete and
        # separately indexed archives, not one ar file with mixed members.
        # Exercise FAT32/FAT64 and both exact architecture selections.
        if args.lipo:
            plain_archive = root / "plain.a"
            run([args.ar, "--format=darwin", "rcS", str(plain_archive),
                 str(obj)])
            run([args.ranlib, str(plain_archive)])
            plain_symbols = nm_exports(args.nm, plain_archive)
            auth_symbols = nm_exports(args.nm, originals[0])
            assert plain_symbols == Counter(["_whp_plain"])
            for format_name, format_flag in (("fat32", None),
                                             ("fat64", "-fat64")):
                universal = root / (format_name + ".a")
                command = [args.lipo, "-create", str(plain_archive),
                           str(originals[0])]
                if format_flag is not None:
                    command.append(format_flag)
                run([*command, "-output", str(universal)])
                assert run([args.lipo, str(universal), "-archs"]).split() == (
                    ["arm64", "arm64e"]
                ), f"{format_name}: missing or merged ABI slices"
                run([args.lipo, str(universal), "-verify_arch",
                     "arm64", "arm64e"])

                for arch, expected_archive, expected_symbols in (
                        ("arm64", plain_archive, plain_symbols),
                        ("arm64e", originals[0], auth_symbols)):
                    extracted = root / (format_name + "-" + arch + ".a")
                    run([args.lipo, str(universal), "-thin", arch, "-output",
                         str(extracted)])
                    assert extracted.read_bytes() == expected_archive.read_bytes(), (
                        f"{format_name}: {arch} archive changed after lipo")
                    assert nm_exports(args.nm, universal, arch) == expected_symbols, (
                        f"{format_name}: llvm-nm selected wrong {arch} symbols")

                # ar/ranlib may not edit the outer FAT container. They
                # must direct callers to llvm-lipo instead of silently
                # treating the container as a regular Darwin archive.
                original = universal.read_bytes()
                for command in ([args.ar, "t", str(universal)],
                                [args.ranlib, str(universal)]):
                    rejected = subprocess.run(command, capture_output=True,
                                              text=True, check=False)
                    assert rejected.returncode != 0
                    assert "universal Mach-O archive" in rejected.stderr, (
                        f"missing FAT archive diagnostic: {command!r}: "
                        f"{rejected.stderr}")
                    assert universal.read_bytes() == original, (
                        f"{format_name}: failed ar/ranlib command mutated FAT")

        # Corrupt a BSD ranlib offset without damaging any Mach-O object.
        broken = bytearray(originals[0].read_bytes())
        struct.pack_into("<I", broken, members(broken)[0][0] + 60 + 20, 0)
        try:
            audit(broken)
        except ArchiveProbeError as error:
            assert "ranlib points outside" in str(error), str(error)
        else:
            raise AssertionError("corrupt Darwin symbol index was accepted")

        if args.sdkroot:
            src = root / "main.c"
            src.write_text(
                "extern void whp_ar_first(void),whp_ar_second(void);\n"
                "int main(void){whp_ar_first();whp_ar_second();return 0;}\n")
            caller = root / "main.o"
            run([args.clang, "-target", "arm64e-apple-macosx13.0",
                 "-c", str(src), "-o", str(caller)])
            binary = root / "linked"
            # Apple ld is intentional: LLD has a separate PAC admission gate.
            run([args.clang, "-arch", "arm64e", "-isysroot", args.sdkroot,
                 "-mmacosx-version-min=" + args.deployment_target,
                 str(caller), str(originals[0]), "-o", str(binary)])
            table = run([args.objdump, "--syms", str(binary)])
            assert "_whp_ar_first" in table and "_whp_ar_second" in table, (
                "linker did not extract both indexed archive members")
            check_macos_executable(binary.read_bytes()[:32])
    print("ARM64e llvm-ar: member bytes, Mach-O ABI, ranlib mapping, "
          "incremental replacement, mixed-ABI rejection and corruption "
          "guards passed" + ("; FAT32/FAT64 universal archives" if args.lipo
                            else "") + ("; Apple linked" if args.sdkroot
                            else "; SDK-free cross objects only"))


if __name__ == "__main__":
    try:
        main()
    except (ArchiveProbeError, RuntimeError, OSError, ValueError, struct.error) as error:
        raise SystemExit(f"ARM64e archive probe failed: {error}") from error
