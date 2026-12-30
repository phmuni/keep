"""The village's houses, church, well, walls and furniture: modelled here, beam by beam. The roofs and the masonry are not
flat walls with a picture on them: their stones, tiles and straw stand out, pushed by the scans' height maps.

A building stands on y = 0 (its base goes 1.2 below, for ground that slopes), its front looks to +z."""
import json

import numpy as np

from common import OUT, UP, Mesh, Relief, smooth, surface, unit, value_noise, write_image

X, Z = np.array([1.0, 0, 0]), np.array([0, 0, 1.0])

# name: (texture's name, meters it covers, how far its relief goes)
SURFACES = {
    "stone": ("castle_wall_slates", 2.5, 0.07), "ashlar": ("rustic_stone_wall", 1.9, 0.05),
    "rubble": ("old_stone_wall", 2.2, 0.05), "drystone": ("stacked_stone_wall", 2.0, 0.10),
    "tiles": ("clay_roof_tiles_03", 2.6, 0.05), "shingles": ("roof_slates_02", 3.0, 0.045),
    "mossy_tiles": ("ceramic_roof_01", 3.5, 0.08), "thatch": ("reed_roof_04", 2.6, 0.12),
}
MATERIALS = {
    "stone": surface("castle_wall_slates", (0.92, 0.90, 0.86)), "ashlar": surface("rustic_stone_wall", (0.88, 0.89, 0.92)),
    "rubble": surface("old_stone_wall", (1, 0.97, 0.93)), "drystone": surface("stacked_stone_wall", (0.95, 0.98, 1)),
    "tiles": surface("clay_roof_tiles_03", (0.62, 0.55, 0.50)), "shingles": surface("roof_slates_02", (0.62, 0.58, 0.54)),
    "mossy_tiles": surface("ceramic_roof_01", (0.78, 0.74, 0.70)), "thatch": surface("reed_roof_04", (0.80, 0.74, 0.62)),
    "white": surface("white_rough_plaster", (0.86, 0.80, 0.68)), "gray": surface("worn_mossy_plasterwall", (1, 0.95, 0.85)),
    "ochre": surface("yellow_plaster", (1, 0.90, 0.78)), "earth": surface("clay_plaster", (1, 0.93, 0.85)),
    "timber": surface("dark_wooden_planks", (0.72, 0.62, 0.52)), "planks": surface("weathered_planks", (1.1, 1, 0.9)),
    "cut": surface("weathered_planks", (1.15, 1.02, 0.82)), "gray_planks": surface("wood_planks_grey", (0.85, 0.80, 0.72)), "door": surface("wooden_gate", (0.75, 0.72, 0.70)),
    "bark": surface("bark_willow", (1, 0.95, 0.9)), "straw": surface("reed_roof_04", (1.0, 0.86, 0.55)),
    "glass": {"color": (0.03, 0.04, 0.05), "roughness": 0.12, "metallic": 0.0},
    "lit_glass": {"color": (0.06, 0.04, 0.03), "roughness": 0.2, "emission": (1, 1, 1), "strength": 1.6,
                  "glow": "../textures/window_glow.png"},
    "lead": {"color": (0.10, 0.10, 0.11), "roughness": 0.55, "metallic": 0.8},
    "iron": {"color": (0.09, 0.085, 0.08), "roughness": 0.6, "metallic": 0.9},
    "gold": {"color": (0.85, 0.60, 0.22), "roughness": 0.35, "metallic": 1.0},
    "clay": {**surface("clay_plaster", (0.72, 0.42, 0.30)), "roughness": 1},
    "linen": {**surface("rough_linen", (0.74, 0.67, 0.54)), "double": True, "occlusion": False},
    "red_linen": {**surface("rough_linen", (0.36, 0.09, 0.07)), "double": True, "occlusion": False},
    "blue_linen": {**surface("rough_linen", (0.13, 0.17, 0.24)), "double": True, "occlusion": False},
    "sack": surface("hessian_230", (1, 0.92, 0.8)), "coal": {"color": (0.02, 0.02, 0.02), "roughness": 0.95},
    "embers": {"color": (0.2, 0.03, 0.01), "roughness": 0.9, "emission": (1.0, 0.25, 0.04), "strength": 7.0},
}


def straw_row(t):
    """Up and down the scan of a thatched roof between its ridge, whose moss would show in bands, and its foot"""
    return 0.10 + 0.86 * np.abs((t / 0.86) % 2 - 1)


def window_glow():
    """What is seen of a room by its fire through old glass: warm and low, darker up and to the sides"""
    v, u = np.mgrid[0:128, 0:128] / 127.0
    light = np.exp(-(((u - 0.45) / 0.42) ** 2 + ((v - 0.72) / 0.40) ** 2)) * (0.75 + 0.5 * value_noise(u, v, 0.16, 5)) + 0.05
    light *= 0.7 + 0.6 * value_noise(u, v, 0.09, 9)  # each pane bends it its own way
    pixels = np.stack([light, light ** 1.15 * 0.66, light ** 1.5 * 0.30, np.ones_like(light)], -1)
    write_image(OUT / "textures/window_glow.png", np.clip(pixels, 0, 1))


def spaced(low, high, step):
    return np.linspace(low, high, max(int(np.ceil((high - low) / step)), 1) + 1)


def breaks(low, high, step, stops):
    """From low to high in steps of about `step`, that stop at each of `stops`"""
    stops = sorted({low, high, *(s for s in stops if low < s < high)})
    return np.unique(np.concatenate([spaced(a, b, step) for a, b in zip(stops, stops[1:])]))


class Building(Mesh):
    def __init__(self, seed):
        super().__init__()
        self.rng = np.random.default_rng(seed)
        self.cores = []  # see core
        self.spots = {}  # where things of other models go: lanterns, smoke, doors

    # ---------------------------------------------------------------------------------------------- pieces

    def sheet(self, material, origin, along, up, us, vs, holes=(), top=None, relief=True, bend=None, taper=0.12, shift=None,
              arches=()):
        """A surface over the plane of `along` and `up`, looking to along x up. `holes` are (u0, u1, v0, v1) left open, `top`
        (us) how high it goes at each u, and `bend` (us, vs) is added to each point (3 values)."""
        origin, along, up = np.asarray(origin, float), np.asarray(along, float), np.asarray(up, float)
        out = unit(np.cross(along, up))
        u, v = np.meshgrid(us, vs)
        if top is not None:
            v = np.minimum(v, top(u))
        name, tile, depth = SURFACES.get(material, (None, 1.8, 0))
        shift = self.rng.random(2) if shift is None else shift
        s, t = u / tile + shift[0], 1 - v / tile + shift[1]
        if material == "thatch":
            t = straw_row(t)
        points = origin + u[..., None] * along + v[..., None] * up
        normal = np.broadcast_to(out, points.shape).copy()
        if bend is not None:
            points = points + bend(u, v)
            du, dv = np.gradient(points, axis=1), np.gradient(points, axis=0)
            bent = np.cross(du, dv)
            good = np.linalg.norm(bent, axis=-1) > 1e-7
            normal[good] = unit(bent[good])
        if relief and depth:
            step = max(np.diff(us).max(), np.diff(vs).max())
            push = (Relief(name, tile, step)(s, t) - 0.6) * depth
            if taper:  # so that walls meet at their corners
                push = push * smooth(0, taper, np.minimum(u - us[0], us[-1] - u))
            points = points + normal * push[..., None]
        rows, columns = len(vs), len(us)
        keep = np.ones((rows - 1, columns - 1), bool)
        mu, mv = (us[1:] + us[:-1]) / 2, (vs[1:] + vs[:-1]) / 2
        for u0, u1, v0, v1 in holes:
            keep &= ~((mu[None] > u0) & (mu[None] < u1) & (mv[:, None] > v0) & (mv[:, None] < v1))
        for middle, foot, radius in arches:  # half circles over openings
            keep &= ~((np.hypot(mu[None] - middle, mv[:, None] - foot) < radius) & (mv[:, None] >= foot))
        if top is not None:
            keep &= v[1:, :-1] + v[1:, 1:] - v[:-1, :-1] - v[:-1, 1:] > 1e-5
        j, i = np.nonzero(keep)
        a = j * columns + i
        used, index = np.unique(np.stack([a, a + 1, a + columns + 1, a, a + columns + 1, a + columns], 1), return_inverse=True)
        self.add(material, points.reshape(-1, 3)[used], normal.reshape(-1, 3)[used], np.stack([s, t], -1).reshape(-1, 2)[used],
                 index.reshape(-1, 3))

    def core(self, low, high, axis=None, rise=0.0, half=None, center=0.0):
        """A plain block inside the walls (and a prism under the roof), unseen: it hides what is behind the building from the
        engine's occlusion culling, that only counts models of few triangles"""
        (x0, y0, z0), (x1, y1, z1) = low, high
        block = Mesh()
        faces = [((x0, z1), (x1, z1)), ((x1, z1), (x1, z0)), ((x1, z0), (x0, z0)), ((x0, z0), (x0, z1))]
        for (a, b), (c, d) in faces:
            block.add("coal", [(a, y0, b), (c, y0, d), (c, y1, d), (a, y1, b)], unit(np.array([b - d, 0, c - a], float)), [(0, 0)] * 4, [(0, 1, 2), (0, 2, 3)])
        if axis is None:
            block.add("coal", [(x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (x0, y1, z0)], UP, [(0, 0)] * 4, [(0, 1, 2), (0, 2, 3)])
        else:
            place = (lambda along, across, y: (along, y, center + across)) if axis == "x" else (lambda along, across, y: (center + across, y, along))
            a, b = (x0, x1) if axis == "x" else (z0, z1)
            for way in (1, -1):
                quad = [place(a, half * way, y1), place(b, half * way, y1), place(b, 0, y1 + rise), place(a, 0, y1 + rise)]
                flip = (way > 0) == (axis == "x")
                block.add("coal", quad, UP, [(0, 0)] * 4, [(0, 1, 2), (0, 2, 3)] if flip else [(0, 2, 1), (0, 3, 2)])
            for along, way in ((b, 1), (a, -1)):
                tip = [place(along, half, y1), place(along, -half, y1), place(along, 0, y1 + rise)]
                flip = (way > 0) == (axis == "x")
                block.add("coal", tip, (X if axis == "x" else Z) * way, [(0, 0)] * 3, [(0, 1, 2)] if flip else [(0, 2, 1)])
        self.cores.append(block)

    def panel(self, material, corners, size=1.0, picture=None):
        """A flat quad, counterclockwise from its lower left"""
        corners = np.asarray(corners, float)
        normal = unit(np.cross(corners[1] - corners[0], corners[3] - corners[0]))
        across, up = np.linalg.norm(corners[1] - corners[0]), np.linalg.norm(corners[3] - corners[0])
        if picture is None:
            a, b = self.rng.random(2)
            picture = a, b, a + across / size, b + up / size
        left, top, right, bottom = picture
        self.add(material, corners, normal, [(left, bottom), (right, bottom), (right, top), (left, top)], [(0, 1, 2), (0, 2, 3)])

    def beam(self, start, end, wide=0.18, deep=0.18, material="timber", face=None, rough=0.006, step=0.6, bevel=0.14):
        """A squared trunk, its edges worn and a little uneven. `face`: which way its `deep` side goes"""
        start, end = np.asarray(start, float), np.asarray(end, float)
        length = np.linalg.norm(end - start)
        along = (end - start) / length
        face = np.asarray(face if face is not None else (Z if abs(along[2]) < 0.9 else UP), float)
        side = unit(np.cross(face, along))
        face = np.cross(along, side)
        w, d, b = wide / 2, deep / 2, bevel * min(wide, deep)
        ring = np.array([(-w + b, d), (w - b, d), (w, d - b), (w, -d + b), (w - b, -d), (-w + b, -d), (-w, -d + b), (-w, d - b)])
        ts = spaced(0, 1, step / length)
        lengths = ts * length
        wobble = self.rng.normal(0, rough, (len(ts), 2))
        grow = 1 + self.rng.normal(0, rough * 3, (len(ts), 8, 1))
        flat = ring[None] * grow + wobble[:, None]
        points = start + lengths[:, None, None] * along + flat[..., :1] * side + flat[..., 1:] * face
        offset, scale = self.rng.random(), 0.5
        for k in range(8):
            m = (k + 1) % 8
            normal = unit(np.cross(points[-1, m] - points[0, m], points[0, k] - points[0, m]))
            strip = np.stack([points[:, k], points[:, m]], 1).reshape(-1, 3)
            if material == "timber":  # its picture has eight planks lying: each face is a part of one
                row = 0.068 + 0.1125 * self.rng.integers(8)
                v0, v1 = row, row + min(0.095, 0.095 * np.linalg.norm(ring[m] - ring[k]) / 0.16)
                uv = [(offset + x * scale, v) for x in lengths for v in (v0, v1)]
            elif material in ("planks", "gray_planks", "bark"):  # standing ones
                column = 0.06 + 0.112 * self.rng.integers(8)
                u0, u1 = column, column + min(0.1, np.linalg.norm(ring[m] - ring[k]) / 2)
                uv = [(u, offset + x * scale) for x in lengths for u in (u0, u1)]
            else:
                uv = [(offset + x * scale, 0.5 * (k + n)) for x in lengths for n in (0, 0.2)]
            quads = np.arange(len(ts) - 1)[:, None, None] * 2 + np.array([[0, 2, 1], [1, 2, 3]])
            normal = normal if normal @ (side * (ring[k] + ring[m])[0] + face * (ring[k] + ring[m])[1]) > 0 else -normal
            if np.cross(strip[2] - strip[0], strip[1] - strip[0]) @ normal < 0:
                quads = quads[..., ::-1]
            self.add(material, strip, normal, uv, quads.reshape(-1, 3))
        for points_, way in ((points[0], -along), (points[-1], along)):
            fan = np.array([(0, n, n + 1) for n in range(1, 7)])
            if np.cross(points_[1] - points_[0], points_[2] - points_[0]) @ way < 0:
                fan = fan[:, ::-1]
            u, v = self.rng.random(2)
            self.add(material, points_, way, ring * 0.45 + (u, v), fan)

    def box(self, material, low, high, size=1.0, turn=0.0):
        low, high = np.asarray(low, float), np.asarray(high, float)
        middle = (low + high) / 2
        c, s = np.cos(turn), np.sin(turn)

        def at(x, y, z):
            p = np.array([x, y, z]) - middle
            return middle + [p[0] * c + p[2] * s, p[1], -p[0] * s + p[2] * c]

        (x0, y0, z0), (x1, y1, z1) = low, high
        for quad in (((x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)), ((x1, y0, z0), (x0, y0, z0), (x0, y1, z0), (x1, y1, z0)),
                     ((x1, y0, z1), (x1, y0, z0), (x1, y1, z0), (x1, y1, z1)), ((x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0)),
                     ((x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (x0, y1, z0)), ((x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1))):
            self.panel(material, [at(*p) for p in quad], size)

    def tube(self, material, start, end, r0, r1=None, sides=12, size=1.0, caps=True, rings=1, picture=None):
        start, end = np.asarray(start, float), np.asarray(end, float)
        r1 = r0 if r1 is None else r1
        along = unit(end - start)
        side = unit(np.cross(along, X if abs(along[0]) < 0.8 else Z))
        other = np.cross(along, side)
        a = np.linspace(0, 2 * np.pi, sides + 1)
        out = np.cos(a)[:, None] * side + np.sin(a)[:, None] * other
        ts = np.linspace(0, 1, rings + 1)
        points = np.concatenate([start + (end - start) * t + out * (r0 + (r1 - r0) * t) for t in ts])
        length, turn = np.linalg.norm(end - start), max(round(2 * np.pi * max(r0, r1) / size), 1)
        shift = self.rng.random()
        uv = [(k / sides * turn, shift + t * length / size) for t in ts for k in range(sides + 1)]
        n = sides + 1
        quads = [(r * n + k, r * n + k + 1, r * n + n + k + 1, r * n + k, r * n + n + k + 1, r * n + n + k)
                 for r in range(rings) for k in range(sides)]
        slope = unit(out + along * (r0 - r1) / max(length, 1e-6))
        self.add(material, points, np.tile(slope, (rings + 1, 1)), uv, np.array(quads).reshape(-1, 3))
        if caps:
            for center, r, way in ((start, r0, -along), (end, r1, along)):
                if r > 0.005:
                    fan = np.array([(0, k, k + 1) for k in range(1, sides - 1)])
                    fan = fan if way @ along > 0 else fan[:, ::-1]
                    self.add(material, center + out[:-1] * r, way,
                             np.stack([np.cos(a), np.sin(a)], 1)[:-1] * r / size + 0.5, fan)

    # ---------------------------------------------------------------------------------------------- walls

    def window(self, corner, along, u0, u1, v0, v1, lit=False, shutters=True, deep=0.17, frame=0.11, stone=False):
        out = np.cross(along, UP)
        at = lambda u, v, d=0.0: corner + along * u + UP * v + out * d
        reveal = "ashlar" if stone else "timber"
        for quad in (((u0, v0, 0), (u0, v0, -deep), (u0, v1, -deep), (u0, v1, 0)), ((u1, v0, -deep), (u1, v0, 0), (u1, v1, 0), (u1, v1, -deep)),
                     ((u0, v0, 0), (u1, v0, 0), (u1, v0, -deep), (u0, v0, -deep)), ((u0, v1, -deep), (u1, v1, -deep), (u1, v1, 0), (u0, v1, 0))):
            self.panel(reveal, [at(*p) for p in quad], 2.0)
        g = -deep + 0.02
        self.panel("lit_glass" if lit else "glass", [at(u0, v0, g), at(u1, v0, g), at(u1, v1, g), at(u0, v1, g)],
                   picture=(0, 0, 1, 1) if self.rng.random() < 0.5 else (1, 0, 0, 1))
        for a, b in (((u0, v0), (u0, v1)), ((u1, v0), (u1, v1)), ((u0 - 0.06, v1), (u1 + 0.06, v1))):
            self.beam(at(*a, 0.02), at(*b, 0.02), frame, 0.10, face=out)
        self.beam(at(u0 - 0.14, v0, 0.05), at(u1 + 0.14, v0, 0.05), 0.09, 0.2, "ashlar" if stone else "timber", face=out)
        halves = 2 if u1 - u0 > 0.75 else 1
        for k in range(1, halves):
            self.beam(at(u0 + (u1 - u0) * k / halves, v0, g + 0.04), at(u0 + (u1 - u0) * k / halves, v1, g + 0.04), 0.06, 0.06, face=out, step=2)
        # Leaded panes, in diamonds
        gap = 0.17
        for way in (1, -1):
            for c in np.arange(-(v1 - v0), u1 - u0, gap):
                a = np.array([c, 0]) if way > 0 else np.array([u1 - u0 - c, 0])
                t0, t1 = max(0, -c), min(v1 - v0, (u1 - u0) - c)
                if t1 - t0 > 0.05:
                    p, q = a + np.array([way, 1]) * t0, a + np.array([way, 1]) * t1
                    d = unit(np.array([q[1] - p[1], p[0] - q[0]])) * 0.005
                    corners = [at(u0 + p[0] - d[0], v0 + p[1] - d[1], g + 0.008), at(u0 + p[0] + d[0], v0 + p[1] + d[1], g + 0.008),
                               at(u0 + q[0] + d[0], v0 + q[1] + d[1], g + 0.008), at(u0 + q[0] - d[0], v0 + q[1] - d[1], g + 0.008)]
                    if np.cross(corners[1] - corners[0], corners[3] - corners[0]) @ out < 0:
                        corners = corners[::-1]
                    self.panel("lead", corners)
        if shutters:
            half = (u1 - u0) / 2 + 0.04
            for hinge, way in ((u0 - 0.05, -1), (u1 + 0.05, 1)):
                open_ = self.rng.uniform(0.05, 0.5) if self.rng.random() < 0.8 else self.rng.uniform(0.6, 1.2)
                to = along * way * np.cos(open_) + out * np.sin(open_)
                base = at(hinge, v0 + 0.03, 0.06)
                n = max(int(half / 0.14), 2)
                for k in range(n):
                    p = base + to * half * (k + 0.5) / n
                    self.beam(p, p + UP * (v1 - v0 - 0.05), half / n - 0.006, 0.03, "gray_planks", face=np.cross(to, UP), step=3, bevel=0.1)
                for h in (0.16, 0.84):
                    p = base + UP * (v1 - v0) * h + np.cross(to, UP) * way * -0.025
                    self.beam(p, p + to * half * 0.95, 0.06, 0.025, "gray_planks", face=np.cross(to, UP), step=3)

    def doorway(self, corner, along, u0, u1, v1, deep=0.2, stone=True, name="door"):
        out = np.cross(along, UP)
        at = lambda u, v, d=0.0: corner + along * u + UP * v + out * d
        side = "ashlar" if stone else "timber"
        self.panel(side, [at(u0, 0, 0), at(u0, 0, -deep), at(u0, v1, -deep), at(u0, v1, 0)], 1.9)
        self.panel(side, [at(u1, 0, -deep), at(u1, 0, 0), at(u1, v1, 0), at(u1, v1, -deep)], 1.9)
        self.panel(side, [at(u0, v1, -deep), at(u1, v1, -deep), at(u1, v1, 0), at(u0, v1, 0)], 1.9)
        g = -deep + 0.05
        n = max(int((u1 - u0) / 0.19), 3)
        for k in range(n):  # the boards
            u = u0 + (u1 - u0) * (k + 0.5) / n
            left = self.rng.integers(0, 8) / 9 + 0.02
            w = (u1 - u0) / n / 2 - 0.004
            z = g + self.rng.uniform(-0.004, 0.004)
            self.panel("door", [at(u - w, 0.02, z), at(u + w, 0.02, z), at(u + w, v1, z), at(u - w, v1, z)], picture=(left, 0.02, left + 0.075, 0.98))
        self.panel("coal", [at(u0, 0, g - 0.02), at(u1, 0, g - 0.02), at(u1, v1, g - 0.02), at(u0, v1, g - 0.02)])
        for h in (0.22, 0.75):
            self.beam(at(u0 + 0.03, v1 * h, g + 0.02), at(u1 - (u1 - u0) * 0.18, v1 * h, g + 0.02), 0.06, 0.014, "iron", face=out, step=2)
        self.tube("iron", at(u1 - 0.14, 1.02, g + 0.03), at(u1 - 0.14, 1.02, g + 0.06), 0.055, sides=10)
        for a, b in (((u0 - 0.04, 0), (u0 - 0.04, v1 + 0.02)), ((u1 + 0.04, 0), (u1 + 0.04, v1 + 0.02))):
            self.beam(at(*a, 0.0), at(*b, 0.0), 0.15, 0.16, face=out)
        self.beam(at(u0 - 0.2, v1 + 0.08, 0.02), at(u1 + 0.2, v1 + 0.08, 0.02), 0.2, 0.2, face=out)
        step = at((u0 + u1) / 2, 0, 0.32)
        wide = along * ((u1 - u0) / 2 + 0.2)
        low, high = np.minimum(step - wide - out * 0.34, step + wide + out * 0.34), np.maximum(step - wide - out * 0.34, step + wide + out * 0.34)
        self.box("ashlar", [low[0], -0.6, low[2]], [high[0], 0.05, high[2]], 1.9)
        self.spots.setdefault("lantern", []).append((at(u1 + 0.38, 1.95, 0.24), out))
        self.spots.setdefault(name, []).append((at((u0 + u1) / 2, 0, 0.9), out))

    def wall(self, material, start, end, low, high, openings=(), timber=False, top=None, step=0.055, stone=False, braces=0.8, lit=0.3):
        """From `start` to `end` (x, z), looking to the right of the way from one to the other as seen from above turned
        out; openings are (kind, middle, width, bottom, height)"""
        a, b = np.array([start[0], low, start[1]], float), np.array([end[0], low, end[1]], float)
        length = np.linalg.norm(b - a)
        along, out = (b - a) / length, np.cross((b - a) / length, UP)
        tall = high - low if top is None else top(np.linspace(0, length, 41)).max()
        holes = [(u - w / 2, u + w / 2, v, v + h) for _, u, w, v, h in openings]
        displaced = SURFACES.get(material, (0, 0, 0))[2] > 0
        size = step if displaced else 0.6
        us = breaks(0, length, size, [x for h in holes for x in h[:2]] + ([length / 2] if top is not None else []))
        vs = breaks(0 if low > 0.3 else -1.2, tall, size, [x for h in holes for x in h[2:]] + [0])
        self.sheet(material, a, along, UP, us, vs, holes, top)
        for (kind, *_), (u0, u1, v0, v1) in zip(openings, holes):
            if kind == "door":
                self.doorway(a, along, u0, u1, v1, stone=stone)
            else:
                self.window(a, along, u0, u1, v0, v1, lit=self.rng.random() < lit, shutters=kind != "bare", stone=stone)
        if stone:  # cut stones around the openings
            for u0, u1, v0, v1 in holes:
                self.beam(a + along * (u0 - 0.22) + UP * (v1 + 0.13) + out * 0.02, a + along * (u1 + 0.22) + UP * (v1 + 0.13) + out * 0.02,
                          0.26, 0.14, "ashlar", face=out, bevel=0.08)
        if not timber:
            return
        at = lambda u, v: a + along * u + UP * v + out * 0.025
        roof = (lambda u: tall) if top is None else (lambda u: float(top(np.array(u))))
        for v in (0.09, *(() if top is not None else (tall - 0.09,))):
            self.beam(at(0, v), at(length, v), 0.2, 0.14, face=out)
        posts = sorted({0.09, length - 0.09, *(x for h in holes for x in (h[0] - 0.07, h[1] + 0.07))} | ({length / 2} if top is not None else set()))
        more = []
        for p, q in zip(posts, posts[1:]):
            n = int(round((q - p) / 1.15))
            if n > 1 and not any(h[0] > p - 0.2 and h[1] < q + 0.2 for h in holes):
                more += [p + (q - p) * k / n for k in range(1, n)]
        posts = sorted(posts + more)
        for u in posts:
            if roof(u) > 0.5 and not any(h[0] < u < h[1] for h in holes):
                self.beam(at(u, 0.12), at(u, roof(u) - 0.1), 0.17, 0.15, face=out)
        for p, q in zip(posts, posts[1:]):
            inside = [h for h in holes if h[0] > p - 0.1 and h[1] < q + 0.1]
            height = min(roof(p), roof(q))
            if inside:
                h = inside[0]
                if h[2] > 0.3:
                    self.beam(at(p, h[2] - 0.05), at(q, h[2] - 0.05), 0.13, 0.13, face=out)
                if height - h[3] > 0.3:
                    self.beam(at(p, h[3] + 0.05), at(q, h[3] + 0.05), 0.13, 0.13, face=out)
            elif height > 1.2 and q - p > 0.45:
                middle = height * 0.52
                self.beam(at(p, middle), at(q, middle), 0.13, 0.13, face=out)
                if self.rng.random() < braces:
                    if p < length * 0.2 or q > length * 0.8:
                        up = p < length / 2
                        self.beam(at(p if up else q, 0.18), at(q if up else p, middle - 0.06), 0.13, 0.12, face=out)
                        self.beam(at(q if up else p, middle + 0.06), at(p if up else q, height - 0.18), 0.13, 0.12, face=out)
                    elif self.rng.random() < 0.45:
                        self.beam(at(p, 0.18), at(q, middle - 0.06), 0.12, 0.11, face=out)
                        self.beam(at(q, 0.18), at(p, middle - 0.06), 0.12, 0.12, face=out)

    def quoins(self, x, z, low, high, material="ashlar"):
        """Cut stones up a corner"""
        y, wide = low, True
        while y < high - 0.1:
            h = self.rng.uniform(0.24, 0.34)
            a, b = (0.26, 0.17) if wide else (0.17, 0.26)
            c = 0.035
            sx, sz = np.sign(x), np.sign(z)
            xs, zs = sorted((x + sx * c, x - sx * a)), sorted((z + sz * c, z - sz * b))
            self.box(material, [xs[0], y, zs[0]], [xs[1], min(y + h - 0.012, high), zs[1]], 1.9)
            y, wide = y + h, not wide

    # ---------------------------------------------------------------------------------------------- roofs

    def gable(self, material, half, length, eaves, rise, middle=(0, 0), axis="x", over=0.45, beyond=0.4, sag=0.07, step=0.05, chimneys=()):
        """A roof over a building `length` along `axis` and 2 x `half` across, its ridge `rise` over the eaves"""
        along = X if axis == "x" else Z
        center = np.array([middle[0], 0, middle[1]], float)
        thick = 0.34 if material == "thatch" else 0.10
        pitch = np.array([half, rise]) / np.hypot(half, rise)
        slope = np.hypot(half, rise) + over
        total = length + 2 * beyond
        seed = int(self.rng.integers(1000))
        for way in (1, -1):
            forward = along * way
            across = np.cross(forward, UP)  # out from the ridge, down this slope
            up = -across * pitch[0] + UP * pitch[1]
            out = unit(np.cross(forward, up))
            low = center + across * (half + over * pitch[0]) + UP * (eaves - over * pitch[1]) - forward * total / 2

            def bend(u, v, thick=thick, out=out, up=up):
                dip = sag * np.sin(np.pi * u / total) * np.sin(np.pi * np.clip(v / slope, 0, 1) * 0.5 + 0.2)
                waves = (value_noise(u + 50 * way, v, 1.7, seed) - 0.5) * (0.10 if material == "thatch" else 0.035)
                lift = thick + waves - dip
                if material == "thatch":  # round at the eaves and the ends
                    edge = np.minimum(np.minimum(u, total - u), v * 1.2)
                    lift = lift - 0.22 * (1 - smooth(0, 0.35, edge)) ** 2
                return lift[..., None] * out

            us, vs = spaced(0, total, step), spaced(0, slope, step)
            self.sheet(material, low, forward, up, us, vs, bend=bend, taper=0, shift=self.rng.random(2) if material == "thatch" else (self.rng.random(), 0))
            under = low - out * 0.02
            self.panel("gray_planks", [under + forward * total, under, under + up * slope, under + forward * total + up * slope], 1.5)
            if material == "thatch":  # the cut ends of the straw
                n = max(int(total / 0.4), 2)
                for k in range(n):
                    p, q = low + forward * total * k / n, low + forward * total * (k + 1) / n
                    self.panel("thatch", [p - out * 0.03, q - out * 0.03, q + out * 0.2, p + out * 0.2], 2.6)
                for edge, turn in ((0, 1), (total, -1)):
                    m = max(int(slope / 0.5), 2)
                    for k in range(m):
                        p, q = low + forward * edge + up * slope * k / m, low + forward * edge + up * slope * (k + 1) / m
                        quad = [q - out * 0.03, p - out * 0.03, p + out * 0.24, q + out * 0.24]
                        self.panel("thatch", quad if turn > 0 else quad[::-1], 2.6)
            else:
                self.beam(low + out * 0.0 + forward * 0.02, low + up * slope + forward * 0.02, 0.05, 0.22, face=out)
                self.beam(low + forward * (total - 0.02), low + up * slope + forward * (total - 0.02), 0.05, 0.22, face=out)
                self.beam(low + out * 0.0, low + forward * total, 0.05, 0.12, face=out)
            for u in np.arange(beyond + 0.15, total - beyond, 0.72):  # the rafters' ends
                p = low + forward * u - out * 0.09
                self.beam(p + up * 0.04, p + up * (over + 0.25), 0.09, 0.13, face=out, step=2)
        ridge = center + UP * (eaves + rise)
        start, end = ridge - along * total / 2, ridge + along * total / 2
        lift = thick / pitch[0] if pitch[0] > 0.3 else thick
        dip = lambda t: -UP * sag * np.sin(np.pi * t) * 0.95
        if material == "thatch":
            n = max(int(total / 0.3), 4)
            for k in range(n):
                p, q = (start + (end - start) * t + dip(t) + UP * (lift - 0.19) for t in (k / n, (k + 1) / n))
                self.tube("thatch", p, q, 0.30 + self.rng.uniform(-0.01, 0.01), sides=14, size=1.2, caps=k in (0, n - 1))
            for u in np.arange(0.3, total, 0.8):  # the rods that hold it
                for way in (1, -1):
                    across = np.cross(along * way, UP)
                    p = start + along * u + dip(u / total) + UP * (lift + 0.10)
                    self.tube("bark", p, p + across * pitch[0] * 0.75 - UP * (pitch[1] * 0.75 + 0.02), 0.014, sides=6)
        else:
            n = int(total / 0.36)
            for k in range(n):
                p, q = (start + (end - start) * t + dip(t) + UP * (lift - 0.045) for t in (k / n, (k + 1.12) / n))
                self.tube("clay" if material != "shingles" else "shingles", p, q + UP * 0.012, 0.13, 0.115, sides=12, size=1.5, caps=True)

    def chimney(self, x, z, low, high, wide=0.75, deep=0.65, material="stone", pots=2):
        w, d = wide / 2, deep / 2
        for start, end in (((x - w, z + d), (x + w, z + d)), ((x + w, z + d), (x + w, z - d)), ((x + w, z - d), (x - w, z - d)), ((x - w, z - d), (x - w, z + d))):
            a, b = np.array([start[0], low, start[1]]), np.array([end[0], low, end[1]])
            self.sheet(material, a, (b - a) / np.linalg.norm(b - a), UP, spaced(0, np.linalg.norm(b - a), 0.05), spaced(0, high - low, 0.05), taper=0.06)
        self.box("ashlar", [x - w - 0.08, high - 0.02, z - d - 0.08], [x + w + 0.08, high + 0.10, z + d + 0.08], 1.9)
        for k in range(pots):
            px = x + (k - (pots - 1) / 2) * 0.34
            self.tube("clay", [px, high + 0.1, z], [px, high + 0.5, z], 0.13, 0.10, sides=14)
            self.tube("coal", [px, high + 0.5, z], [px, high + 0.505, z], 0.085, sides=14)
        self.spots.setdefault("smoke", []).append((np.array([x, high + 0.55, z]), UP))


# ------------------------------------------------------------------------------------------------ houses

def house(seed, wide, deep, floors, walls, plaster, roof, axis="x", jetty=0.0, pitch=1.05, low_floor=2.6, floor=2.5, chimney=0.3, dormers=0, lit=0.3, sign=False):
    """`walls`: what the ground floor is made of; the ones above it are timber and plaster"""
    b = Building(seed)
    w, back, front, y = wide / 2, -deep / 2, deep / 2, 0.0
    b.spots["size"] = (wide, deep + jetty * (floors - 1))
    for level in range(floors):
        stone = walls in SURFACES and level == 0
        material = walls if level == 0 else plaster
        tall = low_floor if level == 0 else floor
        if level and jetty:
            joists = np.arange(-w + 0.25, w, 0.55)
            for x in joists:
                b.beam([x, y - 0.11, front - 0.2], [x, y - 0.11, front + jetty + 0.07], 0.14, 0.18, step=1)
            b.panel("gray_planks", [(-w, y - 0.01, front - 0.1), (w, y - 0.01, front - 0.1), (w, y - 0.01, front + jetty), (-w, y - 0.01, front + jetty)][::1], 1.5)
            for x in (-w + 0.12, w - 0.12):
                b.beam([x, y - 0.85, front + 0.05], [x, y - 0.1, front + jetty - 0.05], 0.15, 0.13)
            front += jetty
        slots = max(int(wide / 2.1), 2)
        middles = [wide * (k + 0.5) / slots for k in range(slots)]
        openings, door = [], int(b.rng.integers(slots)) if level == 0 else -1
        for k, u in enumerate(middles):
            if k == door:
                openings.append(("door", u, 1.05, 0.0, 2.05))
            else:
                openings.append(("window", u, b.rng.choice([0.7, 0.95, 1.15]) if wide / slots > 2 else 0.7, 0.95, b.rng.choice([1.0, 1.15])))
        timber = not stone
        b.wall(material, (-w, front), (w, front), y, y + tall, openings, timber, stone=stone, lit=lit)
        sides = [("window", (front - back) * f, 0.7, 1.0, 1.0) for f in ((0.3, 0.72) if deep > 5.5 else (0.5,)) if b.rng.random() < 0.7]
        b.wall(material, (w, front), (w, back), y, y + tall, sides, timber, stone=stone, lit=lit)
        b.wall(material, (w, back), (-w, back), y, y + tall, [("window", u, 0.7, 1.0, 1.0) for u in middles if b.rng.random() < 0.6], timber, stone=stone, lit=lit)
        b.wall(material, (-w, back), (-w, front), y, y + tall, sides, timber, stone=stone, lit=lit)
        if stone:
            for x in (-w, w):
                for z in (back, front):
                    b.quoins(x, z, -0.6, y + tall)
        elif level == 0:  # a footing of stones, out of the damp
            for s, e in (((-w, front), (w, front)), ((w, front), (w, back)), ((w, back), (-w, back)), ((-w, back), (-w, front))):
                s, e = np.array(s), np.array(e)
                out = np.array([e[1] - s[1], -(e[0] - s[0])]) / np.linalg.norm(e - s) * -0.09
                gaps = [(u - 0.65, u + 0.65, -9, 9) for kind, u, *_ in openings if kind == "door"] if s[1] == front == e[1] else []
                n = np.linalg.norm(e - s)
                b.sheet("rubble", [s[0] + out[0], 0, s[1] + out[1]], [*((e - s) / n)[:1], 0, ((e - s) / n)[1]], UP, breaks(-0.09, n + 0.09, 0.055, [g for h in gaps for g in h[:2]]),
                        breaks(-1.2, 0.42, 0.055, [0]), gaps, bend=lambda u, v, o=np.array([out[0], 0, out[1]]): -np.clip((v - 0.30) / 0.12, 0, 1)[..., None] * o)
        y += tall
    half = w if axis == "z" else (front - back) / 2
    length = front - back if axis == "z" else wide
    middle = (0, (front + back) / 2)
    rise = half * pitch
    end = plaster if walls in SURFACES and floors > 1 or walls not in SURFACES else walls
    slope = lambda u: np.maximum(rise * (1 - np.abs(u / half - 1)), 0)
    attic = [("bare", half, 0.62, 0.75, 0.8)] if rise > 2.6 else []
    ends = [((-w, front), (w, front)), ((w, back), (-w, back))] if axis == "z" else [((w, front), (w, back)), ((-w, back), (-w, front))]
    for s, e in ends:
        b.wall(end, s, e, y, y + rise, attic, end not in SURFACES, slope, stone=end in SURFACES, lit=lit)
    b.gable(roof, half, length, y, rise, middle, axis)
    b.core((-w + 0.35, -0.5, back + 0.35), (w - 0.35, y, deep / 2 - 0.35), axis, rise * (1 - 0.5 / half) - 0.25, half - 0.5, middle[1] if axis == "x" else 0.0)
    if chimney is not None:
        off = -(length / 2 - 0.5) if chimney < 0.5 else length / 2 - 0.5
        x, z = (off, middle[1] + 0.35) if axis == "x" else (0.35, middle[1] + off)
        b.chimney(x, z, y + rise - 1.4, y + rise + 0.95, material="stone" if walls != "rubble" else "rubble")
    for k in range(dormers):  # little gabled windows in the front slope
        x = wide * ((k + 0.5) / dormers - 0.5)
        zf, foot = front - 0.55, y + 0.5 * pitch + 0.10
        dw, dh = 0.72, 1.15
        b.wall(plaster, (x - dw, zf), (x + dw, zf), foot, foot + dh, [("bare", dw, 0.8, 0.22, 0.8)], True, lit=lit, braces=0)
        b.wall(plaster, (x + dw, zf), (x + dw, zf - 2), foot, foot + dh, (), False)
        b.wall(plaster, (x - dw, zf - 2), (x - dw, zf), foot, foot + dh, (), False)
        b.wall(plaster, (x - dw, zf), (x + dw, zf), foot + dh, foot + dh + dw, (), False, lambda u: np.maximum(dw - np.abs(u - dw), 0))
        b.gable(roof, dw, 2.4, foot + dh, dw, (x, zf - 1.15), "z", over=0.18, beyond=0.15, sag=0)
    if sign:
        x, z = -w + 0.5, front + 0.02
        h = low_floor + 0.75
        b.beam([x, h, z], [x, h, z + 1.25], 0.08, 0.08, "iron")
        b.beam([x, h - 0.5, z], [x, h - 0.02, z + 0.6], 0.035, 0.035, "iron")
        for d in (0.45, 1.1):
            b.tube("iron", [x, h, z + d], [x, h - 0.2, z + d], 0.008, sides=5)
        b.box("door", [x - 0.03, h - 0.85, z + 0.35], [x + 0.03, h - 0.2, z + 1.2], 2.2)
        b.tube("gold", [x - 0.045, h - 0.52, z + 0.775], [x + 0.045, h - 0.52, z + 0.775], 0.17, sides=20)
    return b


def barn():
    b = Building(41)
    wide, deep, tall = 11.0, 7.5, 3.4
    w, d = wide / 2, deep / 2
    b.spots["size"] = (wide, deep)
    for s, e, holes in (((-w, d), (w, d), [("open", w, 3.2, 0, 2.9)]), ((w, d), (w, -d), []), ((w, -d), (-w, -d), []), ((-w, -d), (-w, d), [])):
        a, z = np.array([s[0], 0, s[1]]), np.array([e[0], 0, e[1]])
        n = np.linalg.norm(z - a)
        along = (z - a) / n
        cut = [(u - k / 2, u + k / 2, -9, v + h) for _, u, k, v, h in holes]
        b.sheet("rubble", a, along, UP, breaks(0, n, 0.055, [x for h in cut for x in h[:2]]), spaced(-1.2, 0.8, 0.055), cut)
        out = np.cross(along, UP)
        u = 0.09
        while u < n:  # boards with gaps between them
            if not any(h[0] - 0.05 < u < h[1] + 0.05 for h in cut):
                p = a + along * u - out * 0.02
                b.beam(p + UP * (0.76 + b.rng.uniform(-0.03, 0.03)), p + UP * (tall - 0.05), 0.175, 0.035, "gray_planks", face=out, step=4, bevel=0.08)
            elif u > cut[0][0] and u < cut[0][1]:
                p = a + along * u - out * 0.02
                b.beam(p + UP * 2.9, p + UP * (tall - 0.05), 0.175, 0.035, "gray_planks", face=out, step=4)
            u += 0.185
        for u in np.linspace(0.1, n - 0.1, 5):
            if not any(h[0] < u < h[1] for h in cut):
                b.beam(a + along * u + UP * 0.75 + out * 0.03, a + along * u + UP * tall + out * 0.03, 0.22, 0.2, face=out)
        b.beam(a + UP * (tall - 0.1) + out * 0.03, z + UP * (tall - 0.1) + out * 0.03, 0.22, 0.2, face=out)
    for x in (-1.6, 1.6):
        b.beam([x, 0, d + 0.03], [x, tall, d + 0.03], 0.24, 0.24)
        turn = 1.9 * np.sign(x)
        for k in range(8):  # the doors, open
            p = np.array([x, 0.05, d + 0.08]) + np.array([np.sin(turn) * 0.98, 0, 0.45]) * (k + 0.5) * 0.19
            b.beam(p, p + UP * 2.75, 0.185, 0.04, "planks", face=np.array([-0.4 * np.sign(x), 0, 0.9]), step=4)
    rise = d * 1.05
    slope = lambda u: np.maximum(rise * (1 - np.abs(u / d - 1)), 0)
    for s, e in (((w, d), (w, -d)), ((-w, -d), (-w, d))):
        b.wall("gray_planks", s, e, tall, tall + rise, (), True, slope, braces=0.3)
    # Seen from inside, through the open doors
    i, j = w - 0.1, d - 0.1
    for p, q in (((-w, d), (-1.6, d)), ((1.6, d), (w, d)), ((w, d), (w, -d)), ((w, -d), (-w, -d)), ((-w, -d), (-w, d))):
        p, q = ((np.clip(c[0], -i, i), np.clip(c[1], -j, j)) for c in (p, q))
        b.panel("rubble", [(q[0], -0.3, q[1]), (p[0], -0.3, p[1]), (p[0], 0.8, p[1]), (q[0], 0.8, q[1])], 2)
    for x, way in ((-i, 1), (i, -1)):
        corners = [(x, tall - 0.1, d * way), (x, tall - 0.1, -d * way), (x, tall + rise, 0)]
        b.add("gray_planks", corners, X * way, [(0, 0), (deep / 1.5, 0), (d / 1.5, rise / 1.5)], [(0, 1, 2)])
    b.panel("earth", [(-w, 0.02, d), (w, 0.02, d), (w, 0.02, -d), (-w, 0.02, -d)], 2)
    b.gable("thatch", d, wide, tall, rise)
    return b


def smithy():
    """Open at the front, with its forge lit"""
    b = Building(43)
    w, d, tall = 4.0, 3.0, 2.9
    b.spots["size"] = (8, 6)
    b.wall("stone", (w, d - 2), (w, -d), 0, tall, (), stone=True)
    b.wall("stone", (w, -d), (-w, -d), 0, tall, (), stone=True)
    b.wall("stone", (-w, -d), (-w, d), 0, tall, [("window", 3, 0.7, 1.1, 0.9)], stone=True)
    for x in (-w + 0.1, 0, w - 0.1):
        b.beam([x, -0.5, d - 0.1], [x, tall, d - 0.1], 0.24, 0.24)
        for way in (-1, 1):
            if abs(x + way * 0.8) < w:
                b.beam([x, tall - 0.95, d - 0.1], [x + way * 0.8, tall - 0.12, d - 0.1], 0.14, 0.14)
    b.beam([-w, tall - 0.05, d - 0.1], [w, tall - 0.05, d - 0.1], 0.22, 0.24)
    b.panel("rubble", [(-w, 0.03, d), (w, 0.03, d), (w, 0.03, -d), (-w, 0.03, -d)], 2.2)
    for z in (d - 0.4, 0, -d + 0.4):
        b.beam([-w, tall, z], [w, tall, z], 0.2, 0.2)
    for (x0, x1, z0, z1, h) in ((-1.0, 1.0, -d + 0.05, -d + 1.45, 0.95),):
        for s, e in (((x0, z1), (x1, z1)), ((x1, z1), (x1, z0)), ((x0, z0), (x0, z1))):
            a, c = np.array([s[0], 0, s[1]]), np.array([e[0], 0, e[1]])
            b.sheet("rubble", a, unit(c - a), UP, spaced(0, np.linalg.norm(c - a), 0.05), spaced(0, h, 0.05), taper=0.05)
        b.box("coal", [x0 + 0.1, h - 0.05, z0], [x1 - 0.1, h + 0.02, z1 - 0.12])
        for _ in range(70):
            p = np.array([b.rng.normal(0, 0.28), h + 0.03, (z0 + z1) / 2 + b.rng.normal(0, 0.2)])
            r = b.rng.uniform(0.03, 0.07)
            b.box("embers" if np.hypot(p[0], p[2] - (z0 + z1) / 2) < 0.33 else "coal", p - r, p + r, turn=b.rng.random() * 3)
        b.tube("iron", [0, h + 1.0, (z0 + z1) / 2], [0, h + 1.75, (z0 + z1) / 2 - 0.2], 0.85, 0.3, sides=8, caps=False)
    b.spots["fire"] = [(np.array([0, 1.25, -d + 0.95]), UP)]
    b.tube("bark", [1.9, 0, 0.5], [1.9, 0.62, 0.5], 0.26, sides=14, size=0.8)  # the anvil
    b.box("iron", [1.72, 0.62, 0.41], [2.08, 0.72, 0.59])
    b.box("iron", [1.83, 0.72, 0.45], [1.97, 0.84, 0.55])
    b.box("iron", [1.62, 0.84, 0.42], [2.12, 0.98, 0.58])
    b.tube("iron", [1.62, 0.92, 0.5], [1.34, 0.95, 0.5], 0.06, 0.012, sides=10)
    b.gable("shingles", d, 8, tall, d * 0.9)
    slope = lambda u: np.maximum(d * 0.9 * (1 - np.abs(u / d - 1)), 0)
    for s, e in (((w, d), (w, -d)), ((-w, -d), (-w, d))):
        b.wall("gray", s, e, tall, tall + d * 0.9, (), True, slope)
    b.chimney(0, -d + 0.45, tall, tall + 3.9, 1.1, 0.9)
    # Seen from inside, as its front is open: the walls' other side, their ends, and the window's
    thick = 0.3
    i, j = w - thick, d - thick
    left, right, low, high = d - 0.35, d + 0.35, 1.1, 2.0  # the window, along its wall
    for s, e, holes in (((w, -d), (w, d - 2), ()), ((-w, -d), (w, -d), ()), ((-w, d), (-w, -d), [(left, right, low, high)])):
        way = unit(np.array([e[0] - s[0], 0, e[1] - s[1]], float))
        start = np.array([s[0], 0, s[1]]) + np.cross(way, UP) * thick
        n = np.hypot(e[0] - s[0], e[1] - s[1])
        b.sheet("stone", start, way, UP, breaks(0, n, 0.055, [u for h in holes for u in h[:2]]),
                breaks(-0.1, tall, 0.055, [v for h in holes for v in h[2:]]), holes)
    for x, z in (((i, w), d - 2), ((-w, -i), d)):
        b.panel("stone", [(x[0], -1.2, z), (x[1], -1.2, z), (x[1], tall, z), (x[0], tall, z)], 2.5)
    outer, inner, z0, z1 = -w + 0.15, -i + 0.04, d - right, d - left
    b.panel("glass", [(outer - 0.01, low, z1), (outer - 0.01, low, z0), (outer - 0.01, high, z0), (outer - 0.01, high, z1)], picture=(0, 0, 1, 1))
    for quad in ([(outer, low, z1), (inner, low, z1), (inner, low, z0), (outer, low, z0)], [(outer, high, z0), (inner, high, z0), (inner, high, z1), (outer, high, z1)],
                 [(outer, low, z0), (inner, low, z0), (inner, high, z0), (outer, high, z0)], [(inner, low, z1), (outer, low, z1), (outer, high, z1), (inner, high, z1)]):
        b.panel("ashlar", quad, 1.9)
    for x, way in ((-w + 0.1, 1), (w - 0.1, -1)):
        corners = [(x, tall - 0.1, d * way), (x, tall - 0.1, -d * way), (x, tall + d * 0.9, 0)]
        b.add("gray", corners, X * way, [(0, 0), (2 * d / 1.8, 0), (d / 1.8, d * 0.9 / 1.8)], [(0, 1, 2)])
    return b


def arch_ring(b, corner, along, middle, foot, radius, thick=0.24, deep=0.22, out_by=0.05):
    out = np.cross(along, UP)
    n = max(int(np.pi * radius / 0.26) | 1, 5)
    for k in range(n):
        a0, a1 = (np.pi * (k + e) / n for e in (0.02, 0.98))
        pts = [corner + along * (middle + np.cos(a) * r) + UP * (foot + np.sin(a) * r) for a, r in ((a0, radius), (a0, radius + thick), (a1, radius + thick), (a1, radius))]
        front, back = [p + out * out_by for p in pts], [p + out * (out_by - deep) for p in pts]
        for quad in (front, [back[1], front[1], front[2], back[2]][::-1], [back[0], front[0], front[3], back[3]], [front[0], back[0], back[1], front[1]],
                     [front[3], front[2], back[2], back[3]]):
            quad = np.array(quad)
            center = np.mean(front + back, 0)
            if np.cross(quad[1] - quad[0], quad[3] - quad[0]) @ (quad.mean(0) - center) < 0:
                quad = quad[::-1]
            b.panel("ashlar", quad, 1.9)


def church():
    b = Building(47)
    w, length, tall = 4.6, 19.0, 6.8
    z0, z1 = -length / 2 - 2, length / 2 - 2
    b.spots["size"] = (12, 27)

    def bays(start, end, low, high, arches, top=None):
        """A wall with round-headed openings: (middle, foot, half width, height of its straight part, lit)"""
        a, e = np.array([start[0], low, start[1]], float), np.array([end[0], low, end[1]], float)
        n = np.linalg.norm(e - a)
        along = (e - a) / n
        out = np.cross(along, UP)
        us = breaks(0, n, 0.06, [m + s * r for m, _, r, _, _ in arches for s in (-1, 1)] + [n / 2])
        vs = breaks(-1.2 if low < 0.5 else 0, high - low if top is None else top(np.linspace(0, n, 41)).max(), 0.06, [v for _, f, _, h, _ in arches for v in (f, f + h)])
        b.sheet("stone", a, along, UP, us, vs, [(m - r, m + r, f, f + h) for m, f, r, h, _ in arches], top, arches=[(m, f + h, r) for m, f, r, h, _ in arches])
        for m, f, r, h, light in arches:
            arch_ring(b, a, along, m, f + h, r - 0.04)
            for s in (-1, 1):  # its sides
                p = a + along * (m + s * r) + UP * f
                quad = [p, p - out * 0.35, p - out * 0.35 + UP * h, p + UP * h]
                b.panel("ashlar", quad if s < 0 else quad[::-1], 1.9)
                b.beam(p + along * s * 0.10 + out * 0.03, p + along * s * 0.10 + out * 0.03 + UP * h, 0.2, 0.14, "ashlar", face=out, bevel=0.06)
            if light is None:
                continue
            g = a - out * 0.28
            b.panel("lit_glass" if light else "glass", [g + along * (m - r) + UP * f, g + along * (m + r) + UP * f, g + along * (m + r) + UP * (f + h + r), g + along * (m - r) + UP * (f + h + r)], picture=(0, 0, 1, 1))
            b.beam(a + along * m + UP * f - out * 0.24, a + along * m + UP * (f + h + r) - out * 0.24, 0.09, 0.09, "ashlar", face=out)
            for v in np.arange(f + 0.35, f + h + r * 0.9, 0.35):
                b.beam(g + along * (m - r) + UP * v + out * 0.01, g + along * (m + r) + UP * v + out * 0.01, 0.018, 0.02, "lead", face=out, step=3)
            b.box("ashlar", *(lambda p, q: (np.minimum(p, q), np.maximum(p, q)))(a + along * (m - r - 0.2) + UP * (f - 0.14) - out * 0.3, a + along * (m + r + 0.2) + UP * f + out * 0.12), 1.9)

    windows = [(u, 2.3, 0.5, 2.3, True) for u in (2.4, 6.0, 9.6, 13.2, 16.6)]
    bays((w, z1), (w, z0), 0, tall, windows)
    bays((-w, z0), (-w, z1), 0, tall, windows)
    bays((w, z0), (-w, z0), 0, tall, [(w, 2.2, 0.9, 2.4, True)])
    bays((-w, z1), (w, z1), 0, tall, [])
    rise = w * 1.15
    slope = lambda u: np.maximum(rise * (1 - np.abs(u / w - 1)), 0)
    bays((w, z0), (-w, z0), tall, tall + rise, [(w, 1.5, 0.45, 0.9, False)], slope)
    bays((-w, z1), (w, z1), tall, tall + rise, [], slope)
    b.gable("shingles", w, length, tall, rise, (0, (z0 + z1) / 2), "z", over=0.35, beyond=0.3, sag=0.05)
    b.core((-w + 0.5, -0.5, z0 + 0.5), (w - 0.5, tall, z1 - 0.5), "z", rise * (1 - 0.6 / w) - 0.25, w - 0.6)
    for z in (z0 + 0.4, z0 + 4.2, z0 + 7.8, z0 + 11.4, z0 + 14.9):
        for s in (-1, 1):  # buttresses
            for low, high, far in ((-1.2, 3.2, 1.0), (3.2, 5.4, 0.55)):
                xs = sorted((s * (w - 0.1), s * (w + far)))
                b.box("stone", [xs[0], low, z - 0.35], [xs[1], high, z + 0.35], 2.5)
                b.box("ashlar", [min(xs[0], s * (w + far) + s * 0.06 if s < 0 else xs[0]), high, z - 0.4], [max(xs[1], s * (w + far) + 0.06 if s > 0 else xs[1]), high + 0.1, z + 0.4], 1.9)
    t, zt, high = 2.9, z1 + 2.4, 17.0  # the tower, over the way in
    corners = [((-t, zt + t), (t, zt + t)), ((t, zt + t), (t, zt - t)), ((t, zt - t), (-t, zt - t)), ((-t, zt - t), (-t, zt + t))]
    for k, (s, e) in enumerate(corners):
        openings = [(t, 13.2, 0.75, 1.7, None)]
        if k == 0:
            openings += [(t, 0.0, 0.98, 1.95, None), (t, 6.6, 0.45, 1.5, True)]
        elif k != 2:
            openings += [(t, 4.8, 0.3, 1.2, False), (t, 9.0, 0.3, 1.2, False)]
        bays(s, e, 0, high, openings)
    b.core((-t + 0.5, -0.5, zt - t + 0.5), (t - 0.5, 12.4, zt + t - 0.5))
    b.box("coal", [-t + 0.4, 12.9, zt - t + 0.4], [t - 0.4, 13.0, zt + t - 0.4])
    for x in (-t, t):
        for z in (zt - t, zt + t):
            y, big = -0.6, True
            while y < high:
                h, c = b.rng.uniform(0.3, 0.42), 0.05
                e, f = (0.5, 0.32) if big else (0.32, 0.5)
                sx, sz = np.sign(x), np.sign(z - zt)
                xs, zs = sorted((x + sx * c, x - sx * e)), sorted((z + sz * c, z - sz * f))
                b.box("ashlar", [xs[0], y, zs[0]], [xs[1], min(y + h - 0.015, high), zs[1]], 1.9)
                y, big = y + h, not big
    for y in (6.0, 12.4, high):
        b.box("ashlar", [-t - 0.16, y, zt - t - 0.16], [t + 0.16, y + 0.22, zt + t + 0.16], 1.9)
    spire, e = 9.5, t + 0.35
    for s, q in (((-e, e), (e, e)), ((e, e), (e, -e)), ((e, -e), (-e, -e)), ((-e, -e), (-e, e))):
        a, c = np.array([s[0], high + 0.2, zt + s[1]]), np.array([q[0], high + 0.2, zt + q[1]])
        along, top = unit(c - a), np.array([0, high + 0.2 + spire, zt])
        up = top - (a + c) / 2
        size = np.linalg.norm(up)
        half = np.linalg.norm(c - a) / 2
        us, vs = spaced(0, 1, 0.012), spaced(0, size, 0.07)

        def narrow(u, v, along=along):  # to a point, and a little hollow
            wide = 1 - v / size + 0.10 * np.sin(np.pi * v / size) * -1
            return ((u * 2 * half - half) * wide + half - u)[..., None] * along

        b.sheet("shingles", a, along, up / size, us, vs, bend=narrow, relief=False, taper=0)
    b.panel("gray_planks", [(-e, high + 0.21, zt - e), (e, high + 0.21, zt - e), (e, high + 0.21, zt + e), (-e, high + 0.21, zt + e)], 1.5)
    b.tube("iron", [0, high + spire - 0.1, zt], [0, high + spire + 1.9, zt], 0.04, sides=8)
    b.box("gold", [-0.045, high + spire + 0.5, zt - 0.03], [0.045, high + spire + 1.9, zt + 0.03])
    b.box("gold", [-0.42, high + spire + 1.25, zt - 0.03], [0.42, high + spire + 1.34, zt + 0.03])
    b.tube("gold", [0, high + spire + 0.3, zt], [0, high + spire + 0.55, zt], 0.16, sides=14)
    b.tube("gold", [0, 13.9, zt], [0, 14.6, zt], 0.55, 0.28, sides=20)  # the bell
    b.beam([-t + 0.2, 14.75, zt], [t - 0.2, 14.75, zt], 0.22, 0.22)
    for k in range(3):
        b.box("ashlar", [-1.9 - 0.3 * k, -0.9, zt + t - 0.1], [1.9 + 0.3 * k, 0.02 - 0.16 * k, zt + t + 0.7 + 0.38 * k], 1.9)
    b.spots["great_door"] = [(np.array([0, 0.03, zt + t - 0.28]), Z)]
    b.spots["lantern"] = [(np.array([s * 1.75, 2.35, zt + t + 0.2]), Z) for s in (-1, 1)]
    b.spots["door"] = [(np.array([0, 0, zt + t + 2.2]), Z)]
    return b


# ------------------------------------------------------------------------------------------------ smaller things

def well():
    b = Building(51)
    n, r, tall = 120, 0.95, 0.85
    a = np.linspace(0, 2 * np.pi, n + 1)
    for radius, way in ((r, 1), (r - 0.3, -1)):
        def round_(u, v, radius=radius, way=way):
            t = -u / r * way + np.pi / 2
            return np.stack([np.cos(t) * radius - u, np.zeros_like(u), np.sin(t) * radius], -1)
        b.sheet("rubble", [0, 0, 0], X, UP, a * r, spaced(-0.6 if way > 0 else -1.0, tall, 0.05), bend=round_, taper=0, shift=(0, 0))
    for k in range(14):
        t0, t1 = (2 * np.pi * (k + e) / 14 for e in (0.02, 0.98))
        ring = lambda q, y: [np.array([np.cos(t) * s, y, np.sin(t) * s]) for t, s in ((q, r - 0.36), (q, r + 0.07))]
        (p0, q0), (p1, q1), (s0, m0), (s1, m1) = ring(t0, tall + 0.13), ring(t1, tall + 0.13), ring(t0, tall), ring(t1, tall)
        for quad in ([q0, p0, p1, q1], [q1, m1, m0, q0], [p0, s0, s1, p1], [p0, q0, m0, s0], [q1, p1, s1, m1]):
            quad, center = np.array(quad), np.mean([p0, q0, p1, q1, s0, m0, s1, m1], 0)
            if np.cross(quad[1] - quad[0], quad[3] - quad[0]) @ (quad.mean(0) - center) < 0:
                quad = quad[::-1]
            b.panel("ashlar", quad, 1.9)
    b.tube("glass", [0, -0.45, 0], [0, -0.44, 0], r - 0.3, sides=32)
    for x in (-1, 1):
        b.beam([x * 0.85, 0.5, 0], [x * 0.85, 2.5, 0], 0.16, 0.16)
        for z in (-1, 1):
            b.beam([x * 0.85, 1.9, 0], [x * 0.85, 2.42, z * 0.55], 0.09, 0.09, face=X)
    b.tube("bark", [-0.8, 1.75, 0], [0.8, 1.75, 0], 0.09, sides=12, size=0.6)
    b.tube("iron", [0.8, 1.75, 0], [1.15, 1.75, 0], 0.02, sides=8)
    b.tube("iron", [1.15, 1.75, 0], [1.15, 1.45, 0], 0.02, sides=8)
    for k in range(9):
        b.tube("sack", [-0.2 + k * 0.045, 1.75, 0], [-0.16 + k * 0.045, 1.75, 0], 0.108, sides=12, size=0.3)
    b.tube("sack", [0.1, 1.67, 0.09], [0.1, 0.98, 0.05], 0.014, sides=6, size=0.2)
    b.gable("shingles", 0.8, 1.9, 2.4, 0.7, over=0.22, beyond=0.2, sag=0.02)
    b.spots["size"] = (2.6, 2.6)
    return b


def stall(seed, cloth):
    b = Building(seed)
    w, d = 1.45, 0.95
    for x in (-w, w):
        b.beam([x, -0.3, d], [x, 2.15, d], 0.09, 0.09)
        b.beam([x, -0.3, -d], [x, 2.65, -d], 0.09, 0.09)
        b.beam([x, 2.62, -d], [x, 2.12, d + 0.02], 0.07, 0.07)
    b.beam([-w, 2.15, d], [w, 2.15, d], 0.08, 0.08)
    b.beam([-w, 2.65, -d], [w, 2.65, -d], 0.08, 0.08)
    us, vs = spaced(0, 2 * w + 0.5, 0.06), spaced(0, 2.55, 0.06)
    up = unit([0, 0.53, -1.95])

    def sags(u, v):
        between = np.sin(np.pi * np.clip(v / 2.1 - 0.1, 0, 1)) * np.sin(np.pi * np.clip((u - 0.25) / (2 * w), 0, 1))
        waves = (value_noise(u, v, 0.35, seed) - 0.5) * 0.03
        return ((-0.13 * between + waves)[..., None]) * UP
    low = np.array([-w - 0.25, 2.09, d + 0.28])
    for k in range(6):  # in stripes
        part = us[(us >= us[-1] * k / 6 - 1e-6) & (us <= us[-1] * (k + 1) / 6 + 0.061)]
        b.sheet(cloth if k % 2 else "linen", low, X, up, part, vs, bend=sags, shift=(0, 0))
        drop = spaced(0, 0.26, 0.06)
        b.sheet(cloth if k % 2 else "linen", low - UP * 0.26, X, UP, part, drop, shift=(0, 0),
                bend=lambda u, v: np.stack([0 * u, 0.05 * np.abs(np.sin(u * 7)) * (1 - v / 0.26), 0.03 * np.sin(u * 9) * (1 - v / 0.26)], -1))
    for k in range(5):
        z = 0.05 + k * 0.17
        b.beam([-w, 0.82, z], [w, 0.82, z], 0.16, 0.035, "gray_planks", face=UP, step=4)
    for x in (-w + 0.25, w - 0.25):
        for z in (0.12, 0.7):
            b.beam([x, -0.2, z], [x, 0.8, z], 0.07, 0.07, "planks")
    b.beam([-w, 0.72, 0.8], [w, 0.72, 0.8], 0.08, 0.04, "planks")
    b.spots["size"] = (3.4, 2.6)
    return b


def cart():
    b = Building(61)
    for x in (-0.62, 0.62):
        for y in (0.98, 1.2, 1.4):
            b.beam([x, y, -1.05], [x, y, 1.05], 0.15, 0.03, "gray_planks", face=X, step=4)
        for z in (-1.0, 0, 1.0):
            b.beam([x * 1.05, 0.85, z], [x * 1.05, 1.5, z], 0.06, 0.06, "planks")
        b.beam([x * 0.75, 0.80, -1.1], [x * 0.75, 0.62, 2.75], 0.09, 0.09)
        a = np.linspace(0, 2 * np.pi, 21)
        hub = np.array([np.sign(x) * 0.82, 0.66, 0])
        rim = lambda t, r: hub + np.array([0, np.sin(t) * r, np.cos(t) * r])
        for t0, t1 in zip(a, a[1:]):
            b.beam(rim(t0, 0.60), rim(t1, 0.60), 0.075, 0.09, face=X, step=2, rough=0.001)
            b.beam(rim(t0, 0.655), rim(t1, 0.655), 0.015, 0.09, "iron", face=X, step=2, rough=0)
        for t in np.linspace(0, 2 * np.pi, 11)[:-1]:
            b.beam(hub, rim(t, 0.58), 0.05, 0.05, face=X, step=2)
        b.tube("timber", hub - X * 0.13, hub + X * 0.13, 0.12, sides=12, size=0.5)
    b.beam([-0.85, 0.66, 0], [0.85, 0.66, 0], 0.09, 0.09)
    for k in range(8):
        b.beam([-0.6 + k * 0.17, 0.88, -1.05], [-0.6 + k * 0.17, 0.88, 1.05], 0.16, 0.035, "gray_planks", face=UP, step=4)
    b.beam([-0.6, 1.1, -1.05], [0.6, 1.1, -1.05], 0.3, 0.03, "gray_planks")
    b.beam([0.0, 0, 2.4], [0, 0.66, 2.4], 0.06, 0.06)
    b.beam([-0.62, 0.68, 2.4], [0.62, 0.68, 2.4], 0.06, 0.06)
    heap(b, "straw", 0.0, 0.0, 0.58, 0.95, 0.9, 0.75)
    b.spots["size"] = (2.2, 4)
    return b


def heap(b, material, x, z, rx, rz, low, tall, step=0.05):
    """A rounded pile"""
    n = int(2 * np.pi * max(rx, rz) / step)
    us, vs = spaced(0, 1, 1 / n), spaced(0, 1, step / (tall + rx) * 1.2)
    seed = int(b.rng.integers(999))

    def dome(u, v):
        t = -2 * np.pi * u
        r = np.cos(v * np.pi / 2) ** 0.7 * (0.92 + 0.16 * value_noise(np.cos(t) * 3 + 9, np.sin(t) * 3 + v * 4, 1, seed))
        return np.stack([np.cos(t) * r * rx - u, np.sin(v * np.pi / 2) * tall - v, np.sin(t) * r * rz], -1)

    name, tile, depth = SURFACES["thatch"]
    u, v = np.meshgrid(us, vs)
    points = np.stack([u, v, 0 * u], -1) + dome(u, v)
    normal = np.cross(np.gradient(points, axis=1), np.gradient(points, axis=0))
    normal = np.where(np.linalg.norm(normal, axis=-1, keepdims=True) > 1e-9, unit(normal), UP)
    s, t = u * max(round(2 * np.pi * rx / 1.6), 1), 1 - v * (tall + rx) / 1.6
    t = straw_row(t)
    points += normal * ((Relief(name, tile, step)(s, t) - 0.5) * 0.14)[..., None] + [x, low, z]
    rows, columns = u.shape
    a = (np.arange(rows - 1)[:, None] * columns + np.arange(columns - 1)).ravel()
    b.add(material, points, normal.reshape(-1, 3), np.stack([s, t], -1), np.stack([a, a + 1, a + columns + 1, a, a + columns + 1, a + columns], 1))


def haystack():
    b = Building(63)
    heap(b, "straw", 0, 0, 1.6, 1.6, -0.2, 2.9, 0.06)
    b.tube("bark", [0, 2.3, 0], [0.05, 3.1, 0], 0.045, sides=8)
    b.spots["size"] = (3.4, 3.4)
    return b


def fence(seed):
    """2.6 along x"""
    b = Building(seed)
    for x in (0, 1.3):
        lean = b.rng.normal(0, 0.03, 2)
        b.tube("bark", [x, -0.5, 0], [x + lean[0], 1.12, lean[1]], 0.062, 0.05, sides=9, size=0.7)
    for y in (0.42, 0.82):
        b.beam([-0.08, y + b.rng.normal(0, 0.03), 0.07], [2.68, y + b.rng.normal(0, 0.03), 0.07], 0.11, 0.05, "gray_planks", rough=0.012, step=0.5)
    return b


def low_wall(seed):
    """Dry stones, 3 along x"""
    b = Building(seed)
    size, tall, half = 3.0, 1.0, 0.24
    us = spaced(0, size, 0.05)
    lean = lambda s: (lambda u, v: np.stack([0 * u, 0 * u, -s * 0.05 * v], -1))
    b.sheet("drystone", [0, 0, half], X, UP, us, spaced(-0.6, tall, 0.05), bend=lean(1), taper=0, shift=(seed * 0.5, 0))
    b.sheet("drystone", [size, 0, -half], -X, UP, us, spaced(-0.6, tall, 0.05), bend=lean(-1), taper=0, shift=(seed * 0.5, 0))
    for x, way in ((0, -Z), (size, Z)):
        b.sheet("drystone", [x, 0, half * (-1 if way[2] > 0 else 1) * -1 if x == 0 else half], Z if x == 0 else -Z, UP, spaced(0, half * 2, 0.05), spaced(-0.6, tall, 0.05), taper=0.06)
    x = 0.0
    while x < size - 0.05:  # the flat ones on top
        w = min(b.rng.uniform(0.25, 0.5), size - x)
        h = b.rng.uniform(0.08, 0.15)
        b.beam([x + 0.01, tall + h / 2 - 0.02, 0], [x + w - 0.01, tall + h / 2 - 0.02 + b.rng.normal(0, 0.012), 0], half * 2 + b.rng.uniform(0, 0.08), h, "rubble", face=UP, step=0.2, rough=0.012, bevel=0.25)
        x += w
    return b


def firewood():
    b = Building(71)
    for row in range(9):
        for k in range(15 - row % 2):
            r = b.rng.uniform(0.055, 0.082)
            p = np.array([-1.0 + k * 0.145 + (row % 2) * 0.072, 0.07 + row * 0.127, b.rng.normal(0, 0.03)])
            b.tube("bark", p - Z * 0.24, p + Z * 0.24, r, sides=9, size=0.5, caps=False)
            for way in (-1, 1):
                c = np.linspace(0, 2 * np.pi, 10)[:-1]
                ring = p + Z * 0.24 * way + np.stack([np.cos(c) * r, np.sin(c) * r, 0 * c], 1)
                fan = np.array([(0, n, n + 1) for n in range(1, 8)])
                u, v = b.rng.uniform(0.1, 0.9, 2)
                b.add("cut", ring, Z * way, np.stack([np.cos(c), np.sin(c)], 1) * 0.04 + (u, v), fan if way > 0 else fan[:, ::-1])
    for x in (-1.1, 1.1):
        b.beam([x, -0.3, 0], [x, 1.35, 0], 0.08, 0.08)
    b.spots["size"] = (2.4, 0.6)
    return b


def lamp_post():
    b = Building(73)
    b.beam([0, -0.5, 0], [0, 3.0, 0], 0.13, 0.13)
    b.beam([0, 2.85, -0.05], [0, 2.85, 0.75], 0.08, 0.08, face=UP)
    b.beam([0, 2.35, 0.02], [0, 2.82, 0.48], 0.06, 0.06)
    b.box("ashlar", [-0.22, -0.4, -0.22], [0.22, 0.16, 0.22], 1.9)
    b.spots["lantern"] = [(np.array([0, 2.32, 0.66]), Z)]
    return b


def bracket():
    """The iron arm a lantern hangs from: its foot is on a wall that looks to +z"""
    b = Building(75)
    b.beam([0, 0.52, -0.27], [0, 0.52, 0.06], 0.025, 0.025, "iron", rough=0)
    b.beam([0, 0.30, -0.26], [0, 0.51, -0.05], 0.018, 0.018, "iron", rough=0)
    b.beam([0, 0.22, -0.265], [0, 0.6, -0.265], 0.05, 0.012, "iron", rough=0)
    return b


def sacks():
    b = Building(77)
    for x, z, r, h, turn in ((0, 0, 0.27, 0.72, 0), (0.5, 0.1, 0.25, 0.62, 1), (0.2, 0.46, 0.24, 0.5, 2)):
        us, vs = spaced(0, 1, 0.03), spaced(0, 1, 0.05)

        def bag(u, v, x=x, z=z, r=r, h=h, turn=turn):
            t = -2 * np.pi * u
            wide = r * (0.35 + 0.65 * np.sin(np.pi * np.clip(v * 0.80 + 0.12, 0, 1)) ** 0.6) * np.where(v > 0.9, 0.62, 1) * (1 + 0.05 * np.sin(t * 5 + turn + v * 6))
            return np.stack([x + np.cos(t) * wide - u, v * h - v, z + np.sin(t) * wide], -1)
        b.sheet("sack", [0, 0, 0], X, UP, us, vs, bend=bag, shift=(0, 0))
    b.spots["size"] = (1.2, 1)
    return b


KINDS = {
    "inn": lambda: house(1, 11.0, 7.5, 2, "stone", "white", "tiles", jetty=0.45, dormers=3, lit=0.7, sign=True, pitch=1.1),
    "hall": lambda: house(2, 9.0, 7.0, 3, "ashlar", "white", "tiles", axis="z", jetty=0.35, pitch=1.25, lit=0.5),
    "town_a": lambda: house(3, 6.2, 7.0, 3, "gray", "white", "tiles", axis="z", jetty=0.4, pitch=1.35),
    "town_b": lambda: house(4, 7.4, 6.4, 2, "rubble", "ochre", "mossy_tiles", jetty=0.4, dormers=2),
    "town_c": lambda: house(5, 5.6, 7.2, 2, "stone", "white", "shingles", axis="z", jetty=0.45, pitch=1.4),
    "town_d": lambda: house(6, 8.2, 6.4, 2, "white", "earth", "tiles", jetty=0.35, chimney=0.7),
    "town_e": lambda: house(7, 6.6, 6.6, 2, "ochre", "ochre", "shingles", axis="z", jetty=0.3, pitch=1.3, chimney=0.7),
    "cottage_a": lambda: house(8, 8.0, 5.4, 1, "stone", "stone", "thatch", pitch=1.15, low_floor=2.5),
    "cottage_b": lambda: house(9, 6.8, 5.0, 1, "white", "white", "thatch", pitch=1.2, low_floor=2.4, chimney=0.7),
    "cottage_c": lambda: house(10, 7.4, 5.4, 1, "rubble", "rubble", "shingles", pitch=1.0, low_floor=2.5, dormers=1),
    "cottage_d": lambda: house(11, 6.2, 5.2, 1, "earth", "earth", "thatch", axis="z", pitch=1.2, low_floor=2.4),
    "manor": lambda: house(12, 10.0, 7.0, 2, "ashlar", "white", "shingles", pitch=1.2, dormers=2, lit=0.5, floor=2.7),
    "barn": barn, "smithy": smithy, "church": church, "well": well, "stall_a": lambda: stall(55, "red_linen"),
    "stall_b": lambda: stall(56, "blue_linen"), "cart": cart, "haystack": haystack, "fence_a": lambda: fence(81), "fence_b": lambda: fence(82),
    "low_wall_a": lambda: low_wall(1), "low_wall_b": lambda: low_wall(2), "firewood": firewood, "lamp_post": lamp_post, "bracket": bracket, "sacks": sacks,
}


def make(only=None):
    """Writes them all, each with its spots: where its lanterns, smoke and doors are, and its size"""
    (OUT / "spots").mkdir(exist_ok=True)
    for name, build in KINDS.items():
        if only and name not in only:
            continue
        made = build()
        made.write(name, MATERIALS)
        if made.cores:
            whole = Mesh()
            for block in made.cores:
                whole.join(block)
            whole.write(f"core_{name}", MATERIALS)
        spots = {kind: value if kind == "size" else [(p.tolist(), way.tolist()) for p, way in value] for kind, value in made.spots.items()}
        (OUT / f"spots/{name}.json").write_text(json.dumps(spots) + "\n")
        print(f"{name}: {made.triangles()} triangles")
