"""What the village's makers share: reading the downloaded models and height maps, and writing .glb files. It runs in
Blender's Python, for its numpy and its image reader."""
import json
import struct
from pathlib import Path

import bpy
import numpy as np

OUT = Path(__file__).resolve().parents[2] / "examples/assets/games/medieval_village"
UP = np.array([0.0, 1.0, 0.0])


def unit(v):
    v = np.asarray(v, dtype=float)
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-9)


def smooth(low, high, x):
    t = np.clip((x - low) / (high - low), 0, 1)
    return t * t * (3 - 2 * t)


def value_noise(x, z, across, seed):
    """Smooth noise from 0 to 1, whose hills are `across` wide"""
    x, z = np.asarray(x) / across, np.asarray(z) / across
    i, j = np.floor(x).astype(np.int64), np.floor(z).astype(np.int64)
    u, v = x - i, z - j
    u, v = u * u * (3 - 2 * u), v * v * (3 - 2 * v)

    def corner(a, b):
        h = (a * 374761393 + b * 668265263 + seed * 144665) & 0xFFFFFFFF
        h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
        return ((h ^ (h >> 16)) & 0xFFFFFF) / 0xFFFFFF

    near = corner(i, j) * (1 - u) + corner(i + 1, j) * u
    far = corner(i, j + 1) * (1 - u) + corner(i + 1, j + 1) * u
    return near * (1 - v) + far * v


def read_image(path, color=False):
    """Its pixels, the top row first; as they are in the file"""
    image = bpy.data.images.load(str(path))
    image.colorspace_settings.name = "Non-Color"
    width, height = image.size
    pixels = np.empty(width * height * 4, np.float32)
    image.pixels.foreach_get(pixels)
    bpy.data.images.remove(image)
    pixels = pixels.reshape(height, width, 4)[::-1]
    return pixels if color else pixels[..., 0]


def write_image(path, pixels, kind="PNG"):
    height, width = pixels.shape[:2]
    image = bpy.data.images.new("out", width, height, alpha=True, float_buffer=kind == "HDR")
    image.colorspace_settings.name = "Non-Color"
    image.alpha_mode = "CHANNEL_PACKED"
    image.pixels.foreach_set(np.ascontiguousarray(pixels[::-1], dtype=np.float32).ravel())
    image.filepath_raw, image.file_format = str(path), kind
    image.save()
    bpy.data.images.remove(image)


class Relief:
    """A height map to push surfaces out by, from about 0 (deepest) to 1; it repeats"""
    cache = {}

    def __new__(cls, name, tile, step):
        levels = cls.cache.get(name)
        if levels is None:
            pixels = read_image(OUT / f"textures/{name}_height.png")
            low, high = np.percentile(pixels, (2, 98))
            levels = [np.clip((pixels - low) / max(high - low, 1e-6), -0.2, 1.2)]
            while levels[-1].shape[0] > 16:
                last = levels[-1]
                levels.append((last[::2, ::2] + last[1::2, ::2] + last[::2, 1::2] + last[1::2, 1::2]) / 4)
            cls.cache[name] = levels
        self = super().__new__(cls)
        self.pixels = next((level for level in reversed(levels) if level.shape[0] >= tile / step), levels[0])
        return self

    def __call__(self, u, v):
        rows, columns = self.pixels.shape
        x, y = np.asarray(u) * columns - 0.5, np.asarray(v) * rows - 0.5
        i, j = np.floor(x).astype(int), np.floor(y).astype(int)
        s, t = x - i, y - j
        at = lambda a, b: self.pixels[b % rows, a % columns]
        return (at(i, j) * (1 - s) + at(i + 1, j) * s) * (1 - t) + (at(i, j + 1) * (1 - s) + at(i + 1, j + 1) * s) * t


def surface(name, color=(1, 1, 1), roughness=1.0, **more):
    return {"diffuse": f"../textures/{name}_diff.jpg", "normal": f"../textures/{name}_normal.jpg",
            "arm": f"../textures/{name}_arm.jpg", "color": color, "roughness": roughness, **more}


class Mesh:
    """Triangles gathered by material, written as one .glb whose textures are files beside it, shared by all"""

    def __init__(self):
        self.parts = {}

    def add(self, material, positions, normals, uvs, triangles):
        part = self.parts.setdefault(material, [[], [], [], [], 0])
        positions = np.asarray(positions, np.float32).reshape(-1, 3)
        part[0].append(positions)
        part[1].append(np.broadcast_to(np.asarray(normals, np.float32), positions.shape))
        part[2].append(np.asarray(uvs, np.float32).reshape(-1, 2))
        part[3].append(np.asarray(triangles, np.int64).reshape(-1, 3) + part[4])
        part[4] += len(positions)

    def join(self, other):
        for material, (positions, normals, uvs, triangles, _) in other.parts.items():
            start = 0
            for p, n, u, t in zip(positions, normals, uvs, triangles):
                self.add(material, p, n, u, t - start)
                start += len(p)

    def triangles(self):
        return sum(len(t) for part in self.parts.values() for t in part[3])

    def write(self, name, materials):
        blob, views, accessors, primitives, used, textures = bytearray(), [], [], [], [], []

        def store(data, kind, target, component, **more):
            views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": data.nbytes, "target": target})
            blob.extend(data.tobytes())
            accessors.append({"bufferView": len(views) - 1, "componentType": component, "type": kind,
                              "count": data.size if kind == "SCALAR" else len(data), **more})
            return len(accessors) - 1

        def texture(path):
            if path not in textures:
                textures.append(path)
            return {"index": textures.index(path)}

        for material, (positions, normals, uvs, triangles, _) in self.parts.items():
            positions, normals = np.concatenate(positions), unit(np.concatenate(normals)).astype(np.float32)
            look = materials[material]
            used.append({"name": material, "doubleSided": look.get("double", False), "pbrMetallicRoughness": {
                "baseColorFactor": [*look["color"], look.get("opacity", 1)], "metallicFactor": look.get("metallic", 0),
                "roughnessFactor": look["roughness"]}})
            if look.get("diffuse"):
                used[-1]["pbrMetallicRoughness"]["baseColorTexture"] = texture(look["diffuse"])
            if look.get("normal"):
                used[-1]["normalTexture"] = texture(look["normal"])
            if look.get("arm"):
                used[-1]["pbrMetallicRoughness"]["metallicRoughnessTexture"] = texture(look["arm"])
                if look.get("occlusion", True):
                    used[-1]["occlusionTexture"] = texture(look["arm"])
            if look.get("cutout"):
                used[-1].update(alphaMode="MASK", alphaCutoff=look["cutout"])
            if look.get("opacity", 1) < 1:
                used[-1]["alphaMode"] = "BLEND"
            if look.get("emission"):
                used[-1].update(emissiveFactor=list(look["emission"]), extensions={
                    "KHR_materials_emissive_strength": {"emissiveStrength": look["strength"]}})
                if look.get("glow"):
                    used[-1]["emissiveTexture"] = texture(look["glow"])
            primitives.append({"material": len(used) - 1, "attributes": {
                "POSITION": store(positions, "VEC3", 34962, 5126, min=positions.min(0).tolist(),
                                  max=positions.max(0).tolist()),
                "NORMAL": store(normals, "VEC3", 34962, 5126),
                "TEXCOORD_0": store(np.concatenate(uvs), "VEC2", 34962, 5126)},
                "indices": store(np.concatenate(triangles).astype(np.uint32).ravel(), "SCALAR", 34963, 5125)})
        document = {"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
                    "nodes": [{"name": name, "mesh": 0}], "meshes": [{"name": name, "primitives": primitives}],
                    "materials": used, "accessors": accessors, "bufferViews": views,
                    "buffers": [{"byteLength": len(blob)}], "extensionsUsed": ["KHR_materials_emissive_strength"]}
        if textures:
            document |= {"images": [{"uri": path} for path in textures],
                         "textures": [{"source": i} for i in range(len(textures))]}
        text = json.dumps(document).encode()
        text += b" " * (-len(text) % 4)
        (OUT / "models").mkdir(exist_ok=True)
        with open(OUT / f"models/{name}.glb", "wb") as out:
            out.write(struct.pack("<4sIIII", b"glTF", 2, 28 + len(text) + len(blob), len(text), 0x4E4F534A) + text)
            out.write(struct.pack("<II", len(blob), 0x004E4942) + blob)


class Source:
    """A downloaded glTF"""
    TYPES = {5126: np.float32, 5125: np.uint32, 5123: np.uint16, 5121: np.uint8}
    WIDTHS = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}

    def __init__(self, name):
        self.folder = OUT / "source" / name
        self.document = json.loads((self.folder / f"{name}.gltf").read_text())
        self.blob = np.frombuffer((self.folder / self.document["buffers"][0]["uri"]).read_bytes(), np.uint8)

    def read(self, index):
        accessor = self.document["accessors"][index]
        view = self.document["bufferViews"][accessor["bufferView"]]
        kind, width = np.dtype(self.TYPES[accessor["componentType"]]), self.WIDTHS[accessor["type"]]
        start, size = view.get("byteOffset", 0) + accessor.get("byteOffset", 0), kind.itemsize * width
        stride = view.get("byteStride", size)
        rows = np.lib.stride_tricks.as_strided(self.blob[start:], (accessor["count"], size), (stride, 1))
        return np.ascontiguousarray(rows).view(kind).reshape(accessor["count"], width)

    def parts(self):
        """For each primitive: the node's name, its material, positions, normals, uvs and triangles, around the node"""
        for node in self.document["nodes"]:
            if "mesh" not in node:
                continue
            x, y, z, w = node.get("rotation", (0, 0, 0, 1))
            turn = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                             [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                             [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])
            scale = np.array(node.get("scale", (1, 1, 1)))
            for primitive in self.document["meshes"][node["mesh"]]["primitives"]:
                material, at = self.document["materials"][primitive["material"]], primitive["attributes"]
                look = material["pbrMetallicRoughness"]["baseColorTexture"]
                uvs = self.read(at[f"TEXCOORD_{look.get('texCoord', 0)}"]).astype(float)
                if move := look.get("extensions", {}).get("KHR_texture_transform"):
                    uvs = uvs * move.get("scale", (1, 1)) + move.get("offset", (0, 0))
                yield (node["name"], material, (self.read(at["POSITION"]) * scale) @ turn.T,
                       self.read(at["NORMAL"]) @ turn.T, uvs,
                       self.read(primitive["indices"]).reshape(-1, 3).astype(np.int64))

    def look(self, material):
        """The same material for Mesh.write"""
        def path(texture):
            image = self.document["textures"][texture["index"]]["source"]
            return f"../source/{self.folder.name}/{self.document['images'][image]['uri']}"

        pbr = material["pbrMetallicRoughness"]
        look = {"diffuse": path(pbr["baseColorTexture"]), "color": (1, 1, 1), "roughness": 1, "double": True,
                "occlusion": False}
        if "normalTexture" in material:
            look["normal"] = path(material["normalTexture"])
        if "metallicRoughnessTexture" in pbr:
            look["arm"] = path(pbr["metallicRoughnessTexture"])
            look["occlusion"] = "_arm_" in look["arm"]
        return look
