#pragma once
// The player's options (language, volumes, window size, render scale, antialiasing, ambient occlusion, fullscreen,
// vsync) as one service: a registry of named settings, each with a type, a range or a list of choices, and a getter and
// a setter onto the engine. Anything that shows or changes an option (the pause menu's document, a menu a game builds,
// a script) goes through here, so there is one place that knows what an option is and where it is saved.
//
//   engine.settings().set("msaa", 4.0);        // applies it, then keeps it in the save data
//   engine.settings().step("resolution", 1);   // the next window size
//   engine.settings().label("msaa");           // "MSAA 4x"
//
// Lua's `settings` table is this class (see scripting/lua), reached from C++ as engine.settings().
//
// Saved choices are applied when the game starts, whether or not any menu is used (Engine::run, before the game's
// setup), and again when the game names itself (Engine::setGameName). The order of precedence: the engine's defaults,
// then the game's (project.json's "window" and "graphics", or what the code configured before run), then the player's
// saved choice. The values are kept under the same "engine.*" keys they have always had, so old saves still work.
//
// A game has options of its own beside the engine's, declared before its menus are made (add):
//
//   PlayerOption difficulty;
//   difficulty.title = "Difficulty";
//   difficulty.choices = {"Easy", "Normal", "Hard"};
//   difficulty.defaultValue = std::string("Normal");
//   engine.settings().add("difficulty", difficulty);
//
// The engine's are listed in engineSettings.cpp: adding one there is one entry.

#include "foundation/ecs/systemManager.h"
#include <functional>
#include <memory>
#include <string>
#include <variant>
#include <vector>

class Engine;

struct PlayerOption;

class PlayerSettings : public BaseSystem {
public:
  // A number, a boolean, or a string (the choice of a list can be a number, like the MSAA samples, or a string)
  using Value = std::variant<bool, double, std::string>;
  enum class Kind { Number, Bool, Choice };
  struct Range {
    double min = 0.0;
    double max = 1.0;
    double step = 0.0;
  };

  explicit PlayerSettings(Engine &engine);
  ~PlayerSettings() override;

  // An option of the game's own, from here on like the engine's: in menus (settings.<name>), in Lua, in the UI Editor's
  // lists and in the save data ("engine.settings.<name>"). It has what the player chose, or its default. The name is
  // made of letters, digits and _. Again for the same name (a script that is read again) it is described anew and
  // keeps the player's choice. False for a name of the engine's, or a description that makes no sense (see the log).
  bool add(const std::string &name, const PlayerOption &option);

  // Every setting's name, in the order menus show them
  std::vector<std::string> names() const;
  bool has(const std::string &name) const;
  Kind kind(const std::string &name) const;
  // Min, max and step of a number (zeros for the others)
  Range range(const std::string &name) const;
  // What people call it ("Reflections (SSR)"), the kind of option it is ("Language", "Sound", "Screen", "Graphics",
  // "Controls", "Advanced", "Game" or the game's own), and what it does in a sentence
  std::string title(const std::string &name) const;
  std::string group(const std::string &name) const;
  std::string description(const std::string &name) const;

  // What the engine uses now: a number (rounded to its step), a boolean, or for a list the choice's value. A name that
  // is not a setting gives false.
  Value get(const std::string &name);
  // Applies it, then keeps what took effect in the save data (written when the menu closes, or the game quits). A
  // number is clamped and rounded to its step; a boolean also takes a number (0 is false) or "true"/"false"; a choice
  // takes one of its values (a number snaps down to the nearest value) or its display text. False for an unknown
  // name or a value that does not fit.
  bool set(const std::string &name, const Value &value);
  // One step up (+1) or down (-1): a number by its step (stops at the ends), a choice to the next one (around the
  // ends, skipping what the engine refuses, like MSAA levels the GPU lacks), a boolean flips. Saved like set.
  bool step(const std::string &name, int direction);

  // The display texts of the choices of a list, in order (empty for a number or a boolean)
  std::vector<std::string> choices(const std::string &name);
  // What to show for the current value: "MSAA 4x", "1920 x 1080", "75%", "On"
  std::string label(const std::string &name);
  // Whether it matters now: false for what has no effect in the current state (FSR's sharpness while FSR is off or
  // the scene is drawn at full size, the window's size in fullscreen)
  bool enabled(const std::string &name);

  // Back to the game's default (what the engine had before the saved choices were applied), and out of the save data
  void reset(const std::string &name);
  void resetAll();

  // Called with the name of an option that has another value because of set, step, reset or a menu, once for each when
  // several do ("quality" sets others); one of the
  // game's own also when the save data is another (Engine::setGameName). (Lua scripts define
  // onSettingChanged(name, value) instead.)
  void onChanged(std::function<void(const std::string &name)> callback);

private:
  friend class Engine;

  // Remembers the current values as the defaults (once), and applies what the save data holds. The window's size is
  // not applied here: Engine::startWindow restores it with the window's place.
  void captureDefaults();
  void applySaved();

  struct Impl;
  std::unique_ptr<Impl> m_impl;
};

// What an option of the game's own is (PlayerSettings::add). Its default says which kind: a boolean is an on and off, a
// number goes from min to max, and with choices it is one of those.
struct PlayerOption {
  PlayerSettings::Value defaultValue = false; // of a list: one of the choices; the first when it is left out
  double min = 0.0;
  double max = 1.0;
  double step = 0.0; // 0: any number in between
  std::vector<std::string> choices;
  std::string title;       // empty: made from the name ("cameraSpeed" is "Camera speed")
  std::string group;       // empty: "Game"
  std::string description; // for who makes the menus: the UI Editor shows it
};
