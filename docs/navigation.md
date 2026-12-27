# Navigation

The walkable map, agents that walk it, and links. Part of the [documentation](README.md).

- [Finding paths](#finding-paths)
  - [Agents of several sizes](#agents-of-several-sizes)
  - [Mud, roads: what the ground costs](#mud-roads-what-the-ground-costs)
- [Enemies and navigation agents](#enemies-and-navigation-agents)
  - [What is in the way](#what-is-in-the-way)
- [Navigation links](#navigation-links)

## Finding paths

`engine.navigation()` finds paths that go around obstacles over a navigation mesh made by [Recast and
Detour](https://github.com/recastnavigation/recastnavigation) (compiled into the engine, never in its headers).
`build` takes the triangles of the static and kinematic bodies from the physics world (dynamic bodies, sensors and
characters are not ground and not obstacles: they move or do not block) and voxelizes them, `cellSize` wide (0.2 by
default, a voxel is a quarter of that high). A surface is walkable when its slope is at most `maxSlope`, an agent (a
capsule of `agentRadius` and `agentHeight`, stepping over ledges up to `stepHeight`) fits above it, and it is at least
`agentRadius` from a wall or an edge. The ground is a surface, not a height field: a bridge and the floor under it, two
floors joined by stairs, a ramp and a ceiling each get their own polygons, and a point's height says which one it is on
(the ground is looked for from `stepHeight` above the point to `agentHeight` below it, so a character's Transform and
its feet both work). A ceiling lower than `agentHeight` leaves what is under it unwalkable. What is above the top of the
bounds (a roof) is not seen.

The map is made of tiles of 64 x 64 voxels (12.8 x 12.8 units by default; a map may hold 2048, so about 580 x 580
units, and the bounds are rounded out to whole tiles). `rebuild(min, max)` makes again only the tiles a box touches
(a door opened, a wall fell) and `markDirty()` everything. An island of ground smaller than `minRegionArea` square
units (8 by default) that nothing leads to is dropped: the top of a tall box or wall has no step up to it. A larger one
(a floor reached by a lift, a closed room) is walkable ground that no path from outside leads to. `findPath` gives the
shortest way as points on the ground, wherever the way turns or the ground changes its slope, and nothing when there
is none (never a part of the way). Cell size is the main cost: a 200 x 200 level with 300 boxes builds in about 22 ms at
0.2 on an M5 (its tiles are shared out among the cores: 140 ms on one); heights are quantized to a voxel (0.05 units at
the default), a path on a ramp stays within about 0.15 units of it, and one on stairs of 0.25 steps within about a step
of their edges. The map is built when asked: call `build` once the level exists.

```cpp
NavigationSettings settings;   // cellSize, agentRadius, agentHeight, maxSlope, stepHeight, minRegionArea, sizes
engine.navigation().build({-10, -1, -10}, {10, 8, 10}, settings);   // or build(settings), over the static bodies
std::vector<glm::vec3> path = engine.navigation().findPath(from, to);   // on the ground; empty if unreachable
bool ok = engine.navigation().isWalkable(point);
engine.navigation().rebuild({4, -1, -2}, {6, 8, 2});   // after a door opened
```

```lua
nav.build({ agentRadius = 0.35, agentHeight = 1.8 })   -- over the scene's static bodies
local path = nav.path(self.position - vec3(0, 0.9, 0), engine.find("Target").position)
if path then self:move((path[2] - self.position):normalized() * 4) end
nav.rebuild(vec3(4, -1, -2), vec3(6, 8, 2))   -- a door opened: only the tiles it touches are made again
local ground = nav.nearest(self.position, 2)   -- the nearest walkable point within 2 units, or nil
```

Settings has "Show navigation", which draws the walkable polygons and the last path over the scene.
[`examples/assets/scenes/navigation.json`](../examples/assets/scenes/navigation.json) is a small maze where a character with the script
[`nav_walker.lua`](../examples/assets/scripts/nav_walker.lua) walks to a target.

### Agents of several sizes

A map is made for one size of agent, so on a guard's map a troll is sent through doors it does not fit. `sizes` makes one
more map for each other size, and every [agent](#enemies-and-navigation-agents) walks the one of the smallest size it
fits in, by its `radius` and `height`: there is nothing to choose.

```lua
local TROLL = { radius = 1.2, height = 3.5 }
nav.build({ agentRadius = 0.35, agentHeight = 1.8, sizes = { TROLL } })
local troll = engine.create("Troll", { position = position, character = TROLL, agent = { radius = 1.2, height = 3.5 } })
troll:moveTo(player.position)                    -- around, by the gate, where a guard takes the door
local path = nav.path(troll.position, goal, TROLL)     -- nav.walkable and nav.nearest take a size too
```

- **Cost:** each size takes about as long to build, and as much memory, as the first; a very wide one takes longer, since
  every tile is made with a border as wide as the agent.
- **Smaller ones:** a size below `agentRadius` and `agentHeight` works too: a rat gets ground in the crawlspaces that a
  guard's map leaves out.
- **A target it cannot get to:** when the player hides where the troll does not fit, it goes to the ground of its own
  nearest to the player (within 10 units) and reports `"unreachable"`; `moveTo` is false only when there is none.
- **Each other:** agents of different sizes go around one another as those of one size do.
- **Links:** a [NavLink](#navigation-links) is on every map, for the agents whose ground reaches both its ends. That of a
  wider agent begins farther from the edges, so a big one often has no way over a ladder or a gap made for a small one; a
  larger `radius` on the link gives it one.
- **None that fits:** an agent bigger than every size walks the widest map, with a warning. The Nav Agent section of the
  editor tells which map it is on, and "Show navigation" draws the one of the selected agent.

C++: `NavigationSettings::sizes`, and an optional `NavigationAgentSize` as the last argument of `findPath`, `isWalkable` and
`nearestWalkable`.

### Mud, roads: what the ground costs

Every way is the shortest one, unless some ground costs more. A `NavArea` is a box around its entity, turned and scaled with
it, and the walkable ground inside counts as `cost` times as long: agents and `nav.path` go around mud when the way around
is not much longer, and keep to a road that costs less than 1.

```lua
engine.create("Mud", { position = vec3(0, 0, 0) }):setNavArea({ size = vec3(6, 2, 12), cost = 5 })
road:setNavArea({ size = vec3(3, 2, 60), cost = 0.5 })
```

- **Only the choice:** the speed on it stays the same. For mud that slows down who is in it, use a sensor and
  `setAgentSpeed`. Nobody is kept out: with no other way, or a target in the mud, they walk through.
- **Terrain:** each paint has a `navCost` too (View > Terrain, "Walk cost", under Paint). After painting in a game, call
  `nav.rebuild` for the place, as after changing its heights.
- **Holes** in a [terrain](large-worlds.md#holes) are left out of the map, those `engine.digTerrain` makes too.
- **Several:** the smaller box counts where two overlap (boards across the mud), and any box goes over a terrain's paint.
- **Changing it:** a box added, moved, changed or removed has its tiles of the map made again in the background: do not move
  one every frame. A map tells 62 different costs apart; past those the nearest one is used. `cost` is from 0.05 to 1000.
- **Off:** `enabled = false` on the area, or `heedCosts = false` on an agent that does not care, which then takes the
  shortest way.
- **Editor:** Add component > Nav Area. "Show navigation" draws the boxes, and the ground that costs more or less in its
  own colors.

C++: `NavArea`, `GameEntity::setNavArea`, `removeNavArea`, `TerrainLayer::navCost`.

## Enemies and navigation agents

A `NavAgent` makes an entity walk the navigation map on its own: Detour's crowd (`DetourCrowd`, compiled with the rest of
Recast) plans the way to the point it is sent to, steers around walls, corners and the other agents, and each frame
hands the body its velocity. With a `CharacterController` that is the character's `move`, so gravity, steps, slopes and
collisions still apply, and the crowd follows the body: it is put where the body is before every step, so the two never
drift apart (a wall that stops the body slows the agent). Without one the agent moves the Transform itself along the
ground, which is then at its feet; with one the Transform is the capsule's middle as always. Settings (saved in scenes;
where it is going is not): `radius`, `height`, `maxSpeed`, `maxAcceleration`, `stoppingDistance`, `avoidance` (`off`,
`low`, `medium`, `high`: how many samples it takes to go around others), `separation` (how hard agents next to it push
it away), `faceMovement` and `turnSpeed`. A map built again (`nav.build`) or a tile made again under an agent (a door,
streaming) only makes it plan its way anew; its target stays. Up to 256 agents; the crowd's step for 30 agents chasing
one target costs about 0.03 ms a frame on an M-series Mac.

```lua
local guard = engine.create("Guard", { position = vec3(0, 0.9, 0), character = true, agent = { maxSpeed = 3 } })
guard:moveTo(player.position)        -- true, or false with no map / no ground within a unit of the point
if guard:agentState() == "arrived" then ... end   -- or "idle", "moving", "unreachable", "stuck"
guard:setAgentSpeed(1.2)             -- the NavAgent's maxSpeed: a patrol's walk, a chase's run
guard:stopMoving()
if guard:canSee(player, { range = 12, angle = 110 }) then ... end   -- a field of view and a ray that walls block
```

`moveTo` snaps the point to the nearest walkable ground (within a unit). A target nothing leads to (a closed room) sends
the agent to the nearest point it can reach and reports `"unreachable"`. `canSee(target, { range, angle, eyeHeight })`
is true when the target is within `range` of the eye, inside the field of view (`angle` degrees wide, on the ground,
centered on where the entity faces) and a physics ray from the eye to the target's position hits nothing (both
entities' own bodies and sensors are skipped). In the C++ API: `GameEntity::moveTo`, `stopMoving`, `agentState`,
`agentVelocity`, `setAgentSpeed`, `canSee(target, SightOptions)`, `distanceTo`, and `NavAgent` on `EntityDesc::agent`.

[`examples/assets/games/knight/scenes/character.json`](../examples/assets/games/knight/scenes/character.json) has three enemy knights on top of the
[animation example](animation.md#animation-layers), a base to copy. What they do is a [behavior tree](ai.md),
[`enemy.behavior.json`](../examples/assets/games/knight/ai/enemy.behavior.json): walk between the waypoints named in each one's `patrol`,
notice the knight by seeing it or being hit, go after it, swing when in reach, give up after `loseTime` out of sight. The blow itself is in
[`enemy_knight.lua`](../examples/assets/games/knight/scripts/enemy_knight.lua). The enemies swing with the animation's `damage` window
and hurt through the player's own `takeDamage` field: [`knight.lua`](../examples/assets/games/knight/scripts/knight.lua) keeps the health (a bar
in [`examples/assets/games/knight/ui/hud.rml`](../examples/assets/games/knight/ui/hud.rml)), takes no damage from an enemy in front of the raised shield
(right mouse button) nor during the dodge's `invulnerable` window (Q), flinches with the `hit` layer, goes limp (a [ragdoll](characters.md#ragdoll), pushed away from the enemy) at
zero and gets up at the start with the pose blending back. The enemies turn their heads toward the player while they see him ([look-at](characters.md#look-at)), and every knight's feet stand on the steps and the ramp ([foot IK](characters.md#foot-ik)). Settings > Debug views > "Show agents" draws each agent's next path corners, target,
velocity and state, and the vision cone of what called `canSee` lately (green when it saw its target).

### What is in the way

The map knows the static level. A crate, a wall that rose since, or somebody who just stands there is not on it. An agent
that wants to walk and has gotten nowhere for a second does something about it (`unstick`, on by default):

- **Around it:** it looks to both sides, up to 5 units, for a way past that is free of bodies and on the map, and takes the
  nearest. A light crate is still pushed.
- **Head-on:** of two who meet in a door, one goes back, stands beside the way until the other is through, and goes on.
- **No way:** `agentState()` is `"stuck"`. It keeps trying, every two seconds, and goes on by itself once the way is free; the
  script may do something better meanwhile. A [behavior tree](ai.md)'s Move To fails, so that the tree does something else
  (with `nearest` it waits).
- **Waiting is not being stuck:** those who crowd around one target, or stand in line for a door, wait for their turn.

```lua
if self:agentState() == "stuck" then self:strike() end      -- the crate that shuts the door
```

An agent that stands still in a door does not make room, as it is not going anywhere. With `unstick = false` an agent goes on
walking against what is there, and says `"moving"`.

## Navigation links

A `NavLink` joins two places the ground does not: a gap to jump, a ledge to drop from, a ladder. One end is its entity's
position, the other is `to`, in the entity's own space. Paths go over it when that is the shorter way, and an agent that
comes to it walks to its end, is taken across by the engine (through anything in the way, without gravity) and goes on.

```lua
local gap = engine.create("Gap", { position = vec3(-2, 0, 0) })
gap:setNavLink({ type = "jump", to = vec3(4, 0, 0), jumpHeight = 0.5 })                     -- an arc
ledge:setNavLink({ type = "jump", to = vec3(0, -3, -2), bidirectional = false })            -- only down
ladder:setNavLink({ type = "climb", to = vec3(1, 3, 0) })                                  -- up, and over the edge

-- on the agent's script: play the animation
function onNavLink(self, link, phase)   -- "start" as it leaves the ground, "end" as it is over
  self.model:play(phase == "start" and "Jump" or "Run")
end
```

- **Ends:** each needs walkable ground within `radius` (0.6) of it and about a step up or down. The map stays an agent's
  radius away from edges, so put them a little inside. They may be any distance
  apart, on the same map.
- **Types:** `jump` goes over an arc that clears the higher end by `jumpHeight`, in the time a thrown body takes; `climb`
  goes up in front of the wall and over the edge at half the agent's `maxSpeed` (see [Ladders](#ladders)); `walk` one at its speed, on its feet: `onGround` stays true and
  `velocity` is the walk's, so the walking animation goes on (over the others it is off the ground). `duration` sets the seconds instead.
- **`manual`:** the engine stops at the link, calls `"start"`, and the agent's script sets its position (neither gravity nor `move`
  moves it) until it calls `self:finishNavLink()`. `entity:teleport` ends the crossing too.
- **Changing it:** a link added, moved, changed, disabled (`enabled`) or removed has its tile of the map made again in the
  background. A link that moves every frame (on an elevator) would do so all the time: switch `enabled` at the stops.
- **`nav.path`** goes over links too, both ends among its points: a script that walks a path itself has to cross them itself.
- **On the way:** `agent:navLink()` is the link being crossed, or nil. `stopMoving` in the air lets it land first. An agent
  with `useLinks = false` never takes any (a troll too big to jump). Several agents may cross at once.
- **Editor:** Add component > Nav Link, with a handle for each end ("Edit in viewport"); "Show navigation" draws every link,
  red when an end has no ground.

### Ladders

A `climb` link is a ladder: for agents, which take it on their own, and for the player's character, which has no `NavAgent`
and climbs it when the game says so. The way goes from the lower end straight up, and the last `ledge` units (1) on the
level, over the edge and onto the higher end; with the ends farther apart than that, the ladder leans.

```lua
-- on the player's script
function onUpdate(self, dt)
  local ladder = engine.find("Ladder")
  if self:climbing() then
    self:setClimbSpeed(input.axis("moveY") * 1.5)       -- up and down; it comes off by itself at either end
    if input.pressed("jump") then self:jump(4) end      -- leaps off; self:finishNavLink() just lets go
  elseif input.pressed("use") then
    self:climb(ladder)                                  -- false when it is too far, or cannot
  end
end
```

- **Getting on:** `self:climb(ladder, reach)` takes the nearest place of the ladder within `reach` (1.5) of the feet: its
  foot, its top (it goes backward over the edge by itself), or the middle of it in a fall. No navigation map is needed.
- **On it:** gravity and `move` do nothing, and it faces the ladder. `setClimbSpeed` stays set until the next call. It stops
  a body's height from the next one, climber or agent, and an agent waits as far from it: head-on, it is the climber who
  has to go back or let go. Agents still pass each other.
- **Off it:** at an end, `finishNavLink`, a `jump`, a teleport, a ragdoll, or the ladder disabled or gone. `onNavLink`
  tells of `"start"` and `"end"`, as for agents.
- **Animation:** `self:climbing()` has the `height` along the ladder, its `length`, the `speed`, and `over` while it gets on or
  goes over the edge, for agents too. A state whose [`time`](animation.md#animation-state-machines) is a parameter set to
  `height / <what one lap of the clip climbs>` keeps the hands on the rungs at any speed, both ways.

The duel's arena has one ([`world/ladder.lua`](../examples/assets/games/duel/scripts/world/ladder.lua)), with a guard who comes up it. The knight's `Climb`
clip is made by [`tools/addClimbClip.py`](../tools/addClimbClip.py).

C++: `GameEntity::climb(ladder, reach)`, `setClimbSpeed`, `climbing`, and for links `GameEntity::setNavLink(NavLink)`, `removeNavLink`, `navLink`, `finishNavLink`, `Engine::onNavLink`.
[`examples/assets/scenes/nav_links.json`](../examples/assets/scenes/nav_links.json) has a gap, a ladder and a drop.
