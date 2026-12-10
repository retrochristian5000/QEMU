#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Encode generated QEMU RGBA icons as SDL BMP or Windows ICO.

Accept only the specified small, non-interlaced RGBA8 images. Use the
standard library so cross builds need no additional image converter.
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


def decode_png(data, size):
    if size not in (16, 32, 48):
        raise ValueError("unsupported icon size")
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    expected = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    offset = 8
    compressed = bytearray()
    header = False
    end = False
    while offset + 12 <= len(data):
        chunk_size, kind = struct.unpack_from(">I4s", data, offset)
        offset += 8
        if offset + chunk_size + 4 > len(data):
            raise ValueError("truncated PNG chunk")
        payload = data[offset:offset + chunk_size]
        crc, = struct.unpack_from(">I", data, offset + chunk_size)
        if zlib.crc32(kind + payload) != crc:
            raise ValueError("invalid PNG CRC")
        offset += chunk_size + 4
        if not header:
            if kind != b"IHDR" or payload != expected:
                raise ValueError(f"expected non-interlaced {size}x{size} RGBA8 PNG")
            header = True
        elif kind == b"IDAT":
            compressed.extend(payload)
        elif kind == b"IEND":
            if chunk_size or offset != len(data):
                raise ValueError("invalid PNG end")
            end = True
            break
        elif not (kind[0] & 32):
            raise ValueError("unsupported critical PNG chunk")
    if not end:
        raise ValueError("missing PNG end")

    stride = size * 4
    length = size * (stride + 1)
    decoder = zlib.decompressobj()
    raw = decoder.decompress(compressed, length + 1)
    if len(raw) != length or not decoder.eof or decoder.unused_data:
        raise ValueError("invalid PNG image data")
    previous = bytearray(stride)
    rows = []
    for y in range(size):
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
    return rows


def convert(data):
    # BITMAPV5HEADER, BI_BITFIELDS, explicit BGRA channel masks.
    pixels = b"".join(reversed(decode_png(data, 32)))
    dib = struct.pack("<IiiHHIIiiII", 124, 32, 32, 1, 32, 3,
                      len(pixels), 1088, 1088, 0, 0)
    dib += struct.pack("<5I", 0x00ff0000, 0x0000ff00, 0x000000ff,
                       0xff000000, 0x73524742)
    dib += bytes(124 - len(dib))
    offset = 14 + len(dib)
    return (struct.pack("<2sIHHI", b"BM", offset + len(pixels), 0, 0,
                        offset) + dib + pixels)


def ico_image(data, size):
    rows = list(reversed(decode_png(data, size)))
    pixels = b"".join(rows)
    # ICO AND masks are one bit per pixel, MSB first, padded to DWORDs.
    # Retain full alpha in the 32-bit XOR image for modern consumers.
    stride = ((size + 31) // 32) * 4
    mask = bytearray(size * stride)
    for y, row in enumerate(rows):
        for x in range(size):
            if row[x * 4 + 3] == 0:
                mask[y * stride + x // 8] |= 0x80 >> (x % 8)
    dib = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0,
                      len(pixels), 0, 0, 0, 0)
    return dib + pixels + mask


def convert_ico(images):
    sizes = (16, 32, 48)
    if len(images) != len(sizes):
        raise ValueError("expected 16, 32 and 48 pixel PNGs")
    entries = bytearray(struct.pack("<HHH", 0, 1, len(sizes)))
    payload = bytearray()
    offset = 6 + 16 * len(sizes)
    for size, data in zip(sizes, images):
        image = ico_image(data, size)
        entries.extend(struct.pack("<BBBBHHII", size, size, 0, 0, 1, 32,
                                   len(image), offset + len(payload)))
        payload.extend(image)
    return bytes(entries + payload)


if __name__ == "__main__":
    try:
        if len(sys.argv) == 6 and sys.argv[1] == "--ico":
            output = convert_ico([pathlib.Path(p).read_bytes()
                                  for p in sys.argv[3:]])
            pathlib.Path(sys.argv[2]).write_bytes(output)
        elif len(sys.argv) == 3:
            output = convert(pathlib.Path(sys.argv[1]).read_bytes())
            pathlib.Path(sys.argv[2]).write_bytes(output)
        else:
            sys.exit("usage: gen-sdl-icon.py INPUT.png OUTPUT.bmp or "
                     "--ico OUTPUT.ico 16.png 32.png 48.png")
    except (OSError, ValueError, zlib.error) as exc:
        sys.exit(str(exc))
