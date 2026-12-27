#!/usr/bin/env python3
"""Makes the example of grass: examples/assets/scenes/meadow.json with its ground (terrains/meadow.terrain) and its
tufts (grass/meadow.grass), as the editor's brushes would leave them. Run it from anywhere; it only needs Python."""

import json
import math
import random
import struct
from pathlib import Path

ASSETS = Path(__file__).resolve().parent.parent / "examples/assets"
SIZE, HEIGHT, SAMPLES = 96.0, 16.0, 129
DENSITY = 14.0  # tufts per square meter
CELL, TALLEST, MOST_IN_CELL = 8.0, 3.0, 8192  # GrassData
WIDE = 27.0  # how far from the middle the grass goes


def smooth_noise(seed):
    corners = {}

    def corner(i, j):
        if (i, j) not in corners:
            corners[i, j] = random.Random(i * 73856093 ^ j * 19349663 ^ seed).random()
        return corners[i, j]

    def at(x, z, across):
        x, z = x / across, z / across
        i, j = math.floor(x), math.floor(z)
        u, v = x - i, z - j
        u, v = u * u * (3 - 2 * u), v * v * (3 - 2 * v)
        near = corner(i, j) * (1 - u) + corner(i + 1, j) * u
        far = corner(i, j + 1) * (1 - u) + corner(i + 1, j + 1) * u
        return near * (1 - v) + far * v

    return at


hills, bumps, tones, lengths = (smooth_noise(seed) for seed in (11, 12, 13, 14))


def path_middle(z):
    return 3.2 * math.sin(z * 0.11) - 4.0


def on_path(x, z):
    """1 on the path, 0 away from it"""
    return min(max(1.7 - abs(x - path_middle(z)), 0.0), 1.0)


def raw_height(x, z):
    return (hills(x, z, 17.0) - 0.5) * 2.6 + (bumps(x, z, 6.0) - 0.5) * 0.35 - on_path(x, z) * 0.12


def ground():
    step = SIZE / (SAMPLES - 1)
    heights, paint = [], bytearray()
    for j in range(SAMPLES):
        for i in range(SAMPLES):
            x, z = i * step - SIZE / 2, j * step - SIZE / 2
            heights.append(round(32768 + raw_height(x, z) / HEIGHT * 65535))
            dirt = round(on_path(x, z) * 255)
            paint += bytes((255 - dirt, dirt, 0, 0))
    return heights, paint


def height_at(heights, x, z):
    """As the triangles of the ground have it"""
    fx, fz = ((v + SIZE / 2) * (SAMPLES - 1) / SIZE for v in (x, z))
    i, j = int(fx), int(fz)
    u, v = fx - i, fz - j
    a, b = heights[j * SAMPLES + i], heights[j * SAMPLES + i + 1]
    c, d = heights[(j + 1) * SAMPLES + i], heights[(j + 1) * SAMPLES + i + 1]
    y = a + (d - c) * u + (c - a) * v if v > u else a + (b - a) * u + (d - b) * v
    return (y - 32768) / 65535 * HEIGHT


def tufts(heights):
    rng = random.Random(1)
    side = 1 / math.sqrt(DENSITY)
    cells = {}
    reach = int(WIDE / side)
    for j in range(-reach, reach):
        for i in range(-reach, reach):
            x, z = (i + rng.random()) * side, (j + rng.random()) * side
            edge = min(math.hypot(x, z) / WIDE, 1.0)
            tall = (1 - on_path(x, z) * 1.6) * (1 - edge**6)  # shorter beside the path and at the end of the meadow
            if tall < 0.2:
                continue
            y = height_at(heights, x, z)
            slope = [height_at(heights, x - 0.4, z) - height_at(heights, x + 0.4, z), 0.8,
                     height_at(heights, x, z - 0.4) - height_at(heights, x, z + 0.4)]
            long = math.sqrt(sum(v * v for v in slope))
            tone = min(max(tones(x, z, 5) * 0.7 + rng.random() * 0.5 - 0.1, 0), 1)
            height = 0.55 * tall * (1 - 0.5 * (lengths(x, z, 3) * 0.5 + rng.random() * 0.5))
            color = [round((a + (b - a) * tone) * 255) for a, b in zip((0.23, 0.37, 0.12), (0.42, 0.47, 0.20))]
            seed = rng.getrandbits(16)
            cell = [math.floor(v / CELL) for v in (x, y, z)]
            place = [min(65535, round((v / CELL - c) * 65535)) for v, c in zip((x, y, z), cell)]
            tuft = struct.pack("<4H6BH", *place, round(height / TALLEST * 65535), *color, round(0.75 * side * 255),
                               round((slope[0] / long * 0.5 + 0.5) * 255), round((slope[2] / long * 0.5 + 0.5) * 255),
                               seed)
            cells.setdefault((cell[0], cell[2], cell[1]), []).append((seed, tuft))
    return cells


def scene(heights):
    def place(x, z, up=0.0):
        return [round(x, 3), round(height_at(heights, x, z) + up, 3), round(z, 3)]

    entities = [
        {"name": "Camera", "components": {"Transform": {}, "Camera": {
            "active": True, "position": place(1.0, 11.0, 1.9), "yaw": -6, "pitch": -14, "fov": 55,
            "viewDistance": 300, "shadowDistance": 60}}},
        {"name": "Sky", "components": {"Skybox": {"color": [0.55, 0.7, 0.88], "ambientColor": [0.6, 0.68, 0.8],
                                                  "ambientIntensity": 0.35}}},
        {"name": "Sun", "components": {"Transform": {}, "Light": {
            "type": "directional", "direction": [-0.7, -0.55, -0.35], "color": [1, 0.93, 0.8], "intensity": 2.6}}},
        {"name": "Ground", "components": {"Transform": {}, "Terrain": {
            "path": "../assets/terrains/meadow.terrain", "size": SIZE, "height": HEIGHT}}},
        {"name": "Meadow", "components": {"Transform": {}, "Grass": {
            "path": "../assets/grass/meadow.grass", "range": 60, "wind": 0.4, "windDirection": 70}}},
    ]
    for model, x, z, turn, size in (("oak_a", 7.5, -5.0, 40, 0.8), ("oak_b", -11.0, -9.0, 200, 0.9),
                                    ("pine", 3.0, -19.0, 0, 0.9), ("oak_a", -17.0, 2.0, 300, 0.75),
                                    ("pine", 15.0, -14.0, 90, 0.8)):
        entities.append({"name": "Tree", "components": {
            "Transform": {"position": place(x, z, -0.05), "rotation": [0, turn, 0], "scale": [size] * 3},
            "Model": {"path": f"../assets/models/tree/{model}.glb"}}})
    walker = len(entities)
    entities += [
        {"name": "Walker", "components": {"Transform": {"position": place(1.0, 5.4, 0.95)},
                                          "CharacterController": {}, "Script": {"path": "scripts/meadow_walker.lua"}}},
        {"name": "Walker Model", "components": {
            "Transform": {}, "Model": {"path": "models/knight/knight.glb"}, "Animator": {"clip": "Walking_A"},
            "Parent": {"parent": walker, "local": {"position": [0, -0.9, 0]}}}},
    ]
    return {"format": "keep-scene", "version": 3, "entities": entities}


def main():
    heights, paint = ground()
    for folder in ("terrains", "grass", "scenes"):
        (ASSETS / folder).mkdir(parents=True, exist_ok=True)
    (ASSETS / "terrains/meadow.terrain").write_bytes(
        b"MTER" + struct.pack("<II", 1, SAMPLES) + struct.pack(f"<{len(heights)}H", *heights) + paint)
    cells = tufts(heights)
    with open(ASSETS / "grass/meadow.grass", "wb") as out:
        out.write(b"KGRS" + struct.pack("<II", 1, len(cells)))
        for (x, z, y), found in sorted(cells.items()):
            found.sort(key=lambda tuft: tuft[0])  # so that the first of a cell are a thinner field of the same grass
            out.write(struct.pack("<3iI", x, y, z, len(found[:MOST_IN_CELL])))
            out.write(b"".join(tuft for _, tuft in found[:MOST_IN_CELL]))
    (ASSETS / "scenes/meadow.json").write_text(json.dumps(scene(heights), indent=2) + "\n")
    print(sum(map(len, cells.values())), "tufts in", len(cells), "cells")


if __name__ == "__main__":
    main()
