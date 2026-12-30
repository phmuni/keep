# Terrain and large worlds

Terrain, grass, levels of detail, impostors, occlusion culling. Part of the [documentation](README.md).

- [Terrain](#terrain)
- [Grass](#grass)
- [Levels of detail](#levels-of-detail)
- [Impostors](#impostors)
- [Far models](#far-models)
- [Occlusion culling](#occlusion-culling)

## Terrain

3D Object > Terrain makes the ground, and View > Terrain has the brushes, used by dragging in the view: **Sculpt** (Raise,
which Shift turns to lowering, Lower, Smooth, Flatten, and [Hole](#holes)), **Paint** (its layers), **Grass** ([below](#grass)) and **Scatter** (trees, rocks and prefabs,
over any surface, with Shift to remove them). The ground changed is the selected one, or the scene's. A stroke is one
undo step. In Properties, **Import heightmap** takes a
black and white picture (a 16-bit PNG is best) or a square .r16/.raw file. Up to four layers, each with a color, a texture,
a normal map, a size and a [walk cost](navigation.md#mud-roads-what-the-ground-costs) for agents; a place is a mix of them.

The heights and the paint are in a file of their own (`assets/terrains/*.terrain`), written when the scene is saved. The
ground is solid, the navigation map covers it, and the detail goes down with the distance. It is never turned or scaled:
only the position of its entity counts. It gets no lightmap (light probes light it), though a light bake sees it.

```cpp
engine.terrainHeight(x, z);   // the ground's height there, if there is any (Lua: engine.terrainHeight(x, z), or nil)
engine.terrainLayer(x, z);    // 1 to 4, the layer painted the most there, for footsteps; 0 for none (Lua: nil)
engine.editing().createTerrain("Ground", glm::vec3(0.0f), 512.0f, 120.0f, 513);  // size, lowest to highest, samples per side
engine.get<Terrain>(id).edit().importHeightmap(file);
engine.camera().setShadowDistance(200);  // how far the sun's shadows go, 80 by default (Lua: camera.setShadowDistance)
```

### Holes

View > Terrain > Sculpt > **Hole** opens the ground where you drag, for the way into a cave, a crypt or a well; **Fill
hole**, or Shift with Hole, closes it. Everything takes it as open: characters, objects, rays and the camera go through, the sun shines in, light
bakes see it, agents walk around it (or through it, down a stair), and grass and decals stop at its edge.
`engine.terrainHeight` and `engine.terrainLayer` have nothing to give inside.

- **What is under it is yours to build:** the ground is a surface, seen from above only. A cave needs its own floor, walls
  and ceiling, as models.
- **Its edge follows the terrain's samples,** so it is jagged, by one sample at most. Cover it with rocks, or with the
  model of the entrance. A terrain with more samples per side has a finer edge.
- **Grass** painted where a hole is dug goes away. Closing the hole does not bring it back; Ctrl+Z does.

**As the game runs,** a floor falls in, or a blast leaves a crater:

```lua
engine.digTerrain(place, 2)    -- a circle of 2 meters around it; true when it changed anything
engine.fillTerrain(place, 2)   -- closes what is open there
```

The characters and dynamic bodies there fall, the grass goes, and the navigation map follows in the next frames. Terrains side by side are dug across their seam. In C++ they are
`engine.digTerrain` and `engine.fillTerrain` too. Digging makes all of that terrain solid anew, once a frame however many
the holes: 3.4 ms for 512 quads a side on an M5.

- **For a passage that opens,** a hole dug in the editor under a slab is simpler: `slab:destroy()`, then `nav.rebuild`
  there. A save slot remembers the slab is gone.
- **A save slot does not have the holes dug in the game.** Keep that it fell in a field, and dig again:

```lua
saved = { fallen = false }

function onStart(self)
  if self.fallen then engine.digTerrain(self.position, 2) end
end
```

The example is `examples/assets/scenes/crypt.json`: a stair from a field down to a room, with a torch.

## Grass

3D Object > Grass, or View > Terrain > **Grass**, has a brush that grows blades over the terrain and over models. Drag in
the view: **Grow** adds tufts up to the brush's density, **Restyle** gives the ones already there the brush's height and
colors, and Shift takes them away. The brush has a radius, a density, the steepest slope it grows on, and the look: a
height, how much it varies, and the colors. A stroke is one undo step. Sculpting the terrain, or changing its size, takes
its grass along.

The tufts are in a file of their own (`assets/grass/*.grass`, 16 bytes a tuft), written when the scene is saved. One
that cannot be read is never lost: a save leaves it alone, or keeps it as `.bad` if you painted in its place (a
terrain's too). The entity only moves them: it is never turned or scaled. The rest is set for the whole of it, in
Properties or in a script:

| | Default | |
|---|---|---|
| `range` | 60 | how far from the camera the last blades are; what it costs goes with it |
| `wind` | 0.35 | how far the wind bends it: 0 none, 1 a storm |
| `windDirection` | 0 | where the wind blows to, in degrees: 0 is -z, 90 is +x |
| `bladeWidth` | 0.012 | at the root, in world units |
| `bends` | true | away from the characters and navigation agents that walk through it |

```lua
local grass = engine.find("Meadow").grass   -- C++: engine.find("Meadow").grass(), or engine.get<Grass>(id)
grass.wind = 0.9                            -- the storm begins
engine.setGrassDensity(0.5)                 -- C++: engine.graphics().setGrassDensity(0.5f)
```

It is lit by the sun and the lamps, and shadows fall on it. With the distance the blades thin out and sink into the ground,
so there is no line where it ends; giving the ground a color close to the grass's hides the rest. What is outside the view,
or completely behind an [occluder](#occlusion-culling), is not drawn.

**Grass density** is the player's option (`grassDensity`, 0 to 1), in the pause menu and the editor's Settings: with less,
the blades that stay are a little wider, and at 0 there is none, and no cost. A project sets its own with `"graphics":
{ "grassDensity": 0.5 }` in `project.json`.

On an M5 at 1440p, a field of 180 blades per square meter all around the camera costs about 0.25 ms a frame, 0.27 ms
with 100 lamps over it, and next to nothing behind a wall. The range is what costs the most: 0.46 ms at 80.

What it does not do: it casts no shadow, reflection probes do not see it, nothing collides with it, and hills do not hide it
(only models are occluders). Heights that a script changes during the game do not move it. To thin a place that is already
dense, erase it and grow it again.

`examples/assets/scenes/meadow.json` is a field with a path and a knight walking through it.

## Levels of detail

A mesh of 1000 triangles or more gets up to seven simplified versions when it loads (on the loading thread, with
[meshoptimizer](https://github.com/zeux/meshoptimizer), kept in the mesh cache so they are made once). Each level aims at
half the triangles of the one before, without straying further than its limit (from 0.03% of the mesh's size for the
first to 4% for the last), and is kept only if it saves a quarter or more. So a finely modeled house is drawn lighter
from a few steps away, with changes of millimeters. Parts are simplified one by one, so
materials, part colors and per-part shaders stay right, and each part's open border is held in place, so no crack opens
between parts that touch. A skinned model's levels use the same vertices, joints and weights, and the simplifier is told
where each vertex's joints are, so it does not collapse a limb into its neighbor. The levels' indices follow the original
ones in the same index buffer; the original (level 0) is what picking, physics, navigation and the bounds always use.

Every frame each model is given the coarsest level whose error (how far the simplified surface can lie from the original,
in model units, times the model's scale), seen from the camera, is under one pixel of the render target (so the render
scale counts). The camera's passes all use that level; a shadow map uses it or a coarser one, as detailed as its own pixels
can show; a probe's capture always draws full detail. A model goes to a
coarser level only when it is under 0.8 pixels, and to a finer one as soon as it is over one, so one at a boundary does not
change level every frame. Models at the same level are still drawn in one instanced call.

**Leaves** cannot be simplified: taking triangles from a cut-out picture opens holes in it. So where a part whose material is
cut out (`alphaMode` mask) is made of many separate cards, its levels draw fewer of them, and larger, down to about an
eighth: the crown stays as full with a fraction of the triangles. This needs nothing from the model but that its leaves are
separate pieces. A cut-out part in one piece (a net), and cards that all stand upright or face the same way (a fence), stay as they are.
`lod = false` keeps every leaf of a model.

```cpp
engine.graphics().setLodBias(2.0f);   // engine.graphics().lodBias(): scales the pixel; above 1 takes coarser levels sooner, 0 turns them off (0 to 8)
engine.get<Model>(id).lod = false;   // this model always draws at full detail (saved in scenes as "lod": false)
```

A surface whose shader moves its vertices (waves on a flat sheet) keeps them near, where the shape alone would not need
them.

**How many versions** a model gets is up to the game: Settings > Rendering > **LOD levels** in the editor, 0 (none) to 7
(the default). The slider saves it in `project.json` and gives the models already open theirs again. Fewer take less
memory and make each change larger, so they come in further away.

```json
"graphics": { "lodLevels": 4 }
```

```cpp
engine.graphics().setLodLevels(4);    // engine.graphics().lodLevels(); in Lua engine.setLodLevels(4), engine.lodLevels()
```

`engine.setLodBias` and `engine.lodBias` are in Lua too, and the player setting `lodBias` (0 to 4) is in the pause menu's
settings service. In the editor, a model's inspector shows its levels' triangle counts and the level it is drawn at, with
a "Level of detail" switch; Settings > Debug views > **Show LOD levels** colors every model by its level (white is full
detail, then blue to pink as they get simpler, purple an impostor, gray a model too small to have any), which is the way to
see them change, since the picture hardly does; Settings > Rendering has the LOD bias slider, and Settings > Performance and the stats overlay
(F5) show the triangles drawn per frame (`RenderStats::triangles`).

## Impostors

A detailed model that is small on the screen (under 96 pixels across, times the LOD bias) is drawn as a picture of itself
on one quad: two triangles, however detailed it is. The engine takes the pictures on its own the first time they are worth
having: 64 views of the model from its upper half sphere, in one texture (about 11 MB for each kind of model, shared by
every copy of it, at most 16 kinds at a time: those that save the most triangles, so a forest comes before the buckets
of a village). The shader blends the three views nearest to the camera's. The pictures hold
the surface (color, normal, depth), not the lit result, so the sun, point lights, shadows and fog work as on the model.

| `Model::impostor` | In scenes | |
|---|---|---|
| `Auto` (default) | | when the far models of its kind add up to 4000 triangles or more (a million when no material of theirs is cut out, as leaves are), and it has no lightmap |
| `Yes` | `"impostor": true` | always |
| `No` | `"impostor": false` | never |

Skinned models, see-through ones, and ones with a custom shader or a hidden part never are, nor those with the level of
detail off. Their shadows are still the mesh's. Long thin parts (antennas, wings edge-on) are what the pictures show worst:
say No for a model where it can be seen.

So in Auto it is mostly plants that get pictures: a crate or a barrel looks better in its simpler levels of detail, which
cost little. The change between a model and its picture takes half a second, except after a cut to another view.

How they change places is the player's **Impostor fade** (Settings > Rendering in the editor, `impostorFade` in the options):

| | |
|---|---|
| `"dither"` (default) | Each pixel shows one of the two, more and more of them the new one. The model is never seen twice over itself. A fine grain while it lasts, which TAA smooths |
| `"alpha"` | One blends over the other, which is drawn whole meanwhile. Smoother without TAA, and the slowest |
| `"none"` | At once |

The distance only starts the change, and time completes it: a camera that stops there does not leave a tree halfway. In
the village's forest, with many trees changing together, on an M5 at 1440p, dithering costs about 0.8 ms a frame and blending 1.3.

```cpp
engine.graphics().setImpostorFade(ImpostorFade::Alpha);  // engine.graphics().impostorFade(); in Lua engine.setImpostorFade("alpha")
```

No picture shows a model from below, so one whose underside is a good part of what the camera sees (a crate on a ledge
overhead) is drawn as itself.

```cpp
engine.graphics().setImpostors(false);                             // engine.graphics().impostors(): on by default (Lua too)
engine.get<Model>(id).impostor = ImpostorMode::No;
engine.camera().setViewDistance(800);                   // how far the camera sees, 100 by default (Lua: camera.setViewDistance)
```

## Far models

A far model is one simple model drawn instead of a whole group of them (a village, a castle) when the camera is far: one
draw, a tenth of the triangles, one texture painted with what their materials look like.

1. Put the group's models under one entity, and create 3D Object > Far Model in it.
2. Properties > Far Model > **Bake Far Model**, then save the scene. The panel says "Stale" when the models have changed
   since: press it again.

It stands for the static models under its parent; with no parent, for all the ones of its scene; or for those of a
streaming `area`, in which case it is also what is seen while that area is not loaded. The file is a .glb in
`assets/models/far`. What moves (a door, a person) is still drawn itself, see-through parts are left out, and near `distance`
(150) the two change places at once. Collision, clicks and the light bake are always the real models'.

## Occlusion culling

Models completely hidden behind large opaque ones (walls, floors, pillars) are not drawn in the camera's passes (the
SSAO depth prepass, the lit pass and the transparent pass). Each frame the CPU
rasterizes the front faces of nearby occluders into a small conservative depth image (`OcclusionBuffer`, 320 pixels along
its longer side, storing `1 / distance` minus half a pixel's slope, with a min-nearness mip pyramid) and tests every other
in-frustum model's world bounding box (widened by a pixel in every direction) against it. Everything is computed from the
current frame's transforms, so a camera cut never flashes missing geometry, and shadow passes and cubemap captures
still draw every caster so hidden objects cast visible shadows.

By default (`Model::occluder == OccluderMode::Auto`), opaque, unskinned, standard-shaded models with no physics body or a
static one that cover enough of the view act as occluders (up to 20,000 triangles per frame, nearest first). One of up to
2000 triangles does with its own shape. A more detailed one does with up to three boxes that fit within it, found when it
loads: a house, a rock or a tower hides what is behind it with nothing to prepare. The boxes are only used when the shape
is closed, seen from the sides and from above (a missing floor is fine): one that can be seen into, or through, hides
nothing. What is inside the model is always drawn, as it may show through a window, and so is all when the camera is inside
it. `OccluderMode::Always` includes moving models (such as a moving platform) and open detailed ones, with all their triangles, `Never`
excludes a model, and `Model::occludable = false` keeps a model drawn even when covered.

```cpp
engine.graphics().setOcclusionCulling(false);                  // engine.graphics().occlusionCulling(): on by default; also --no-occlusion on the CLI
engine.get<Model>(id).occluder = OccluderMode::Always; // saved in scenes as "occluder": "always" | "never"
engine.get<Model>(id).occludable = false;           // saved in scenes as "occludable": false
```

`engine.setOcclusionCulling` and `engine.occlusionCulling` are in Lua too, alongside the `occlusionCulling` player setting.
In the editor, a model's Material inspector has **Occluder** and **Occludable**, Settings > Rendering has **Occlusion
culling**, Settings > Debug views has **Show occlusion buffer** (draws the depth buffer in the corner of the Game view),
and Settings > Performance and F5 show how many models were hidden and the CPU time spent (`examples/assets/scenes/dungeon.json` is
an interior test scene of rooms and corridors with ~400 props).
