"""Lays the village out and writes its scenes: the ground, the paved streets, where each building, tree and barrel is, the
grass and the light. The same seed makes the same village."""
import json
import math
import struct
from collections import Counter
from contextlib import contextmanager

import numpy as np

import buildings
from common import OUT, UP, Mesh, Relief, Source, read_image, smooth, surface, unit, value_noise, write_image

GAME = "games/medieval_village"
SIZE, HEIGHT, SAMPLES = 512.0, 110.0, 1025
STEP = SIZE / (SAMPLES - 1)
PLAZA = 14.5
CHURCH = (-7.0, -74.0, 4.0)  # x, z, the way it looks

# (half width, points): every one starts in the plaza
STREETS = {
    "west": (2.9, [(0, 0), (-22, 3), (-48, 12), (-78, 9), (-110, 22), (-150, 18), (-200, 40), (-262, 44)]),
    "east": (2.9, [(0, 0), (20, -6), (46, -9), (74, -22), (108, -20), (150, -38), (200, -34), (262, -52)]),
    "church": (2.4, [(0, 0), (-2, -18), (-9, -34), (-7, -52), (-7, -60)]),
    "south": (2.3, [(0, 0), (5, 20), (1, 42), (10, 66), (4, 96), (18, 140), (10, 200), (20, 262)]),
}
# What stands along the streets, near and far
TOWN = ["town_a", "town_b", "town_c", "town_d", "town_e"]
COTTAGES = ["cottage_a", "cottage_b", "cottage_c", "cottage_d"]
# name: (source, a part of its nodes' names, their size)
PROPS = {
    "barrel_a": ("wooden_barrels_01", "barrel01", 1), "barrel_b": ("wooden_barrels_01", "barrel02", 1), "barrel_c": ("wine_barrel_01", "", 1),
    "crate": ("wooden_crate_01", "", 1.15), "bucket": ("wooden_bucket_01", "", 1), "tub": ("wooden_bucket_02", "", 1),
    "basket": ("wicker_basket_01", "", 1.3), "stool": ("wooden_stool_01", "", 1), "table": ("WoodenTable_01", "", 1.15),
    "spinning_wheel": ("spinning_wheel_01", "", 1), "stump": ("tree_stump_01", "", 1), "great_door": ("large_castle_door", "", 0.93),
    "rock_a": ("rock_moss_set_01", "rock02", 1), "rock_b": ("rock_moss_set_01", "rock05", 1), "rock_c": ("rock_moss_set_02", "rock11", 1),
    "lantern": ("wooden_lantern_01", "", 1), "apple": ("food_apple_01", "", 1), "onion": ("yellow_onion", "", 1), "potato": ("sweet_potato", "", 1),
}


def curve(points, step=0.5):
    """Smoothly through the points"""
    p = np.array([points[0], *points, points[-1]], float)
    made = []
    for a, b, c, d in zip(p, p[1:], p[2:], p[3:]):
        for t in np.arange(0, 1, step / max(np.linalg.norm(c - b), 0.1)):
            made.append(0.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (3 * b - a - 3 * c + d) * t ** 3))
    return np.array([*made, p[-1]])


class Ground:
    def __init__(self):
        self.lines = {name: (half, curve(points)) for name, (half, points) in STREETS.items()}
        side = np.arange(SAMPLES) * STEP - SIZE / 2
        self.x, self.z = np.meshgrid(side, side)
        self.edge = self.to_street(self.x, self.z)
        x, z, r = self.x, self.z, np.hypot(self.x, self.z)
        hills = (value_noise(x, z, 95, 3) * 0.62 + value_noise(x, z, 41, 4) * 0.26 + value_noise(x, z, 16, 5) * 0.09 - 0.30) * 62
        height = hills * smooth(75, 240, r) + (value_noise(x, z, 60, 6) - 0.5) * 4.0
        height += (value_noise(x, z, 11, 7) - 0.5) * 0.5 * smooth(1, 9, self.edge) + (value_noise(x, z, 3.1, 8) - 0.5) * 0.14 * smooth(0.5, 4, self.edge)
        height += 3.6 * np.exp(-((x - CHURCH[0]) ** 2 + (z - CHURCH[1]) ** 2) / (2 * 19.0 ** 2))
        height -= 0.10 * smooth(0.6, -0.4, self.edge)  # worn down by those who walk on them
        self.height = height

    def to_street(self, x, z):
        """How far each place is from the edge of the nearest street; less than 0 on it"""
        best = np.hypot(x, z) - PLAZA - (value_noise(x, z, 5, 11) - 0.5) * 2.5
        for half, line in self.lines.values():
            coarse = line[::2]
            for row in range(0, x.shape[0], 64):
                a, b = x[row:row + 64], z[row:row + 64]
                near = np.full(a.shape, 1e9)
                for p, q in zip(coarse, coarse[1:]):  # to each piece of the line
                    d = q - p
                    t = np.clip(((a - p[0]) * d[0] + (b - p[1]) * d[1]) / (d @ d), 0, 1)
                    near = np.minimum(near, (a - p[0] - d[0] * t) ** 2 + (b - p[1] - d[1] * t) ** 2)
                best[row:row + 64] = np.minimum(best[row:row + 64], np.sqrt(near) - half)
        return best

    def sample(self, field, x, z):
        """As the triangles of the ground have it"""
        fx, fz = (np.clip((np.asarray(v, float) + SIZE / 2) / STEP, 0, SAMPLES - 1.001) for v in (x, z))
        i, j = fx.astype(int), fz.astype(int)
        u, v = fx - i, fz - j
        a, b, c, d = field[j, i], field[j, i + 1], field[j + 1, i], field[j + 1, i + 1]
        return np.where(v > u, a + (d - c) * u + (c - a) * v, a + (b - a) * u + (d - b) * v)

    def at(self, x, z):
        return self.sample(self.height, x, z)

    def flatten(self, x, z, turn, wide, deep):
        """Level under a building, and back to the slope around it"""
        c, s = math.cos(turn), math.sin(turn)
        lx, lz = (self.x - x) * c - (self.z - z) * s, (self.x - x) * s + (self.z - z) * c
        away = np.hypot(np.maximum(np.abs(lx) - wide / 2, 0), np.maximum(np.abs(lz) - deep / 2, 0))
        level = float(self.at(x + math.sin(turn) * deep / 2, z + math.cos(turn) * deep / 2))
        blend = smooth(5.0, 0.6, away) * smooth(-0.6, 1.2, self.edge)
        self.height = self.height + (level - self.height) * blend
        return level


class Village:
    def __init__(self):
        self.rng = np.random.default_rng(12)
        self.ground = Ground()
        self.spots = {path.stem: json.loads(path.read_text()) for path in (OUT / "spots").glob("*.json")}
        self.entities, self.lights, self.taken, self.houses = [], [], [], []
        self.within = None  # the entity that the next ones hang from, see inside
        self.buildings, self.plaza_things, self.roadside, self.plants, self.streets = (
            self.group(name) for name in ("Buildings", "Plaza", "Roadside", "Vegetation", "Streets"))

    # ------------------------------------------------------------------------------------------------ placing

    def add(self, name, transform, **components):
        entity = {"name": name, "components": {"Transform": transform, **components}, "within": self.within}
        self.entities.append(entity)
        return entity

    def group(self, name):
        """An empty entity, where what it hangs from is, to keep others together"""
        return self.add(name, dict(self.within["components"]["Transform"]) if self.within else {"position": [0, 0, 0], "rotation": [0, 0, 0], "scale": [1, 1, 1]})

    @contextmanager
    def inside(self, entity):
        """What is put meanwhile hangs from this one; a name makes a new group"""
        before = self.within
        self.within = self.group(entity) if isinstance(entity, str) else entity
        try:
            yield self.within
        finally:
            self.within = before

    def put(self, name, x, z, turn=0.0, size=1.0, y=None, up=0.0, tilt=(0, 0), called=None, **model):
        y = float(self.ground.at(x, z)) if y is None else y
        scale = [round(float(v), 3) for v in (size if isinstance(size, (list, tuple)) else [size] * 3)]
        return self.add(called or name.removesuffix("_far").replace("_", " ").title(), {
            "position": [round(float(x), 3), round(y + up, 3), round(float(z), 3)],
            "rotation": [round(tilt[0], 2), round(math.degrees(turn), 2), round(tilt[1], 2)], "scale": scale},
            Model={"path": f"{GAME}/models/{name}.glb", "static": True, **model})

    def corners(self, x, z, turn, wide, deep, more=0.0):
        c, s, w, d = math.cos(turn), math.sin(turn), wide / 2 + more, deep / 2 + more
        return np.array([(x + a * c + b * s, z - a * s + b * c) for a, b in ((-w, -d), (w, -d), (w, d), (-w, d))])

    def free(self, x, z, turn, wide, deep, more=0.5, street=0.35):
        box = self.corners(x, z, turn, wide, deep, more)
        ts = np.linspace(0, 1, 9)[:, None]
        rim = np.concatenate([a + (b - a) * ts for a, b in zip(box, np.roll(box, -1, 0))])
        if self.ground.sample(self.ground.edge, rim[:, 0], rim[:, 1]).min() < street - more:
            return False
        for other in self.taken:
            if np.linalg.norm(other.mean(0) - box.mean(0)) > 22:
                continue
            apart = False
            for shape in (box, other):
                for a, b in zip(shape, np.roll(shape, -1, 0)):
                    axis = np.array([b[1] - a[1], a[0] - b[0]])
                    p, q = box @ axis, other @ axis
                    apart |= p.max() < q.min() or q.max() < p.min()
            if not apart:
                return False
        return True

    def build(self, kind, x, z, turn):
        wide, deep = self.spots[kind]["size"]
        y = self.ground.flatten(x, z, turn, wide, deep)
        self.taken.append(self.corners(x, z, turn, wide, deep))
        self.houses.append((kind, x, y, z, turn, wide, deep))

    def spot(self, house, place, way):
        """A spot of a building, in the world"""
        _, x, y, z, turn, *_ = house
        c, s = math.cos(turn), math.sin(turn)
        return x + place[0] * c + place[2] * s, y + place[1], z - place[0] * s + place[2] * c, turn + math.atan2(way[0], way[2])

    def settle(self):
        self.build("church", *CHURCH[:2], math.radians(CHURCH[2]))
        self.taken.append(np.array([(-10, -60), (-4, -60), (-4, -52), (-10, -52)], float))
        around = ["hall", "town_b", "inn", "town_a", "manor", "town_c", "town_d", "town_e"]
        angle, k = 0.35, 0
        while angle < 0.35 + 2 * math.pi - 0.2:  # around the plaza
            kind = around[k % len(around)]
            wide, deep = self.spots[kind]["size"]
            for far in np.arange(PLAZA + 0.6 + deep / 2, PLAZA + 4 + deep / 2, 0.5):
                x, z = math.sin(angle) * far, math.cos(angle) * far
                if self.free(x, z, angle + math.pi, wide, deep, 0.35):
                    self.build(kind, x, z, angle + math.pi)
                    k += 1
                    break
            angle += 0.03
        for name, (half, line) in self.ground.lines.items():
            steps = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(line, axis=0), axis=1))])
            for side in (1, -1):
                along, wait, last = 16.0, 0.0, None
                while along < (58 if name == "church" else 118):
                    along += 0.5
                    wait -= 0.5
                    if wait > 0:
                        continue
                    n = min(np.searchsorted(steps, along), len(line) - 2)
                    d = unit(line[n + 1] - line[n - 1])
                    out = np.array([-d[1], d[0]]) * side
                    turn = math.atan2(-out[0], -out[1])
                    if last is None:
                        far = along > 55
                        last = str(self.rng.choice(COTTAGES if self.rng.random() < (0.92 if far else 0.25) else TOWN))
                        if name == "south" and side == 1 and 30 < along < 50:
                            last = "smithy"
                        elif far and self.rng.random() < 0.16:
                            last = "barn"
                    wide, deep = self.spots[last]["size"]
                    back = half + 0.7 + deep / 2 + (self.rng.uniform(0.6, 4) if along > 60 else self.rng.uniform(0, 0.5))
                    x, z = line[n] + out * back
                    turn += self.rng.normal(0, 0.025 if along < 60 else 0.08)
                    if self.free(x, z, turn, wide, deep, 0.35):
                        self.build(last, x, z, turn)
                        wait = wide * 0.6 + (self.rng.uniform(0, 1.5) if along < 45 else self.rng.uniform(2, 12))
                        last = None

    # ------------------------------------------------------------------------------------------------ what fills it

    def lamp(self, x, y, z, turn, shadows=False):
        lantern = self.put("lantern", x, z, turn, y=y, size=1.25)
        lantern["components"]["Light"] = light((1.0, 0.62, 0.28), 1, 11, shadows, (0, 0.27, 0))  # as bright as the scene says
        self.lights.append(lantern)

    def furnish(self):
        self.homes = []  # the houses' entities
        for house in self.houses:
            with self.inside(self.buildings):
                self.homes.append(self.put(house[0], house[1], house[3], house[4], y=house[2]))
            with self.inside(self.homes[-1]):
                self.furnish_one(house)

    def furnish_one(self, house):
        kind, x, y, z, turn, wide, deep = house
        if (OUT / f"models/core_{kind}.glb").exists():
            self.put(f"core_{kind}", x, z, turn, y=y, called="Occluder", occluder="always", impostor=False)
        spots, rng = self.spots[kind], self.rng
        for place, way in spots.get("lantern", []):
            if kind in ("church", "inn", "hall", "manor") or rng.random() < 0.5:
                a, b, c, face = self.spot(house, place, way)
                with self.inside(self.put("bracket", a, c, face, y=b)):
                    self.lamp(a, b - 0.17, c, face, kind in ("inn", "hall"))
        for place, way in spots.get("great_door", []):
            a, b, c, face = self.spot(house, place, way)
            self.put("great_door", a, c, face, y=b)
        for place, _ in spots.get("smoke", []):
            if rng.random() < 0.62:
                a, b, c, _ = self.spot(house, place, UP)
                self.smoke(a, b, c)
        for place, _ in spots.get("fire", []):
            a, b, c, _ = self.spot(house, place, UP)
            self.add("Forge", {"position": [round(float(v), 3) for v in (a, b, c)]}, Light=light((1, 0.42, 0.12), 14, 11, True))
        # Along the walls: barrels, crates, wood, and what grows there
        doors = [self.spot(house, place, way) for place, way in spots.get("door", [])]
        clear = lambda a, c, far: all(math.hypot(a - d[0], c - d[2]) > far for d in doors)
        if kind != "church":
            for _ in range(int(rng.integers(2, 6))):
                side, along = int(rng.integers(0, 4)), rng.uniform(-0.42, 0.42)
                front = side < 2
                lx, lz = (along * wide, deep / 2 + 0.42) if front else ((wide / 2 + 0.45) * (1 if side == 2 else -1), along * deep)
                a, _, c, face = self.spot(house, (lx, 0, lz), (0, 0, 1) if front else (np.sign(lx), 0, 0))
                if clear(a, c, 1.5):
                    self.pile(a, c, face)
        with self.inside("Plants"):
            for _ in range(int((wide + deep) * (0.8 if kind != "church" else 1.6))):
                side, along = int(rng.integers(0, 4)), rng.uniform(-0.5, 0.5)
                out = rng.uniform(0.2, 0.75)
                lx, lz = ((along * wide, (deep / 2 + out) * (1 if side else -1)) if side < 2 else ((wide / 2 + out) * (1 if side == 2 else -1), along * deep))
                a, _, c, _ = self.spot(house, (lx, 0, lz), UP)
                if clear(a, c, 1.3) and self.ground.sample(self.ground.edge, a, c) > 0.15:
                    plant, size = [("fern", 1.2), ("weed", 3.2), ("nettle", 3.6), ("bush_a", 0.7), ("bush_b", 0.8), ("flower_a", 1.6), ("shrub_c", 0.9)][
                        rng.choice(7, p=[0.2, 0.3, 0.12, 0.1, 0.08, 0.12, 0.08])]
                    self.put(plant, a, c, rng.uniform(0, 6.3), size * rng.uniform(0.7, 1.3), up=-0.03)

    def pile(self, x, z, face):
        rng = self.rng
        what = rng.choice(["barrels", "crates", "wood", "sacks", "tub", "stool", "wheel"], p=[0.3, 0.2, 0.2, 0.12, 0.08, 0.07, 0.03])
        side = lambda far, out=0.0: (x + math.cos(face) * far + math.sin(face) * out, z - math.sin(face) * far + math.cos(face) * out)
        spin = lambda: rng.uniform(0, 6.3)
        if what == "barrels":
            for k in range(int(rng.integers(1, 4))):
                self.put(f"barrel_{'abc'[rng.integers(3)]}", *side(k * 0.78 + rng.uniform(-0.05, 0.05), rng.uniform(0, 0.2)), spin(), rng.uniform(0.92, 1.05), up=-0.02)
        elif what == "crates":
            self.put("crate", x, z, face + rng.normal(0, 0.1))
            self.put("crate", *side(1.05), face + rng.normal(0, 0.15))
            if rng.random() < 0.6:
                self.put("crate", *side(0.4), face + rng.normal(0, 0.2), y=float(self.ground.at(x, z)) + 0.37)
        elif what == "wood":
            self.put("firewood", x, z, face, up=-0.03)
        elif what == "sacks":
            self.put("sacks", x, z, face + rng.normal(0, 0.4), up=-0.02)
        elif what == "tub":
            self.put("tub", x, z, spin())
            self.put("bucket", *side(0.6, 0.15), spin())
        elif what == "stool":
            self.put("stool", x, z, spin())
            self.put("basket", *side(0.5, 0.1), spin())
        else:
            self.put("spinning_wheel", x, z, face + 1.3)

    def smoke(self, x, y, z):
        self.add("Smoke", {"position": [round(x, 3), round(y, 3), round(z, 3)]}, ParticleEmitter={
            "emitRate": 8, "particleLifetime": 7, "speed": 0.8, "speedVariance": 0.2, "spread": 0.10, "size": 0.42, "sizeDecay": -0.34,
            "gravity": [0.10, 0.02, 0.05], "startColor": [0.66, 0.66, 0.67, 0.30], "endColor": [0.62, 0.62, 0.63, 0], "additiveBlending": False,
            "maxParticles": 80, "lit": True, "texture": "textures/particles/smoke.png", "columns": 4, "rows": 1, "randomFrame": True,
            "angleVariance": 180, "spinVariance": 14, "softness": 0.5, "sphereRadius": 0.1})

    def plaza(self):
        rng = self.rng
        with self.inside(self.plaza_things):
            self.put("well", 1.5, -1.0, 0.5)
            self.taken.append(self.corners(1.5, -1.0, 0, 2.6, 2.6))
            for k, (x, z, turn) in enumerate(((-7.0, 5.2, 2.5), (-3.4, 8.2, 2.9), (7.4, 5.0, -2.2), (8.6, -3.5, -1.4), (-8.6, -4.4, 1.1))):
                stall = self.put(f"stall_{'ab'[k % 2]}", x, z, turn)
                self.taken.append(self.corners(x, z, turn, 3.4, 2.6))
                c, s, y = math.cos(turn), math.sin(turn), float(self.ground.at(x, z))
                goods = ["apple", "onion", "potato"]
                with self.inside(stall):
                    for n in range(5):  # baskets on the counter, filled
                        a, d = -1.15 + n * 0.57, 0.38
                        px, pz = x + a * c + d * s, z - a * s + d * c
                        basket = self.put("basket", px, pz, turn + rng.normal(0, 0.1), y=y + 0.84, size=1.15)
                        for _ in range(9):
                            u, w = rng.uniform(-0.16, 0.16), rng.uniform(-0.09, 0.09)
                            with self.inside(basket):
                                self.put(goods[(n + k) % 3], px + u * c + w * s, pz - u * s + w * c, rng.uniform(0, 6), y=y + 0.90 + rng.uniform(0, 0.06), size=1.1, tilt=(rng.uniform(-60, 60), 0))
                    self.pile(x + 2.1 * c - 0.5 * s, z - 2.1 * s - 0.5 * c, turn)
            self.put("cart", 5.2, 9.4, 0.7)
            for x, z in ((-11.5, 1.5), (0.5, 12.0), (11.2, -7.0), (-3.5, -11.0), (11.5, 6.0)):
                self.post(x, z, math.atan2(-x, -z))
        with self.inside(self.roadside):
            posts = self.group("Lamp Posts")
        for name, (half, line) in self.ground.lines.items():
            for k, n in enumerate(range(44, 230, 34)):
                if n >= len(line) - 2:
                    break
                d = unit(line[n + 1] - line[n - 1])
                out = np.array([-d[1], d[0]]) * (1 if k % 2 else -1)
                x, z = line[n] + out * (half - 0.15)
                with self.inside(posts):
                    self.post(x, z, math.atan2(-out[0], -out[1]))
        for x, z, turn in ((-52, 16.6, 1.6), (30, -12.5, 1.9), (9.5, 52, 0.3)):
            if self.free(x, z, turn, 2.2, 4, 0.1, -1.5):
                with self.inside(self.roadside):
                    self.put("cart", x, z, turn)

    def post(self, x, z, turn):
        y = float(self.ground.at(x, z))
        with self.inside(self.put("lamp_post", x, z, turn)):
            self.lamp(x + math.sin(turn) * 0.66, y + 2.32, z + math.cos(turn) * 0.66, turn, True)

    def fences(self):
        """Along the streets where no house is, and around the gardens behind"""
        def run(points, kinds, size, skip=0.03):
            points = np.asarray(points, float)
            steps = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(points, axis=0), axis=1))])
            for s in np.arange(0, steps[-1] - size, size):
                a, b = (np.array([np.interp(t, steps, points[:, k]) for k in (0, 1)]) for t in (s, s + size))
                d = unit(b - a)
                turn = math.atan2(-d[1], d[0])
                middle = (a + b) / 2
                if self.rng.random() < skip or not self.free(*middle, turn, size, 0.3, 0.0, 0.2):
                    continue
                ya, yb = float(self.ground.at(*a)), float(self.ground.at(*b))
                self.put(kinds[self.rng.integers(len(kinds))], a[0], a[1], turn, y=ya, tilt=(0, math.degrees(math.atan2(yb - ya, size))))

        with self.inside(self.roadside):
            walls = self.group("Walls and Fences")
        for name, (half, line) in self.ground.lines.items():
            if name == "church":
                continue
            for side in (1, -1):
                d = unit(np.gradient(line, axis=0))
                beside = (line + np.stack([-d[:, 1], d[:, 0]], 1) * side * (half + 1.3))[::4]
                far = np.hypot(beside[:, 0], beside[:, 1])
                with self.inside(walls):
                    run(beside[(far > 40) & (far < 95)], ["low_wall_a", "low_wall_b"], 3.0)
                    run(beside[(far >= 95) & (far < 190)], ["fence_a", "fence_b"], 2.6, 0.06)
        x, z = CHURCH[:2]  # the churchyard
        yard = [(x - 3.4, z + 24), (x - 17, z + 22), (x - 21, z), (x - 17, z - 21), (x, z - 24), (x + 17, z - 21), (x + 21, z), (x + 17, z + 22), (x + 3.4, z + 24)]
        with self.inside(self.homes[0]), self.inside("Churchyard Wall"):
            run(curve(yard, 1.5), ["low_wall_a", "low_wall_b"], 3.0, 0)
        for house, home in zip(self.houses, self.homes):
            kind, x, y, z, turn, wide, deep = house
            if kind in COTTAGES and self.rng.random() < 0.8:
                points = [self.spot(house, p, UP)[::2][:2] for p in ((-wide / 2 - 1.5, 0, -deep / 2 + 1), (-wide / 2 - 2.5, 0, -deep / 2 - 9), (wide / 2 + 2.5, 0, -deep / 2 - 9), (wide / 2 + 1.5, 0, -deep / 2 + 1))]
                with self.inside(home), self.inside("Garden"):
                    for a, b in zip(points, points[1:]):
                        run([a, b], ["fence_a", "fence_b"], 2.6, 0.05)
                    if self.rng.random() < 0.5:
                        a, _, c, _ = self.spot(house, (self.rng.uniform(-2, 2), 0, -deep / 2 - 5), UP)
                        if self.free(a, c, 0, 3.4, 3.4):
                            self.put("haystack", a, c, self.rng.uniform(0, 6), self.rng.uniform(0.75, 1.1))
                            self.taken.append(self.corners(a, c, 0, 3.4, 3.4))

    def trees(self):
        rng, placed = self.rng, []
        with self.inside(self.plants):
            among, woods, low = (self.group(name) for name in ("Village Trees", "Woods", "Bushes and Rocks"))
        far_enough = lambda x, z, gap: all((x - a) ** 2 + (z - b) ** 2 > gap * gap for a, b in placed)

        def tree(kind, x, z, size, near):
            name = kind if near else {"oak": "oak_far", "ash": "ash_far", "fir_a": "fir_far", "fir_b": "fir_far"}.get(kind, kind)
            with self.inside(among if len(placed) < 34 else woods):
                self.put(name, x, z, rng.uniform(0, 6.3), size, up=-0.12)
            placed.append((x, z))
        for x, z, kind, size in ((CHURCH[0] - 14, CHURCH[1] + 9, "yew", 2.3), (CHURCH[0] + 13, CHURCH[1] - 11, "oak", 0.72), (CHURCH[0] - 13, CHURCH[1] - 13, "ash", 2.6)):
            tree(kind, x, z, size, True)
        tries = 0
        while len(placed) < 34 and tries < 4000:  # among the houses
            tries += 1
            x, z = rng.uniform(-85, 85, 2)
            if np.hypot(x, z) < 24 or not self.free(x, z, 0, 5, 5, 0, 1.2) or not far_enough(x, z, 10):
                continue
            kind = str(rng.choice(["ash", "oak", "yew"], p=[0.62, 0.2, 0.18]))
            tree(kind, x, z, {"ash": 2.1, "oak": 0.55, "yew": 1.9}[kind] * rng.uniform(0.8, 1.2), True)
        for _ in range(9000):  # the woods
            x, z = rng.uniform(-250, 250, 2)
            r = math.hypot(x, z)
            wood = float(value_noise(x, z, 46, 21)) + smooth(95, 190, r) * 0.42 - 0.62
            if r < 88 or rng.random() > wood * 4 or float(self.ground.sample(self.ground.edge, x, z)) < 5:
                continue
            if not self.free(x, z, 0, 3, 3) or len(placed) > 1500 or not far_enough(x, z, 4.2 if r > 130 else 5.5):
                continue
            pine = float(value_noise(x, z, 70, 22)) > 0.47
            kind = str(rng.choice(["fir_a", "fir_b"]) if pine else rng.choice(["ash", "oak"], p=[0.6, 0.4]))
            if kind == "oak" and r > 125:
                kind = "ash"  # the lighter one: from here they look the same
            tree(kind, x, z, {"ash": 2.7, "oak": 0.7, "fir_a": 1.25, "fir_b": 1.3}[kind] * rng.uniform(0.75, 1.25), r < 105)
        for _ in range(420):  # bushes and rocks at the edge of the woods and by the walls
            x, z = rng.uniform(-150, 150, 2)
            if np.hypot(x, z) < 38 or not self.free(x, z, 0, 1.5, 1.5, 0.2, 0.5):
                continue
            name, size = [("shrub_a", 1.1), ("shrub_b", 1.2), ("bush_a", 1.1), ("bush_b", 1.2), ("fern", 1.7), ("rock_a", 0.6), ("rock_b", 0.55), ("rock_c", 0.8), ("stump", 0.9)][
                rng.choice(9, p=[0.2, 0.18, 0.14, 0.12, 0.14, 0.06, 0.06, 0.06, 0.04])]
            with self.inside(low):
                self.put(name, x, z, rng.uniform(0, 6.3), size * rng.uniform(0.7, 1.4), up=-0.06)

    # ------------------------------------------------------------------------------------------------ ground

    def paving(self):
        """The streets' stones, each standing out of the ground, in pieces of 8 x 8, with rain left in the hollows"""
        size, step, tile = 8.0, 0.0625, 2.1
        relief = Relief("cobblestone_floor_04", tile, step)
        ground, rng = self.ground, np.random.default_rng(3)
        puddles = []
        while len(puddles) < 64:
            name = str(rng.choice(list(ground.lines)))
            half, line = ground.lines[name]
            x, z = line[rng.integers(10, min(150, len(line)))] + rng.uniform(-half, half, 2) * 0.8 if len(puddles) > 14 else rng.uniform(-11, 11, 2)
            r = rng.uniform(0.5, 1.5)
            around = [float(ground.at(x + math.cos(a) * r, z + math.sin(a) * r)) for a in np.arange(0, 6.3, 0.5)]
            if ground.sample(ground.edge, x, z) < -0.5 and max(around) - min(around) < 0.16:
                puddles.append((x, z, r, sum(around) / len(around)))
        names = []
        for i in range(-13, 13):
            for j in range(-13, 13):
                side = np.arange(int(size / step) + 1) * step
                x, z = np.meshgrid(i * size + side, j * size + side)
                edge = ground.sample(ground.edge, x, z) + (value_noise(x, z, 0.7, 31) - 0.5) * 0.7 + (value_noise(x, z, 3.5, 32) - 0.5) * 0.8
                edge += smooth(58, 92, np.hypot(x, z) + (value_noise(x, z, 9, 33) - 0.5) * 24) * 5  # out of the village, earth
                if edge.min() > 0.3:
                    continue
                s, t = x / tile, z / tile
                low = np.zeros_like(x)
                mesh = Mesh()
                for px, pz, r, level in puddles:
                    away = np.hypot(x - px, z - pz) / r * (0.75 + 0.5 * value_noise(x + 7, z, 0.6, 34))
                    low = np.maximum(low, 0.075 * smooth(1.25, 0.35, away))
                    if i * size <= px < (i + 1) * size and j * size <= pz < (j + 1) * size:
                        a = np.linspace(0, 2 * np.pi, 25)[:-1]
                        rim = np.stack([px + np.cos(a) * r * 1.35, np.full(24, level - 0.022), pz + np.sin(a) * r * 1.35], 1)
                        mesh.add("water", rim, UP, rim[:, ::2], [(0, k + 1, k) for k in range(1, 23)])
                y = ground.at(x, z) + 0.02 + relief(s, t) * 0.055 - low + (value_noise(x, z, 1.3, 35) - 0.5) * 0.04 - 0.2 * smooth(-0.45, 0.3, edge)
                points = np.stack([x, y, z], -1)
                plain = np.stack([x, ground.at(x, z), z], -1)
                normal = unit(np.cross(np.gradient(plain, axis=0), np.gradient(plain, axis=1)))
                n = x.shape[1]
                inside = (edge[1:, 1:] < 0.3) | (edge[:-1, :-1] < 0.3)
                b, c = np.nonzero(inside)
                a = b * n + c
                used, index = np.unique(np.stack([a, a + n, a + n + 1, a, a + n + 1, a + 1], 1), return_inverse=True)
                mesh.add("cobbles", points.reshape(-1, 3)[used], normal.reshape(-1, 3)[used], np.stack([s, t], -1).reshape(-1, 2)[used], index.reshape(-1, 3))
                name = f"street_{i + 13:02}_{j + 13:02}"
                mesh.write(name, {"cobbles": surface("cobblestone_floor_04", (0.62, 0.59, 0.55)), "water": {"color": (0.035, 0.032, 0.028), "opacity": 0.94, "roughness": 0.03}})
                names.append((name, "water" in mesh.parts))
        with self.inside(self.streets):
            for px, pz, r, level in puddles:  # the stones around stay wet
                self.add("Wet Stones", {"position": [round(float(px), 2), round(float(level), 2), round(float(pz), 2)], "rotation": [0, 0, 0], "scale": [1, 1, 1]},
                         WetArea={"size": [round(float(r) * 3.6, 2), 0.8, round(float(r) * 3.6, 2)], "amount": 0.7, "softness": 0.6})
            for name, wet in names:  # the water ends softly on the stones (it is the first part)
                self.put(name, 0, 0, y=0.0, impostor=False, **({"parts": [{"part": 0, "softEdge": 0.025}]} if wet else {}))
        return len(names)

    def terrain(self):
        g, x, z = self.ground, self.ground.x, self.ground.z
        r = np.hypot(x, z)
        path = smooth(1.3, -0.1, g.edge + (value_noise(x, z, 1.6, 41) - 0.5) * 1.6)
        mud = smooth(0.52, 0.72, value_noise(x, z, 9, 42) * 0.6 + value_noise(x, z, 2.4, 43) * 0.4) * smooth(100, 40, r) * 0.85
        for box in self.taken:  # bare beside the walls
            middle = box.mean(0)
            near = (np.abs(x - middle[0]) < 16) & (np.abs(z - middle[1]) < 16)
            along, across = unit(box[1] - box[0]), unit(box[3] - box[0])
            d = np.stack([x[near] - middle[0], z[near] - middle[1]], -1)
            away = np.hypot(np.maximum(np.abs(d @ along) - np.linalg.norm(box[1] - box[0]) / 2, 0), np.maximum(np.abs(d @ across) - np.linalg.norm(box[3] - box[0]) / 2, 0))
            mud[near] = np.maximum(mud[near], 0.8 * smooth(1.5, 0.1, away + value_noise(x[near], z[near], 1.2, 44) * 0.8))
        woods = smooth(0.45, 0.8, value_noise(x, z, 46, 21) + smooth(95, 190, r) * 0.42 - 0.1)
        weights = np.stack([np.ones_like(x) * 0.02 + (1 - woods) * (1 - mud), path * 3, mud, woods * (1 - mud)], -1)
        weights[..., [0, 2, 3]] *= (1 - path)[..., None]
        paint = np.floor(weights / weights.sum(-1, keepdims=True) * 255).astype(np.uint8)
        paint[..., 0] += (255 - paint.sum(-1, dtype=int)).astype(np.uint8)
        # Under the stones, lower than the hollows the rain stays in
        under = 0.16 * smooth(-0.7, -1.2, g.edge) * smooth(62, 52, r)
        heights = np.clip(np.round(32768 + (g.height - under) / HEIGHT * 65535), 0, 65535).astype("<u2")
        (OUT / "village.terrain").write_bytes(b"MTER" + struct.pack("<II", 1, SAMPLES) + heights.tobytes() + paint.tobytes())
        self.bare = np.maximum(path, mud * 0.75)

    def grass(self):
        rng, g = np.random.default_rng(8), self.ground
        found = []
        for density, near, far in ((26, 0, 62), (14, 62, 105), (6, 105, 150)):
            count = int(density * (2 * far) ** 2)
            x, z = rng.uniform(-far, far, (2, count))
            r = np.hypot(x, z)
            bare = g.sample(self.bare, x, z)
            keep = (r >= near) & (r < far) & (g.sample(g.edge, x, z) > 0.12) & (rng.random(count) > bare * 1.1)
            x, z = x[keep], z[keep]
            for box in self.taken:  # not in the houses
                middle, along, across = box.mean(0), box[1] - box[0], box[3] - box[0]
                a, b = np.linalg.norm(along), np.linalg.norm(across)
                inside = (np.abs((x - middle[0]) * along[0] + (z - middle[1]) * along[1]) < a * a / 2) & (np.abs((x - middle[0]) * across[0] + (z - middle[1]) * across[1]) < b * b / 2)
                x, z = x[~inside], z[~inside]
            found.append(np.stack([x, z], 1))
        x, z = np.concatenate(found).T
        y, r = g.at(x, z), np.hypot(x, z)
        slope = np.stack([g.at(x - 0.5, z) - g.at(x + 0.5, z), np.ones_like(x), g.at(x, z - 0.5) - g.at(x, z + 0.5)], 1)
        slope = unit(slope)
        patch, tone = value_noise(x, z, 6, 51), value_noise(x, z, 13, 52) * 0.75 + rng.random(len(x)) * 0.35
        tall = (0.13 + 0.40 * patch ** 1.6 + 0.16 * smooth(45, 90, r)) * (0.65 + 0.6 * rng.random(len(x))) * smooth(-0.2, 1.4, g.sample(g.edge, x, z))
        tall = np.clip(tall, 0.05, 1.2)
        fresh, dry = np.array([0.24, 0.32, 0.10]), np.array([0.50, 0.46, 0.22])
        color = fresh + (dry - fresh) * np.clip(tone, 0, 1)[:, None]
        records = np.zeros(len(x), np.dtype([("place", "<u2", 3), ("tall", "<u2"), ("color", "u1", 3), ("spread", "u1"), ("normal", "u1", 2), ("seed", "<u2")]))
        points = np.stack([x, y, z], 1)
        cell = np.floor(points / 8).astype(int)
        records["place"] = np.clip(np.round((points / 8 - cell) * 65535), 0, 65535)
        records["tall"] = np.round(tall / 3 * 65535)
        records["color"] = np.round(color * 255)
        records["spread"] = np.where(r < 62, 42, np.where(r < 105, 58, 80))
        records["normal"] = np.round((slope[:, ::2] * 0.5 + 0.5) * 255)
        records["seed"] = rng.integers(0, 65536, len(x))
        order = np.lexsort((records["seed"], cell[:, 1], cell[:, 2], cell[:, 0]))
        records, cell = records[order], cell[order]
        starts = np.flatnonzero(np.any(np.diff(cell, axis=0, prepend=cell[:1] - 1) != 0, axis=1))
        with open(OUT / "village.grass", "wb") as out:
            out.write(b"KGRS" + struct.pack("<II", 1, len(starts)))
            for a, b in zip(starts, [*starts[1:], len(cell)]):
                out.write(struct.pack("<3iI", *cell[a].tolist(), min(b - a, 8192)) + records[a:min(b, a + 8192)].tobytes())
        return len(x)

    # ------------------------------------------------------------------------------------------------ light

    def scene(self, night):
        sky, sun = ({"path": f"{GAME}/textures/sky.hdr", "rotation": SKY_TURN}, sun_light()) if not night else (
            {"color": [0.012, 0.018, 0.035], "ambientColor": [0.35, 0.48, 0.8], "ambientIntensity": 0.05},
            {"type": "directional", "direction": [0.45, -0.62, 0.5], "color": [0.55, 0.68, 1.0], "intensity": 0.20, "castShadows": True})
        sky |= {
            "fog": {"enabled": True, "mode": "exponential", "density": 0.0016 if not night else 0.006, "matchSky": False, "color": [0.72, 0.72, 0.72] if not night else [0.02, 0.028, 0.045]},
            "volumetricFog": {"enabled": True, "density": 0.003 if not night else 0.012, "height": 6, "falloff": 0.05, "anisotropy": 0.65, "distance": 160},
            "ssr": {"enabled": True, "maxRoughness": 0.35, "thickness": 0.1}, "ssaoRadius": 0.7, "ssaoIntensity": 1.15,
            "exposure": {"automatic": True, "compensation": 0.25 if not night else -0.4, "minimum": -1.0, "maximum": 0.8 if not night else 1.6},
            "grading": {"contrast": 1.06, "saturation": 1.04, "temperature": 0.05 if not night else 0.0, "vignette": 0.12}}
        layer = lambda name, color, tile, rough: {"texture": f"{GAME}/textures/{name}_diff.jpg", "normalMap": f"{GAME}/textures/{name}_normal.jpg", "color": color, "tile": tile, "roughness": rough}
        x, z = -40.0, 9.5
        for lantern in self.lights:
            lantern["components"]["Light"]["intensity"] = 7.5 if night else 2.5
        entities = [
            {"name": "Camera", "components": {"Transform": {}, "Camera": {"active": True, "position": [x, round(float(self.ground.at(x, z)) + 1.75, 2), z], "yaw": -14, "pitch": 2, "fov": 60, "viewDistance": 700, "shadowDistance": 130, "moveSpeed": 5}}},
            {"name": "Sky", "components": {"Skybox": sky}}, {"name": "Moon" if night else "Sun", "components": {"Transform": {}, "Light": sun}},
            {"name": "Ground", "components": {"Transform": {}, "Terrain": {"path": f"{GAME}/village.terrain", "size": SIZE, "height": HEIGHT, "layers": [
                layer("leafy_grass", [0.62, 0.78, 0.45], 3.2, 0.95), layer("stony_dirt_path", [0.92, 0.95, 0.98], 2.4, 0.9),
                layer("brown_mud_leaves_01", [0.58, 0.66, 0.68], 2.2, 0.85), layer("leafy_grass", [0.50, 0.48, 0.34], 4.1, 0.95)]}}},
            {"name": "Grass", "components": {"Transform": {}, "Grass": {"path": f"{GAME}/village.grass", "range": 85, "wind": 0.35, "windDirection": 70, "bladeWidth": 0.011}}},
            *linked(self.entities, 5)]
        return {"format": "keep-scene", "version": 3, "entities": entities}


def light(color, intensity, reach, shadows, place=(0, 0, 0)):
    return {"type": "point", "position": list(place), "color": list(color), "intensity": intensity, "range": reach, "castShadows": shadows,
            "flicker": "torch", "flickerAmount": 0.25}


def linked(entities, first):
    """As the scene's file has them, from place `first` of its list on: each with a name of its own among those that hang
    from the same one, and where it is as seen from there"""
    places = {id(entity): first + k for k, entity in enumerate(entities)}
    key = lambda entity: (id(entity["within"]), entity["name"])
    many, seen, made = Counter(map(key, entities)), Counter(), []
    for entity in entities:
        seen[key(entity)] += 1
        name, components, parent = entity["name"], dict(entity["components"]), entity["within"]
        if many[key(entity)] > 1:
            name += f" {seen[key(entity)]:0{len(str(many[key(entity)]))}}"
        if parent:
            own = {"position": [0, 0, 0], "rotation": [0, 0, 0], "scale": [1, 1, 1]}
            it, at = own | components["Transform"], own | parent["components"]["Transform"]
            assert at["rotation"][0] == at["rotation"][2] == 0 and len(set(at["scale"])) == 1, "only what stands straight has others"
            turn, size = math.radians(at["rotation"][1]), at["scale"][0]
            x, y, z = (a - b for a, b in zip(it["position"], at["position"]))
            c, s = math.cos(turn), math.sin(turn)
            components["Parent"] = {"parent": places[id(parent)], "local": {
                "position": [round(v / size, 5) for v in (x * c - z * s, y, x * s + z * c)],
                "rotation": [it["rotation"][0], round(it["rotation"][1] - at["rotation"][1], 3), it["rotation"][2]],
                "scale": [round(v / size, 5) for v in it["scale"]]}}
        made.append({"name": name, "components": components})
    return made


SKY_TURN = 0.0


def sun_light():
    return json.loads((OUT / "spots/sun.txt").read_text())


def sky():
    """The panorama without its sun, that the scene has as a light of its own: it would be there twice"""
    pixels = read_image(OUT / "source/sky.hdr", color=True).copy()
    bright = pixels[..., :3].sum(-1)
    near = bright > bright.max() * 0.3
    rows, columns = np.nonzero(near)
    row, column = rows.mean(), columns.mean()
    up = math.pi / 2 - (row + 0.5) / bright.shape[0] * math.pi
    turn = ((column + 0.5) / bright.shape[1] - 0.5) * 2 * math.pi + math.radians(SKY_TURN)
    to = np.array([math.sin(turn) * math.cos(up), math.sin(up), -math.cos(turn) * math.cos(up)])
    print(f"the sun: {math.degrees(up):.1f} degrees up, {math.degrees(turn):.1f} to the right of -z; brightest {bright.max():.0f}")
    (OUT / "spots").mkdir(exist_ok=True)
    (OUT / "spots/sun.txt").write_text(json.dumps({"type": "directional", "direction": (-to).round(4).tolist(), "color": [1.0, 0.86, 0.68], "intensity": 3.4, "castShadows": True}))
    pixels[..., :3] *= np.minimum(1, 10 / np.maximum(bright, 1e-6))[..., None]
    pixels[..., 3] = 1
    write_image(OUT / "textures/sky.hdr", pixels, "HDR")


def props():
    for name, (origin, part, size) in PROPS.items():
        source, mesh, looks = Source(origin), Mesh(), {}
        nodes = {node["name"]: node.get("translation", (0, 0, 0)) for node in source.document["nodes"]}
        whole = not part
        for node, material, positions, normals, uvs, triangles in source.parts():
            if part in node:
                glass = material.get("alphaMode") == "BLEND"
                looks[material["name"]] = buildings.MATERIALS["lit_glass"] | {"glow": None, "emission": (1.0, 0.55, 0.2), "strength": 3.0} if glass else source.look(material)
                mesh.add(material["name"], (positions + (nodes[node] if whole else 0)) * size, normals, uvs, triangles)
        mesh.write(name, looks)


def make():
    village = Village()
    village.settle()
    village.furnish()
    village.plaza()
    village.fences()
    village.trees()
    chunks = village.paving()
    village.terrain()
    tufts = village.grass()
    (OUT / "scenes").mkdir(exist_ok=True)
    for name, night in (("village", False), ("village_night", True)):
        (OUT / f"scenes/{name}.json").write_text(json.dumps(village.scene(night)) + "\n")
    print(f"{len(village.houses)} buildings, {len(village.entities)} things, {len(village.lights)} lanterns, {chunks} pieces of street, {tufts} tufts")
