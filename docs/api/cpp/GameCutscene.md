<!-- Written by tools/generate_api_docs.py from src/engine/gameCutscene.h, src/engine/cutscene.h: edit the comments there, not this file. -->

# GameCutscene

Declared in `engine/gameCutscene.h`.

The game API for cutscenes: the entrance of a boss, a door that opens. Lua's `cutscene` table is this class (see scripting/lua), reached from C++ as engine.cutscene().

A cutscene (engine/cutscene.h, docs/cutscenes.md) is camera shots and a timeline of animations, sounds, moves, screen effects and calls to scripts. While it plays the game reads no input and its documents are hidden (both can be left on); the world goes on, so what should wait (the AI of an enemy) asks isPlaying(). At the end the player has the control at once, and the view glides back to the game's camera.

Only what is seen changes: the game's camera (engine.camera(), the Camera component) goes on under it, with what it follows, and answers as if there were no cutscene.

It runs on game time: a pause holds it, slow motion slows it. One plays at a time. It ends with its scene: another scene loaded in its place, or the editor's Stop, stops it. Nothing of it is saved.

### `play`

Plays a file under assets/ ("cutscenes/boss_intro.json"), or one made in code (see Cutscene::prepare). One that is playing is skipped to its end first. False, with the reason in the log, when it cannot be read or has nothing in it.

```cpp
bool play(std::string_view path, const CutsceneOptions &options = {});
bool play(const Cutscene &scene, const CutsceneOptions &options = {});
```

### `skip`

Jumps to the end, as the player does with Enter, Space or the south button: everything that lasts happens at once (what moves gets there, doors are open, calls are made with `skipped`), then onEnd(true)

```cpp
void skip();
```

### `stop`, `isPlaying`

Ends it where it is: nothing more of it happens, and onEnd is not called

```cpp
void stop();
bool isPlaying() const;
```

### `time`, `length`

Seconds into the one playing, and how long it is; 0 with none

```cpp
float time() const;
float length() const;
```

## CutsceneOptions

```cpp
// It is over: at its end, or because it was skipped. Not called by stop() nor when its scene goes.
std::function<void(bool skipped)> onEnd;
// Its "call" events that name no entity: the function's name and what the file gives it. `skipped`: the player
// skipped past it, so only what is to last matters.
std::function<void(const std::string &name, const nlohmann::json &with, bool skipped)> onEvent;
```

## Cutscene

```cpp
// Where the camera is at a time of its shot, and what it looks at. In the world, or relative to the entities of the
// shot (see Shot).
struct Key {
  glm::vec3 position{0.0f};
  glm::vec3 look{0.0f};
  float fov = 0.0f;  // degrees; 0: the game camera's
  float time = 0.0f; // seconds into the shot
  float blur = 0.0f; // of what is out of focus, 0 to 1 (CameraFocus)
  // In focus is what it looks at, unless it says a distance (not 0) or the name of an entity
  float focus = 0.0f;
  std::string focusOn;
};
// One view after another: a shot is on until the next begins, held where it ended if it is over before
struct Shot {
  float at = 0.0f;      // seconds into the cutscene
  float seconds = 3.0f; // how long its movement takes
  float blend = 0.0f;   // seconds to come from what was shown before; 0: a cut
  Ease ease = Ease::Linear;
  std::string target; // looks at this entity wherever it goes; the keys' `look` is then an offset from it
  std::string around; // `position` (and `look`, without a target) relative to this entity: x right, y up, z behind it
  std::vector<Key> keys; // one: still; more: a smooth path through them. Never empty, their times rising
  int source = -1;       // its place in the file's list; -1 for one made in code

  // Its key at some seconds into it, along the path. Keys without a field of view take `fov`. What is in focus is
  // not in it: that is between the two it is between (see shotView).
  Key sample(float seconds, float fov) const;
  struct Between {
    size_t from = 0, to = 0; // the same one before the first and past the last
    float share = 0.0f;
    float time = 0.0f; // on the path, which `ease` makes another than what was asked for
  };
  Between between(float seconds) const;
};
struct Event {
  enum class Type { Animation, Trigger, Sound, Move, Effect, Shake, Call };
  Type type = Type::Call;
  float at = 0.0f;
  bool whenSkipped =
      true;           // whether it still happens when the player skips past it (never a sound, an effect or a shake)
  std::string entity; // by name
  std::string name;   // the clip, the trigger, the sound's path, the effect or the function
  float seconds = 0.0f;  // of a move, an effect coming in or a shake; the crossfade of an animation
  float strength = 1.0f; // the volume of a sound, the degrees of a shake
  bool loop = true;      // an animation
  bool voice = false;    // a sound that someone says
  std::optional<glm::vec3> position, rotation, scale; // of a move
  Ease ease = Ease::Linear;                           // of a move
  ColorGrading effect;
  nlohmann::json with; // what a call is given
  int source = -1;     // as a shot's
};
std::vector<Shot> shots; // by time
std::vector<Event> events; // by time
float length = 0.0f; // seconds; 0: as long as what is in it (see prepare)
float blendOut = 0.5f; // seconds the view takes to go back to the game's camera; the player already has the control
bool skippable = true;
std::string skipAction; // the input action that skips; empty: Enter, Space or the south button
bool blockInput = true; // the game reads no input meanwhile
bool hideUI = true; // the game's documents are not drawn (an open menu is)
// Puts one made in code in order, as parse does: shots and events by time, the length as what is in it when it is 0.
// False, with the reason in `error`, for one that cannot play (no keys in a shot, times that do not rise, a number
// that is none).
bool prepare(std::string &error);
// Reads one; nothing, with the reason in `error`, when something in it is wrong
static std::optional<Cutscene> parse(const nlohmann::json &data, std::string &error);
// All that is wrong with one, for the editor, which shows it while it is being made
struct Problem {
  enum class In { File, Shots, Events };
  In in = In::File;
  int index = -1; // of the shot or the event in the file
  std::string text;
};
struct Span {
  float at = 0.0f, seconds = 0.0f;
};
struct Reading;
// It goes on after a mistake: see Reading
static Reading read(const nlohmann::json &data);
```
