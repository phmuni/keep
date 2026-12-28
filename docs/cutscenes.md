# Cutscenes

The entrance of a boss, a door that opens somewhere else, the end of a fight: camera shots, with a timeline of
animations, sounds, moves and calls to scripts. One is a file under `assets/`, made in the [editor](#the-editor) or by
hand, or a Lua table of the same shape.

```lua
cutscene.play("cutscenes/boss_intro.json", {
  onEnd = function(skipped) boss.script.awake = true end,
})
```

C++: `engine.cutscene().play("cutscenes/boss_intro.json", options)`, with the same calls (`GameCutscene`), or a
`Cutscene` made in code.

While one plays:

- **The game reads no input** (keys, actions, mouse, gamepad), as under a menu. A key still held when it ends reads as
  down, without a press. `"blockInput": false` leaves the input on.
- **The game's documents are hidden**, unless a menu is open. `"hideUI": false` leaves them on, for
  subtitles of yours; their buttons then answer to clicks, whatever `blockInput` says.
- **The world goes on.** An enemy that should wait asks `cutscene.isPlaying()`.
- **The game's own camera goes on under it**: only what is seen changes. `camera.position()` and the rest still tell of
  the game's, and what follows the player is behind them when it ends. The player has the control at once, and the view
  glides back over `blendOut` seconds.
- **[Streaming](scenes.md) stays with the game** too: a shot of a place far away shows the areas that are loaded, so give
  that one `"load": "always"`, or load it before.
- **A pause holds it**, and slow motion slows it. The pause menu opens as always.

It ends with its scene: another one loaded in its place, or the editor's Stop, stops it with no call to `onEnd`. Nothing
of it is saved. The free camera (Settings, and the scene viewer of the examples) flies around a cutscene, so the shots
are not seen while it is on.

## The file

```json
{
  "format": "keep-cutscene",
  "blendOut": 1.0,
  "shots": [
    { "seconds": 3, "blend": 1, "ease": "easeInOutSine", "keys": [
      { "position": [1.6, 2.2, 6], "look": [0, 1.8, 0], "fov": 50 },
      { "position": [0.3, 1.6, 3.4], "look": [0, 1.5, -4], "fov": 42 } ] },
    { "seconds": 2.5, "target": "Boss", "around": "Boss", "position": [0.5, 1.9, -1.7], "look": [0, 1.7, 0], "fov": 35, "blur": 0.8 }
  ],
  "events": [
    { "at": 0.8, "type": "move", "entity": "Gate", "position": [0, 5, 0], "seconds": 2.2 },
    { "at": 3.2, "type": "animation", "entity": "Boss", "clip": "Roar", "loop": false },
    { "at": 5.4, "type": "call", "entity": "Boss", "name": "wake" }
  ]
}
```

A mistake in it (a field that does not exist, a shot without a `look`) is an error that says where, and nothing plays.
Any object may have a `"comment"`.

| Field | What it is | Default |
|---|---|---|
| `shots`, `events` | Below. One of the two is enough. | none |
| `length` | Seconds. | the end of the last shot or event |
| `blendOut` | Seconds the view takes to go back to the game's camera. 0 is a cut. | 0.5 |
| `skippable` | Whether the player may skip it. | true |
| `skipAction` | The [action](input.md) that skips it. | Enter, Space or the south button |
| `blockInput`, `hideUI` | Above. | true |

### Shots

A shot is on until the next one begins. Before the first, the view is the game's.

| Field | What it is | Default |
|---|---|---|
| `at` | When it begins, in seconds. | where the one before ends |
| `seconds` | How long its movement takes. | until the next one; 3 for the last |
| `blend` | Seconds to come from what was shown before. | 0: a cut |
| `position`, `look`, `fov` | A still view: where the camera is, what it looks at, and how wide it sees, in degrees. | the `fov` of the game's camera |
| `blur` | How blurred what is out of focus gets, 0 to 1 ([depth of field](camera.md#depth-of-field)). | 0: all is sharp |
| `focus` | What is in focus: the name of an entity, wherever it goes, or a distance from the camera. | what it looks at |
| `keys` | A list of views, in place of the one above: the camera goes through them on a smooth curve. Each may have a `time`, in seconds into the shot. Two in a row in the same place are a wait. With another `focus` in each, the focus goes from one to the other. | evenly spread |
| `ease` | How the speed changes over the whole path, by the [names of the tweens](scripting.md). | `linear` |
| `target` | The name of an entity to keep looking at, wherever it goes. `look` is then an offset from it, and may be left out. | |
| `around` | The name of an entity `position` is relative to: x to its right, y up, z behind it. Without a `target`, `look` is too. | |

An entity's position is where its origin is: the feet of most models, the middle of a character. An entity that goes
away leaves the shot where it was.

### Events

All have `at` (0 when left out) and `type`. Entities are found by name.

| `type` | Fields |
|---|---|
| `animation` | `entity`, `clip`, `fade` (0.2 seconds), `loop` (true). Plays on the entity's model, or a child's. A state machine takes over again when it next changes state. |
| `trigger` | `entity`, `name`: a trigger of its [state machine](animation.md), or a child's. |
| `sound` | `path`, `volume` (1); with an `entity`, it is heard from there; `"voice": true` for what someone says, on the player's volume for voices. |
| `move` | `entity`, any of `position`, `rotation` and `scale`, `seconds` (0), `ease`. Not for a body that physics moves. |
| `effect` | The fields of a [screen effect](lighting.md#exposure-and-color-grading), and `seconds` to come in. With a `name`, several at once. All go away over `blendOut`. A fade to black: `"shadows": [0, 0, 0], "midtones": [0, 0, 0], "highlights": [0, 0, 0]`. |
| `shake` | `degrees` (1), `seconds` (0.3). |
| `call` | `name`, and `with`: anything. With an `entity`, the function of that name in its script; without one, `onEvent`. |

```lua
-- in the boss's script
function wake(self, with, skipped)
  self.awake = true
end

-- a call that names no entity
cutscene.play("cutscenes/intro.json", { onEvent = function(name, with, skipped) ... end })
```

## Skipping

The player skips it after the first half second, and the game may at any time with `cutscene.skip()`. Everything is left
as if it had been seen to the end: what moves gets there, each entity plays the last of its animations (one that does not
loop, at its last pose), triggers go off, and the calls are made in order, with `skipped` true. Sounds, shakes and
effects that did not come do not. An event with `"whenSkipped": false` is only for who watches: a roar's trigger, a call
that starts a line of dialogue.

`cutscene.stop()` ends it where it is instead: nothing else happens, and `onEnd` is not called.

## The editor

![The Cutscene window, with a gate that opens on a guardian](images/cutscene-window.png)

**+ Create > Cutscene** in Assets, or **New cutscene** in the empty window, makes a file, and a double click opens a `.cutscene.json`, or any `.json` in a
`cutscenes/` folder, in the Cutscene window (**View > Cutscene**). Open the scene it happens in too.

**To film a shot**, fly to where the camera is to be (right button and WASD) and press **+ Shot**. Fly on and press
**+ View from here**, and the camera goes from one to the other. **Use this view** puts the selected view where you are
now. With an entity in **Looks at**, the camera keeps to it wherever it goes; with one in **Moves with**, its views go
along with it. **Blur** leaves sharp only what is **In focus**: what the view looks at, an entity, or a distance.

**The timeline** has the shots on its first row and a row for each type of event.

| Do this | To get |
|---|---|
| Drag along the ruler | The scene as it is then |
| Drag a shot or an event; its right end | It begins at another time; it lasts longer. The shots after one follow it, unless they say their own `at` |
| Drag a mark in a shot | That view comes sooner or later |
| Double-click a row | An event of its type there, or a shot. On an item: go to it |
| Right-click | The menu: add, copy, duplicate, delete, and the order of the shots |
| Wheel, `Shift` + wheel or middle button, `F` | Zoom, pan, all of it in sight. The wheel over the names of the rows scrolls them |
| `Space`, arrows, `Home`, `End` | Play or stop, a step, the beginning, the end |

The keys are the timeline's while the mouse is over it: also `Ctrl` + `C`, `X`, `V` and `D`, and `Delete`, which takes
the view whose mark was clicked last, or else the whole shot or event. Times snap to a twentieth of a second, and to the playhead and what is near (`Alt`: neither). With nothing selected, the
fields on the right are the cutscene's own. An event that names an entity begins with the one selected in the scene, and
a **move** where it is: put the entity where it is to go, press **=**, and take it back with `Ctrl` + `Z`.

**The preview** shows the scene at the playhead while you edit: the camera, characters in the pose of their clip, what
moves, and the screen effects. None of it is saved with the scene. Flying leaves the cutscene's camera and keeps the rest
(**Its camera** takes it back). Seen from outside, the selected shot has its path drawn in the scene, and **Edit in
viewport** puts handles on its views and on what they look at.

- Sounds, shakes, triggers and calls are not in the preview, and a clip is shown without its `fade`. Press Play in the
  bar of the Game view, then **Play in the game** in this window, to have them all.
- An event moves an entity from where the scene has it now, not from where the game will have taken it by then.
- An item in red has a mistake, which its fields tell. It can be saved like that, but the game does not play it.

## In a script

`cutscene.isPlaying()`, `cutscene.time()` and `cutscene.length()` tell how it goes, and a coroutine can wait for it:

```lua
self:run(function()
  cutscene.play({
    shots = { { seconds = 2, target = "Door", position = vec3(0, 2, 6), blend = 1 } },
    events = { { at = 0.5, type = "move", entity = "Door", position = vec3(0, 4, 0), seconds = 1 } },
  })
  while cutscene.isPlaying() do wait() end
  self.quest = "enter"
end)
```

One plays at a time: `play` over another skips that one to its end first. The callbacks belong to the script that gave
them: when its entity goes they are not called, and the cutscene goes on.

[`cutscene.json`](../examples/assets/scenes/cutscene.json) is a gate that opens on a guardian, with
[its cutscene](../examples/assets/cutscenes/guardian.json) (`cd bin && ./engine scene
../examples/assets/scenes/cutscene.json --play`).
