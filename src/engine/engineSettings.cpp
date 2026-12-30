// The engine's own player options, one entry each: what people call it, its values, and how it is read from the engine
// and applied. To add one, write its entry in the function of its group; menus, Lua, the saves and the UI Editor pick
// it up from there (and docs/ui.md has a table of them).

#include "engine/engine.h"
#include "engine/settingsRegistry.h"
#include "gpu/gpu.h"
#include "rendering/renderer.h"
#include "systems/audio/audioSystem.h"
#include "systems/scene/saveData.h"
#include "systems/ui/gameUISystem.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace settingsRegistry {
namespace {
std::string twoDecimals(double value) {
  char text[16];
  std::snprintf(text, sizeof(text), "%.2f", value);
  return text;
}
std::string sizeText(const glm::ivec2 &size) { return std::to_string(size.x) + " x " + std::to_string(size.y); }
std::optional<glm::ivec2> parseSize(const std::string &text) {
  int width = 0, height = 0;
  if (std::sscanf(text.c_str(), "%d x %d", &width, &height) == 2 && width > 0 && height > 0)
    return glm::ivec2(width, height);
  return std::nullopt;
}

// --- The kinds of entries -------------------------------------------------------------------------------------------

Setting toggle(const char *name, About about, std::function<bool()> read, std::function<void(bool)> apply) {
  Setting setting;
  setting.name = name;
  setting.about = std::move(about);
  setting.kind = Kind::Bool;
  setting.saveKey = std::string("engine.") + name;
  setting.read = [read] { return Value(read()); };
  setting.apply = [apply](const Value &value) { apply(asBool(value)); };
  setting.format = onOff;
  return setting;
}

Setting number(const char *name, About about, Range range, std::function<float()> read,
               std::function<void(float)> apply, std::string (*format)(double) = percentText) {
  Setting setting;
  setting.name = name;
  setting.about = std::move(about);
  setting.kind = Kind::Number;
  setting.range = range;
  setting.saveKey = std::string("engine.") + name;
  setting.read = [read] { return Value(static_cast<double>(read())); };
  setting.apply = [apply](const Value &value) { apply(static_cast<float>(asNumber(value))); };
  setting.format = [format](const Value &value) { return format(asNumber(value)); };
  return setting;
}

Setting choice(const char *name, About about, std::function<std::vector<Choice>()> choices, std::function<Value()> read,
               std::function<void(const Value &)> apply) {
  Setting setting;
  setting.name = name;
  setting.about = std::move(about);
  setting.kind = Kind::Choice;
  setting.saveKey = std::string("engine.") + name;
  setting.choices = std::move(choices);
  setting.read = std::move(read);
  setting.apply = std::move(apply);
  return setting;
}

// Of texts that never change: { "low", "Low" }
std::function<std::vector<Choice>()> fixed(const std::vector<std::pair<const char *, const char *>> &texts) {
  std::vector<Choice> choices;
  for (const auto &[value, label] : texts)
    choices.push_back({Value(std::string(value)), label});
  return [choices] { return choices; };
}
std::function<std::vector<Choice>()> lowToHigh() {
  return fixed({{"low", "Low"}, {"medium", "Medium"}, {"high", "High"}});
}

// Frame rates, and the game's own when it is another
std::vector<Choice> frameRates(std::vector<double> rates, double current) {
  if (std::find(rates.begin(), rates.end(), current) == rates.end())
    rates.push_back(current);
  std::sort(rates.begin(), rates.end());
  std::vector<Choice> choices;
  for (double rate : rates)
    choices.push_back({Value(rate), rate > 0.0 ? std::to_string(std::lround(rate)) + " FPS" : std::string("Off")});
  return choices;
}

// --- Language and sound ---------------------------------------------------------------------------------------------

// The languages the game has. With none for what its texts are written in (GameLanguage's default), that is a choice
// too.
std::vector<Choice> languages(Engine &engine) {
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

void addLanguage(Engine &engine, std::function<std::string()> automatic, std::vector<Setting> &out) {
  Setting language = choice(
      "language", {"Language", "Language", "The language of the game's texts: one of those in assets/languages/"},
      [&engine] { return languages(engine); }, [&engine] { return Value(engine.language().current()); },
      [&engine](const Value &value) { engine.language().set(asString(value)); });
  language.enabled = [&engine] { return languages(engine).size() > 1; };
  language.initial = [automatic] { return Value(automatic()); };
  out.push_back(std::move(language));
}

void addSound(Engine &engine, std::vector<Setting> &out) {
  AudioSystem &audio = engine.getSystemManager().getSystem<AudioSystem>();
  const auto volume = [&out](const char *name, const char *key, About about, std::function<float()> read,
                             std::function<void(float)> apply) {
    out.push_back(number(name, std::move(about), {0.0, 1.0, 0.01}, std::move(read), std::move(apply)));
    out.back().saveKey = key;
  };
  const auto bus = [&](const char *name, const char *key, About about, AudioSystem::Bus which) {
    volume(
        name, key, std::move(about), [&audio, which] { return audio.getBusVolume(which); },
        [&audio, which](float value) { audio.setBusVolume(which, value); });
  };
  volume(
      "masterVolume", "engine.volume.master", {"Master volume", "Sound", "Of everything that is heard"},
      [&audio] { return audio.getMasterVolume(); }, [&audio](float value) { audio.setMasterVolume(value); });
  bus("musicVolume", "engine.volume.music", {"Music volume", "Sound", "Of the music alone"}, AudioSystem::Bus::Music);
  bus("effectsVolume", "engine.volume.effects",
      {"Effects volume", "Sound", "Of steps, blows, doors and the other sounds"}, AudioSystem::Bus::Effects);
  bus("voiceVolume", "engine.volume.voice", {"Voice volume", "Sound", "Of what the characters say"},
      AudioSystem::Bus::Voice);
}

// --- Screen: the window, the picture as a whole and its pace --------------------------------------------------------

// The window's size: the 16:9 sizes that fit the display, and the window's own when it is not one of them (it was
// dragged). Kept as the two keys the engine also remembers the window's place under (Engine::startWindow).
Setting windowSize(Engine &engine) {
  Setting setting = choice(
      "resolution", {"Window size", "Screen", "The size of the window; it does nothing in fullscreen"},
      [&engine] {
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
      },
      [&engine] { return Value(sizeText(engine.windowSize())); },
      [&engine](const Value &value) {
        if (engine.isFullscreen()) // the size is the display's then; the window keeps its own for when it comes back
          return;
        if (const auto size = parseSize(asString(value)))
          engine.setWindowSize(size->x, size->y);
      });
  setting.enabled = [&engine] { return !engine.isFullscreen(); };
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
  return setting;
}

void addScreen(Engine &engine, std::vector<Setting> &out) {
  GameGraphics &graphics = engine.graphics();
  out.push_back(windowSize(engine));
  out.push_back(toggle(
      "fullscreen", {"Fullscreen", "Screen", "The whole display, with no window"},
      [&engine] { return engine.isFullscreen(); }, [&engine](bool on) { engine.setFullscreen(on); }));
  out.push_back(number(
      "brightness",
      {"Brightness", "Screen", "Above 100%, what is dark in the 3D picture is easier to see. Menus stay the same"},
      {kMinBrightness, kMaxBrightness, 0.05}, [&graphics] { return graphics.brightness(); },
      [&graphics](float value) { graphics.setBrightness(value); }));
  out.push_back(number(
      "uiScale",
      {"Interface size", "Screen",
       "Of menus and of the game's UI, where it is measured in dp. Best with < and > buttons: "
       "a slider would move under the mouse"},
      {GameUISystem::kMinScale, GameUISystem::kMaxScale, 0.1}, [&engine] { return engine.ui().scale(); },
      [&engine](float value) { engine.ui().setScale(value); }));
  out.push_back(toggle(
      "vsync", {"VSync", "Screen", "Waits for the display: no torn picture, and no more frames than it shows"},
      [&engine] { return engine.isToggled(Toggle::VSync); },
      [&engine](bool on) { engine.setToggle(Toggle::VSync, on); }));
  out.push_back(choice(
      "frameLimit",
      {"Frame rate limit", "Screen",
       "The most frames in a second: less heat, noise and battery. VSync limits them too"},
      [&graphics] { return frameRates({0.0, 30.0, 60.0, 90.0, 120.0, 144.0, 240.0}, graphics.frameLimit()); },
      [&graphics] { return Value(static_cast<double>(graphics.frameLimit())); },
      [&graphics](const Value &value) { graphics.setFrameLimit(static_cast<int>(asNumber(value))); }));
  out.push_back(number(
      "renderScale",
      {"Render scale", "Screen", "How many pixels the 3D scene is drawn with. Less is faster and softer"},
      {Renderer::kMinRenderScale, Renderer::kMaxRenderScale, 0.05}, [&graphics] { return graphics.renderScale(); },
      [&graphics](float value) { graphics.setRenderScale(value); }));
  out.push_back(toggle(
      "dynamicResolution",
      {"Dynamic resolution", "Screen", "Lowers the render scale by itself to keep the target frame rate"},
      [&graphics] { return graphics.dynamicResolution().enabled; },
      [&graphics](bool on) {
        DynamicResolutionSettings current = graphics.dynamicResolution();
        current.enabled = on;
        graphics.setDynamicResolution(current);
      }));
  out.push_back(choice(
      "targetFps", {"Target frame rate", "Screen", "What the dynamic resolution aims for"},
      [&graphics] { return frameRates({30.0, 60.0, 90.0, 120.0, 144.0}, graphics.dynamicResolution().targetFps); },
      [&graphics] { return Value(static_cast<double>(graphics.dynamicResolution().targetFps)); },
      [&graphics](const Value &value) {
        DynamicResolutionSettings current = graphics.dynamicResolution();
        current.targetFps = static_cast<float>(asNumber(value));
        graphics.setDynamicResolution(current);
      }));
  out.back().enabled = [&graphics] { return graphics.dynamicResolution().enabled; };
}

// --- Graphics -------------------------------------------------------------------------------------------------------

// Low, Medium and High set the others. Medium is what the engine starts with.
Setting overallQuality() {
  const auto text = [](const char *value) { return Value(std::string(value)); };
  // A GPU without 2 samples gives the next count it has
  const auto samples = [](int wanted) { return Value(static_cast<double>(gpu::samplesFor(wanted))); };
  Setting setting;
  setting.name = "quality";
  setting.about = {"Quality", "Graphics",
                   "Low, Medium or High for shadows, edges, reflections and the others at once. Custom: they were "
                   "chosen one by one"};
  setting.kind = Kind::Choice;
  setting.presets = {
      {{text("low"), "Low"},
       {{"renderScale", 0.75},
        {"msaa", 0.0},
        {"fxaa", true},
        {"shadowQuality", text("low")},
        {"ssao", false},
        {"ssr", false},
        {"volumetricFog", text("low")},
        {"depthOfField", false},
        {"grassDensity", 0.5},
        {"lodBias", 2.0}}},
      {{text("medium"), "Medium"},
       {{"renderScale", 1.0},
        {"msaa", samples(2)},
        {"fxaa", false},
        {"shadowQuality", text("medium")},
        {"ssao", true},
        {"ssaoQuality", text("medium")},
        {"ssr", true},
        {"ssrQuality", text("medium")},
        {"volumetricFog", text("medium")},
        {"depthOfField", true},
        {"grassDensity", 1.0},
        {"lodBias", 1.0}}},
      {{text("high"), "High"},
       {{"renderScale", 1.0},
        {"msaa", samples(4)},
        {"fxaa", false},
        {"shadowQuality", text("high")},
        {"ssao", true},
        {"ssaoQuality", text("high")},
        {"ssr", true},
        {"ssrQuality", text("high")},
        {"volumetricFog", text("high")},
        {"depthOfField", true},
        {"grassDensity", 1.0},
        {"lodBias", 0.5}}},
  };
  return setting;
}

void addGraphics(Engine &engine, std::vector<Setting> &out) {
  GameGraphics &graphics = engine.graphics();
  out.push_back(overallQuality());
  out.push_back(choice(
      "shadowQuality", {"Shadows", "Graphics", "How detailed the shadows of the sun and of the lamps are"}, lowToHigh(),
      [&graphics] { return Value(std::string(shadowQualityName(graphics.shadowQuality()))); },
      [&graphics](const Value &value) {
        if (const auto quality = shadowQualityFromName(asString(value)))
          graphics.setShadowQuality(*quality);
      }));

  // Smooth edges, and the upscaling of a smaller picture
  out.push_back(choice(
      "msaa",
      {"Smooth edges (MSAA)", "Graphics", "Softens the edges of the models. The most precise, and it costs the most"},
      [] {
        return std::vector<Choice>{
            {Value(0.0), "Off"}, {Value(2.0), "MSAA 2x"}, {Value(4.0), "MSAA 4x"}, {Value(8.0), "MSAA 8x"}};
      },
      [&graphics] { return Value(static_cast<double>(graphics.msaa())); },
      [&graphics](const Value &value) { graphics.setMsaa(static_cast<int>(asNumber(value))); }));
  out.push_back(toggle(
      "fxaa",
      {"Smooth edges, cheap (FXAA)", "Graphics", "Softens the edges of the finished picture. It blurs a little"},
      [&graphics] { return graphics.fxaa(); }, [&graphics](bool on) { graphics.setFxaa(on); }));
  out.push_back(toggle(
      "taa", {"Smooth edges over time (TAA)", "Graphics", "Softens edges and flicker with the frames before"},
      [&graphics] { return graphics.taa(); }, [&graphics](bool on) { graphics.setTaa(on); }));
  // With TAA on, TAAU upscales and FSR is skipped: the choice is kept but does nothing until TAA is off
  out.push_back(toggle(
      "fsr", {"Upscaling (FSR)", "Graphics", "Makes a render scale below 100% look sharper; not with TAA"},
      [&graphics] { return graphics.fsr(); }, [&graphics](bool on) { graphics.setFsr(on); }));
  out.back().enabled = [&graphics] { return !graphics.taa(); };
  out.push_back(number(
      "fsrSharpness", {"Upscaling softness (FSR)", "Graphics", "0 is the sharpest; more sharpens less"},
      {kMinFsrSharpness, kMaxFsrSharpness, 0.05}, [&graphics] { return graphics.fsrSharpness(); },
      [&graphics](float value) { graphics.setFsrSharpness(value); }, twoDecimals));
  // FSR sharpens the upscale: it matters while FSR is on, TAA is off and the scene is drawn below full size
  out.back().enabled = [&graphics] {
    return graphics.fsr() && !graphics.taa() &&
           (graphics.renderScale() < 1.0f - 1e-4f || graphics.dynamicResolution().enabled);
  };

  // Reflections, and the shadows in corners
  out.push_back(toggle(
      "ssr", {"Reflections (SSR)", "Graphics", "Wet floors and polished surfaces reflect what is on the screen"},
      [&graphics] { return graphics.ssr(); }, [&graphics](bool on) { graphics.setSsr(on); }));
  out.push_back(choice(
      "ssrQuality", {"Reflections quality (SSR)", "Graphics", "How finely the reflections are looked for"}, lowToHigh(),
      [&graphics] { return Value(std::string(ssrQualityName(graphics.ssrSettings().quality))); },
      [&graphics](const Value &value) {
        if (const auto quality = ssrQualityFromName(asString(value))) {
          SsrSettings current = graphics.ssrSettings();
          current.quality = *quality;
          graphics.setSsrSettings(current);
        }
      }));
  out.back().enabled = [&graphics] { return graphics.ssr(); };
  out.push_back(toggle(
      "ssao", {"Ambient occlusion (SSAO)", "Graphics", "Soft shadows in corners and where things touch"},
      [&graphics] { return graphics.ssao(); }, [&graphics](bool on) { graphics.setSsao(on); }));
  out.push_back(choice(
      "ssaoQuality", {"Ambient occlusion quality", "Graphics", "How finely those shadows are made"}, lowToHigh(),
      [&graphics] { return Value(std::string(ssaoQualityName(graphics.ssaoSettings().quality))); },
      [&graphics](const Value &value) {
        if (const auto quality = ssaoQualityFromName(asString(value))) {
          SsaoSettings current = graphics.ssaoSettings();
          current.quality = *quality;
          graphics.setSsaoSettings(current);
        }
      }));
  out.back().enabled = [&graphics] { return graphics.ssao(); };

  // What a scene may have
  out.push_back(choice(
      "volumetricFog", {"Fog with light", "Graphics", "Fog that lamps and the sun show in, where a scene has it"},
      fixed({{"off", "Off"}, {"low", "Low"}, {"medium", "Medium"}, {"high", "High"}}),
      [&graphics] { return Value(std::string(volumetricFogQualityName(graphics.volumetricFogQuality()))); },
      [&graphics](const Value &value) {
        if (const auto quality = volumetricFogQualityFromName(asString(value)))
          graphics.setVolumetricFogQuality(*quality);
      }));
  out.push_back(toggle(
      "depthOfField", {"Focus blur", "Graphics", "The blur of what a camera has out of focus"},
      [&graphics] { return graphics.depthOfField(); }, [&graphics](bool on) { graphics.setDepthOfField(on); }));
  out.push_back(number(
      "grassDensity", {"Grass density", "Graphics", "How much of the grass there is"}, {0.0, 1.0, 0.25},
      [&graphics] { return graphics.grassDensity(); }, [&graphics](float value) { graphics.setGrassDensity(value); },
      [](double value) { return value <= 0.0 ? std::string("Off") : percentText(value); }));
  out.push_back(number(
      "lodBias", {"Distant detail", "Graphics", "How soon far models get simpler: more is faster, 0 never does it"},
      {0.0, 4.0, 0.25}, [&graphics] { return graphics.lodBias(); },
      [&graphics](float value) { graphics.setLodBias(value); },
      [](double value) { return value <= 0.0 ? std::string("Off") : twoDecimals(value); }));
}

// --- Controls (the keys and buttons are GameInput's) ----------------------------------------------------------------

void addControls(Engine &engine, std::vector<Setting> &out) {
  GameInput &input = engine.input();
  out.push_back(toggle(
      "rumble", {"Vibration", "Controls", "Whether gamepads rumble"}, [&input] { return input.rumbleEnabled(); },
      [&input](bool on) { input.setRumbleEnabled(on); }));
}

// --- Advanced: for who makes the game, or for finding a problem -----------------------------------------------------

void addAdvanced(Engine &engine, std::vector<Setting> &out) {
  GameGraphics &graphics = engine.graphics();
  out.push_back(toggle(
      "ssrHalfResolution", {"Reflections at half size (SSR)", "Advanced", "Faster and softer reflections"},
      [&graphics] { return graphics.ssrSettings().halfResolution; },
      [&graphics](bool on) {
        SsrSettings current = graphics.ssrSettings();
        current.halfResolution = on;
        graphics.setSsrSettings(current);
      }));
  out.back().enabled = [&graphics] { return graphics.ssr(); };
  out.push_back(choice(
      "ssaoMethod", {"Ambient occlusion method", "Advanced", "SSAO is the simple one, GTAO the more faithful one"},
      fixed({{"ssao", "SSAO"}, {"gtao", "GTAO"}}),
      [&graphics] { return Value(std::string(aoMethodName(graphics.ssaoSettings().method))); },
      [&graphics](const Value &value) {
        if (const auto method = aoMethodFromName(asString(value))) {
          SsaoSettings current = graphics.ssaoSettings();
          current.method = *method;
          graphics.setSsaoSettings(current);
        }
      }));
  out.back().enabled = [&graphics] { return graphics.ssao(); };
  out.push_back(choice(
      "impostorFade",
      {"Distant change", "Advanced",
       "How a far model becomes a picture of itself. Dithering is the faster, Blending the smoother"},
      fixed({{"dither", "Dithering"}, {"alpha", "Blending"}, {"none", "At once"}}),
      [&graphics] { return Value(std::string(impostorFadeName(graphics.impostorFade()))); },
      [&graphics](const Value &value) {
        if (const auto fade = impostorFadeFromName(asString(value)))
          graphics.setImpostorFade(*fade);
      }));
  out.back().enabled = [&graphics] { return graphics.impostors(); };
  out.push_back(toggle(
      "occlusionCulling", {"Skip what is hidden", "Advanced", "Does not draw what is behind walls. It looks the same"},
      [&graphics] { return graphics.occlusionCulling(); }, [&graphics](bool on) { graphics.setOcclusionCulling(on); }));
}
} // namespace

std::vector<Setting> engineSettings(Engine &engine, std::function<std::string()> automaticLanguage) {
  std::vector<Setting> settings;
  addLanguage(engine, std::move(automaticLanguage), settings);
  addSound(engine, settings);
  addScreen(engine, settings);
  addGraphics(engine, settings);
  addControls(engine, settings);
  addAdvanced(engine, settings);
  return settings;
}
} // namespace settingsRegistry
