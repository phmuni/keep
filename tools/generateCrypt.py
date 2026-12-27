#!/usr/bin/env python3
"""Makes the example of a hole in the ground: examples/assets/scenes/crypt.json, a stair that goes from a field down to
a room under it, with its ground (terrains/crypt.terrain), as the editor's Hole brush would leave it. Run it from
anywhere; it only needs Python."""

import json
import math
import struct
from pathlib import Path

ASSETS = Path(__file__).resolve().parent.parent / "examples/assets"
SIZE, HEIGHT, SAMPLES = 64.0, 24.0, 129
STONE, DARK = [0.52, 0.5, 0.47], [0.36, 0.35, 0.34]
WIDE, DEEP = 1.6, 4.0  # half of the stair's width, and how far down the room is


def rise(x, z):
    """A mound over the room, level around the stair"""
    far = math.hypot(x, z + 13) / 13
    return 2.6 * (1 - far * far) ** 2 if far < 1 else 0.0


def ground():
    step = SIZE / (SAMPLES - 1)
    heights, paint, holes = [], bytearray(), bytearray((SAMPLES * SAMPLES + 7) // 8)
    for j in range(SAMPLES):
        for i in range(SAMPLES):
            x, z = i * step - SIZE / 2, j * step - SIZE / 2
            heights.append(round(32768 + rise(x, z) / HEIGHT * 65535))
            near = max(abs(x) - WIDE, abs(z - 0.5) - 5.5)
            dirt = round(min(max(1.6 - near * 0.8, 0), 1) * 255)
            paint += bytes((255 - dirt, dirt, 0, 0))
            if abs(x) < WIDE + 0.1 and -4.6 < z < 5.6:
                at = j * SAMPLES + i
                holes[at // 8] |= 1 << (at % 8)
    return heights, paint, holes


def box(name, at, size, color=STONE):
    return {"name": name, "components": {
        "Transform": {"position": at, "scale": size},
        "Model": {"path": "models/box/box.obj", "parts": [{"part": 0, "color": color}],
                  "static": True}, "RigidBody": {"type": "static"}}}


def scene():
    entities = [
        {"name": "Camera", "components": {"Transform": {}, "Camera": {
            "active": True, "position": [2.6, 4.6, 10.5], "yaw": -13, "pitch": -27, "fov": 55,
            "viewDistance": 200, "shadowDistance": 50}}},
        {"name": "Sky", "components": {"Skybox": {"color": [0.55, 0.7, 0.88], "ambientColor": [0.6, 0.68, 0.8],
                                                  "ambientIntensity": 0.2}}},
        {"name": "Sun", "components": {"Transform": {}, "Light": {
            "type": "directional", "direction": [-0.45, -0.75, -0.5], "color": [1, 0.93, 0.8], "intensity": 2.4}}},
        {"name": "Ground", "components": {"Transform": {}, "Terrain": {
            "path": "../assets/terrains/crypt.terrain", "size": SIZE, "height": HEIGHT}}},
    ]
    steps = 16
    for i in range(steps):
        down = DEEP * (i + 1) / steps
        entities.append(box("Step", [0, round(-down - 0.5, 3), round(5.5 - (i + 0.5) * 0.6, 3)], [WIDE * 2 + 0.6, 1, 0.6]))
    # The stair's sides rise a little over the ground: they cover the hole's edge
    for side in (-1, 1):
        entities.append(box("Side", [side * (WIDE + 0.45), -2.3, 0.5], [0.7, 5.2, 11.2], DARK))
    entities += [
        box("Lintel", [0, 0.35, -4.7], [WIDE * 2 + 1.6, 1.9, 1.2], DARK),
        box("Room Floor", [0, -4.5, -10.0], [10, 1, 11]),
        box("Room Ceiling", [0, -0.65, -10.4], [10, 0.4, 10]),
        box("Room Back", [0, -2.3, -15.6], [10, 4, 0.6], DARK),
        box("Room Left", [-5.2, -2.3, -10.4], [0.6, 4, 11], DARK),
        box("Room Right", [5.2, -2.3, -10.4], [0.6, 4, 11], DARK),
        box("Room Front Left", [-3.5, -2.3, -5.2], [3, 4, 0.6], DARK),
        box("Room Front Right", [3.5, -2.3, -5.2], [3, 4, 0.6], DARK),
        box("Tomb", [0, -3.5, -12.0], [1.6, 1.0, 3.0]),
        {"name": "Torch", "components": {"Transform": {"position": [0, -1.6, -8.2]}, "Light": {
            "type": "point", "color": [1, 0.62, 0.28], "intensity": 30.0, "range": 14, "castShadows": True}}},
    ]
    return {"format": "keep-scene", "version": 3, "entities": entities}


def main():
    heights, paint, holes = ground()
    for folder in ("terrains", "scenes"):
        (ASSETS / folder).mkdir(parents=True, exist_ok=True)
    (ASSETS / "terrains/crypt.terrain").write_bytes(
        b"MTER" + struct.pack("<II", 2, SAMPLES) + struct.pack(f"<{len(heights)}H", *heights) + paint + holes)
    (ASSETS / "scenes/crypt.json").write_text(json.dumps(scene(), indent=2) + "\n")


if __name__ == "__main__":
    main()
