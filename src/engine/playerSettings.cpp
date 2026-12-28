// The player's options: how they are applied, kept and restored, and those a game adds. See playerSettings.h; the
// engine's are listed in engineSettings.cpp.

#include "engine/playerSettings.h"

#include "engine/engine.h"
#include "engine/settingsRegistry.h"
#include "foundation/logger.h"
#include "scripting/scriptSystem.h"
#include "systems/scene/saveData.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>

namespace settingsRegistry {
double asNumber(const Value &value) {
  if (const double *number = std::get_if<double>(&value))
    return *number;
  if (const bool *flag = std::get_if<bool>(&value))
    return *flag ? 1.0 : 0.0;
  return std::strtod(std::get<std::string>(value).c_str(), nullptr);
}
bool asBool(const Value &value) {
  if (const bool *flag = std::get_if<bool>(&value))
    return *flag;
  if (const double *number = std::get_if<double>(&value))
    return *number != 0.0;
  const std::string &text = std::get<std::string>(value);
  return text == "true" || text == "on" || text == "On" || text == "1";
}
std::string asString(const Value &value) {
  if (const std::string *text = std::get_if<std::string>(&value))
    return *text;
  if (const bool *flag = std::get_if<bool>(&value))
    return *flag ? "true" : "false";
  char text[32];
  std::snprintf(text, sizeof(text), "%g", std::get<double>(value));
  return text;
}
std::string percentText(double value) { return std::to_string(static_cast<int>(std::lround(value * 100.0))) + "%"; }
std::string onOff(const Value &value) { return asBool(value) ? "On" : "Off"; }
} // namespace settingsRegistry

using namespace settingsRegistry;

namespace {
// "cameraSpeed" and "camera_speed": "Camera speed"
std::string titleFrom(const std::string &name) {
  const auto upper = [&name](size_t i) { return i < name.size() && std::isupper(static_cast<unsigned char>(name[i])); };
  std::string title;
  for (size_t i = 0; i < name.size(); ++i) {
    // A word starts at a capital after a small letter, and at the last of several ("FOVScale")
    const bool word = upper(i) && i > 0 && (!upper(i - 1) || (i + 1 < name.size() && !upper(i + 1)));
    if ((word || name[i] == '_') && !title.empty() && title.back() != ' ')
      title += ' ';
    const auto letter = static_cast<unsigned char>(name[i]);
    if (letter != '_')
      title += static_cast<char>(title.empty() ? std::toupper(letter) : std::tolower(letter));
  }
  if (!title.empty() && title.back() == ' ')
    title.pop_back();
  return title;
}

bool sameValue(const Value &a, const Value &b) {
  if (a.index() != b.index())
    return false;
  if (const double *number = std::get_if<double>(&a))
    return std::fabs(*number - std::get<double>(b)) < 1e-9;
  return a == b;
}

// A number clamped to its range and rounded to its step; written the way a person would (0.49, not 0.4900000001)
double snap(double value, const Range &range) {
  value = std::clamp(value, range.min, range.max);
  if (range.step <= 0.0)
    return value;
  const double inverse = std::round(1.0 / range.step);
  if (std::fabs(inverse * range.step - 1.0) < 1e-9)
    return std::clamp(std::round(value * inverse) / inverse, range.min, range.max);
  return std::clamp(range.min + std::round((value - range.min) / range.step) * range.step, range.min, range.max);
}

nlohmann::json toJson(const Value &value, Kind kind) {
  if (const bool *flag = std::get_if<bool>(&value))
    return *flag;
  if (const double *number = std::get_if<double>(&value)) {
    // A list's numbers (MSAA samples) are whole; a number is kept as it is
    if (kind == Kind::Choice && std::floor(*number) == *number)
      return static_cast<long long>(*number);
    return *number;
  }
  return std::get<std::string>(value);
}
} // namespace

struct PlayerSettings::Impl {
  explicit Impl(Engine &e) : engine(e) {
    for (Setting &setting : engineSettings(e, [&e] { return e.language().automatic(); }))
      add(std::move(setting));
  }

  Engine &engine;
  std::deque<Setting> settings; // an entry stays where it is when another is added, by a script that hears a change
  std::function<void(const std::string &)> changed;
  std::map<std::string, Value> defaults;
  std::set<std::string> appliedFromSave; // what the save data changed, to put back if the game's save changes
  bool defaultsCaptured = false;

  SaveData &save() { return engine.save().values(); }

  const Setting *find(const std::string &name) const {
    for (const Setting &setting : settings)
      if (setting.name == name)
        return &setting;
    return nullptr;
  }

  // --- The options -------------------------------------------------------------------------------------------------

  Setting &add(Setting setting) {
    if (!setting.presets.empty())
      standForOthers(setting);
    if (!setting.save)
      setting.save = [key = setting.saveKey, kind = setting.kind](SaveData &data, const Value &value) {
        data.setJson(key, toJson(value, kind));
      };
    if (!setting.unsave)
      setting.unsave = [key = setting.saveKey](SaveData &data) { data.remove(key); };
    if (!setting.restore)
      setting.restore = [key = setting.saveKey](SaveData &data) -> std::optional<Value> {
        if (!data.has(key))
          return std::nullopt;
        const nlohmann::json json = data.getJson(key);
        if (json.is_boolean())
          return Value(json.get<bool>());
        if (json.is_number())
          return Value(json.get<double>());
        if (json.is_string())
          return Value(json.get<std::string>());
        return std::nullopt;
      };
    for (Setting &known : settings)
      if (known.name == setting.name) {
        known = std::move(setting);
        return known;
      }
    settings.push_back(std::move(setting));
    return settings.back();
  }

  // One of the game's: its value is kept here
  void addOwn(const std::string &name, const PlayerOption &option, Kind kind, const Value &initial) {
    Setting setting;
    setting.name = name;
    setting.kind = kind;
    setting.ofGame = true;
    setting.about = {option.title.empty() ? titleFrom(name) : option.title,
                     option.group.empty() ? "Game" : option.group, option.description};
    setting.saveKey = "engine.settings." + name;
    if (kind == Kind::Number) {
      setting.range = {option.min, option.max, option.step};
      const bool share = option.min == 0.0 && option.max == 1.0;
      setting.format = [share](const Value &value) { return share ? percentText(asNumber(value)) : asString(value); };
    } else if (kind == Kind::Bool) {
      setting.format = onOff;
    } else {
      std::vector<Choice> choices;
      for (const std::string &choice : option.choices)
        choices.push_back({Value(choice), choice});
      setting.choices = [choices] { return choices; };
    }
    const auto held = std::make_shared<Value>(initial);
    setting.read = [held] { return *held; };
    setting.apply = [held](const Value &value) { *held = value; };
    setting.initial = [initial] { return initial; };
    const Setting &added = add(std::move(setting));
    // Saved when it was another kind of option (the game's next version): any text would do for an on and off
    if (const std::optional<Value> saved = added.restore(save());
        saved && (kind != Kind::Bool || std::holds_alternative<bool>(*saved)))
      if (const std::optional<Value> value = coerce(added, *saved)) {
        added.apply(*value);
        appliedFromSave.insert(name);
      }
  }

  // Does something that changes `name`, then tells of it and of every other option that changed with it: an overall
  // quality changes several, and is another when one of those is. Told once all is done: whoever hears it may change
  // others, or add one.
  template <typename Change> void telling(std::string name, Change change) {
    std::vector<std::pair<std::string, Value>> before;
    for (const Setting &setting : settings)
      before.emplace_back(setting.name, current(setting));
    change();
    std::vector<std::string> others;
    bool itself = false;
    for (const auto &[known, value] : before)
      if (!sameValue(value, current(*find(known)))) {
        if (known == name)
          itself = true;
        else
          others.push_back(known);
      }
    if (itself)
      tell(name);
    for (const std::string &other : others)
      tell(other);
  }
  void tell(const std::string &name) {
    if (changed)
      changed(name);
    engine.scripts().settingChanged(name);
  }

  // --- One that stands for others ----------------------------------------------------------------------------------

  // It reads as the choice whose values the others have, or "custom"; they are what is applied and saved
  void standForOthers(Setting &setting) {
    const std::vector<Preset> presets = setting.presets;
    setting.read = [this, presets] {
      for (const Preset &preset : presets)
        if (std::all_of(preset.values.begin(), preset.values.end(),
                        [this](const auto &wanted) { return sameValue(current(*find(wanted.first)), wanted.second); }))
          return preset.choice.value;
      return Value(std::string("custom"));
    };
    setting.choices = [presets, read = setting.read] {
      std::vector<Choice> choices;
      for (const Preset &preset : presets)
        choices.push_back(preset.choice);
      if (read() == Value(std::string("custom"))) // no choice to go to, only what it is now
        choices.push_back({Value(std::string("custom")), "Custom"});
      return choices;
    };
    const auto applied = std::make_shared<std::vector<std::string>>(); // what the last choice set: all it saves
    setting.apply = [this, presets, applied](const Value &value) {
      applied->clear();
      for (const Preset &preset : presets)
        if (preset.choice.value == value)
          for (const auto &[name, wanted] : preset.values) {
            find(name)->apply(wanted);
            applied->push_back(name);
          }
    };
    setting.save = [this, applied](SaveData &, const Value &) {
      for (const std::string &name : *applied)
        persist(*find(name));
    };
    setting.unsave = [](SaveData &) {};
    setting.restore = [](SaveData &) -> std::optional<Value> { return std::nullopt; }; // each restores its own
  }

  static std::set<std::string> partsOf(const Setting &setting) {
    std::set<std::string> names;
    for (const Preset &preset : setting.presets)
      for (const auto &[name, value] : preset.values)
        names.insert(name);
    return names;
  }

  // --- Values ------------------------------------------------------------------------------------------------------

  std::vector<Choice> choicesOf(const Setting &setting) const {
    return setting.choices ? setting.choices() : std::vector<Choice>{};
  }

  // What was asked for, as a value this setting holds; nothing when it does not fit
  std::optional<Value> coerce(const Setting &setting, const Value &requested) const {
    switch (setting.kind) {
    case Kind::Bool:
      return Value(asBool(requested));
    case Kind::Number:
      if (std::holds_alternative<bool>(requested))
        return std::nullopt;
      if (const std::string *text = std::get_if<std::string>(&requested)) {
        char *end = nullptr;
        std::strtod(text->c_str(), &end);
        if (text->empty() || *end != '\0')
          return std::nullopt;
      }
      if (std::isnan(asNumber(requested))) // clamping keeps NaN: it would reach a buffer size or a volume
        return std::nullopt;
      return Value(snap(asNumber(requested), setting.range));
    case Kind::Choice: {
      const std::vector<Choice> choices = choicesOf(setting);
      for (const Choice &choice : choices)
        if (sameValue(choice.value, requested))
          return choice.value;
      if (const std::string *text = std::get_if<std::string>(&requested))
        for (const Choice &choice : choices)
          if (choice.label == *text)
            return choice.value;
      if (std::holds_alternative<double>(requested)) { // numbers snap down, as the engine does for MSAA
        const double wanted = std::get<double>(requested);
        const Choice *best = nullptr;
        for (const Choice &choice : choices) {
          if (!std::holds_alternative<double>(choice.value))
            continue;
          const double number = std::get<double>(choice.value);
          if (number <= wanted && (!best || number > std::get<double>(best->value)))
            best = &choice;
        }
        if (!best) // below the lowest: the lowest
          for (const Choice &choice : choices)
            if (std::holds_alternative<double>(choice.value) &&
                (!best || std::get<double>(choice.value) < std::get<double>(best->value)))
              best = &choice;
        if (best)
          return best->value;
      }
      return std::nullopt;
    }
    }
    return std::nullopt;
  }

  Value current(const Setting &setting) const {
    Value value = setting.read();
    if (setting.kind == Kind::Number)
      return Value(snap(asNumber(value), setting.range));
    return value;
  }

  void persist(const Setting &setting) { setting.save(save(), current(setting)); }

  // --- Defaults and the save data ----------------------------------------------------------------------------------

  void captureDefaults() {
    if (defaultsCaptured)
      return;
    defaultsCaptured = true;
    for (const Setting &setting : settings)
      if (!setting.initial)
        defaults[setting.name] = setting.read();
  }

  void applyDefault(const Setting &setting) {
    captureDefaults();
    setting.apply(setting.initial ? setting.initial() : defaults[setting.name]);
  }

  // To its default, and out of the save data
  void putBack(const Setting &setting) {
    applyDefault(setting);
    setting.unsave(save());
    appliedFromSave.erase(setting.name);
  }

  void applySaved() {
    captureDefaults();
    SaveData &data = save();
    std::vector<std::string> others; // of the game's, which only hears of them this way
    for (const Setting &setting : settings) {
      const Value before = setting.ofGame ? setting.read() : Value(false);
      const std::optional<Value> saved = setting.restore(data);
      const bool otherKind =
          setting.ofGame && setting.kind == Kind::Bool && saved && !std::holds_alternative<bool>(*saved);
      const std::optional<Value> value = saved && !otherKind ? coerce(setting, *saved) : std::nullopt;
      if (value) {
        setting.apply(*value);
        appliedFromSave.insert(setting.name);
      } else if (appliedFromSave.erase(setting.name)) {
        applyDefault(setting); // the game's save changed (setGameName): this one is not in the new one
      }
      if (setting.ofGame && !sameValue(before, setting.read()))
        others.push_back(setting.name);
    }
    for (const std::string &name : others)
      tell(name);
  }
};

PlayerSettings::PlayerSettings(Engine &engine) : m_impl(std::make_unique<Impl>(engine)) {}
PlayerSettings::~PlayerSettings() = default;

bool PlayerSettings::add(const std::string &name, const PlayerOption &option) {
  const auto refuse = [&name](const char *why) {
    LOG_W("[PlayerSettings] The option \"%s\" was not added: %s", name.c_str(), why);
    return false;
  };
  if (name.empty() || !std::isalpha(static_cast<unsigned char>(name[0])) ||
      !std::all_of(name.begin(), name.end(), [](unsigned char c) { return c < 128 && (std::isalnum(c) || c == '_'); }))
    return refuse("a name is made of letters, digits and _, and starts with a letter");
  if (const Setting *known = m_impl->find(name); known && !known->ofGame)
    return refuse("the engine has one of that name");
  if (!option.choices.empty()) {
    const std::string *chosen = std::get_if<std::string>(&option.defaultValue);
    if (!chosen && !sameValue(option.defaultValue, PlayerOption().defaultValue))
      return refuse("the default of a list is one of its choices");
    if (chosen && std::find(option.choices.begin(), option.choices.end(), *chosen) == option.choices.end())
      return refuse("its default is not one of its choices");
    m_impl->addOwn(name, option, Kind::Choice, Value(chosen ? *chosen : option.choices.front()));
    return true;
  }
  if (std::holds_alternative<bool>(option.defaultValue)) {
    m_impl->addOwn(name, option, Kind::Bool, option.defaultValue);
    return true;
  }
  const double *number = std::get_if<double>(&option.defaultValue);
  if (!number)
    return refuse("a text is for one that has choices");
  if (!std::isfinite(*number) || !std::isfinite(option.min) || !std::isfinite(option.max) ||
      !std::isfinite(option.step) || option.min >= option.max || option.step < 0.0)
    return refuse("its min has to be below its max, and its step not below 0");
  m_impl->addOwn(name, option, Kind::Number, Value(snap(*number, {option.min, option.max, option.step})));
  return true;
}

std::vector<std::string> PlayerSettings::names() const {
  std::vector<std::string> names;
  for (const Setting &setting : m_impl->settings)
    names.push_back(setting.name);
  return names;
}

bool PlayerSettings::has(const std::string &name) const { return m_impl->find(name) != nullptr; }

PlayerSettings::Kind PlayerSettings::kind(const std::string &name) const {
  const Setting *setting = m_impl->find(name);
  return setting ? setting->kind : Kind::Bool;
}

PlayerSettings::Range PlayerSettings::range(const std::string &name) const {
  const Setting *setting = m_impl->find(name);
  return setting && setting->kind == Kind::Number ? setting->range : Range{0.0, 0.0, 0.0};
}

std::string PlayerSettings::title(const std::string &name) const {
  const Setting *setting = m_impl->find(name);
  return setting ? setting->about.title : std::string();
}
std::string PlayerSettings::group(const std::string &name) const {
  const Setting *setting = m_impl->find(name);
  return setting ? setting->about.group : std::string();
}
std::string PlayerSettings::description(const std::string &name) const {
  const Setting *setting = m_impl->find(name);
  return setting ? setting->about.description : std::string();
}

void PlayerSettings::onChanged(std::function<void(const std::string &)> callback) {
  m_impl->changed = std::move(callback);
}

PlayerSettings::Value PlayerSettings::get(const std::string &name) {
  const Setting *setting = m_impl->find(name);
  return setting ? m_impl->current(*setting) : Value(false);
}

bool PlayerSettings::set(const std::string &name, const Value &value) {
  const Setting *setting = m_impl->find(name);
  if (!setting)
    return false;
  const std::optional<Value> coerced = m_impl->coerce(*setting, value);
  if (!coerced) {
    LOG_W("[PlayerSettings] %s: that value does not fit", name.c_str());
    return false;
  }
  m_impl->captureDefaults();
  m_impl->telling(name, [&] {
    setting->apply(*coerced);
    m_impl->persist(*setting); // what took effect (the GPU may have another MSAA count), not what was asked for
  });
  return true;
}

bool PlayerSettings::step(const std::string &name, int direction) {
  const Setting *setting = m_impl->find(name);
  if (!setting || direction == 0)
    return false;
  const int sign = direction > 0 ? 1 : -1;
  switch (setting->kind) {
  case Kind::Bool:
    return set(name, Value(!asBool(get(name))));
  case Kind::Number: {
    const double unit =
        setting->range.step > 0.0 ? setting->range.step : (setting->range.max - setting->range.min) / 20.0;
    return set(name, Value(asNumber(get(name)) + sign * unit));
  }
  case Kind::Choice: {
    const std::vector<Choice> choices = m_impl->choicesOf(*setting);
    const int count = static_cast<int>(choices.size());
    if (count == 0)
      return false;
    m_impl->captureDefaults();
    const Value before = setting->read();
    int index = -1;
    for (int i = 0; i < count; ++i)
      if (sameValue(choices[i].value, before))
        index = i;
    if (index < 0) // not on the list: the first one going up, the last going down
      index = sign > 0 ? -1 : count;
    // The next one the engine takes: a level the GPU does not have leaves things as they were, so on to the next
    m_impl->telling(name, [&] {
      for (int i = 1; i <= count; ++i) {
        const int next = ((index + sign * i) % count + count) % count;
        setting->apply(choices[next].value);
        if (!sameValue(setting->read(), before))
          break;
      }
      m_impl->persist(*setting);
    });
    return true;
  }
  }
  return false;
}

std::vector<std::string> PlayerSettings::choices(const std::string &name) {
  std::vector<std::string> labels;
  if (const Setting *setting = m_impl->find(name))
    for (const Choice &choice : m_impl->choicesOf(*setting))
      labels.push_back(choice.label);
  return labels;
}

std::string PlayerSettings::label(const std::string &name) {
  const Setting *setting = m_impl->find(name);
  if (!setting)
    return "";
  const Value value = m_impl->current(*setting);
  if (setting->kind == Kind::Choice) {
    for (const Choice &choice : m_impl->choicesOf(*setting))
      if (sameValue(choice.value, value))
        return choice.label;
    return asString(value);
  }
  return setting->format ? setting->format(value) : asString(value);
}

bool PlayerSettings::enabled(const std::string &name) {
  const Setting *setting = m_impl->find(name);
  return setting && (!setting->enabled || setting->enabled());
}

void PlayerSettings::reset(const std::string &name) {
  const Setting *setting = m_impl->find(name);
  if (!setting)
    return;
  m_impl->telling(name, [&] {
    m_impl->putBack(*setting);
    for (const std::string &part : Impl::partsOf(*setting))
      m_impl->putBack(*m_impl->find(part));
  });
}

void PlayerSettings::resetAll() {
  for (const std::string &name : names())
    reset(name);
}

void PlayerSettings::captureDefaults() { m_impl->captureDefaults(); }
void PlayerSettings::applySaved() { m_impl->applySaved(); }
