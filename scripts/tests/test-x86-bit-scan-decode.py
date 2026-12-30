#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check F3 bit-scan aliases against independently advertised CPU features."""
import argparse
from pathlib import Path
import subprocess
import tempfile


def check_decoder(work):
    root = Path(__file__).resolve().parents[2] / "target/i386/tcg"
    for variant in ("generic", "original-x86"):
        source = (root / f"decode-{variant}.c.inc").read_text()
        assert source.count('#include "decode-bit-scan.c.inc"') == 1
        assert "static void decode_0FBC(" not in source
        assert "static void decode_0FBD(" not in source
    source = (root / "decode-generic.c.inc").read_text()
    start = source.index("static inline const X86OpEntry *decode_by_prefix(")
    prefix = source[start:source.index("\n}", start) + 2]
    decoder = (root / "decode-bit-scan.c.inc").read_text()
    stub = r"""
#include <assert.h>
#include <stdint.h>
#define PREFIX_REPZ 1
#define PREFIX_REPNZ 2
#define PREFIX_DATA 4
#define CPUID_7_0_EBX_BMI1 (1u << 3)
#define CPUID_EXT3_ABM (1u << 5)
typedef struct { unsigned prefix, cpuid_ext3_features, cpuid_7_0_ebx_features; } DisasContext;
typedef struct { int op; } X86OpEntry;
typedef struct { int unused; } CPUX86State;
enum { BSF, BSR, TZCNT, LZCNT };
#define X86_OP_ENTRY3(op, ...) { op }
#define X86_OP_ENTRYwr(op, ...) { op }
"""
    checks = r"""
int main(void)
{
    static const unsigned prefixes[] = {0, 1, 2, 4, 5, 6};
    for (unsigned i=0; i<sizeof(prefixes)/sizeof(prefixes[0]); i++) {
        for (unsigned bmi=0; bmi<2; bmi++) {
            for (unsigned abm=0; abm<2; abm++) {
                DisasContext s = {prefixes[i], abm ? CPUID_EXT3_ABM : 0,
                                  bmi ? CPUID_7_0_EBX_BMI1 : 0};
                X86OpEntry entry;
                uint8_t b = 0xbc;
                decode_0FBC(&s, 0, &entry, &b);
                assert(entry.op == (bmi && (s.prefix & 1) ? TZCNT : BSF));
                b = 0xbd;
                decode_0FBD(&s, 0, &entry, &b);
                assert(entry.op == (abm && (s.prefix & 1) ? LZCNT : BSR));
            }
        }
    }
}
"""
    c, exe = work / "check.c", work / "check"
    c.write_text(stub + prefix + decoder + checks)
    subprocess.run(["cc", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                    str(c), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    print("48 opcode/prefix/independent feature combinations passed", flush=True)


def rom_source(bmi, abm):
    source = r"""
.code16
.text
.global start
start:
    cli
    xorw %ax, %ax
    movw %ax, %ss
    movw $0x7000, %sp
"""
    cases = 0
    for width in (16, 32):
        reg, suffix = ("%ax", "w") if width == 16 else ("%eax", "l")
        for leading, opcode, enabled in ((False, 0xbc, bmi), (True, 0xbd, abm)):
            for prefixes in ((), (0xf3,)):
                count = enabled and bool(prefixes)
                for value in (0, 1, 0x10, 1 << (width - 1)):
                    # Legacy BSF/BSR leave destination undefined for zero.
                    if not value:
                        expected = width if count else None
                    elif leading:
                        expected = width - value.bit_length() if count else value.bit_length() - 1
                    else:
                        expected = (value & -value).bit_length() - 1
                    zf = expected == 0 if count else value == 0
                    # Keep the actual opcode bytes explicit. 0x66 is an ordinary
                    # size prefix and must not mask F3's feature choice.
                    enc = ([0x66] if width == 32 else []) + list(prefixes) + [0x0f, opcode, 0xc0]
                    source += f"    mov{suffix} ${value}, {reg}\n"
                    source += "    .byte " + ", ".join(hex(x) for x in enc) + "\n"
                    source += "    pushfw\n    popw %dx\n"
                    if expected is not None:
                        source += f"    cmp{suffix} ${expected}, {reg}\n    jne fail\n"
                    mask = 0x40 | (1 if count else 0)
                    flags = (0x40 if zf else 0) | (1 if count and not value else 0)
                    source += f"    andw ${mask}, %dx\n    cmpw ${flags}, %dx\n    jne fail\n"
                    cases += 1
    return source + r"""
    movb $0x10, %al
    jmp done
fail:
    movb $0x11, %al
done:
    outb %al, $0xf4
    hlt
    jmp done
.org 0xfff0
    ljmp $0xf000, $start
.org 0x10000
""", cases


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--qemu", required=True, type=Path)
    parser.add_argument("--assemble-only", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="qemu-bit-scan-") as temp:
        work = Path(temp)
        check_decoder(work)
        for bmi, abm in ((False, False), (True, False), (False, True), (True, True)):
            source, cases = rom_source(bmi, abm)
            asm, obj, rom = (work / name for name in ("test.S", "test.o", "test.bin"))
            asm.write_text(source)
            subprocess.run(["as", "--32", str(asm), "-o", str(obj)], check=True)
            subprocess.run(["ld", "-m", "elf_i386", "-Ttext", "0", "--oformat",
                            "binary", "-e", "start", str(obj), "-o", str(rom)], check=True)
            assert rom.stat().st_size == 65536
            if args.assemble_only:
                continue
            cpu = f"max,bmi1={'on' if bmi else 'off'},abm={'on' if abm else 'off'}"
            result = subprocess.run([
                str(args.qemu.resolve()), "-machine", "pc", "-cpu", cpu,
                "-accel", "tcg,thread=single", "-nodefaults", "-display", "none",
                "-monitor", "none", "-serial", "none", "-no-reboot", "-bios", str(rom),
                "-device", "isa-debug-exit,iobase=0xf4,iosize=0x4",
            ], timeout=15, capture_output=True, text=True)
            if result.returncode != 33:
                raise RuntimeError(f"{cpu}: exit={result.returncode}\n{result.stderr}")
            print(f"{cpu}: {cases} real-mode bit-scan result/flag cases passed", flush=True)
        if args.assemble_only:
            print("All four bit-scan ROMs assembled")


if __name__ == "__main__":
    main()
