#!/usr/bin/env python3
"""Downloads what the medieval village is made of from Poly Haven (https://polyhaven.com, all CC0: free for any use, with
no credit needed): scanned surfaces, plants, props and a sky. It goes to examples/assets/games/medieval_village/ (ignored
by git, about 1 GB); what is already there is kept.

  python3 tools/medieval_village/download.py
Standard library only.
"""
import hashlib
import json
import sys
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

OUT = Path(__file__).resolve().parents[2] / "examples/assets/games/medieval_village"
SKY = "table_mountain_1_puresky"

# Those with True bring their height map: buildings.py makes real relief of it
TEXTURES = {
    "rustic_stone_wall": True, "castle_wall_slates": True, "old_stone_wall": True, "clay_roof_tiles_03": True,
    "roof_slates_02": True, "ceramic_roof_01": True, "reed_roof_04": True, "cobblestone_floor_04": True,
    "mossy_cobblestone": True, "stacked_stone_wall": True, "white_rough_plaster": False, "worn_mossy_plasterwall": False,
    "yellow_plaster": False, "clay_plaster": False, "dark_wooden_planks": False, "weathered_planks": False,
    "wood_planks_grey": False, "wooden_gate": False, "bark_willow": False, "brown_mud_leaves_01": False,
    "stony_dirt_path": False, "leafy_grass": False, "sparse_grass": False, "rough_linen": False, "hessian_230": False,
}
MODELS = [
    "tree_small_02", "jacaranda_tree", "fir_sapling_medium", "island_tree_02", "searsia_lucida", "shrub_02", "fern_02",
    "nettle_plant", "weed_plant_02", "periwinkle_plant", "rock_moss_set_01", "rock_moss_set_02", "tree_stump_01",
    "wine_barrel_01", "wooden_barrels_01", "wooden_crate_01", "wooden_bucket_01", "wooden_bucket_02",
    "wicker_basket_01", "wooden_lantern_01", "spinning_wheel_01", "large_castle_door", "WoodenTable_01",
    "wooden_stool_01", "food_apple_01", "yellow_onion", "sweet_potato", "hatchet",
]

# The cut-out of these ones' leaves is a file of its own, that the glTF does not have
LEAVES = {
    "tree_small_02": "leaves_alpha", "jacaranda_tree": "leaves_alpha", "fir_sapling_medium": "twigs_alpha",
    "island_tree_02": "leaves_alpha", "searsia_lucida": "Alpha", "shrub_02": "Alpha", "fern_02": "Alpha",
    "nettle_plant": "Alpha", "weed_plant_02": "Alpha", "periwinkle_plant": "opacity",
}


def fetch(url):
    request = urllib.request.Request(url, headers={"User-Agent": "asset-fetch/1.0"})
    with urllib.request.urlopen(request, timeout=120) as answer:
        return answer.read()


def files_of(asset):
    return json.loads(fetch(f"https://api.polyhaven.com/files/{asset}"))


def save(job):
    source, path = job
    if path.exists() and path.stat().st_size == source["size"] and hashlib.md5(path.read_bytes()).hexdigest() == source["md5"]:
        return 0
    data = fetch(source["url"])
    if hashlib.md5(data).hexdigest() != source["md5"]:
        raise RuntimeError(f"{path.name}: the file does not match its checksum")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return len(data)


def texture_jobs(name, height):
    maps = files_of(name)
    kinds = {"diff": ("Diffuse", "jpg"), "normal": ("nor_gl", "jpg"), "arm": ("arm", "jpg")}
    if height:
        kinds["height"] = ("Displacement", "png")
    return [(maps[key]["2k"][kind], OUT / f"textures/{name}_{short}.{kind}") for short, (key, kind) in kinds.items()]


def model_jobs(name):
    maps = files_of(name)
    sizes = maps["gltf"]
    model = sizes["2k" if "2k" in sizes else sorted(sizes)[0]]["gltf"]
    folder = OUT / "source" / name
    jobs = [(model, folder / f"{name}.gltf")]
    for path, source in model["include"].items():
        target = (folder / path).resolve()
        if folder.resolve() not in target.parents:
            raise RuntimeError(f"{name}: a file outside its folder, {path}")
        jobs.append((source, target))
    if name in LEAVES:
        jobs.append((maps[LEAVES[name]]["2k"]["png"], folder / "alpha.png"))
    return jobs


def main():
    with ThreadPoolExecutor(12) as pool:
        lists = [pool.submit(texture_jobs, name, height) for name, height in TEXTURES.items()]
        lists += [pool.submit(model_jobs, name) for name in MODELS]
        jobs = [job for made in lists for job in made.result()]
        jobs.append((files_of(SKY)["hdri"]["4k"]["hdr"], OUT / "source/sky.hdr"))
        got = sum(pool.map(save, jobs))
    print(f"{len(jobs)} files, {got / 1e6:.0f} MB downloaded, in {OUT}")


if __name__ == "__main__":
    sys.exit(main())
