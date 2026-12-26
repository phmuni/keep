#!/usr/bin/env python3
"""Writes the demo particle sheets to examples/assets/textures/particles: smoke.png (4 different puffs side by side) and
fire.png (a flame that rises and breaks up, 4 x 4 frames). Used by examples/assets/scenes/particles.json."""
import math
import random
import struct
import zlib
from pathlib import Path

OUT = Path(__file__).resolve().parent.parent / "examples/assets/textures/particles"
SIDE = 128  # of a frame


def write(name, columns, rows, pixel):
    """pixel(frame, x, y): r, g, b, a from 0 to 1, for x and y from -1 to 1 (y down)"""
    data = bytearray()
    for y in range(rows * SIDE):
        data.append(0)
        for x in range(columns * SIDE):
            frame = y // SIDE * columns + x // SIDE
            color = pixel(frame, (x % SIDE + 0.5) / SIDE * 2 - 1, (y % SIDE + 0.5) / SIDE * 2 - 1)
            data += bytes(int(max(0.0, min(1.0, v)) * 255 + 0.5) for v in color)

    def chunk(kind, content):
        return struct.pack(">I", len(content)) + kind + content + struct.pack(">I", zlib.crc32(kind + content))

    header = struct.pack(">IIBBBBB", columns * SIDE, rows * SIDE, 8, 6, 0, 0, 0)
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / name).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
                             chunk(b"IDAT", zlib.compress(bytes(data), 9)) + chunk(b"IEND", b""))


def noise(seed):
    rng = random.Random(seed)
    values = [[rng.random() for _ in range(64)] for _ in range(64)]

    def at(x, y):
        ix, iy = math.floor(x), math.floor(y)
        fx, fy = x - ix, y - iy
        fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
        top, below = values[iy % 64], values[(iy + 1) % 64]
        a, b = ix % 64, (ix + 1) % 64
        return (top[a] * (1 - fx) + top[b] * fx) * (1 - fy) + (below[a] * (1 - fx) + below[b] * fx) * fy

    return lambda x, y: at(x, y) * 0.55 + at(x * 2.1, y * 2.1) * 0.28 + at(x * 4.3, y * 4.3) * 0.17


def smooth(a, b, x):
    t = max(0.0, min(1.0, (x - a) / (b - a)))
    return t * t * (3 - 2 * t)


def smoke():
    puffs = [noise(f"smoke{i}") for i in range(4)]

    def pixel(frame, x, y):
        rough = puffs[frame]
        edge = math.hypot(x, y) + (rough(x * 2.5 + 9, y * 2.5 + 9) - 0.5) * 0.9
        inside = rough(x * 3 + 30, y * 3 + 30)
        light = 0.62 + 0.3 * inside - 0.18 * y  # a little brighter above
        frame_edge = 1 - smooth(0.8, 0.98, max(abs(x), abs(y)))
        return light, light, light, (1 - smooth(0.25, 0.85, edge)) * (0.45 + 0.55 * inside) * frame_edge

    return pixel


def fire():
    rough = noise("fire")

    def pixel(frame, x, y):
        age = frame / 15
        up = (1 - y) / 2  # 0 at the bottom
        wide = 0.75 * (1 - 0.65 * up) * (1 - 0.35 * age)
        sway = (rough(up * 3 - age * 4, 5.0) - 0.5) * 0.7 * up
        shape = 1 - math.hypot((x - sway) / wide, (y - 0.15) / 0.85)
        heat = shape + (rough(x * 3 + 20, y * 3 + 20 + age * 6) - 0.5) * (0.7 + age) - age * 0.45
        frame_edge = 1 - smooth(0.8, 0.98, max(abs(x), abs(y)))
        return 1.0, smooth(0.0, 0.75, heat), smooth(0.45, 1.1, heat), smooth(0.0, 0.3, heat) * frame_edge

    return pixel


if __name__ == "__main__":
    write("smoke.png", 4, 1, smoke())
    write("fire.png", 4, 4, fire())
