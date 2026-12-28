// The player's options: the registry of settings and how they are applied, kept and restored. See playerSettings.h.

#include "engine/playerSettings.h"

#include "engine/engine.h"
#include "foundation/logger.h"
#include "rendering/renderer.h"
#include "scripting/scriptSystem.h"
#include "systems/audio/audioSystem.h"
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

namespace {
using Value = PlayerSettings::Value;
using Kind = PlayerSettings::Kind;
using Range = PlayerSettings::Range;

struct Choice {
  Value value;
  std::string label;
};

// What one option is and how it reaches the engine and the save data. The functions after saveKey are defaults filled
// in by add() when an entry leaves them out.
struct Setting {
  std::string name;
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
  std::string title, group, description;                   // empty in an entry: from kAbout
  bool ofGame = false;                                     // made by add()
};

// The engine's options for people: menus and the UI Editor show these, not the names
struct About {
  const char *name, *title, *group, *description;
};
constexpr About kAbout[] = {
    {"language", "Language", "Language", "The language of the game's texts: one of those in assets/languages/"},
    {"masterVolume", "Master volume", "Sound", "Of everything that is heard"},
    {"musicVolume", "Music volume", "Sound", "Of the music alone"},
    {"effectsVolume", "Effects volume", "Sound", "Of steps, blows, doors and the other sounds"},
    {"voiceVolume", "Voice volume", "Sound", "Of what the characters say"},
    {"resolution", "Window size", "Screen", "The size of the window; it does nothing in fullscreen"},
    {"fullscreen", "Fullscreen", "Screen", "The whole display, with no window"},
    {"vsync", "VSync", "Screen", "Waits for the display: no torn picture, and no more frames than it shows"},
    {"renderScale", "Render scale", "Screen", "How many pixels the 3D scene is drawn with. Less is faster and softer"},
    {"dynamicResolution", "Dynamic resolution", "Screen",
     "Lowers the render scale by itself to keep the target frame rate"},
    {"targetFps", "Target frame rate", "Screen", "What the dynamic resolution aims for"},
    {"msaa", "Smooth edges (MSAA)", "Graphics",
     "Softens the edges of the models. The most precise, and it costs the most"},
    {"fxaa", "Smooth edges, cheap (FXAA)", "Graphics", "Softens the edges of the finished picture. It blurs a little"},
    {"taa", "Smooth edges over time (TAA)", "Graphics", "Softens edges and flicker with the frames before"},
    {"fsr", "Upscaling (FSR)", "Graphics", "Makes a render scale below 100% look sharper; not with TAA"},
    {"fsrSharpness", "Upscaling softness (FSR)", "Graphics", "0 is the sharpest; more sharpens less"},
    {"ssr", "Reflections (SSR)", "Graphics", "Wet floors and polished surfaces reflect what is on the screen"},
    {"ssrQuality", "Reflections quality (SSR)", "Graphics", "How finely the reflections are looked for"},
    {"ssrHalfResolution", "Reflections at half size (SSR)", "Graphics", "Faster and softer reflections"},
    {"ssao", "Ambient occlusion (SSAO)", "Graphics", "Soft shadows in corners and where things touch"},
    {"ssaoQuality", "Ambient occlusion quality", "Graphics", "How finely those shadows are made"},
    {"ssaoMethod", "Ambient occlusion method", "Graphics", "SSAO is the simple one, GTAO the more faithful one"},
    {"volumetricFog", "Fog with light", "Graphics", "Fog that lamps and the sun show in, where a scene has it"},
    {"depthOfField", "Focus blur", "Graphics", "The blur of what a camera has out of focus"},
    {"grassDensity", "Grass density", "Graphics", "How much of the grass there is"},
    {"lodBias", "Distant detail", "Graphics", "How soon far models get simpler: more is faster, 0 never does it"},
    {"occlusionCulling", "Skip what is hidden", "Graphics", "Does not draw what is behind walls. It looks the same"},
};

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

std::string percentText(double value) { return std::to_string(static_cast<int>(std::lround(value * 100.0))) + "%"; }
std::string twoDecimals(double value) {
  char text[16];
  std::snprintf(text, sizeof(text), "%.2f", value);
  return text;
}
std::string onOff(const Value &value) { return asBool(value) ? "On" : "Off"; }

std::string sizeText(const glm::ivec2 &size) { return std::to_string(size.x) + " x " + std::to_string(size.y); }
std::optional<glm::ivec2> parseSize(const std::string &text) {
  int width = 0, height = 0;
  if (std::sscanf(text.c_str(), "%d x %d", &width, &height) == 2 && width > 0 && height > 0)
    return glm::ivec2(width, height);
  return std::nullopt;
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
  explicit Impl(Engine &e) : engine(e) { registerSettings(); }

  Engine &engine;
  std::deque<Setting> settings; // an entry stays where it is when another is added, by a script that hears a change
  std::function<void(const std::string &)> changed;
  std::map<std::string, Value> defaults;
  std::set<std::string> appliedFromSave; // what the save data changed, to put back if the game's save changes
  bool defaultsCaptured = false;

  AudioSystem &audio() { return engine.getSystemManager().getSystem<AudioSystem>(); }
  SaveData &save() { return engine.save().values(); }

  const Setting *find(const std::string &name) const {
    for (const Setting &setting : settings)
      if (setting.name == name)
        return &setting;
    return nullptr;
  }

  // --- The registry: one entry per option. A new option is a new call here. ----------------------------------------

  Setting &add(Setting setting) {
    for (const About &about : kAbout)
      if (setting.title.empty() && setting.name == about.name) {
        setting.title = about.title;
        setting.group = about.group;
        setting.description = about.description;
      }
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
    setting.title = option.title.empty() ? titleFrom(name) : option.title;
    setting.group = option.group.empty() ? "Game" : option.group;
    setting.description = option.description;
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

  // Told once everything about the change is done: whoever hears it may change others, or add one
  void tell(const std::string &name) {
    if (changed)
      changed(name);
    engine.scripts().settingChanged(name);
  }

  void addVolume(const char *name, const char *key, std::function<float()> read, std::function<void(float)> apply) {
    Setting setting;
    setting.name = name;
    setting.kind = Kind::Number;
    setting.range = {0.0, 1.0, 0.01};
    setting.saveKey = key;
    setting.read = [read] { return Value(static_cast<double>(read())); };
    setting.apply = [apply](const Value &value) { apply(static_cast<float>(asNumber(value))); };
    setting.format = [](const Value &value) { return percentText(asNumber(value)); };
    add(std::move(setting));
  }

  void addToggle(const char *name, const char *key, std::function<bool()> read, std::function<void(bool)> apply,
                 std::function<bool()> enabled = {}) {
    Setting setting;
    setting.name = name;
    setting.kind = Kind::Bool;
    setting.saveKey = key;
    setting.read = [read] { return Value(read()); };
    setting.apply = [apply](const Value &value) { apply(asBool(value)); };
    setting.format = onOff;
    setting.enabled = std::move(enabled);
    add(std::move(setting));
  }

  // The languages the game has. With none for what its texts are written in (GameLanguage's default), that is a choice
  // too.
  std::vector<Choice> languages() {
    std::vector<Choice> choices;
    bool hasDefault = false;
    for (const GameLanguage::Language &language : engine.language().list()) {
      choices.push_back({Value(language.id), language.name});
      hasDefault = hasDefault || language.id == engine.language().defaultLanguage();
    }
    if (!choices.empty() && !hasDefault)
      choices.insert(choices.begin(), {Value(std::string()), "Original"});
    return choices;
  }

  void registerSettings() {
    {
      Setting setting;
      setting.name = "language";
      setting.kind = Kind::Choice;
      setting.saveKey = "engine.language";
      setting.choices = [this] { return languages(); };
      setting.read = [this] { return Value(engine.language().current()); };
      setting.apply = [this](const Value &value) { engine.language().set(asString(value)); };
      setting.enabled = [this] { return languages().size() > 1; };
      setting.initial = [this] { return Value(engine.language().automatic()); };
      add(std::move(setting));
    }
    addVolume(
        "masterVolume", "engine.volume.master", [this] { return audio().getMasterVolume(); },
        [this](float volume) { audio().setMasterVolume(volume); });
    addVolume(
        "musicVolume", "engine.volume.music", [this] { return audio().getBusVolume(AudioSystem::Bus::Music); },
        [this](float volume) { audio().setBusVolume(AudioSystem::Bus::Music, volume); });
    addVolume(
        "effectsVolume", "engine.volume.effects", [this] { return audio().getBusVolume(AudioSystem::Bus::Effects); },
        [this](float volume) { audio().setBusVolume(AudioSystem::Bus::Effects, volume); });
    addVolume(
        "voiceVolume", "engine.volume.voice", [this] { return audio().getBusVolume(AudioSystem::Bus::Voice); },
        [this](float volume) { audio().setBusVolume(AudioSystem::Bus::Voice, volume); });

    // The window's size: the 16:9 sizes that fit the display, and the window's own when it is not one of them (it was
    // dragged). Kept as the two keys the engine also remembers the window's place under (Engine::startWindow).
    {
      Setting setting;
      setting.name = "resolution";
      setting.kind = Kind::Choice;
      setting.saveKey = "engine.window.width";
      setting.choices = [this] {
        std::vector<glm::ivec2> sizes = engine.resolutions();
        const glm::ivec2 current = engine.windowSize();
        if (std::find(sizes.begin(), sizes.end(), current) == sizes.end())
          sizes.push_back(current);
        std::sort(sizes.begin(), sizes.end(), [](const glm::ivec2 &a, const glm::ivec2 &b) {
          return static_cast<long long>(a.x) * a.y < static_cast<long long>(b.x) * b.y;
        });
        std::vector<Choice> choices;
        for (const glm::ivec2 &size : sizes)
          choices.push_back({Value(sizeText(size)), sizeText(size)});
        return choices;
      };
      setting.read = [this] { return Value(sizeText(engine.windowSize())); };
      setting.apply = [this](const Value &value) {
        if (engine.isFullscreen()) // the size is the display's then; the window keeps its own for when it comes back
          return;
        if (const auto size = parseSize(asString(value)))
          engine.setWindowSize(size->x, size->y);
      };
      setting.enabled = [this] { return !engine.isFullscreen(); };
      setting.save = [](SaveData &data, const Value &value) {
        if (const auto size = parseSize(asString(value))) {
          data.set("engine.window.width", size->x);
          data.set("engine.window.height", size->y);
        }
      };
      setting.unsave = [](SaveData &data) {
        data.remove("engine.window.width");
        data.remove("engine.window.height");
      };
      // Applied with the window's place, when it is shown (Engine::startWindow)
      setting.restore = [](SaveData &) -> std::optional<Value> { return std::nullopt; };
      add(std::move(setting));
    }

    {
      Setting setting;
      setting.name = "renderScale";
      setting.kind = Kind::Number;
      setting.range = {Renderer::kMinRenderScale, Renderer::kMaxRenderScale, 0.05};
      setting.saveKey = "engine.renderScale";
      setting.read = [this] { return Value(static_cast<double>(engine.graphics().renderScale())); };
      setting.apply = [this](const Value &value) {
        engine.graphics().setRenderScale(static_cast<float>(asNumber(value)));
      };
      setting.format = [](const Value &value) { return percentText(asNumber(value)); };
      add(std::move(setting));
    }

    addToggle(
        "dynamicResolution", "engine.dynamicResolution",
        [this] { return engine.graphics().dynamicResolution().enabled; },
        [this](bool on) {
          DynamicResolutionSettings current = engine.graphics().dynamicResolution();
          current.enabled = on;
          engine.graphics().setDynamicResolution(current);
        });
    {
      Setting setting;
      setting.name = "targetFps";
      setting.kind = Kind::Choice;
      setting.saveKey = "engine.targetFps";
      setting.choices = [this] {
        std::vector<double> rates = {30.0, 60.0, 90.0, 120.0, 144.0};
        const double current = engine.graphics().dynamicResolution().targetFps; // the game's own, when it is another
        if (std::find(rates.begin(), rates.end(), current) == rates.end())
          rates.push_back(current);
        std::sort(rates.begin(), rates.end());
        std::vector<Choice> choices;
        for (double rate : rates)
          choices.push_back({Value(rate), std::to_string(std::lround(rate)) + " FPS"});
        return choices;
      };
      setting.read = [this] { return Value(static_cast<double>(engine.graphics().dynamicResolution().targetFps)); };
      setting.apply = [this](const Value &value) {
        DynamicResolutionSettings current = engine.graphics().dynamicResolution();
        current.targetFps = static_cast<float>(asNumber(value));
        engine.graphics().setDynamicResolution(current);
      };
      setting.enabled = [this] { return engine.graphics().dynamicResolution().enabled; };
      add(std::move(setting));
    }

    {
      Setting setting;
      setting.name = "msaa";
      setting.kind = Kind::Choice;
      setting.saveKey = "engine.msaa";
      setting.choices = [] {
        return std::vector<Choice>{
            {Value(0.0), "Off"}, {Value(2.0), "MSAA 2x"}, {Value(4.0), "MSAA 4x"}, {Value(8.0), "MSAA 8x"}};
      };
      setting.read = [this] { return Value(static_cast<double>(engine.graphics().msaa())); };
      setting.apply = [this](const Value &value) { engine.graphics().setMsaa(static_cast<int>(asNumber(value))); };
      add(std::move(setting));
    }

    addToggle(
        "fxaa", "engine.fxaa", [this] { return engine.graphics().fxaa(); },
        [this](bool on) { engine.graphics().setFxaa(on); });
    addToggle(
        "taa", "engine.taa", [this] { return engine.graphics().taa(); },
        [this](bool on) { engine.graphics().setTaa(on); });
    addToggle(
        "ssr", "engine.ssr", [this] { return engine.graphics().ssr(); },
        [this](bool on) { engine.graphics().setSsr(on); });
    {
      Setting setting;
      setting.name = "ssrQuality";
      setting.kind = Kind::Choice;
      setting.saveKey = "engine.ssrQuality";
      setting.choices = [] {
        return std::vector<Choice>{{Value(std::string("low")), "Low"},
                                   {Value(std::string("medium")), "Medium"},
                                   {Value(std::string("high")), "High"}};
      };
      setting.read = [this] { return Value(std::string(ssrQualityName(engine.graphics().ssrSettings().quality))); };
      setting.apply = [this](const Value &value) {
        if (const auto quality = ssrQualityFromName(asString(value))) {
          SsrSettings current = engine.graphics().ssrSettings();
          current.quality = *quality;
          engine.graphics().setSsrSettings(current);
        }
      };
      setting.enabled = [this] { return engine.graphics().ssr(); };
      add(std::move(setting));
    }
    addToggle(
        "ssrHalfResolution", "engine.ssrHalfResolution",
        [this] { return engine.graphics().ssrSettings().halfResolution; },
        [this](bool on) {
          SsrSettings current = engine.graphics().ssrSettings();
          current.halfResolution = on;
          engine.graphics().setSsrSettings(current);
        },
        [this] { return engine.graphics().ssr(); });
    // With TAA on, TAAU upscales and FSR is skipped: the choice is kept but does nothing until TAA is off
    addToggle(
        "fsr", "engine.fsr", [this] { return engine.graphics().fsr(); },
        [this](bool on) { engine.graphics().setFsr(on); }, [this] { return !engine.graphics().taa(); });

    {
      Setting setting;
      setting.name = "fsrSharpness";
      setting.kind = Kind::Number;
      setting.range = {0.0, 2.0, 0.05};
      setting.saveKey = "engine.fsrSharpness";
      setting.read = [this] { return Value(static_cast<double>(engine.graphics().fsrSharpness())); };
      setting.apply = [this](const Value &value) {
        engine.graphics().setFsrSharpness(static_cast<float>(asNumber(value)));
      };
      setting.format = [](const Value &value) { return twoDecimals(asNumber(value)); };
      // FSR sharpens the upscale: it matters while FSR is on, TAA is off and the scene is drawn below full size
      setting.enabled = [this] {
        return engine.graphics().fsr() && !engine.graphics().taa() &&
               (engine.graphics().renderScale() < 1.0f - 1e-4f || engine.graphics().dynamicResolution().enabled);
      };
      add(std::move(setting));
    }

    addToggle(
        "ssao", "engine.ssao", [this] { return engine.graphics().ssao(); },
        [this](bool on) { engine.graphics().setSsao(on); });
    {
      Setting setting;
      setting.name = "ssaoQuality";
      setting.kind = Kind::Choice;
      setting.saveKey = "engine.ssaoQuality";
      setting.choices = [] {
        return std::vector<Choice>{{Value(std::string("low")), "Low"},
                                   {Value(std::string("medium")), "Medium"},
                                   {Value(std::string("high")), "High"}};
      };
      setting.read = [this] { return Value(std::string(ssaoQualityName(engine.graphics().ssaoSettings().quality))); };
      setting.apply = [this](const Value &value) {
        if (const auto quality = ssaoQualityFromName(asString(value))) {
          SsaoSettings current = engine.graphics().ssaoSettings();
          current.quality = *quality;
          engine.graphics().setSsaoSettings(current);
        }
      };
      setting.enabled = [this] { return engine.graphics().ssao(); };
      add(std::move(setting));
    }

    {
      Setting setting;
      setting.name = "ssaoMethod";
      setting.kind = Kind::Choice;
      setting.saveKey = "engine.ssaoMethod";
      setting.choices = [] {
        return std::vector<Choice>{{Value(std::string("ssao")), "SSAO"}, {Value(std::string("gtao")), "GTAO"}};
      };
      setting.read = [this] { return Value(std::string(aoMethodName(engine.graphics().ssaoSettings().method))); };
      setting.apply = [this](const Value &value) {
        if (const auto method = aoMethodFromName(asString(value))) {
          SsaoSettings current = engine.graphics().ssaoSettings();
          current.method = *method;
          engine.graphics().setSsaoSettings(current);
        }
      };
      setting.enabled = [this] { return engine.graphics().ssao(); };
      add(std::move(setting));
    }

    {
      Setting setting;
      setting.name = "volumetricFog";
      setting.kind = Kind::Choice;
      setting.saveKey = "engine.volumetricFog";
      setting.choices = [] {
        return std::vector<Choice>{{Value(std::string("off")), "Off"},
                                   {Value(std::string("low")), "Low"},
                                   {Value(std::string("medium")), "Medium"},
                                   {Value(std::string("high")), "High"}};
      };
      setting.read = [this] {
        return Value(std::string(volumetricFogQualityName(engine.graphics().volumetricFogQuality())));
      };
      setting.apply = [this](const Value &value) {
        if (const auto quality = volumetricFogQualityFromName(asString(value)))
          engine.graphics().setVolumetricFogQuality(*quality);
      };
      add(std::move(setting));
    }

    addToggle(
        "depthOfField", "engine.depthOfField", [this] { return engine.graphics().depthOfField(); },
        [this](bool on) { engine.graphics().setDepthOfField(on); });

    {
      Setting setting;
      setting.name = "grassDensity";
      setting.kind = Kind::Number;
      setting.range = {0.0, 1.0, 0.25};
      setting.saveKey = "engine.grassDensity";
      setting.read = [this] { return Value(static_cast<double>(engine.graphics().grassDensity())); };
      setting.apply = [this](const Value &value) {
        engine.graphics().setGrassDensity(static_cast<float>(asNumber(value)));
      };
      setting.format = [](const Value &value) {
        return asNumber(value) <= 0.0 ? std::string("Off") : percentText(asNumber(value));
      };
      add(std::move(setting));
    }

    {
      Setting setting;
      setting.name = "lodBias";
      setting.kind = Kind::Number;
      setting.range = {0.0, 4.0, 0.25};
      setting.saveKey = "engine.lodBias";
      setting.read = [this] { return Value(static_cast<double>(engine.graphics().lodBias())); };
      setting.apply = [this](const Value &value) { engine.graphics().setLodBias(static_cast<float>(asNumber(value))); };
      setting.format = [](const Value &value) {
        return asNumber(value) <= 0.0 ? std::string("Off") : twoDecimals(asNumber(value));
      };
      add(std::move(setting));
    }

    addToggle(
        "occlusionCulling", "engine.occlusionCulling", [this] { return engine.graphics().occlusionCulling(); },
        [this](bool on) { engine.graphics().setOcclusionCulling(on); });

    addToggle(
        "fullscreen", "engine.fullscreen", [this] { return engine.isFullscreen(); },
        [this](bool on) { engine.setFullscreen(on); });
    addToggle(
        "vsync", "engine.vsync", [this] { return engine.isToggled(Toggle::VSync); },
        [this](bool on) { engine.setToggle(Toggle::VSync, on); });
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
  return setting ? setting->title : std::string();
}
std::string PlayerSettings::group(const std::string &name) const {
  const Setting *setting = m_impl->find(name);
  return setting ? setting->group : std::string();
}
std::string PlayerSettings::description(const std::string &name) const {
  const Setting *setting = m_impl->find(name);
  return setting ? setting->description : std::string();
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
  const Value before = m_impl->current(*setting);
  setting->apply(*coerced);
  m_impl->persist(*setting); // what took effect (the GPU may have another MSAA count), not what was asked for
  if (!sameValue(before, m_impl->current(*setting)))
    m_impl->tell(name);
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
    for (int i = 1; i <= count; ++i) {
      const int next = ((index + sign * i) % count + count) % count;
      setting->apply(choices[next].value);
      if (!sameValue(setting->read(), before))
        break;
    }
    m_impl->persist(*setting);
    if (!sameValue(before, setting->read()))
      m_impl->tell(name);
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
  const Value before = m_impl->current(*setting);
  m_impl->applyDefault(*setting);
  setting->unsave(m_impl->save());
  m_impl->appliedFromSave.erase(name);
  if (!sameValue(before, m_impl->current(*setting)))
    m_impl->tell(name);
}

void PlayerSettings::resetAll() {
  for (const std::string &name : names())
    reset(name);
}

void PlayerSettings::captureDefaults() { m_impl->captureDefaults(); }
void PlayerSettings::applySaved() { m_impl->applySaved(); }
