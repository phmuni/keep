#!/usr/bin/env python3
"""Draws examples/assets/textures/decals/poster.png: squares with an arrow up, which show where a decal is stretched,
cut or bent at a corner. Run it from anywhere; it only needs Python."""

import struct
import zlib
from pathlib import Path

SIDE = 512
CELLS = 8
OUT = Path(__file__).resolve().parent.parent / "examples/assets/textures/decals/poster.png"

PAPER = (238, 228, 205)
INK = (52, 78, 104)
ACCENT = (196, 62, 44)


def inside_arrow(u, v):
    """u to the right, v up, both from 0 to 1"""
    if 0.18 <= v <= 0.55:
        return abs(u - 0.5) <= 0.07
    return 0.55 < v <= 0.82 and abs(u - 0.5) <= (0.82 - v) * 0.8


def color(x, y):
    u, v = (x + 0.5) / SIDE, 1.0 - (y + 0.5) / SIDE
    if min(u, v, 1.0 - u, 1.0 - v) < 0.02:
        return ACCENT
    if inside_arrow(u, v):
        return ACCENT
    dark = (int(u * CELLS) + int(v * CELLS)) % 2 == 0
    return INK if dark else PAPER


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def main():
    rows = b"".join(b"\0" + b"".join(bytes((*color(x, y), 255)) for x in range(SIDE)) for y in range(SIDE))
    header = struct.pack(">IIBBBBB", SIDE, SIDE, 8, 6, 0, 0, 0)
    OUT.write_bytes(
        b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b"")
    )
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
