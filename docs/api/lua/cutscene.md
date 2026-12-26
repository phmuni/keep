<!-- Written by tools/generate_api_docs.py from templates/common/lua/types/engine.lua: edit the comments there, not this file. -->

# cutscene

### CutsceneKey

A view of a cutscene's camera, in the world or relative to the shot's entities.

| Field | Type | |
| --- | --- | --- |
| `position` | `vec3` |  |
| `look` | `vec3` (optional) | What it looks at. With the shot's `target`, an offset from it (none by default) |
| `fov` | `number` (optional) | Degrees; the game camera's when left out |
| `time` | `number` (optional) | Seconds into the shot; evenly spread when left out |

### CutsceneShot

A shot of a cutscene: one view (`position`, `look`, `fov`), or `keys` for a smooth path through several.

| Field | Type | |
| --- | --- | --- |
| `at` | `number` (optional) | Seconds into the cutscene; where the shot before ends when left out |
| `seconds` | `number` (optional) | How long it lasts; until the next one, or 3 |
| `blend` | `number` (optional) | Seconds to come from what was shown before (default 0, a cut) |
| `ease` | `Easing` (optional) | Over the whole path. Defaults to "linear" |
| `target` | `string` (optional) | The entity it keeps looking at, by name |
| `around` | `string` (optional) | The entity `position` is relative to: x right, y up, z behind it |
| `keys` | `CutsceneKey[]` (optional) |  |
| `position` | `vec3` (optional) |  |
| `look` | `vec3` (optional) |  |
| `fov` | `number` (optional) |  |

### CutsceneEvent

Something that happens in a cutscene. The other fields are the type's own: animation: `entity`, `clip`, `fade` (0.2), `loop` (true). trigger: `entity`, `name`. sound: `path`, `volume`, and `entity` for where it is heard from. move: `entity`, `position`, `rotation`, `scale`, `seconds`, `ease`. effect: the fields of engine.setScreenEffect, `seconds` to come in, and a `name` for several at once. shake: `degrees`, `seconds`. call: `name`, `with`, and `entity` for a function of its script, name(self, with, skipped); without one it goes to play's onEvent.

| Field | Type | |
| --- | --- | --- |
| `at` | `number` (optional) | Seconds into the cutscene (default 0) |
| `type` | `"animation"\|"trigger"\|"sound"\|"move"\|"effect"\|"shake"\|"call"` |  |
| `whenSkipped` | `boolean` (optional) | Whether it still happens when the player skips past it (default true; never a sound, an effect or a shake) |
| `entity` | `string` (optional) | By name |
| `[string]` | `any` |  |

### CutsceneData

A cutscene, as in its file (docs/cutscenes.md of the engine).

| Field | Type | |
| --- | --- | --- |
| `shots` | `CutsceneShot[]` (optional) |  |
| `events` | `CutsceneEvent[]` (optional) |  |
| `length` | `number` (optional) | Seconds; as long as what is in it when left out |
| `blendOut` | `number` (optional) | Seconds the view takes to go back to the game's camera (default 0.5) |
| `skippable` | `boolean` (optional) | Whether the player may skip it (default true) |
| `skipAction` | `string` (optional) | The input action that skips; Enter, Space or the gamepad's south button when left out |
| `blockInput` | `boolean` (optional) | Whether the game reads no input meanwhile (default true) |
| `hideUI` | `boolean` (optional) | Whether the game's documents are hidden meanwhile (default true) |

### CutsceneOptions

| Field | Type | |
| --- | --- | --- |
| `onEnd` | `fun(skipped: boolean)` (optional) | It is over, or was skipped; not after cutscene.stop, nor when its scene goes |
| `onEvent` | `fun(name: string, with: any, skipped: boolean)` (optional) | Its "call" events that name no entity |

Camera shots with a timeline of animations, sounds, moves and calls: the entrance of a boss, a door that opens.

### `cutscene.play(source, options)`

Plays a cutscene: a file relative to assets/, or a table of the same shape. One that is playing is skipped to its end first. False when the file cannot be read (the log says why); a wrong table is an error.

```lua
cutscene.play("cutscenes/boss_intro.json", { onEnd = function() boss.script.awake = true end })
```

| Argument | Type | |
| --- | --- | --- |
| `source` | `string\|CutsceneData` |  |
| `options` | `CutsceneOptions` (optional) |  |

Returns `boolean`.

### `cutscene.skip()`

Jumps to the end, as the player does: what moves gets there, its calls are made with `skipped`, then onEnd(true).

### `cutscene.stop()`

Ends it where it is, without onEnd.

### `cutscene.isPlaying()`

Whether one is playing: what an enemy's script asks before it attacks.

Returns `boolean`.

### `cutscene.time()`

Seconds into the one playing (0 with none).

Returns `number`.

### `cutscene.length()`

How long the one playing is, in seconds (0 with none).

Returns `number`.
