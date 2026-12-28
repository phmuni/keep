"""Turns the downloaded plants, some of millions of triangles, into ones a game can draw by the hundred: every separate
leaf, frond or twig becomes one flat card with its cut-out picture, and the wood is simplified."""
import os
from pathlib import Path

import bpy
import numpy as np

from common import OUT, UP, Mesh, Source, read_image, unit, write_image

# name: (source, part of the node's name, share of the leaves kept, how much larger they are made, triangles of wood)
PLANTS = {
    "oak": ("jacaranda_tree", "", 0.55, 1.35, 26000),
    "oak_far": ("jacaranda_tree", "", 0.030, 5.2, 1200),
    "ash": ("tree_small_02", "", 0.8, 1.25, 14000),
    "ash_far": ("tree_small_02", "", 0.055, 4.4, 900),
    "yew": ("island_tree_02", "", 0.5, 1.5, 16000),
    "shrub_a": ("searsia_lucida", "_a_", 1, 1.25, 4000),
    "shrub_b": ("searsia_lucida", "_c_", 1, 1.25, 3000),
    "shrub_c": ("searsia_lucida", "_e_", 1, 1.2, 1500),
}
# Small ones, taken as they are but for their cut-out
SMALL = {"bush_a": ("shrub_02", "_a"), "bush_b": ("shrub_02", "_d"), "fern": ("fern_02", "_b"), "nettle": ("nettle_plant", "tall_b"),
         "weed": ("weed_plant_02", "_a_"), "flower_a": ("periwinkle_plant", "_02_"), "flower_b": ("periwinkle_plant", "_03_")}


def islands(positions, triangles):
    """For each triangle, the number of the connected piece it is of"""
    _, welded = np.unique(np.round(positions * 20000).astype(np.int64), axis=0, return_inverse=True)
    corners = welded.ravel()[triangles]
    label = np.arange(corners.max() + 1)
    while True:
        before = label.copy()
        np.minimum.at(label, corners.ravel(), np.repeat(label[corners].min(1), 3))
        label = label[label]
        if (label == before).all():
            return np.unique(label[corners[:, 0]], return_inverse=True)[1].ravel()


def cards(positions, normals, uvs, triangles, share, larger, rng):
    """Each piece as one rectangle of the picture, where the plane nearest to it is"""
    piece = islands(positions, triangles)
    order = np.argsort(piece, kind="stable")
    starts = np.flatnonzero(np.diff(np.concatenate(([-1], piece[order]))))
    made = [[], [], []]
    for part in np.split(order, starts[1:]):
        if rng.random() > share:
            continue
        corners = np.unique(triangles[part])
        p, uv = positions[corners], uvs[corners]
        middle, center = uv.mean(0), p.mean(0)
        spread = uv - middle
        if np.linalg.matrix_rank(spread, tol=1e-4) < 2:
            continue
        across = np.linalg.lstsq(spread, p - center, rcond=1e-3)[0]
        low, high = uv.min(0), uv.max(0)
        rectangle = np.array([[low[0], low[1]], [high[0], low[1]], [high[0], high[1]], [low[0], high[1]]])
        # Grown from where it holds to its twig: the corner of it nearest to the trunk's axis
        placed = center + (rectangle - middle) @ across
        stem = p[np.argmin(np.hypot(p[:, 0], p[:, 2]) + p[:, 1] * 0.3)]
        made[0].append(stem + (placed - stem) * larger)
        made[1].append(np.repeat(unit(normals[corners].mean(0))[None], 4, 0))
        made[2].append(rectangle)
    count = len(made[0])
    quads = np.arange(count)[:, None, None] * 4 + np.array([[0, 1, 2], [0, 2, 3]])
    return *(np.concatenate(rows) for rows in made), quads.reshape(-1, 3)


def simplified(positions, uvs, triangles, target):
    if len(triangles) <= target:
        return None
    if len(triangles) > target * 6:  # thousands of loose twigs, each too simple to simplify: the shortest go
        piece = islands(positions, triangles)
        ends = positions[triangles].reshape(-1, 9)
        low, high = np.full((piece.max() + 1, 3), np.inf), np.full((piece.max() + 1, 3), -np.inf)
        for corner in range(0, 9, 3):
            np.minimum.at(low, piece, ends[:, corner:corner + 3])
            np.maximum.at(high, piece, ends[:, corner:corner + 3])
        order = np.argsort(-np.linalg.norm(high - low, axis=1))
        kept = np.zeros(len(order), bool)
        kept[order[np.cumsum(np.bincount(piece)[order]) <= max(target * 6, np.bincount(piece)[order[0]])]] = True
        triangles = triangles[kept[piece]]
    data = bpy.data.meshes.new("wood")
    # Welded, or the simplifier would tear it along the seams of its picture
    welded, first, at = np.unique(np.round(positions, 5), axis=0, return_index=True, return_inverse=True)
    faces = at.ravel()[triangles]
    whole = (faces[:, 0] != faces[:, 1]) & (faces[:, 1] != faces[:, 2]) & (faces[:, 0] != faces[:, 2])
    data.from_pydata(welded.tolist(), [], faces[whole].tolist())
    data.uv_layers.new().data.foreach_set("uv", uvs[triangles[whole]].astype(np.float32).ravel())
    data.validate()  # two faces over the same corners, and the simplifier does nothing
    thing = bpy.data.objects.new("wood", data)
    bpy.context.scene.collection.objects.link(thing)
    decimate = thing.modifiers.new("less", "DECIMATE")
    decimate.ratio, decimate.use_collapse_triangulate = target / whole.sum(), True
    done = thing.evaluated_get(bpy.context.evaluated_depsgraph_get()).to_mesh()
    done.calc_loop_triangles()
    points, loops = np.empty(len(done.vertices) * 3, np.float32), np.empty(len(done.loop_triangles) * 3, np.int32)
    done.vertices.foreach_get("co", points)
    points = points.reshape(-1, 3)
    done.loop_triangles.foreach_get("loops", loops)
    corners, uv = np.empty(len(done.loops), np.int32), np.empty(len(done.loops) * 2, np.float32)
    done.loops.foreach_get("vertex_index", corners)
    done.uv_layers[0].data.foreach_get("uv", uv)
    corners, uv = corners[loops], uv.reshape(-1, 2)[loops]
    ends = points[corners].reshape(-1, 3, 3)
    face = np.cross(ends[:, 1] - ends[:, 0], ends[:, 2] - ends[:, 0])
    normals = np.zeros_like(points)
    np.add.at(normals, corners, np.repeat(face, 3, 0))
    bpy.data.objects.remove(thing)
    rows, index = np.unique(np.concatenate([corners[:, None], np.round(uv, 5)], 1), axis=0, return_inverse=True)
    at = rows[:, 0].astype(int)
    return points[at], unit(normals[at]), rows[:, 1:], index.ravel().reshape(-1, 3)


def leaf_picture(source, look, name=""):
    """The leaves' picture with its cut-out in it; the color is spread past the leaves' edges, or a dark line shows"""
    model, name = name, source.folder.name
    path = OUT / f"textures/{name}_leaves.png"
    made_from = (source.folder / "alpha.png", Path(__file__))
    if not path.exists() or path.stat().st_mtime < max(p.stat().st_mtime for p in made_from):
        pixels = read_image(source.folder / look["diffuse"].split(name + "/", 1)[1], color=True).copy()
        cut = read_image(source.folder / "alpha.png")
        color, weight = pixels[..., :3] * cut[..., None], cut.copy()
        for reach in (1, 2, 4, 8, 16, 32):
            for axis in (0, 1):
                color = color + np.roll(color, reach, axis) + np.roll(color, -reach, axis)
                weight = weight + np.roll(weight, reach, axis) + np.roll(weight, -reach, axis)
            size = np.maximum(weight.max(), 1e-6)
            color, weight = color / size, weight / size
        spread = color / np.maximum(weight, 1e-9)[..., None]
        pixels[..., :3] = np.where(cut[..., None] > 0.6, pixels[..., :3], np.clip(spread, 0, 1))
        pixels[..., 3] = cut
        whole = path.with_name(f"{path.stem}.{os.getpid()}.png")  # two Blenders may make it at once, or one be stopped
        write_image(whole, pixels)
        os.replace(whole, path)
    # Without the scan's gloss: a card is flat where a leaf is not, and the whole of it would shine at once
    # Small in the picture, the leaves are averaged with the gaps between them: with the cut of the near ones they go
    cutout = 0.12 if model.endswith("_far") else 0.22 if model.startswith("fir") else 0.32
    return {**look, "diffuse": f"../textures/{path.name}", "cutout": cutout, "arm": None, "roughness": 0.85}


def spruce(name, height, wide, gap, rng):
    """A spruce made of whorls of the scanned one's twigs: its own model has a hundred thousand of them"""
    source, mesh = Source("fir_sapling_medium"), Mesh()
    looks = {row[1]["name"]: source.look(row[1]) for row in source.parts()}
    twigs, bark = "fir_sapling_medium_twigs", "fir_sapling_medium_branches"
    looks[twigs] = leaf_picture(source, looks[twigs], name)
    pictures = np.array([[0.308, 0.40, 0.637, 0.77], [0.637, 0.453, 0.958, 0.83], [0.653, 0.04, 0.934, 0.368]])
    around = np.linspace(0, 2 * np.pi, 9)
    rings = np.linspace(0, 1, 8)
    trunk = np.array([[np.cos(a) * 0.19 * (1.02 - t), t * height, np.sin(a) * 0.19 * (1.02 - t)] for t in rings for a in around])
    grid = np.array([(r * 9 + c, r * 9 + 9 + c, r * 9 + c + 1) for r in range(7) for c in range(8)]
                    + [(r * 9 + c + 1, r * 9 + 9 + c, r * 9 + c + 10) for r in range(7) for c in range(8)])
    mesh.add(bark, trunk, unit(trunk * [1, 0, 1]), [(a, 0.92 + 0.07 * t) for t in rings for a in np.linspace(0, 1, 9)], grid)

    def card(base, along, side, size, picture):
        left, top, right, bottom = picture
        half = side * size * 0.45
        corners = [base - half, base + half, base + half + along * size, base - half + along * size]
        # Lit as the round tree it is part of, not as a flat card
        normal = unit(np.cross(side, along) * (1 if np.cross(side, along)[1] > 0 else -1) + unit(base * [1, 0, 1]) * 0.7)
        mesh.add(twigs, corners, normal, [(left, bottom), (right, bottom), (right, top), (left, top)], [(0, 1, 2), (0, 2, 3)])

    y = height * 0.07
    while y < height * 0.97:
        t = y / height
        reach = wide * (1 - t) ** 0.85 * (0.85 + 0.3 * rng.random()) + 0.25
        branches = 5 + int(5 * (1 - t))
        start = rng.random() * 7
        for b in range(branches):
            angle = start + (b + rng.random() * 0.6) * 2 * np.pi / branches
            out = np.array([np.cos(angle), 0, np.sin(angle)])
            side = np.array([-out[2], 0, out[0]])
            sag = 0.10 + 0.32 * (1 - t) + 0.12 * rng.random()
            size, at = min(1.5, 0.55 + reach * 0.42), 0.12
            while at < reach:
                base = out * at + UP * (y + rng.uniform(-0.15, 0.15) - sag * at + 0.05 * at * at)
                for turn in ((-0.75, 0.75) if at < reach - size * 0.6 else (-0.35, 0.35)):
                    turn += rng.uniform(-0.2, 0.2)
                    along = unit(out * np.cos(turn) + side * np.sin(turn) - UP * (sag + rng.uniform(-0.1, 0.15)))
                    roll = rng.uniform(-0.5, 0.5)
                    flat = unit(np.cross(along, UP))
                    card(base, along, flat * np.cos(roll) + np.cross(flat, along) * np.sin(roll), size * rng.uniform(0.8, 1.15),
                         pictures[rng.integers(3)])
                at += size * 0.42
        y += gap * (1.25 - 0.5 * t)
    card(np.array([0, height * 0.94, 0.0]), UP, np.array([1.0, 0, 0]), 1.0, pictures[2])
    card(np.array([0, height * 0.94, 0.0]), UP, np.array([0, 0, 1.0]), 1.0, pictures[2])
    mesh.write(name, looks)
    print(f"{name}: {mesh.triangles()} triangles")


def make(only=None):
    for name, (origin, part, share, larger, wood) in PLANTS.items():
        if only and name not in only:
            continue
        source, mesh, looks, rng = Source(origin), Mesh(), {}, np.random.default_rng(5)
        parts = [row for row in source.parts() if part in row[0]]
        woody = sum(len(row[5]) for row in parts if row[1].get("alphaMode") != "BLEND")
        for _, material, positions, normals, uvs, triangles in parts:
            looks[material["name"]] = source.look(material)
            if material.get("alphaMode") == "BLEND":
                looks[material["name"]] = leaf_picture(source, looks[material["name"]], name)
                mesh.add(material["name"], *cards(positions, normals, uvs, triangles, share, larger, rng))
            else:
                less = simplified(positions, uvs, triangles, max(int(wood * len(triangles) / woody), 200))
                mesh.add(material["name"], *(less or (positions, normals, uvs, triangles)))
        mesh.write(name, looks)
        print(f"{name}: {mesh.triangles()} triangles")
    for name, height, wide, gap, seed in (("fir_a", 13, 3.1, 0.38, 1), ("fir_b", 10, 2.3, 0.36, 2), ("fir_far", 13, 3.1, 0.75, 3)):
        if not only or name in only:
            spruce(name, height, wide, gap, np.random.default_rng(seed))
    for name, (origin, part) in SMALL.items():
        if only and name not in only:
            continue
        source, mesh, looks = Source(origin), Mesh(), {}
        for node, material, positions, normals, uvs, triangles in source.parts():
            if part in node:
                looks[material["name"]] = leaf_picture(source, source.look(material))
                mesh.add(material["name"], positions - [0, positions[:, 1].min(), 0], normals, uvs, triangles)
        mesh.write(name, looks)
        print(f"{name}: {mesh.triangles()} triangles")
