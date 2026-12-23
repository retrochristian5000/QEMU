#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Boot the genuine LILO 24.2 diagnostic floppy and collect its BIOS report.

The Ubuntu Jammy package includes bootsect.b and disk.com. Its own floppy
Makefile concatenates those two files; no LILO installation, loop device,
guest OS or host boot-sector modification is needed.
"""
import argparse
import hashlib
import json
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import time
import urllib.request

URL = ("https://archive.ubuntu.com/ubuntu/pool/universe/l/lilo/"
       "lilo_24.2-5.1_amd64.deb")
SHA256 = "8b9767ad324865a76ba02fe6dc16695d169c7ac762f9ef736f89f323b89b2d7b"


def prepare(root, package):
    if package is None:
        package = root / "lilo.deb"
        with urllib.request.urlopen(URL, timeout=30) as response:
            package.write_bytes(response.read(2 * 1024 * 1024))
    assert hashlib.sha256(package.read_bytes()).hexdigest() == SHA256, (
        "Unexpected LILO package contents")
    subprocess.run(["dpkg-deb", "-x", str(package), str(root / "pkg")],
                   check=True, timeout=15)
    floppy = root / "pkg/usr/lib/lilo/floppy"
    boot = (floppy / "bootsect.b").read_bytes()
    program = (floppy / "disk.com").read_bytes()
    assert len(boot) == 512 and boot[-2:] == b"\x55\xaa"
    assert boot[497] == (len(program) + 511) // 512 == 8
    assert b"Disk Detection and Parameter Display" in program
    assert b"ALL OKAY" in program
    diskette = root / "lilo.img"
    with diskette.open("wb") as f:
        f.write(boot + program)
        f.truncate(1440 * 1024)

    # One sparse >8.4 GB ATA disk: LILO can compare CHS, EDD and drive
    # counts, and the BIOS-data collector can read a real MBR.
    hard = root / "large.img"
    mbr = bytearray(512)
    struct.pack_into("<I", mbr, 440, 0x4f4c494c)
    struct.pack_into("<B3sB3sII", mbr, 446, 0x80, b"\x20\x21\x00",
                     0x83, b"\x61\x21\x00", 2048, 4096)
    mbr[510:] = b"\x55\xaa"
    with hard.open("wb") as f:
        f.write(mbr)
        f.truncate(9 * 1024 ** 3)
    print("Verified LILO 24.2 diagnostic, 8 setup sectors and 1.44 MiB floppy")
    return diskette, hard


class Qmp:
    def __init__(self, path, process):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        deadline = time.monotonic() + 10
        while True:
            try:
                self.sock.connect(str(path))
                break
            except (FileNotFoundError, ConnectionRefusedError):
                if process.poll() is not None or time.monotonic() >= deadline:
                    self.sock.close()
                    raise
                time.sleep(0.05)
        self.sock.settimeout(5)
        self.stream = self.sock.makefile("rwb")
        assert "QMP" in self.read()
        self.command("qmp_capabilities")

    def read(self):
        line = self.stream.readline()
        if not line:
            raise EOFError("QMP connection closed")
        return json.loads(line)

    def command(self, name, **arguments):
        request = {"execute": name, "arguments": arguments}
        self.stream.write(json.dumps(request).encode() + b"\n")
        self.stream.flush()
        while True:
            reply = self.read()
            if "error" in reply:
                raise RuntimeError(f"{name}: {reply['error']}")
            if "return" in reply:
                return reply["return"]

    def close(self):
        self.stream.close()
        self.sock.close()


def screen_text(raw):
    assert len(raw) == 4000
    chars = raw[::2].decode("cp437").replace("\0", " ")
    return "\n".join(chars[i:i + 80].rstrip() for i in range(0, 2000, 80))


def run(args, root, diskette, hard, machine):
    qmp_path = root / "qmp.sock"
    screen = root / "screen.bin"
    debug = root / "bios.log"
    stderr = root / "qemu.log"
    qmp_path.unlink(missing_ok=True)
    command = [
        str(args.qemu.resolve()), "-M", machine, "-accel", "tcg",
        "-cpu", "486", "-m", "32M", "-nodefaults", "-vga", "std",
        "-display", "none", "-monitor", "none", "-serial", "none",
        "-bios", str(args.bios.resolve()), "-L", str(args.rom_path.resolve()),
        "-boot", "a", "-no-reboot",
        "-drive", f"if=floppy,format=raw,readonly=on,file={diskette}",
        "-drive", f"if=ide,format=raw,snapshot=on,file={hard}",
        "-qmp", f"unix:{qmp_path},server=on,wait=off",
        "-debugcon", f"file:{debug}", "-global", "isa-debugcon.iobase=0x402",
    ]
    qmp = None
    transcript = []
    last = sent = ""
    with stderr.open("wb") as log:
        proc = subprocess.Popen(command, stdout=subprocess.DEVNULL, stderr=log)
        try:
            qmp = Qmp(qmp_path, proc)
            deadline = time.monotonic() + 90
            while time.monotonic() < deadline:
                if proc.poll() is not None:
                    raise RuntimeError(f"QEMU exited before diagnostic: {proc.returncode}")
                qmp.command("pmemsave", val=0xb8000, size=4000,
                            filename=str(screen))
                text = screen_text(screen.read_bytes())
                if text != last:
                    transcript.append(text)
                    last = text
                if "ALL OKAY" in text and "Hit any key to reboot" in text:
                    report = "\n".join(transcript)
                    for witness in ("Disk Detection and Parameter Display",
                                    "Drive 0x00", "Drive 0x80", "EDD rev",
                                    "BIOS data collection test"):
                        if witness not in report:
                            raise RuntimeError(f"Missing LILO evidence: {witness}")
                    if "But probing has found" in report:
                        raise RuntimeError("BIOS drive count disagrees with probing")
                    print(f"{machine}: LILO floppy, CHS/EDD disk probes and "
                          "BIOS data collection reached ALL OKAY")
                    print(text)
                    return
                # Advance only the diagnostic's continuation prompts,
                # never send ESC (which bypasses the BIOS-data test).
                lines = [line for line in text.splitlines() if line.strip()]
                if lines and text != sent and (
                        "Hit any key to continue..." in lines[-1] or
                        "Hit <ESC> to bypass, any other key to continue..." in lines[-1]):
                    qmp.command("send-key", keys=[{"type": "qcode", "data": "ret"}])
                    sent = text
                time.sleep(0.15)
            raise TimeoutError("LILO diagnostic did not finish")
        except (OSError, RuntimeError, TimeoutError, EOFError):
            print("\n--- LILO screen history ---\n" + "\n-----\n".join(transcript[-8:]))
            if debug.exists():
                print("\n--- BIOS debug log ---\n" + debug.read_text(errors="replace")[-6000:])
            print("\n--- QEMU stderr ---\n" + stderr.read_text(errors="replace")[-2000:])
            raise
        finally:
            if qmp is not None:
                qmp.close()
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--package", type=Path, help="Already downloaded pinned .deb")
    p.add_argument("--qemu", type=Path)
    p.add_argument("--bios", type=Path)
    p.add_argument("--rom-path", type=Path)
    p.add_argument("--machine", action="append", default=[])
    args = p.parse_args()
    if args.qemu and not (args.bios and args.rom_path):
        p.error("--qemu requires --bios and --rom-path")
    with tempfile.TemporaryDirectory(prefix="whp-lilo-") as tmp:
        root = Path(tmp)
        floppy, hard = prepare(root, args.package)
        if args.qemu is None:
            return
        for machine in args.machine or ["pc,chipset-controllers=on",
                                        "pc-vs440fx,chipset-controllers=on,acpi=off"]:
            run(args, root, floppy, hard, machine)


if __name__ == "__main__":
    main()
