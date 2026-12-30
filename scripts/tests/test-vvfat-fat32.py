#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Read-only VVFAT FAT32 layout and file-data integration regression."""
import argparse
import struct
import subprocess
import tempfile
from pathlib import Path


def command(tool, *args, ok=True):
    result = subprocess.run([str(tool), *map(str, args)], capture_output=True,
                            text=True, timeout=120, check=False)
    assert (result.returncode == 0) == ok, (args, result.stderr)
    return result


def u16(data, offset):
    return struct.unpack_from("<H", data, offset)[0]


def u32(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def entry_cluster(entry):
    return (u16(entry, 20) << 16) | u16(entry, 26)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--qemu-img", required=True, type=Path)
    tool = parser.parse_args().qemu_img.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="vvfat-fat32-") as tmp:
        root = Path(tmp)
        source = root / "files"
        source.mkdir()
        payload = bytes(range(256)) * 32 + b"tail"
        (source / "PAYLOAD.BIN").write_bytes(payload)
        sub = source / "SUBDIR"
        sub.mkdir()
        (sub / "INNER.TXT").write_bytes(b"nested\n")
        for i in range(150):
            (source / f"F{i:03d}.TXT").touch()
        raw = root / "volume.raw"
        opts = f"driver=vvfat,dir={source},fat-type=32,volume-id=305419896"
        command(tool, "convert", "--image-opts", "-O", "raw", opts, raw)
        with raw.open("rb") as disk:
            def read_sector(lba, count=1):
                disk.seek(lba * 512)
                data = disk.read(count * 512)
                assert len(data) == count * 512
                return data

            mbr = read_sector(0)
            assert mbr[510:] == b"\x55\xaa" and mbr[450] in (0x0b, 0x0c)
            start, total = struct.unpack_from("<II", mbr, 454)
            boot = read_sector(start)
            assert boot[510:] == b"\x55\xaa" and boot[82:90] == b"FAT32   "
            assert u16(boot, 11) == 512 and boot[13] == 8
            assert u16(boot, 14) == 32 and boot[16] == 2
            assert u16(boot, 17) == u16(boot, 19) == u16(boot, 22) == 0
            assert u32(boot, 28) == start and u32(boot, 32) == total
            assert raw.stat().st_size == (start + total) * 512
            assert u32(boot, 44) == 2 and u32(boot, 67) == 305419896
            assert u16(boot, 48) == 1 and u16(boot, 50) == 6
            assert read_sector(start + 6) == boot
            info = read_sector(start + 1)
            assert read_sector(start + 7) == info
            assert (u32(info, 0), u32(info, 484), u32(info, 508)) == (
                0x41615252, 0x61417272, 0xaa550000)
            spf = u32(boot, 36)
            spc = boot[13]
            fat_start = start + 32
            data_start = fat_start + 2 * spf
            clusters = (total - 32 - 2 * spf) // spc
            assert 65525 <= clusters and spf * 128 >= clusters + 2
            fat = read_sector(fat_start, spf)
            assert fat == read_sector(fat_start + spf, spf)
            assert u32(fat, 0) & 0x0fffffff == 0x0ffffff8
            assert u32(fat, 4) & 0x0fffffff >= 0x0ffffff8

            def chain(first):
                seen = set()
                data = bytearray()
                while first < 0x0ffffff8:
                    assert 2 <= first < clusters + 2 and first not in seen
                    seen.add(first)
                    data += read_sector(data_start + (first - 2) * spc, spc)
                    first = u32(fat, first * 4) & 0x0fffffff
                return bytes(data)

            def entries(data):
                return {data[i:i+11]: data[i:i+32]
                        for i in range(0, len(data), 32)
                        if data[i] not in (0, 0xe5) and data[i+11] != 0x0f}

            root_data = chain(2)
            assert len(root_data) > spc * 512
            files = entries(root_data)
            payload_entry = files[b"PAYLOAD BIN"]
            assert u32(payload_entry, 28) == len(payload)
            actual = chain(entry_cluster(payload_entry))
            assert actual[:len(payload)] == payload
            assert not any(actual[len(payload):])
            nested = entries(chain(entry_cluster(files[b"SUBDIR     "])))
            assert entry_cluster(nested[b"..         "]) == 0
            inner = nested[b"INNER   TXT"]
            assert chain(entry_cluster(inner))[:u32(inner, 28)] == b"nested\n"

        command(tool, "info", "--image-opts", opts + ",rw=on", ok=False)
        command(tool, "info", "--image-opts", opts + ",floppy=on", ok=False)
        assert (source / "PAYLOAD.BIN").read_bytes() == payload
    print("VVFAT FAT32 BPB, FSInfo, FAT mirrors, root chain and data checks passed")


if __name__ == "__main__":
    main()
