#!/usr/bin/env python3
"""Pure-python BMP (32-bit, top-down) -> PNG converter for the preview screenshots (no dependencies)."""
import struct
import sys
import zlib


def convert(src, dst):
    data = open(src, "rb").read()
    off = struct.unpack_from("<I", data, 10)[0]
    w, h = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    assert bpp == 32, "expected 32-bit BMP"
    top_down = h < 0
    h = abs(h)
    stride = w * 4
    raw = bytearray()
    for y in range(h):
        row_y = y if top_down else h - 1 - y
        row = data[off + row_y * stride: off + (row_y + 1) * stride]
        out = bytearray(w * 3)
        for x in range(w):  # BGRA -> RGB
            out[x * 3] = row[x * 4 + 2]
            out[x * 3 + 1] = row[x * 4 + 1]
            out[x * 3 + 2] = row[x * 4]
        raw += b"\x00" + out

    def chunk(tag, payload):
        c = struct.pack(">I", len(payload)) + tag + payload
        return c + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(bytes(raw), 6)) + chunk(b"IEND", b"")
    open(dst, "wb").write(png)
    print("wrote", dst, "(%dx%d)" % (w, h))


if __name__ == "__main__":
    for p in sys.argv[1:]:
        convert(p, p.rsplit(".", 1)[0] + ".png")
