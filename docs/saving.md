# Saved data

Values that stay between runs, and save slots. Part of the [documentation](README.md).

A small key-value store keeps a game's progress (level reached, best score, unlocked items) and settings between runs.
It is a JSON file, `save.json`, in the user's preferences folder for the game (on macOS
`~/Library/Application Support/Keep/<game>/`; SDL picks the folder on each system). The folder
follows `project.json`'s `"name"` (`setGameName` in a program without one). Changes are
kept in memory and written when the game quits and on `write()`; the file is replaced atomically (a temp file, then a
rename), so a crash cannot leave half of it. Runs with `--deterministic` keep the data in memory and never touch the
file, so regression tests stay repeatable.

```cpp
void setup(Engine& engine) override {
    auto& save = engine.save().values();
    best = static_cast<int>(save.getNumber("bestScore", 0));
}

void onGameOver(Engine& engine) {
    auto& save = engine.save().values();
    if (score > best)
        save.set("bestScore", score);   // numbers, bools and strings
    save.set("player", nlohmann::json{{"level", 3}, {"items", {"key", "map"}}});   // structured, with systems/scene/saveData.h
    save.write();                        // now, not just when the game closes
}
```

`getNumber`, `getBool` and `getString` take a fallback for a missing key; `has`, `remove` and `clear` do what they say.
Structured values go through `setJson` / `getJson` (include `<nlohmann/json.hpp>` for those; `engine.h` does not pull
the JSON library in). In Lua:

```lua
game.best = save.get("bestScore", 0)               -- the default when nothing was saved yet
save.set("bestScore", 12)
save.set("player", { level = 3, items = { "key", "map" } })   -- tables, nested; 1..n tables are arrays
if save.has("player") then print(save.get("player").level) end
save.remove("player")
save.write()                                       -- now, not just when the game closes
```

Lua tables hold numbers, strings, booleans, `vec3`s and other tables, with keys 1..n or names; anything else (functions, entities) is refused with an
error in the log. Whole numbers come back as integers (`12`, not `12.0`). The engine keeps its own settings (the pause
player settings) under keys that start with `engine.`: avoid that prefix.

## Save slots

A game with playthroughs (Continue, Load, New Game) keeps each in a **save slot**: a file `slot_<n>.json` next to
`save.json`. A slot holds its own values, the scene entities the game destroyed, and the state the entities kept.
It can also [keep the world](#the-world-in-a-slot): where things are, fields of scripts, items the game spawned.
Until a slot is picked nothing is recorded, and scenes load as their files have them.

```lua
save.useSlot(1)                              -- before loading the level
save.setSlotValue("souls", 1200)             -- save.slotValue("souls", 0)
self:setSavedState("opened", true)           -- in an entity's script; read back with self:savedState("opened", false)
for _, info in ipairs(save.slots()) do       -- slot, scene, savedAt, playTime: for a Continue or Load menu
  print(info.slot, info.scene, info.playTime)
end
save.respawn(); engine.loadScene(save.slotValue("bonfire", "scenes/level.json"))   -- a bonfire rest
```

- **Ids.** Each entity of a scene file has a stable `"id"` (`entity.saveId`): from the file, or else made from its name
  and order. The editor writes one into every entity on the first Save of an older scene; copies get new ones.
  Entities the game creates while it runs have none, and slots do not track them (but see spawned prefabs, below).
- **Destroyed stays destroyed.** With a slot picked and the game running, destroying an entity (`entity:destroy()`) records it, and scenes
  loaded later come without it. An entity with **Respawn** (`"respawn": true`, `entity.respawns`) comes back after
  `save.respawn()` and the next load, its state forgotten.
- **Autosave** (on by default): the slot writes itself about a second after it changes and when the game quits.
  `save.setAutosave(false)` leaves it to `save.write()` (bonfires, checkpoints); quitting then drops what was not saved.
  An editor Play session never autosaves, and Stop puts the slot back as it was at Play.
- `save.deleteSlot(n)`, `save.slot()`, `save.playTime()` (seconds played in the slot). In C++: `engine.save()`
  ([`GameSave`](../src/engine/gameSave.h)), with `slots()` (`GameProgress`), and `GameEntity::setSavedState`. The `save.get` / `save.set` values belong to
  the whole game, not to slots.

### The world in a slot

What is marked is kept, and nothing else: a game that marks nothing has the slots it had before.

```lua
-- scripts/guard.lua
saved = { health = 100, alerted = false }    -- fields of self the slot keeps, and what they begin as

function onStart(self)                       -- the slot's values are already there
  self.fighter = Fighter.new(self.health)
end
function onSave(self)                        -- optional: the slot is about to read the fields
  self.health = self.fighter.health
end
function onRespawn(self)                     -- optional: save.respawn() was called, and this entity respawns
  self.fighter:heal()                        -- the fields are as they begin; the rest is the script's
  self:teleport(self.homePosition)
end
```

- **Fields.** What `save.set` takes: numbers, booleans, strings, `vec3`s and tables. A field that holds anything else
  keeps the last value that could be saved, with a warning in the log. One that is also in `properties` begins as the entity's
  property. One set to `nil` is back at its beginning the next time.
- **Place.** An entity with **Saved** in the Properties panel (`"saved": true` in the scene file, `entity.saved`,
  `GameEntity::setSaved`) comes back where it was, position and rotation, once it has moved. Something on a parent is
  kept relative to it. `entity.homePosition` and `homeRotation` are where the scene file has it: a guard's post, wherever
  the guard is now. Setting `saved` while the game runs works too, such as for an enemy only once it is dead.
- **Spawned prefabs.** One spawned with `engine.spawn(prefab, position, rotation, { saved = true })` (in C++,
  `SpawnOptions`), or whose file has Saved on its root, is kept until it is destroyed: a dropped item is there the next
  time, with its script's fields and its saved state. Spawn it when something happens, not in every `onStart`, or there
  is one more each time. In a streamed world it goes and comes with the area it lies in, or with what it is attached to;
  it comes back where it was in the world, attached to nothing. Its model loads on the spot then: `preloadModel` it if
  that is during play.
- **When.** The slot reads the world each time it is written, when an area unloads, when another scene replaces the open
  ones, and when the game quits. A changed field makes the autosave write, as `setSavedState` does (one that `onSave`
  sets does not, by itself); something that only moved waits for the next write, so a crash can lose its last place.
- **The player** is an entity like the others: mark it to continue where the game was left, or keep a bonfire in a slot
  value and place the player there.
- **A rest** (`save.respawn()`) forgets all this for the entities that respawn, and nothing of the others. An entity that
  is there now and has no `onRespawn` is as it was until its scene loads again, and the slot leaves it out until then.
- **Pick the slot before the level loads.** An `onStart` that ran before that built its things from the first values: the
  fields change under it, and its `onSave` may write the old ones back.
- **Another slot.** After switching from one slot to another, or deleting the one in use, what is open belongs to the
  other playthrough and is not kept: load the scene (and the Game layer) again.

Not kept: velocities, the animation that was playing, ragdoll poses, what a behavior tree remembers, scale, and the
children of a spawned prefab. What `engine.create` makes cannot be saved. A scene edited after the save puts a moved
entity where the slot says, even if there is a wall there now.
