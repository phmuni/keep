<!-- Written by tools/generate_api_docs.py from templates/common/lua/types/engine.lua: edit the comments there, not this file. -->

# nav

### NavAgentSize

The size of an agent, for nav.build's `sizes` and the queries. Left out: 0.35 and 1.8.

| Field | Type | |
| --- | --- | --- |
| `radius` | `number` (optional) |  |
| `height` | `number` (optional) |  |

### NavBuildOptions

Options for nav.build. Everything is optional; without min and max the map covers the static bodies.

| Field | Type | |
| --- | --- | --- |
| `min` | `vec3` (optional) |  |
| `max` | `vec3` (optional) |  |
| `cellSize` | `number` (optional) | Voxel width (default 0.2) |
| `agentRadius` | `number` (optional) |  |
| `agentHeight` | `number` (optional) |  |
| `maxSlope` | `number` (optional) | Degrees |
| `stepHeight` | `number` (optional) |  |
| `minRegionArea` | `number` (optional) | Square units; islands of ground smaller than this are left out (default 8) |
| `sizes` | `NavAgentSize[]` (optional) | Agents of other sizes that walk here too: one more map to build for each |

Path finding over a navigation mesh made from the static and kinematic bodies.

### `nav.build(options)`

Builds the navigation map; returns whether it worked.

| Argument | Type | |
| --- | --- | --- |
| `options` | `NavBuildOptions` (optional) |  |

Returns `boolean`.

### `nav.path(from, to, size)`

The points to walk, on the ground, or nil when there is no way (or no map).

| Argument | Type | |
| --- | --- | --- |
| `from` | `vec3` |  |
| `to` | `vec3` |  |
| `size` | `NavAgentSize` (optional) | For an agent of that size (one of nav.build's `sizes`); without it, of agentRadius and agentHeight |

Returns `vec3[]|nil`.

### `nav.walkable(point, size)`

Whether a point is on walkable ground.

| Argument | Type | |
| --- | --- | --- |
| `point` | `vec3` |  |
| `size` | `NavAgentSize` (optional) | As for nav.path |

Returns `boolean`.

### `nav.rebuild(min, max)`

Builds again, now, only the tiles of the map that the box touches (after a door opened or a wall fell); returns whether it did (false without a map or outside it).

| Argument | Type | |
| --- | --- | --- |
| `min` | `vec3` |  |
| `max` | `vec3` |  |

Returns `boolean`.

### `nav.nearest(point, maxDistance, size)`

The nearest walkable ground to a point within a distance (sideways), or nil. The ground is looked for from a step above the point down to an agent's height below it.

| Argument | Type | |
| --- | --- | --- |
| `point` | `vec3` |  |
| `maxDistance` | `number` (optional) | Defaults to 1 |
| `size` | `NavAgentSize` (optional) | As for nav.path |

Returns `vec3|nil`.
