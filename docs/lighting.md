# Lighting and atmosphere

Sky, fog, baked light, ambient occlusion, reflections, exposure and color grading. Part of the [documentation](README.md).

- [Skybox](#skybox)
- [Ambient occlusion](#ambient-occlusion)
- [Screen-space reflections and refraction](#screen-space-reflections-and-refraction)
- [Volumetric fog](#volumetric-fog)
- [Exposure and color grading](#exposure-and-color-grading)

## Skybox

A `Skybox` component draws an equirectangular panorama (360 by 180 degrees, twice as wide as tall, the usual format of HDRI sites) behind everything. The first one in the scene is drawn, from any entity:

```cpp
engine.entities().create("Sky").withSkybox("../assets/textures/skybox/space.png", 1.0f /* intensity */, 0.0f /* rotation, degrees */).build();
```

```json
{ "name": "Sky", "components": { "Skybox": { "path": "../assets/textures/skybox/space.png", "intensity": 1.0 } } }
```

Its `color` (black by default) is what the image is cleared to, the sky color: with no `path` a plain sky, and with one the panorama draws over it. `engine.graphics().setSkyColor({0.5f, 0.7f, 1.0f})` (`engine.setSkyColor(vec3(0.5, 0.7, 1))` in Lua) sets it on the first Skybox, adding an entity named "Sky" with one when the scene has none; the Properties panel edits it, and scene files keep it: `{ "name": "Sky", "components": { "Skybox": { "color": [0.53, 0.72, 0.95] } } }`.

The same component holds the scene's fog and ambient light (a scene without them loads as before):

```cpp
Fog fog;
fog.enabled = true;                  // blends lit things toward the fog color with distance from the camera
fog.mode = FogMode::Linear;          // clear up to `start`, solid from `finish`; or Exponential, with `density`
fog.start = 20.0f; fog.finish = 90.0f;
engine.graphics().setFog(fog);                  // fog.matchSky (the default) uses the sky color, so far things fade into the sky
engine.graphics().setAmbient({0.5f, 0.6f, 0.8f}, 0.3f); // light added to everything lit (lights have no ambient of their own)
```

```lua
engine.setFog({ start = 20, finish = 90 })          -- only the fields given change; color = vec3(...) picks a color
engine.setFog({ mode = "exponential", density = 0.02 })
engine.setFog(false)
engine.setAmbient(vec3(0.5, 0.6, 0.8), 0.3)
```

```json
{ "name": "Sky", "components": { "Skybox": { "color": [0.53, 0.72, 0.95], "fog": { "enabled": true, "start": 20, "finish": 90 }, "ambientColor": [0.5, 0.6, 0.8], "ambientIntensity": 0.3 } } }
```

The fog is in the lit shader behind one branch (nothing to pay while it is off), the sky itself is not fogged,
and particles fade out with distance instead of mixing toward the fog color, as they are drawn after tone mapping
(those that are `lit` or `glow` are drawn before it, and mix).
Ambient is a scene-wide term (lights have none of their own; older scene files are converted when loaded); 0, the default, adds nothing. The Skybox panel in the
editor edits all of it.

The sky also lights the scene (image-based lighting): objects get diffuse light and reflections from the panorama, so
a metal sphere shows the sky it stands under. From the image the engine makes, once and again only when the image
changes, a 32-per-face diffuse irradiance cube, a GGX pre-filtered specular cube
map (128, 5 roughness levels) and a BRDF table; `rotation` and `intensity` turn and scale the lighting without
making them again. A `.hdr` panorama keeps its range (a very bright sun lights and reflects as bright as it is). A sky
with only a `color` lights evenly with that color, and the default black sky adds nothing. `environmentIntensity`
(1 by default, `engine.setEnvironmentIntensity(x)`) scales it; 0 turns it off.

The panorama image goes through the same texture cache and streaming as model textures. Its center column is straight ahead (-Z); `intensity` above 1 lets bright stars reach the bloom. [`tools/generateSpaceSkybox.c`](../tools/generateSpaceSkybox.c) generated the space panorama used by Space Aliens.

### Cubemaps

Also known as reflection probes (the component's name until December 2026: scenes saved with it still load). Indoors
the sky should not light things: add a **Cubemap** component (Add Entity or Add Component in the
editor) to an entity in the room. It is a static capture of what is around its position, lit as the game lights it
(the sun's and the lights' shadows, the sky, transparent surfaces; no ambient occlusion, particles or other probes:
first bounce only), turned into pre-filtered reflections and spherical-harmonics diffuse light the same way as the sky.
Things whose bounds overlap its box (`size`, centered on the entity, aligned to the world axes; make it reach a little
past the walls) are lit by it instead of the sky, fading in over `blendDistance` from the box's faces; up to 4 probes
light one thing (smallest box first) and the sky fills what their weights leave. `boxProjection` corrects reflections
for the box so walls appear where they are; `intensity` scales the probe (the Skybox's `environmentIntensity` scales the
sky's light, which a capture already contains). `resolution` (64, 128 or 256) is the capture's face size; the stored
reflections are always 128 across.

Probes are static: captured when their scene loads (or read from the file below), again only on request. The editor's
Lighting > Bake Cubemaps (or Bake in the probe's section) writes `assets/probes/<scene file name>/<entity
name>.probe` (about 0.8 MB each) and sets `bakedPath`; save the scene to keep it. The file carries a hash of the
probe's position, size and resolution, and the inspector says "Stale" when it no longer matches. A missing, unreadable
or other-version file is logged and the probe captured at load instead. From code: `engine.bakeCubemaps()`,
`entity:bakeCubemap()`, `entity:refreshCubemap()` (memory only, for when the room changed),
`entity:isCubemapStale()`; C++ has the same names, on `Engine` and `GameEntity`. Probes belong to their scene: unloading it removes
them. Not baked while the editor is testing (Play).

### Baked lighting: lightmaps and light probes

The engine works out light in two places: as the game runs, and once, in the editor (a **bake**). A bake brings the
light that bounces off the walls, so a room lit by one torch is not black where the torch does not reach, and can take
whole lights off the frame. Each light says how much of it is baked (Light section, or `light.mode` in Lua):

| Mode | Direct light and shadows | Bounced light | For |
|---|---|---|---|
| **Realtime** (default) | real time | none | what moves, or goes on and off: a lantern in hand, an explosion |
| **Mixed** | real time | baked | the sun, the torches: they may flicker or go out |
| **Baked** | baked | baked | the many small lights that never change: they cost nothing in the frame |

What moves casts no shadow from a baked light, and baked lights give no highlights. Until a bake, a light of any mode
looks like a real-time one.

1. Only what never moves blocks and bounces the light, and the engine finds it by itself: every model with no script,
   animation, moving body... on it or on what it hangs from. Where it guesses wrong, as with a door that a lever's script
   opens, set **Static** in the Model section to No (or Yes).
2. Set the lights to **Mixed** or **Baked**: Lighting > **Suggest Light Modes** lists the mode each would do best with
   and why, to change or untick before **Apply**; or one by one, several selected at once, or all (Lighting > Set All
   Lights to). It suggests Realtime for what a script, an animation or a body may move, Baked for small still lights
   with no shadows inside a Light Probe Volume, and Mixed for the rest. The window that a bake opens when every light is
   Realtime leads there too, and back to the bake. It does not see what a script elsewhere does to
   a light.
3. Add a **Lightmap** (Add Entity > Effects), one per scene: the static models get a texture of the light on them. It sets
   the texels per unit, the light paths per texel (more is smoother and slower) and the bounces; a model's "Lightmap
   scale" gives it more or fewer texels, and 0 leaves it out. Without a Lightmap, baked lights shine in real time.
   Plants (models mostly of cut-out leaves) take no part of it, and are lit by the probes: put a Light Probe Volume where
   they are.
4. Add a **Light Probe Volume** around each room (Add Entity > Effects; "Cubemap + Light Probes" makes one entity with
   both, the cubemap for the reflections): a grid of points, `spacing` apart, that remember the light reaching them, for
   what moves and for the models with no lightmap. It takes the place of the sky's and the cubemaps' diffuse light inside
   its box, fading in over `blendDistance` from its faces; where volumes overlap the smallest wins. The 8 nearest the
   camera are used.
5. Lighting > **Bake Lighting** (Bake All also bakes the cubemaps afterwards), then save the scene. When the scene has
   nowhere to keep the light (no Lightmap nor Light Probe Volume, or Baked lights and no Lightmap), every light is
   Realtime or no model is static, a window says so first and can add the Lightmap or set the lights. Then one
   shows how far the bake is and about how long is left, and can cancel it: the editor goes on working meanwhile. The
   menu bar says when it is done. The files go to
   `assets/lighting/<scene file name>/<entity name>.lightmap` and `.lightprobes`.

A bake also remembers where the mixed lights' shadows fall on the lightmapped models, and uses it past the distance of the
real-time shadows or when a light gets none (up to 4 mixed lights over the same spot).

A light can **flicker** (Light section, or `light.flicker` in Lua): `torch` trembles like a flame, `pulse` goes up and
down, `faulty` has fits of going off and on, and `script` leaves it to the game, through `light.dimmer` (0 is off, 1 as it
is). Choose it before the bake: the bake keeps the light of those that flicker apart, so that what they bounce on the
walls, and all of a Baked light's, follows them. To put out a torch, with its bounce:

```lua
self.light.dimmer = 0 -- not intensity, which the baked light does not follow
```

Up to 32 lights flicker in a bake. On a lightmap any 4 can overlap over the same spot, and a light probe volume has the 4
that light it most; of the others what is baked stays steady. Each adds to the size of the files, and a light that is
moved or destroyed takes its flickering part with it.

A lightmap has up to 8 pages of 2048 x 2048. A scene that needs more gets fewer texels per unit than it asks for, and
the end of the bake says how many. The time goes with the texels and the samples: for a look at a large scene bake with
32 samples first. A scene can also be split into areas, each a scene with a lightmap of its own (up to 8 open at a time).

It is never redone by itself: the Lightmap's and the volume's sections say "Stale" when a static model, a light, the sky
or their own settings changed, and Clear Lighting goes back to all real time. A model that moved loses its lightmap
until the next bake. Textures count by their average color, and cut-out (alpha) textures block light as if solid. A
model that gets no lightmap blocks light in a simpler shape, up to 0.05 units off. From
code: `engine.bakeLighting()`, `engine.clearLighting()`, `engine.isLightingStale(entity)`; not while the editor is
testing.

## Shadow quality

How detailed the shadows of the sun and of the lamps are is the player's: `engine.setShadowQuality("low")`, `"medium"`
(the default) or `"high"`, `engine.graphics().setShadowQuality(ShadowQuality::Low)` in C++, `shadowQuality` in the
Options, `"graphics": { "shadowQuality": "low" }` in `project.json`.

| | Sun, each of 3 maps | Lamp, each of 6 faces | Video memory, with lamps |
| --- | --- | --- | --- |
| Low | 1024 x 1024 | 256 x 256 | 22 MB |
| Medium | 2048 x 2048 | 512 x 512 | 89 MB |
| High | 4096 x 4096 | 1024 x 1024 | 354 MB |

Up to 16 lamps cast shadows at a time, the most important to the view; the others light without them. The memory above is
for up to eight: with more the lamps' part doubles. Once something moves in the sun, or near a lamp, its maps take as
much again, until another scene replaces this one.

However far toward the sun something stands, as a mountain with the sun low, its shadow reaches what the camera sees (on a
GPU without depth clamping, from up to about 500 m).

While the game plays, the lamps' shadows are made little by little where nobody can tell: slots left over go to the lamps
near the camera and out of view, so their shadows are ready when it turns to them, and a lamp already seen without a
shadow stays so for the few frames it takes to make one.

The maps are kept from frame to frame, so that walking costs about as much as standing still. The sun's lie on a grid
that does not move with the camera: walking or turning, only the tiles that come into view are drawn. What moves (a
character, a door) is drawn each frame over a copy of the tiles it is in, and the scenery around it is not. For a lamp
it is the same, by the faces of its cube. While the camera zooms (its field
of view changes) the sun's maps go on being used as long as they cover what is seen, and finer ones are made over the
next frames. The maps of the view it zoomed in from are kept meanwhile, as they should be, so aiming and coming back,
gradually or at once, as with a sniper's scope, costs no long frame. The first zoom takes the memory for them: 8 MB
at Low, 30 MB at Medium and 122 MB at High, until another scene replaces this one. A cut to a view wider than any before it, or to
another place, still draws the maps whole in that frame. Lamps that come into view as it zooms out at once get their
shadows one a frame.

The sun can turn, for a day that goes by. Up to about a degree a second (a day of six minutes) its shadows follow at a
small and even cost: one map at a time is drawn again, a part of it each frame, in one kept to spare, and is seen when it
is whole. The shadows are a few frames behind the light, which shows only as very small steps in long shadows. Faster
than that, all the maps are drawn each frame.

Models are as detailed as a map's pixels can show, and when only that changes they wait their
turn, a few tiles and one face a frame. What is small and there is a lot of (cups, nails, pebbles) can be left out of
the shadows, which makes them cheaper: **Cast shadows** in the Model section, `entity:setCastShadows(false)`, or
`"castShadows": false` in a scene. Baked light does not go by it.

## Ambient occlusion

Screen-space ambient occlusion is **on by default**: it darkens the *ambient and indirect* light (the Skybox's
ambient and the sky's lighting) where geometry shuts a point in, so objects get contact shadows where they meet the
floor and creases get dark. Direct lights, emission, unlit materials, transparent surfaces and particles are not
affected, and with it off the image is exactly what it was.

Each frame the opaque geometry is drawn once into a depth texture of its own (a prepass with the
lit shaders cut short, so `vertex()` displacement, skinning, instancing, alpha mask and custom-shader `discard` all match
what is lit). The AO is computed from it with a hemisphere kernel (normals rebuilt from the depth, a 4x4 rotation noise,
a range check) and blurred without crossing edges; the lit shader brings it to the render size, comparing depths. By
default all of it, the depth texture included, is at half the render size (the depth is whole while screen-space
reflections or refraction read it too): on a tile-based GPU, passes of the full size cost the most. Because the
prepass is single-sample and separate, SSAO does not depend on how the scene target is antialiased.

| Setting | Default | Meaning |
| --- | --- | --- |
| `radius` | 0.5 | how far (world units, 0.05 to 10) geometry can shade a point |
| `intensity` | 1 | the AO's power (0 to 4); 0 turns it off |
| `quality` | `"medium"` | `"low"`, `"medium"` or `"high"`: 8, 16 or 32 samples |
| `method` | `"ssao"` | `"ssao"` or `"gtao"`, below |
| `halfResolution` | `true` | compute at half the render size (about 1.4 ms instead of 4 at 3024x1834 on an M5) |

```cpp
engine.graphics().setSsao(false);                       // engine.graphics().ssao()
SsaoSettings ssao = engine.graphics().ssaoSettings();
ssao.radius = 1.0f;
ssao.quality = SsaoQuality::High;
engine.graphics().setSsaoSettings(ssao);                // clamped to the limits above
```

```lua
engine.setSsao(false)                        -- engine.ssao()
engine.setSsaoSettings { radius = 1, quality = "high" }  -- only the fields given change; engine.ssaoSettings()
```

There are two ways to compute it, for about the same time (with the same prepass, blur and settings). **SSAO** counts how
many points around are behind something. **GTAO** (ground-truth AO, [`gtao.frag`](../assets/shaders/gtao.frag)) looks along a
few directions for how high the geometry rises on either side and integrates what is left of the sky between; it is
closer to how light really gets into corners, with no dark halos around things.

`radius` and `intensity` belong to the level: they are the `ssaoRadius` and `ssaoIntensity` of the scene's `Skybox`
component, saved in the scene file (and edited in its inspector), and `setSsaoSettings` writes them there. Whether AO is
on, and its quality, are the player's: `project.json` sets the game's defaults, `"graphics": { "ssao": true,
"ssaoQuality": "medium", "ssaoMethod": "gtao" }` (all optional), and the pause menu's Options has an **Ambient occlusion** Off / Low /
Medium / High selector, kept in the save data (`engine.ssao`, `engine.ssaoQuality`, `engine.ssaoMethod`), which wins over the project's. In
the editor, Settings > Interface has the same controls plus **Show AO only**, to tune the radius and intensity.

## Screen-space reflections and refraction

Screen-space reflections (SSR) are **off by default**: when turned on, glossy opaque surfaces (wet stone, polished
metal, puddles) and transparent surfaces (water, glass) reflect what is currently on the screen — including moving
characters, pillars, and torches — instead of only the sky and the baked cubemaps. Where a reflection ray
misses or leaves the screen, the surface falls back smoothly to the probes and sky. With SSR off and no material using
refraction, no extra pass or texture is allocated and the rendered image is identical.

**Opaque surfaces.** When SSR is on, the shared depth prepass (`DepthPrepass`) attaches an `RGBA16F` surface buffer
holding octahedral-encoded view-space normals, roughness, and a lit-surface mask. Before the lit passes run,
[`ssr.frag`](../assets/shaders/ssr.frag) marches each glossy pixel's reflection ray in screen space (perspective-correct
linear depth, 5 binary refinement steps) and samples the previous frame's resolved HDR color (or TAA's gathered
picture) reprojected by the camera's motion. Each surface then takes the
reflections traced at its own depth, over a wider blur the rougher it is (`screenReflection` in
[`surface.frag`](../assets/shaders/surface.frag)). The prepass is only as large as what reads it: half the render size
in each direction, unless water or glass that reflects or refracts is in view or a `halfResolution` is off. In the lit
shader (`environmentLight`), the SSR radiance replaces the probe reflection by its confidence, so Fresnel, the BRDF
table, roughness, and specular occlusion all still apply.

A ray that passes behind something near (a lamp post before a wall) cannot see what it meets there, as the screen does
not have it: the closest visible place of what is farther stands for it, so the near thing leaves no outline of sky in
the reflection.

**Transparent surfaces (water and glass).** Because transparent surfaces are not in the opaque prepass, a frame that
draws at least one transparent part needing SSR or refraction copies the HDR scene color (after opaque, sky, and
decals, resolving MSAA) into a single-sample `RGBA16F` texture (`PROFILE_GPU("opaque copy")`). Transparent draws then
use a dedicated `#define TRANSPARENT_SSR` shader variant that traces reflections inline (as many places as `quality` says + 5 binary steps)
against the opaque prepass depth and samples this frame's opaque copy directly. A material can opt out with
`entity:setScreenReflections(false)` (`Material::screenReflections`, default `true`) or `#pragma noscreenreflections`
in a custom shader; if no transparent part needs SSR or refraction, no opaque copy is made.

**Mirrors.** An opaque material with the standard shader and a roughness of 0.15 or less (a puddle, polished metal;
`Material::isMirror`) does not read the smaller picture: each of its pixels traces its own reflection, in the last
frame's color, so outlines are sharp and the edges of a puddle are not left to the sky. It costs by how much of the
screen mirrors cover: on an M5 at 2560x1440, 0.3 ms for a square with puddles and 1.2 ms for one that fills a good part
of the view.

**Refraction.** Refraction is a material property (`entity:setRefraction(strength)`, `0..1`, default `0`, or
`s.refraction` in a custom `surface()` shader) and works whether SSR is on or off. When `refraction > 0`, the
transparent fragment offsets its screen UV by its view-space normal scaled by `refraction` and the depth to the opaque
surface behind it, falling back to no offset if the offset lands on an object in front of the surface. It composes the
refracted background itself while keeping specular reflections at full strength (not faded by alpha). The example
shaders [`water.glsl`](../examples/assets/shaders/examples/water.glsl) and
[`glass.glsl`](../examples/assets/shaders/examples/glass.glsl) demonstrate both refraction and transparent SSR.

**Soft edge.** Water that meets what stands in it in a line looks like a sheet of paper. `entity:setSoftEdge(meters)`
(material file and scene: `softEdge`; Inspector: **Soft edge**) lets what is less than that far under a transparent surface
show, more the shallower it is, while its reflections go only at the very edge. The material has to blend (`"alpha":
"blend"`). It works with refraction and without. Smooth water (roughness 0.15 or less, the standard shader, no refraction)
reflects the last frame, as mirrors do, so it needs no copy of the picture: on an M5 at 2560x1440 the puddles of a village
square cost the same as opaque ones.

| Setting | Default | Meaning |
| --- | --- | --- |
| `quality` | `"medium"` | `"low"`, `"medium"` or `"high"`: a ray looks at 64, 128 or 256 places along the height of the screen (and at most), so on a 1440p one a post of 22, 11 or 6 pixels is not jumped over |
| `maxDistance` | 100 | world units a reflection ray travels (1 to 200) |
| `thickness` | 0.3 | how thick everything is taken to be, in world units (0.01 to 5), as the screen does not tell. Too much stretches the reflections of thin things (a lantern, a branch): 0.1 suits them; too little leaves gaps in those of thick ones |
| `maxRoughness` | 0.5 | rougher surfaces get no SSR (full strength up to 0.6 of this, faded to 0 at it; 0 to 1) |
| `intensity` | 1 | how much SSR replaces probes on a hit (0 to 1) |
| `halfResolution` | `true` | trace at half the render size; each surface takes those at its own depth (mirrors trace their own, see above) |

```cpp
engine.graphics().setSsr(true);                          // engine.graphics().ssr()
SsrSettings ssr = engine.graphics().ssrSettings();
ssr.quality = SsrQuality::High;
ssr.maxDistance = 40.0f;
engine.graphics().setSsrSettings(ssr);                   // clamped to the limits above; NaN returns to default
pane.setRefraction(0.2f);                     // 0..1 on transparent materials
pane.setScreenReflections(false);             // opt a transparent part out of SSR
```

```lua
engine.setSsr(true)                           -- engine.ssr()
engine.setSsrSettings { quality = "high", maxDistance = 40 } -- only the fields given change; engine.ssrSettings()
pane:setRefraction(0.2)
pane:setScreenReflections(false)
```

The scene's `Skybox` component stores whether the scene wants SSR (`ssrEnabled`, off by default) and its `maxDistance`,
`thickness`, `maxRoughness` and `intensity` (saved in the scene JSON under `Skybox.ssr`); `setSsrSettings` writes those
into the scene's Skybox when there is one. `quality` and `halfResolution` are the player's, the same in every scene: the
player settings `"ssrQuality"` and `"ssrHalfResolution"` (`engine.ssrQuality` and `engine.ssrHalfResolution` in save
data), with the game's defaults in `project.json`, `"graphics": { "ssrQuality": "medium", "ssrHalfResolution": true }`.
The player setting `"ssr"` (`engine.ssr` in save data, on by default) only permits SSR: SSR is active when **the scene's
Skybox wants it AND the player setting allows it** (a scene without a Skybox has no SSR). `engine.setSsr` changes only
the player flag and never modifies the scene's Skybox; `engine.ssrActive()` returns the effective state.

In the editor, the Skybox (its section, or the Environment panel) turns **Screen-space reflections** on for the scene
and has its parameters, Settings > Rendering has the player's settings too, the Material inspector exposes **Screen
reflections** and **Refraction**, and Debug views has **Show SSR** to inspect the raw reflected radiance times
confidence.

With SSR off and no refracting transparent material, the extra cost is 0 ms. A custom shader whose every pixel refracts
says so with `#pragma refracts`, which is cheaper with MSAA (see [materials.md](materials.md#custom-surface-shaders)).

**Limits (out of scope):**
- Transparent refraction samples the opaque copy, so transparent surfaces behind a refracting one are not seen through
  it; transparent surfaces also do not reflect or refract other transparent surfaces or particles.
- No planar reflections, caustics, underwater fog, or chromatic dispersion; probes and the sky cover off-screen rays.
- No hierarchical depth (Hi-Z) tracing, standalone temporal SSR accumulation, or per-object motion vectors for moving
  reflectors (TAA smooths the interleaved-gradient-noise jitter when enabled; moving objects may lag one frame in
  opaque reflections).
- No dynamic reflection probes or ray tracing.

## Volumetric fog

Fog that the lights show in: shafts of sunlight, cones around lamps, with the shadows of both. It is another thing than
the Skybox's **Fog**, which only fades what is far into a color and costs nothing; a scene may have both. It is **off
until a scene turns it on**, in its Skybox (the editor's Skybox inspector, or the Environment's) or in code:

```cpp
VolumetricFog fog = engine.graphics().volumetricFog();
fog.enabled = true;
fog.density = 0.03f;
engine.graphics().setVolumetricFog(fog);                // kept in the scene file
```

```lua
engine.setVolumetricFog { density = 0.03 }   -- only the fields given change, and it is turned on; false turns it off
```

| Field | Default | Meaning |
| --- | --- | --- |
| `density` | 0.02 | per world unit; the default hides most of what is 100 away |
| `color` | white | how much of each color of the light it scatters |
| `height`, `falloff` | 0, 0.1 | up to that height in the world it is that dense, and above it thins out, that fast per unit (0: not at all) |
| `anisotropy` | 0.5 | how much brighter it is looking toward the light (0 to 0.95) |
| `distance` | 120 | how far from the camera it is drawn |
| `ambient` | 1 | how much of the scene's ambient and sky light it takes |

How finely it is drawn, or not at all, is the player's: `engine.setVolumetricFogQuality` (`"off"`, `"low"`, `"medium"`,
the default, or `"high"`), `"graphics": { "volumetricFog": "low" }` in `project.json`, the pause menu's Options, kept in the
save data as `engine.volumetricFog`. For each pixel of a picture a third of the size (half on `"high"`) the ray to
what is seen there is walked in 16, 28 or 48 steps, each adding the light that reaches it; the picture is then blurred,
keeping to edges, and blended over the scene ([`volumetricFog.cpp`](../src/rendering/volumetricFog.cpp)). In a village
with the sun and 60 lanterns it costs about 2 ms a frame at 2560x1440 on an M5. Each lamp whose light reaches the air in
view adds to that, so a scene with hundreds of them pays much more.

Limits: baked lights do not show in it (their light is not there at run time); see-through surfaces are fogged as what is
behind them is; areas cannot have their own; and reflections do not have it.

## Exposure and color grading

How the light of a scene becomes a picture. Both are kept in its Skybox (the editor's Skybox inspector, or the
Environment's), and an [area](scenes.md) may have its own, which come in over its border as its fog does. A scene that sets
neither looks as it did without them, and pays nothing.

```lua
engine.setExposure { automatic = true, maximum = 3 }             -- only the fields given change; false puts it all back
engine.setColorGrading { saturation = 0.7, temperature = -0.3, shadows = vec3(0.85, 0.95, 1.2) }
```

```cpp
Exposure exposure = engine.graphics().exposure();
exposure.automatic = true;
engine.graphics().setExposure(exposure);
```

**Exposure** is how bright the light is shown, in stops: 1 more is twice as bright, 1 less half. Automatic, it follows what
is seen as eyes do: a dark cave slowly brightens, and coming out of it the day dazzles for a moment. After a cut (another
scene, another camera, a teleport of the player) it is right at once. The border of an area with a `blendDistance` of 0
changes the settings at once, as it does the fog; the eyes still take their time where the exposure is automatic, but a
place with a fixed one shows it from the first frame.

| Field | Default | Meaning |
| --- | --- | --- |
| `automatic` | false | follow what is seen |
| `compensation` | 0 | stops added always, automatic or not |
| `minimum`, `maximum` | -2, 2 | the most it darkens a bright place and brightens a dark one, in stops. A low `maximum` keeps a crypt dark |
| `toBright`, `toDark` | 3, 1 | how fast it gets used to more light and to less, per second |

**Color grading** changes the colors of the finished picture: the scene, its bloom and its particles, not the UI.

| Field | Default | Meaning |
| --- | --- | --- |
| `saturation` | 1 | 0 is black and white |
| `contrast` | 1 | around the middle gray |
| `temperature` | 0 | -1 cold (blue) to 1 warm (orange) |
| `tint` | 0 | -1 green to 1 magenta |
| `shadows`, `midtones`, `highlights` | white | what the dark, the middle and the bright parts are multiplied by |
| `vignette` | 0 | how far the corners go to `vignetteColor`: 1 all the way, and half of it in the middle of an edge |
| `vignetteColor` | black | |

A **screen effect** is for what happens to the player: little health, a death, a poison. It has the fields of the color
grading and is done over the scene's and the areas', not in their place, so it shows everywhere and what they set stays as
it was. The UI does not change. Each has a name, and all that there are show together, so the script of the poison and the
one of the health need not know of each other.

```lua
engine.setScreenEffect("hurt", { saturation = 0.3, time = 0.5 })
engine.setScreenEffect("poison", { vignette = 0.6, vignetteColor = vec3(0, 0.4, 0), time = 1 })
engine.setScreenEffect("poison", { time = 1 })   -- away, in a second; false takes it away at once
```

```cpp
ColorGrading hurt;
hurt.saturation = 0.3f;
engine.graphics().setScreenEffect("hurt", hurt, 0.5f);
```

The table is all of that effect: a field left out changes nothing. Together, saturation, contrast and the colors of the
parts are multiplied, temperature and tint are added, and vignettes add up, their colors
mixed by how strong each is. `time` is in real seconds, so a
slow motion does not hold it, but a paused game does, and so does a teleport while its area loads. A script may set one
every frame: asked again for what is already coming in, it goes on. The editor does not show them while a scene is edited.
Another scene in place of the open ones ends them all, and they are not kept in the scene file or in a save.

The automatic exposure is found on the GPU ([`exposure.comp`](../assets/shaders/exposure.comp)): a histogram of the
picture, of which the darkest and the brightest tenth are left out, so a lamp in a corner does not darken the room; what
is black has no say. The average of the rest goes to the middle gray, within the limits. What blooms is what is bright as
it is shown, so the same lamp glows more in the dark.

[`area_look.json`](../examples/assets/scenes/area_look.json) has a dark cave, a sunny field and a marsh, each with its own
(`cd bin && ./engine scene ../examples/assets/scenes/area_look.json`).

Limits: trails, and particles that are neither `lit` nor `glow`, keep their brightness whatever the exposure, as their
colors are the screen's (the grading does change them); an area's settings replace the scene's, so what a script sets with
`engine.setColorGrading` does not show inside an area with a grading of its own (a screen effect does); there are no lookup tables (LUT).
