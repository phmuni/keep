# Camera

Following an entity and locking on to a target. Part of the [documentation](README.md).

## Camera follow

A `CameraRig` component on the active camera's entity makes the camera trail another entity, found by its name. The
offset is in the target's frame (x to its right, y up, z behind it), `lookAhead` looks in front of it, the smoothing
times (seconds to catch up, 0 for rigid) calm position and turning, `avoidWalls` (off by default) brings the camera closer when
a wall, a static or kinematic body or terrain, is between it and the target, and `orbit` turns around the target with the mouse
(while it is captured, or with the right button) and the gamepad's right stick. The rig is saved in scene files and
edited in the Properties panel, or set up from code (the same fields; it adds a rig to the active camera):

```lua
camera.follow(player, { offset = vec3(0, 4, 7), lookAhead = 2, smoothing = 0.1 })   -- camera.stopFollow() to end it
```
```cpp
CameraRig rig;  rig.offset = {0.0f, 4.0f, 7.0f};  rig.lookAhead = 2.0f;  rig.positionSmoothing = 0.1f;
engine.camera().follow(player, rig);
```

CameraSystem moves the camera after physics and the game's update, so it never trails a frame behind a character. Who
wins: the free camera (Settings, off by default) switches the rig off, like it does `lookAt` (so does flying the editor's view while editing, until the game runs again: see
[the editor's view](editor.md#play-and-stop), which leaves the scene's camera alone), and a `lookAt` in a frame wins over the
rig for that frame (the rig takes over again, from where it should be, when `lookAt` stops). A scene load replaces the
camera entity: call `follow` again in `onSceneLoaded`, or keep the rig in the scene file.

## Lock-on

While the camera follows an entity, `camera.lockOn()` keeps a target in view from behind it, looking toward it. Without
an argument it picks, of the entities tagged `lockable` within 15 units and in sight, the one nearest the middle of the
screen; `camera.lockOn(enemy)` takes that one. A quick mouse flick (with the cursor captured or the right button held)
or the right stick pushed to a side switches targets (`camera.switchLockTarget(-1 / 1)` from code). The lock lets go
when the target is destroyed, loses the tag, gets past 20 units, or stays out of sight for 2 seconds; the rig's `lockTag`,
`lockRange`, `lockBreakRange`, `lockHeight` and `lockLostSight` change those.

```lua
if input.pressed("lock") then
  if camera.isLocked() then camera.unlock() else camera.lockOn() end
end
function onLockChanged(self, target) end   -- the followed entity's script; the game script gets onLockChanged(target)
```

In C++: `engine.camera().lockOn()`, `unlock()`, `lockTarget()`, `isLocked()`, `switchLockTarget(direction)` and
`Engine::onLockChanged`. The [knight example](animation.md#animation-layers) locks with the middle button or Tab.

## Depth of field

A camera may be focused on one distance, as a lens is: what is nearer or farther is blurred, the more the farther from
it. It leads the eye to a face in a dialogue, or to the enemy an arrow is aimed at. The game's UI stays sharp.

```lua
camera.setFocus { on = npc, blur = 0.6, time = 0.4 }      -- on an entity, wherever it goes
camera.setFocus { distance = 6, blur = 0.6, time = 0.4 }  -- or on a distance from the camera
camera.setFocus { time = 0.4 }                            -- all sharp again; false does it at once
```

```cpp
engine.camera().setFocus(npc, 0.6f, 0.4f);   // or a distance in place of the entity
engine.camera().setFocus(6.0f, 0.0f, 0.4f);  // all sharp again
CameraFocus seen = engine.camera().focus();
```

`blur` is 0 (all sharp) to 1 (a point far away is a disc 4 % of the picture's height across). `time` is in real seconds,
so a slow motion does not hold it, but a paused game does. A script may ask every frame: asked again for what is already
coming in, it goes on. Another scene in place of the open ones ends it.

A camera has its own in the scene file too (**Blur** and **Focus distance** in the editor's Camera inspector), and each
view of a [cutscene](cutscenes.md#shots) may. Where the editor flies by itself all is sharp.

It is the player's to turn off: **Focus blur** in the pause menu's Options, kept in the save data as
`engine.depthOfField`. The game's default is `"graphics": { "depthOfField": true }` in `project.json`; at run time,
`engine.setDepthOfField(false)`.

It is drawn on the light of the scene, before it becomes a picture, so a lamp out of focus is a bright disc
([`depthOfField.cpp`](../src/rendering/depthOfField.cpp)). At 2560x1440 on an M5 it costs about 1.3 ms a frame while
something is blurred, 0.1 ms more where a see-through surface that hides more than half covers the picture, and nothing
otherwise.

What is see-through is blurred by how far itself is where it hides more than half of what is behind it (a ghost, deep
water), and as what is behind it where it hides less (clear glass). Particles and ribbons ([trails](scripting.md)) are
blurred each by how far they are.

Limits: a pixel has one distance, so where a surface hides about half, either it or what is behind it is not as blurred
as it should be. Screen-space [reflections](lighting.md) show the picture before, blurred as it was.
