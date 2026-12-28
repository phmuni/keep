#pragma once
// What PlayerSettings is made of, for its two files alone: engineSettings.cpp lists the engine's options, and
// playerSettings.cpp keeps them, the game's own and the player's choices. Games use playerSettings.h.

#include "engine/playerSettings.h"
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class SaveData;

namespace settingsRegistry {
using Value = PlayerSettings::Value;
using Kind = PlayerSettings::Kind;
using Range = PlayerSettings::Range;

struct Choice {
  Value value;
  std::string label;
};

// What people read of an option: menus and the UI Editor show these, not its name
struct About {
  std::string title, group, description;
};

// One choice of an option that stands for several others: the values it gives them
struct Preset {
  Choice choice;
  std::vector<std::pair<std::string, Value>> values;
};

// What one option is and how it reaches the engine and the save data. The functions after saveKey are defaults that
// PlayerSettings fills in when an entry leaves them out.
struct Setting {
  std::string name;
  About about;
  Kind kind = Kind::Bool;
  Range range;
  std::function<std::vector<Choice>()> choices;        // a list: the values and their texts (may change: window sizes)
  std::function<Value()> read;                         // from the engine
  std::function<void(const Value &)> apply;            // onto the engine
  std::function<std::string(const Value &)> format;    // the text of a number or a boolean
  std::function<bool()> enabled;                       // empty: always
  std::string saveKey;                                 // the "engine.*" key in the save data
  std::function<void(SaveData &, const Value &)> save; // empty: the value under saveKey
  std::function<void(SaveData &)> unsave;              // empty: saveKey removed
  std::function<std::optional<Value>(SaveData &)> restore; // empty: the value under saveKey
  std::function<Value()> initial;                          // empty: what the engine had before the saved choices
  std::vector<Preset> presets; // of one that stands for others, which is all it needs: it has no value of its own
  bool ofGame = false;         // made by PlayerSettings::add
};

// The engine's options, in the order menus show them. `automaticLanguage` is the language without a choice.
std::vector<Setting> engineSettings(Engine &engine, std::function<std::string()> automaticLanguage);

double asNumber(const Value &value);
bool asBool(const Value &value);
std::string asString(const Value &value);
std::string percentText(double value); // 0.75: "75%"
std::string onOff(const Value &value);
} // namespace settingsRegistry
