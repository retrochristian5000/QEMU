#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run a read-only x86 ATA ROM on both Darwin TCG JIT mapping modes."""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--qemu", required=True)
parser.add_argument("--clang", default="clang")
parser.add_argument("--objcopy", default="llvm-objcopy")
args = parser.parse_args()
source = Path(__file__).with_name("arm64e-ata-runtime.S")

with tempfile.TemporaryDirectory(prefix="tcg-ata-runtime-") as tmp:
    root = Path(tmp)
    obj, rom, disk = (root / name for name in ("probe.o", "probe.bin", "disk.img"))
    subprocess.run([args.clang, "-target", "i386-unknown-none-elf", "-c",
                    str(source), "-o", str(obj)], check=True)
    subprocess.run([args.objcopy, "-O", "binary", "-j", ".text",
                    str(obj), str(rom)], check=True)
    assert rom.stat().st_size == 65536
    assert rom.read_bytes()[0xfff0:0xfff5] == bytes.fromhex("ea000000f0")
    with disk.open("wb") as f:
        f.truncate(16 * 1024 * 1024)
        f.seek(512)
        for base in (0x1000, 0x2000):
            f.write(struct.pack("<256H", *(base + i for i in range(256))))
    for mode in ("off", "on"):
        for icount in (False, True):
            cmd = [args.qemu, "-machine", "pc", "-accel",
                   f"tcg,thread=single,split-wx={mode}", "-cpu", "pentium_mmx",
                   "-smp", "1", "-m", "16M", "-nodefaults", "-display", "none",
                   "-monitor", "none", "-serial", "none", "-no-reboot",
                   "-bios", str(rom), "-drive",
                   f"if=ide,index=0,format=raw,snapshot=on,file={disk}",
                   "-device", "isa-debug-exit,iobase=0xf4,iosize=4"]
            if icount:
                cmd += ["-icount", "shift=0,sleep=off"]
            result = subprocess.run(cmd, timeout=60, capture_output=True, text=True)
            if result.returncode != 33:
                raise SystemExit(f"ATA runtime split-wx={mode} icount={icount}: "
                                 f"exit {result.returncode}: {result.stderr}")
            print(f"ATA runtime split-wx={mode} icount={icount}: passed")
