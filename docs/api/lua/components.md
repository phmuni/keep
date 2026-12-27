<!-- Written by tools/generate_api_docs.py from templates/common/lua/types/engine.lua: edit the comments there, not this file. -->

# Components

### Transform

An entity's position, rotation (degrees) and scale.

| Field | Type | |
| --- | --- | --- |
| `position` | `vec3` |  |
| `rotation` | `vec3` |  |
| `scale` | `vec3` |  |

### Light

A light component. It is placed and aimed by its entity: a spot light on a child entity (a headlight, a torch) turns with its parent.

| Field | Type | |
| --- | --- | --- |
| `color` | `vec3` |  |
| `intensity` | `number` |  |
| `range` | `number` | How far a point or spot light reaches, in world units: it falls off like the inverse square of the distance and is exactly 0 at the range |
| `mode` | `"realtime"\|"mixed"\|"baked"` | What engine.bakeLighting does with it: "mixed" bakes the light it bounces off static models (its direct light stays real time), "baked" all of it (the scene needs a Lightmap) |
| `flicker` | `"none"\|"torch"\|"pulse"\|"faulty"\|"script"` | How its brightness changes by itself; "script": the game changes it, through `dimmer`. What a mixed or baked light bounced follows, when it was baked with any of these but "none" |
| `flickerSpeed` | `number` | 1 is the normal speed |
| `flickerAmount` | `number` | How much of the light the flicker takes away at most, from 0 to 1 |
| `dimmer` | `number` | Times the intensity: 0 is off, 1 (the default) as it is. Change this one, not `intensity`, to put out a light whose bounce is baked |

### Grass

The grass of an entity (`entity.grass`), painted in the editor (View > Terrain, the Grass tab).

| Field | Type | |
| --- | --- | --- |
| `range` | `number` | How far from the camera the last of it is, in world units (default 60); what it costs goes with it |
| `wind` | `number` | How far the wind bends it: 0 none, 1 a storm (default 0.35) |
| `windDirection` | `number` | Where the wind blows to, in degrees about the vertical: 0 is -z, 90 is +x |
| `bladeWidth` | `number` | Of a blade at its root, in world units (default 0.012) |
| `bends` | `boolean` | Whether it leans away from the characters and agents that walk through it (default true) |

### ParticleEmitter

The particle emitter of an entity (`entity.particles`). Colors are an rgb vec3 with the alpha apart, so setting `startColor` keeps the alpha. Whatever you change applies to the particles emitted from then on.

| Field | Type | |
| --- | --- | --- |
| `active` | `boolean` | Whether it emits continuously (false: it only emits when you call Entity:burst; live particles keep flying) |
| `emitRate` | `number` | Particles per second while active |
| `lifetime` | `number` | Seconds a particle lives (varies by up to 20%) |
| `speed` | `number` | Initial speed |
| `speedVariance` | `number` |  |
| `size` | `number` | Initial size |
| `sizeDecay` | `number` | How much of its size a particle loses per second (below 0 it grows, like smoke) |
| `gravity` | `vec3` |  |
| `startColor` | `vec3` | Color at birth (rgb) |
| `startAlpha` | `number` |  |
| `endColor` | `vec3` | Color at the end of life (rgb) |
| `endAlpha` | `number` |  |
| `direction` | `vec3` | The way a cone or box emitter points |
| `offset` | `vec3` | From the entity's position |
| `spread` | `number` | How far the cone opens (0: a line) |
| `maxParticles` | `integer` | The most alive at once; emitting and Entity:burst stop there |
| `additive` | `boolean` | Additive blending (glowing) instead of alpha |
| `friction` | `number` |  |
| `shape` | `string` | "cone", "sphere", "box" or "ring" |
| `radius` | `number` | Of the "sphere" shape |
| `surfaceOnly` | `boolean` | "sphere": spawn on its surface instead of inside |
| `innerRadius` | `number` | "ring" |
| `outerRadius` | `number` | "ring" |
| `thickness` | `number` | "ring": half its height |
| `halfExtents` | `vec3` | "box" |
| `texture` | `string` | The picture on each particle, relative to assets/, times its color ("": a soft disc). The change shows on the live ones too, like that of the next four |
| `columns` | `integer` | Frames across the texture, 1 to 64: it is then a sheet, read from the top left, a row at a time |
| `rows` | `integer` | Frames down the texture |
| `frameRate` | `number` | Frames per second, over and over (0: all of them once in the particle's life) |
| `randomFrame` | `boolean` | Each particle starts on a frame of its own, and with a frameRate of 0 stays on it |
| `angleVariance` | `number` | Each particle is made turned by up to this many degrees, either way |
| `spinVariance` | `number` | And goes on turning by up to this many degrees a second, either way |
| `lit` | `boolean` | The scene's lights, shadows and sky fall on the particles (false: they show their color as it is) |
| `glow` | `number` | Light they give off, times their color: 1 shows about that color, more blooms (0: none) |
| `softness` | `number` | They fade out over this distance to what is behind them, instead of ending in a line there (0: a line) |
| `count` | `integer` | (read-only) particles alive now |

### Trail

A ribbon left behind by an edge that moves: a sword's swing, a projectile, a dash.

| Field | Type | |
| --- | --- | --- |
| `active` | `boolean` | Whether it leaves a ribbon (false: what there is fades) |
| `start` | `vec3` | One end of the edge, in the entity's own space |
| `tip` | `vec3` | The other end, where the ribbon is strongest |
| `lifetime` | `number` | Seconds until a piece of it is gone. Defaults to 0.2 |
| `startColor` | `vec3` | Color at the edge (rgb) |
| `startAlpha` | `number` |  |
| `endColor` | `vec3` | Color where it ends (rgb) |
| `endAlpha` | `number` |  |
| `additive` | `boolean` | Additive blending (glowing, the default) instead of alpha |
| `count` | `integer` | (read-only) points it has now |
