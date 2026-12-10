#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate the SDL fallback BMP from the checked-in 32x32 RGBA PNG.

Only the fixed, non-interlaced RGBA8 icon format is accepted. Use the
standard library so cross builds do not need a native image converter.
"""
import pathlib
import struct
import sys
import zlib


def paeth(a, b, c):
    p = a + b - c
    da, db, dc = abs(p - a), abs(p - b), abs(p - c)
    if da <= db and da <= dc:
        return a
    if db <= dc:
        return b
    return c


def convert(data):
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    expected = struct.pack(">IIBBBBB", 32, 32, 8, 6, 0, 0, 0)
    offset = 8
    compressed = bytearray()
    header = False
    end = False
    while offset + 12 <= len(data):
        size, kind = struct.unpack_from(">I4s", data, offset)
        offset += 8
        if offset + size + 4 > len(data):
            raise ValueError("truncated PNG chunk")
        payload = data[offset:offset + size]
        crc, = struct.unpack_from(">I", data, offset + size)
        if zlib.crc32(kind + payload) != crc:
            raise ValueError("invalid PNG CRC")
        offset += size + 4
        if not header:
            if kind != b"IHDR" or payload != expected:
                raise ValueError("expected non-interlaced 32x32 RGBA8 PNG")
            header = True
        elif kind == b"IDAT":
            compressed.extend(payload)
        elif kind == b"IEND":
            if size or offset != len(data):
                raise ValueError("invalid PNG end")
            end = True
            break
        elif not (kind[0] & 32):
            raise ValueError("unsupported critical PNG chunk")
    if not end:
        raise ValueError("missing PNG end")

    stride = 32 * 4
    length = 32 * (stride + 1)
    decoder = zlib.decompressobj()
    raw = decoder.decompress(compressed, length + 1)
    if len(raw) != length or not decoder.eof or decoder.unused_data:
        raise ValueError("invalid PNG image data")
    previous = bytearray(stride)
    rows = []
    for y in range(32):
        start = y * (stride + 1)
        mode = raw[start]
        if mode > 4:
            raise ValueError("invalid PNG filter")
        row = bytearray(raw[start + 1:start + 1 + stride])
        for x in range(stride):
            a = row[x - 4] if x >= 4 else 0
            b = previous[x]
            c = previous[x - 4] if x >= 4 else 0
            if mode == 1:
                delta = a
            elif mode == 2:
                delta = b
            elif mode == 3:
                delta = (a + b) // 2
            elif mode == 4:
                delta = paeth(a, b, c)
            else:
                delta = 0
            row[x] = (row[x] + delta) & 255
        # Keep the decoded RGBA row for the next PNG filter.
        previous = row
        bgra = bytearray(row)
        bgra[0::4], bgra[2::4] = row[2::4], row[0::4]
        rows.append(bgra)

    # BITMAPV5HEADER, BI_BITFIELDS, explicit BGRA channel masks.
    pixels = b"".join(reversed(rows))
    dib = struct.pack("<IiiHHIIiiII", 124, 32, 32, 1, 32, 3,
                      len(pixels), 1088, 1088, 0, 0)
    dib += struct.pack("<5I", 0x00ff0000, 0x0000ff00, 0x000000ff,
                       0xff000000, 0x73524742)
    dib += bytes(124 - len(dib))
    offset = 14 + len(dib)
    return (struct.pack("<2sIHHI", b"BM", offset + len(pixels), 0, 0,
                        offset) + dib + pixels)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit("usage: gen-sdl-icon.py INPUT.png OUTPUT.bmp")
    try:
        output = convert(pathlib.Path(sys.argv[1]).read_bytes())
        pathlib.Path(sys.argv[2]).write_bytes(output)
    except (OSError, ValueError, zlib.error) as exc:
        sys.exit(str(exc))
