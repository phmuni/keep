#!/usr/bin/env python3
"""Makes the medieval village, a scene to see how much the engine can draw: downloads its scans (about 1 GB, once) and
builds its models, ground, grass and two scenes, by day and by night, in examples/assets/games/medieval_village/ (ignored
by git).

  python3 tools/medieval_village/make.py            # all of it: about a minute after the download
  python3 tools/medieval_village/make.py --layout   # only the ground and the scenes, from the models already made

Then: cd bin && ./engine scene ../examples/assets/games/medieval_village/scenes/village.json   (or village_night.json)
It needs Blender (https://www.blender.org) for its Python, numpy and simplification; BLENDER says where when not found.
"""
import argparse
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUT = HERE.parents[1] / "examples/assets/games/medieval_village"
# What each Blender makes, of about the same length each
MODELS = [
    ["plants", "oak", "ash"], ["plants", "yew", "oak_far", "ash_far"],
    ["plants", "shrub_a", "shrub_b", "shrub_c", "fir_a", "fir_b", "fir_far", "bush_a", "bush_b", "fern", "nettle", "weed", "flower_a", "flower_b"],
    ["props"], ["buildings", "church"], ["buildings", "inn", "town_b", "cottage_a", "well", "stall_a", "stall_b", "cart"],
    ["buildings", "hall", "town_c", "cottage_b", "haystack", "fence_a", "fence_b", "sacks"],
    ["buildings", "town_a", "town_d", "cottage_c", "smithy", "firewood", "lamp_post", "bracket"],
    ["buildings", "town_e", "manor", "cottage_d", "barn", "low_wall_a", "low_wall_b"],
]


def blender():
    chosen = os.environ.get("BLENDER")
    if chosen:
        return chosen if Path(chosen).is_file() else sys.exit(f"BLENDER is not a program: {chosen}")
    for place in (shutil.which("blender"), "/Applications/Blender.app/Contents/MacOS/Blender"):
        if place and Path(place).is_file():
            return place
    sys.exit("Blender was not found: install it, or say where it is in the BLENDER environment variable")


def run(task):
    # Its Python may not write beside the scripts, nor inside Blender's own folder
    done = subprocess.run([blender(), "-b", "--factory-startup", "--python-use-system-env", "--python-exit-code", "1", "-P", __file__, "--", *task],
                          capture_output=True, text=True, env={**os.environ, "PYTHONDONTWRITEBYTECODE": "1"})
    if done.returncode:
        raise RuntimeError(f"{' '.join(task)} failed:\n{(done.stdout + done.stderr)[-3000:]}")
    print("\n".join(line for line in done.stdout.splitlines() if "triangles" in line or "buildings," in line), flush=True)


def inside(task, *names):
    """In Blender"""
    sys.path.insert(0, str(HERE))
    import buildings
    import plants
    import village
    if task == "plants":
        plants.make(names)
    elif task == "buildings":
        buildings.make(names)
    elif task == "props":
        buildings.window_glow()
        village.sky()
        village.props()
    else:
        village.make()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--layout", action="store_true", help="only the ground and the scenes")
    options = parser.parse_args()
    blender()  # before the long download
    if not options.layout:
        subprocess.run([sys.executable, str(HERE / "download.py")], check=True)
        with ThreadPoolExecutor(min(5, os.cpu_count() or 1)) as pool:
            list(pool.map(run, MODELS))
    elif not (OUT / "spots/sun.txt").exists() or not (OUT / "spots/church.json").exists():
        sys.exit("The models are not made yet: run it without --layout first")
    run(["layout"])


if __name__ == "__main__":
    if "--" in sys.argv and "bpy" in sys.modules:
        inside(*sys.argv[sys.argv.index("--") + 1:])
    else:
        main()
