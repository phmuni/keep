// See cutsceneDocument.h.

#include "editor/cutsceneDocument.h"

#include "foundation/config.h"
#include "foundation/jsonFile.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <map>
#include <string_view>
#include <utility>

namespace {
using Json = CutsceneDocument::Json;
using Kind = CutsceneField::Kind;

constexpr float kMostSeconds = 3600.0f;
// The fields of a shot that are written after its "seconds"
const std::initializer_list<std::string_view> kAfterSeconds = {"blend", "ease", "target", "around", "position",
                                                               "look",  "fov",  "blur",   "focus",  "keys"};

long long writtenAt(const std::string &asset) {
  std::error_code error;
  const auto time = std::filesystem::last_write_time(std::filesystem::u8path(EngineConfig::resolveAsset(asset)), error);
  return error ? 0 : static_cast<long long>(time.time_since_epoch().count());
}

double rounded(float value) { return std::round(static_cast<double>(value) * 1.0e3) / 1.0e3; } // short in the file
Json vectorJson(const glm::vec3 &v) { return Json::array({rounded(v.x), rounded(v.y), rounded(v.z)}); }
glm::vec3 vectorOf(const Json &from, const char *name) {
  glm::vec3 read(0.0f);
  const auto found = from.find(name);
  if (found != from.end() && found->is_array() && found->size() == 3)
    for (int i = 0; i < 3; ++i)
      read[i] = (*found)[static_cast<size_t>(i)].is_number() ? (*found)[static_cast<size_t>(i)].get<float>() : 0.0f;
  return read;
}

// Sets a field that is not there yet before the first of `tail`, which are long or come last
void put(Json &object, const std::string &name, const Json &value, std::initializer_list<std::string_view> tail) {
  if (object.contains(name)) {
    object[name] = value;
    return;
  }
  Json written = Json::object();
  bool done = false;
  for (const auto &[key, old] : object.items()) {
    if (!done && std::find(tail.begin(), tail.end(), key) != tail.end()) {
      written[name] = value;
      done = true;
    }
    written[key] = old;
  }
  if (!done)
    written[name] = value;
  object = std::move(written);
}

const CutsceneField kNote = {"comment", "Note", Kind::Text, "", false, 0.0f, 0.0f, "For people: the game ignores it"};
const CutsceneField kWhenSkipped = {
    "whenSkipped",
    "Also when skipped",
    Kind::Flag,
    true,
    false,
    0.0f,
    0.0f,
    "Whether it still happens when the player skips the cutscene before it: a door that is to be open does"};

std::vector<CutsceneField> fileFields() {
  return {
      {"length", "Length", Kind::Number, nullptr, false, 0.0f, kMostSeconds,
       "Seconds. Off: until the end of the last shot or event."},
      {"blendOut", "Back to the game", Kind::Number, 0.5, false, 0.0f, 60.0f,
       "Seconds the view takes to go back to the game's camera at the end; 0 is a cut. The player has the control at "
       "once."},
      {"skippable", "Can be skipped", Kind::Flag, true},
      {"skipAction", "Skip with", Kind::Action, "", false, 0.0f, 0.0f,
       "The input action that skips it. Empty: Enter, Space or the south button."},
      {"blockInput", "Holds the input", Kind::Flag, true, false, 0.0f, 0.0f, "The game reads no input meanwhile"},
      {"hideUI", "Hides the game's UI", Kind::Flag, true, false, 0.0f, 0.0f, "Menus that are open stay"},
      kNote,
  };
}

std::vector<CutsceneField> shotFields() {
  return {
      {"blend", "Blend", Kind::Number, 0, false, 0.0f, 60.0f, "Seconds to come from what was shown before; 0 is a cut"},
      {"ease", "Ease", Kind::Ease, "linear", false, 0.0f, 0.0f, "How the speed changes along the path"},
      {"target", "Looks at", Kind::Entity, "", false, 0.0f, 0.0f,
       "An entity to keep looking at, wherever it goes. What a view looks at is then an offset from it."},
      {"around", "Moves with", Kind::Entity, "", false, 0.0f, 0.0f,
       "An entity the views are relative to: x to its right, y up, z behind it"},
      kNote,
  };
}

std::map<std::string, std::vector<CutsceneField>> eventFields() {
  const CutsceneField entity = {"entity", "Entity", Kind::Entity, "", true};
  const CutsceneField color = {"", "", Kind::Color, Json::array({1, 1, 1}), false, 0.0f, 4.0f};
  const auto colored = [&](const char *name, const char *label, const Json &initial, const char *tip) {
    CutsceneField field = color;
    field.name = name;
    field.label = label;
    field.initial = initial;
    field.tip = tip;
    return field;
  };
  std::map<std::string, std::vector<CutsceneField>> fields;
  fields["animation"] = {entity,
                         {"clip", "Clip", Kind::Clip, "", true},
                         {"fade", "Fade", Kind::Number, 0.2, false, 0.0f, 10.0f, "Seconds to come from what it did"},
                         {"loop", "Loops", Kind::Flag, true},
                         kWhenSkipped,
                         kNote};
  fields["trigger"] = {
      entity, {"name", "Trigger", Kind::Trigger, "", true, 0.0f, 0.0f, "Of its state machine"}, kWhenSkipped, kNote};
  fields["sound"] = {{"path", "Sound", Kind::Sound, "", true},
                     {"volume", "Volume", Kind::Number, 1, false, 0.0f, 10.0f},
                     {"entity", "From", Kind::Entity, "", false, 0.0f, 0.0f,
                      "The entity it is heard from. Empty: everywhere, as music is."},
                     {"voice", "Speech", Kind::Flag, false, false, 0.0f, 0.0f,
                      "What someone says: on the player's volume for voices, not the effects' one"},
                     kNote};
  fields["move"] = {
      entity,
      {"position", "Position", Kind::Vector, nullptr, false, 0.0f, 0.0f, "Where it goes, in the world"},
      {"rotation", "Rotation", Kind::Vector, nullptr, false, 0.0f, 0.0f, "Degrees"},
      {"scale", "Scale", Kind::Vector, nullptr},
      {"ease", "Ease", Kind::Ease, "linear"},
      kWhenSkipped,
      kNote,
  };
  fields["effect"] = {
      {"name", "Name", Kind::Text, "", false, 0.0f, 0.0f, "Effects of different names are seen together"},
      {"saturation", "Saturation", Kind::Number, 1, false, 0.0f, 4.0f, "0 is black and white"},
      {"contrast", "Contrast", Kind::Number, 1, false, 0.0f, 4.0f},
      {"temperature", "Temperature", Kind::Number, 0, false, -1.0f, 1.0f, "-1 cold to 1 warm"},
      {"tint", "Tint", Kind::Number, 0, false, -1.0f, 1.0f, "-1 green to 1 magenta"},
      colored("shadows", "Shadows", Json::array({1, 1, 1}), "All three black: a fade to black"),
      colored("midtones", "Midtones", Json::array({1, 1, 1}), ""),
      colored("highlights", "Highlights", Json::array({1, 1, 1}), ""),
      {"vignette", "Vignette", Kind::Number, 0, false, 0.0f, 1.0f, "How far the corners go to its color"},
      colored("vignetteColor", "Vignette color", Json::array({0, 0, 0}), ""),
      kNote,
  };
  fields["shake"] = {{"degrees", "Degrees", Kind::Number, 1, false, 0.0f, 45.0f}, kNote};
  fields["call"] = {
      {"name", "Function", Kind::Function, "", true},
      {"entity", "In the script of", Kind::Entity, "", false, 0.0f, 0.0f, "Empty: the onEvent given to cutscene.play"},
      {"with", "With", Kind::Value, nullptr, false, 0.0f, 0.0f,
       "What it is given, as JSON: 3, \"text\", {\"phase\": 2}"},
      kWhenSkipped,
      kNote};
  return fields;
}
} // namespace

// --- The file --------------------------------------------------------------------------------------------------------

bool CutsceneDocument::open(const std::string &asset, std::string &error) {
  std::ifstream in(std::filesystem::u8path(EngineConfig::resolveAsset(asset)), std::ios::binary);
  if (!in) {
    error = "Cannot open " + asset;
    return false;
  }
  const long long time = writtenAt(asset);
  Json data = Json::parse(in, nullptr, false);
  const auto isList = [&](const char *key) {
    return !data.contains(key) ||
           (data[key].is_array() &&
            std::all_of(data[key].begin(), data[key].end(), [](const Json &one) { return one.is_object(); }));
  };
  const auto isShot = [](const Json &shot) {
    return !shot.contains("keys") ||
           (shot["keys"].is_array() && !shot["keys"].empty() &&
            std::all_of(shot["keys"].begin(), shot["keys"].end(), [](const Json &key) { return key.is_object(); }));
  };
  const bool fits = !data.is_discarded() && data.is_object() &&
                    (!data.contains("format") || data["format"] == "keep-cutscene") && isList("shots") &&
                    isList("events") &&
                    (!data.contains("shots") || std::all_of(data["shots"].begin(), data["shots"].end(), isShot));
  if (!fits) {
    error = asset + " is not a cutscene";
    return false;
  }
  m_asset = asset;
  m_time = time;
  m_saved = data;
  m_state = {std::move(data), {}};
  changed({});
  return true;
}

bool CutsceneDocument::save(std::string &error) {
  if (!isOpen())
    return false;
  if (!JsonFile::writeText(EngineConfig::resolveAsset(m_asset), JsonFile::compact(m_state.data))) {
    error = "Could not save " + m_asset;
    return false;
  }
  m_saved = m_state.data;
  m_time = writtenAt(m_asset);
  return true;
}

bool CutsceneDocument::changedOnDisk() const { return isOpen() && writtenAt(m_asset) != m_time; }

void CutsceneDocument::restore(const State &state) {
  m_state = state;
  changed(state.selected);
}

bool CutsceneDocument::changed(const Selection &selected) {
  m_reading = std::make_shared<const Cutscene::Reading>(Cutscene::read(nlohmann::json(m_state.data)));
  ++m_revision;
  select(selected);
  return true;
}

// --- What is in it ---------------------------------------------------------------------------------------------------

int CutsceneDocument::size(In in) const {
  const auto found = in == In::File ? m_state.data.end() : m_state.data.find(in == In::Shots ? "shots" : "events");
  return found != m_state.data.end() ? static_cast<int>(found->size()) : 0;
}

bool CutsceneDocument::has(const Selection &what) const {
  return what.in == In::File ? isOpen() : what.index >= 0 && what.index < size(what.in);
}

void CutsceneDocument::select(const Selection &what) {
  m_state.selected = has(what) ? what : Selection();
  if (what.in == In::Shots && has(what))
    m_state.selected.key = std::clamp(what.key, 0, keyCount(what.index) - 1);
}

CutsceneDocument::Json &CutsceneDocument::list(In in) {
  Json &all = m_state.data;
  const char *name = in == In::Shots ? "shots" : "events";
  if (!all.contains(name))
    put(all, name, Json::array(), {"events"});
  return all[name];
}

CutsceneDocument::Json &CutsceneDocument::at(const Selection &what) {
  return what.in == In::File ? m_state.data : list(what.in)[static_cast<size_t>(what.index)];
}
const CutsceneDocument::Json &CutsceneDocument::json(const Selection &what) const {
  return const_cast<CutsceneDocument *>(this)->at(what);
}

std::string CutsceneDocument::typeOf(int event) const {
  const Json &own = json({In::Events, event});
  const auto type = own.find("type");
  return type != own.end() && type->is_string() ? type->get<std::string>() : "";
}

const std::vector<CutsceneField> &CutsceneDocument::fields(const Selection &what) const {
  static const std::vector<CutsceneField> ofFile = fileFields(), ofShots = shotFields(), none;
  static const std::map<std::string, std::vector<CutsceneField>> ofEvents = eventFields();
  if (what.in == In::File)
    return ofFile;
  if (!has(what))
    return none;
  if (what.in == In::Shots)
    return ofShots;
  const auto found = ofEvents.find(typeOf(what.index));
  return found != ofEvents.end() ? found->second : none;
}

nlohmann::json CutsceneDocument::field(const Selection &what, const CutsceneField &field) const {
  if (!has(what))
    return nullptr;
  const Json &own = json(what);
  return own.contains(field.name) ? nlohmann::json(own[field.name]) : field.initial;
}

bool CutsceneDocument::setField(const Selection &what, const std::string &name, const nlohmann::json &value) {
  if (!has(what) || name == "shots" || name == "events" || name == "keys" || name == "type" || name == "format")
    return false;
  const std::vector<CutsceneField> &known = fields(what);
  const auto field =
      std::find_if(known.begin(), known.end(), [&](const CutsceneField &one) { return name == one.name; });
  const bool leaveOut = value.is_null() || (field != known.end() && !field->required && value == field->initial);
  Json &own = at(what);
  const Json before = own;
  if (leaveOut)
    own.erase(name);
  else if (what.in == In::File)
    put(own, name, value, {"shots", "events"});
  else if (what.in == In::Shots)
    put(own, name, value, {"position", "look", "fov", "blur", "focus", "keys"});
  else
    put(own, name, value, {"with"});
  return own != before && changed(m_state.selected);
}

// --- Shots -----------------------------------------------------------------------------------------------------------

// Whether it says how long it is, and does not last until the next one begins
bool CutsceneDocument::isTimed(int shot) const {
  const Json &own = json({In::Shots, shot});
  return own.contains("seconds") || (own.contains("keys") && own["keys"].back().contains("time"));
}

// It says how long it is, before what comes after it changes
void CutsceneDocument::keepSeconds(int shot) {
  if (!json({In::Shots, shot}).contains("seconds")) // (key times end its movement, not the shot)
    put(at({In::Shots, shot}), "seconds", rounded(reading().shots[static_cast<size_t>(shot)].seconds), kAfterSeconds);
}

// The shots after it in the file that do not say when they begin move along with its end; the next that does say
// stays, and none of them may pass it
float CutsceneDocument::roomAfter(int shot) const {
  const std::vector<Cutscene::Span> &spans = reading().shots;
  int last = shot;
  while (last + 1 < size(In::Shots) && !json({In::Shots, last + 1}).contains("at"))
    ++last;
  float next = kMostSeconds;
  for (int i = 0; i < size(In::Shots); ++i)
    if ((i < shot || i > last) && spans[static_cast<size_t>(i)].at > spans[static_cast<size_t>(shot)].at)
      next = std::min(next, spans[static_cast<size_t>(i)].at);
  return next - kLeast - spans[static_cast<size_t>(last)].at;
}

bool CutsceneDocument::setShotStart(int shot, float start) {
  if (!has({In::Shots, shot}) || !std::isfinite(start))
    return false;
  const std::vector<Cutscene::Span> &spans = reading().shots;
  const float now = spans[static_cast<size_t>(shot)].at;
  float least = 0.0f;
  for (const Cutscene::Span &span : spans)
    if (span.at < now)
      least = std::max(least, span.at + kLeast);
  const float most = now + std::max(roomAfter(shot), 0.0f);
  start = std::max(std::min(start, most), least);
  const Cutscene::Span before = shot > 0 ? spans[static_cast<size_t>(shot - 1)] : Cutscene::Span();
  const bool follows = shot == 0 || isTimed(shot - 1);
  Json &own = at({In::Shots, shot});
  const Json was = own;
  if (follows && std::abs(start - (before.at + before.seconds)) < 5.0e-4f) {
    own.erase("at");
  } else if (own.contains("at")) {
    own["at"] = rounded(start);
  } else { // first of all
    Json written = {{"at", rounded(start)}};
    for (const auto &[key, value] : own.items())
      written[key] = value;
    own = std::move(written);
  }
  return own != was && changed(m_state.selected);
}

bool CutsceneDocument::setShotSeconds(int shot, float seconds) {
  if (!has({In::Shots, shot}) || !std::isfinite(seconds))
    return false;
  const float now = reading().shots[static_cast<size_t>(shot)].seconds;
  const bool followed = shot + 1 < size(In::Shots) && !json({In::Shots, shot + 1}).contains("at");
  const float most = followed ? now + std::max(roomAfter(shot), 0.0f) : kMostSeconds;
  seconds = std::max(std::min(seconds, most), kLeast);
  Json &own = at({In::Shots, shot});
  const Json was = own;
  put(own, "seconds", rounded(seconds), kAfterSeconds);
  if (own.contains("keys") && now > 0.0f)
    for (Json &key : own["keys"])
      if (key.contains("time") && key["time"].is_number())
        key["time"] = std::min(rounded(key["time"].get<float>() * seconds / now), rounded(seconds));
  return own != was && changed(m_state.selected);
}

bool CutsceneDocument::moveShot(int shot, int by) {
  const int to = shot + by;
  if ((by != 1 && by != -1) || !has({In::Shots, shot}) || !has({In::Shots, to}))
    return false;
  keepSeconds(shot); // one that lasts until the next begins would last until another
  keepSeconds(to);
  Json &first = at({In::Shots, std::min(shot, to)}), &second = at({In::Shots, std::max(shot, to)});
  // The one that is now first begins where the pair did, and the other after it
  const Json at = first.contains("at") ? first["at"] : Json();
  std::swap(first, second);
  second.erase("at");
  first.erase("at");
  if (!at.is_null()) {
    Json written = {{"at", at}};
    for (const auto &[key, value] : first.items())
      written[key] = value;
    first = std::move(written);
  }
  Selection selected = m_state.selected;
  if (selected.in == In::Shots && (selected.index == shot || selected.index == to))
    selected.index = selected.index == shot ? to : shot;
  return changed(selected);
}

// --- Their views -----------------------------------------------------------------------------------------------------

int CutsceneDocument::keyCount(int shot) const {
  if (!has({In::Shots, shot}))
    return 0;
  const Json &own = json({In::Shots, shot});
  return own.contains("keys") ? static_cast<int>(own["keys"].size()) : 1;
}

CutsceneDocument::Json &CutsceneDocument::keyJson(int shot, int index) {
  Json &own = at({In::Shots, shot});
  return own.contains("keys") ? own["keys"][static_cast<size_t>(index)] : own;
}

CutsceneDocument::View CutsceneDocument::key(int shot, int index) const {
  if (index < 0 || index >= keyCount(shot))
    return {};
  const Json &own = const_cast<CutsceneDocument *>(this)->keyJson(shot, index);
  const auto number = [&own](const char *name) {
    const auto found = own.find(name);
    return found != own.end() && found->is_number() ? found->get<float>() : 0.0f;
  };
  const auto on = own.find("focus");
  return {vectorOf(own, "position"),
          vectorOf(own, "look"),
          number("fov"),
          number("blur"),
          number("focus"),
          on != own.end() && on->is_string() ? on->get<std::string>() : ""};
}

float CutsceneDocument::keyTime(int shot, int index) const {
  const int count = keyCount(shot);
  if (index < 0 || index >= count)
    return 0.0f;
  for (const Cutscene::Shot &read : reading().scene.shots)
    if (read.source == shot)
      return read.keys[static_cast<size_t>(index)].time;
  return count > 1 ? reading().shots[static_cast<size_t>(shot)].seconds * static_cast<float>(index) /
                         static_cast<float>(count - 1)
                   : 0.0f;
}

namespace {
void writeView(Json &into, const CutsceneDocument::View &view, bool looks) {
  put(into, "position", vectorJson(view.position), {"look", "fov", "blur", "focus", "time", "keys"});
  if (looks || view.look != glm::vec3(0.0f))
    put(into, "look", vectorJson(view.look), {"fov", "blur", "focus", "time", "keys"});
  else
    into.erase("look");
  if (view.fov > 0.0f)
    put(into, "fov", std::round(static_cast<double>(std::clamp(view.fov, 1.0f, 179.0f)) * 10.0) / 10.0,
        {"blur", "focus", "time"});
  else
    into.erase("fov");
  if (view.blur > 0.0f)
    put(into, "blur", rounded(std::min(view.blur, 1.0f)), {"focus", "time"});
  else
    into.erase("blur");
  if (!view.focusOn.empty())
    put(into, "focus", view.focusOn, {"time"});
  else if (view.focus > 0.0f)
    put(into, "focus", rounded(std::clamp(view.focus, 0.01f, 1.0e6f)), {"time"});
  else
    into.erase("focus");
}

bool isFinite(const CutsceneDocument::View &view) {
  const float sum = glm::dot(view.position, glm::vec3(1.0f)) + glm::dot(view.look, glm::vec3(1.0f)) + view.fov +
                    view.blur + view.focus;
  return std::isfinite(sum);
}
} // namespace

bool CutsceneDocument::insert(In in, int index, const Json &entry) {
  auto &entries = *list(in).get_ptr<Json::array_t *>();
  index = std::clamp(index, 0, static_cast<int>(entries.size()));
  entries.insert(entries.begin() + index, entry);
  return changed({in, index, 0});
}

// The shot goes in after that one and takes `seconds`: those that follow it move along. When there is no room for that
// before the next that says when it begins, it is shorter, or else all that say so move along too.
bool CutsceneDocument::insertShot(int after, Json shot, float seconds, bool mayShrink) {
  if (after >= 0) {
    keepSeconds(after);
    const std::vector<Cutscene::Span> &spans = reading().shots;
    const Cutscene::Span span = spans[static_cast<size_t>(after)];
    int last = after; // of those that follow it
    while (last + 1 < size(In::Shots) && !json({In::Shots, last + 1}).contains("at"))
      ++last;
    float next = std::numeric_limits<float>::max();
    for (int i = 0; i < size(In::Shots); ++i)
      if (json({In::Shots, i}).contains("at") && spans[static_cast<size_t>(i)].at > span.at)
        next = std::min(next, spans[static_cast<size_t>(i)].at);
    const float room =
        last > after ? next - kLeast - spans[static_cast<size_t>(last)].at : next - (span.at + span.seconds);
    if (room < seconds && mayShrink && room >= kLeast) {
      seconds = room;
    } else if (room < seconds) {
      for (int i = 0; i < size(In::Shots); ++i)
        if (Json &other = at({In::Shots, i}); other.contains("at") && spans[static_cast<size_t>(i)].at > span.at)
          other["at"] = rounded(spans[static_cast<size_t>(i)].at + seconds - room);
    }
  }
  shot.erase("at");
  if (!shot.contains("seconds") || shot["seconds"] != Json(rounded(seconds)))
    put(shot, "seconds", rounded(seconds), kAfterSeconds);
  return insert(In::Shots, after + 1, shot);
}

bool CutsceneDocument::addShot(int after, const View &view) {
  if (!isOpen() || !isFinite(view) || after < -1 || after >= size(In::Shots))
    return false;
  Json shot = {{"seconds", 3}};
  writeView(shot, view, true);
  return insertShot(after, std::move(shot), 3.0f, true);
}

bool CutsceneDocument::addKey(int shot, int after, const View &view) {
  if (!has({In::Shots, shot}) || !isFinite(view) || after < 0 || after >= keyCount(shot))
    return false;
  Json &own = at({In::Shots, shot});
  if (!own.contains("keys")) { // a still one: its view is the first
    Json first = Json::object();
    for (const char *name : {"position", "look", "fov", "blur", "focus"})
      if (own.contains(name)) {
        first[name] = own[name];
        own.erase(name);
      }
    own["keys"] = Json::array({first});
  }
  auto &keys = *own["keys"].get_ptr<Json::array_t *>();
  Json key = Json::object();
  writeView(key, view, !own.contains("target"));
  // Halfway to the next one, when that says its time; after one at the end, that one no longer says it
  if (after + 1 == static_cast<int>(keys.size())) {
    Json &last = keys.back();
    if (after > 0 && last.contains("time") && last["time"].is_number() &&
        last["time"].get<float>() >= reading().shots[static_cast<size_t>(shot)].seconds)
      last.erase("time");
    if (!own.contains("seconds"))
      put(own, "seconds", rounded(reading().shots[static_cast<size_t>(shot)].seconds),
          {"blend", "ease", "target", "around", "keys"});
  }
  auto &grown = *at({In::Shots, shot})["keys"].get_ptr<Json::array_t *>(); // the object may have been written again
  grown.insert(grown.begin() + after + 1, std::move(key));
  return changed({In::Shots, shot, after + 1});
}

bool CutsceneDocument::setKey(int shot, int index, const View &view) {
  if (index < 0 || index >= keyCount(shot) || !isFinite(view))
    return false;
  const bool looks = !json({In::Shots, shot}).contains("target");
  Json &own = keyJson(shot, index);
  const Json was = own;
  writeView(own, view, looks);
  return own != was && changed(m_state.selected);
}

bool CutsceneDocument::setKeyTime(int shot, int index, float time) {
  const int count = keyCount(shot);
  if (count < 2 || index < 0 || index >= count || !std::isfinite(time))
    return false;
  constexpr float kApart = 0.01f;
  const float least = index > 0 ? keyTime(shot, index - 1) + kApart : 0.0f;
  const float most =
      index + 1 < count ? keyTime(shot, index + 1) - kApart : reading().shots[static_cast<size_t>(shot)].seconds;
  time = std::max(std::min(time, most), least);
  const Json &now = json({In::Shots, shot})["keys"][static_cast<size_t>(index)];
  if (now.contains("time") && now["time"] == Json(rounded(time)))
    return false;
  if (!at({In::Shots, shot}).contains("seconds")) // it may have been as long as its last key
    put(at({In::Shots, shot}), "seconds", rounded(reading().shots[static_cast<size_t>(shot)].seconds),
        {"blend", "ease", "target", "around", "keys"});
  Json &own = keyJson(shot, index);
  own["time"] = rounded(time);
  return changed(m_state.selected);
}

bool CutsceneDocument::removeKey(int shot, int index) {
  const int count = keyCount(shot);
  if (count < 2 || index < 0 || index >= count)
    return false;
  Json &own = at({In::Shots, shot});
  const float seconds = reading().shots[static_cast<size_t>(shot)].seconds;
  auto &keys = *own["keys"].get_ptr<Json::array_t *>();
  keys.erase(keys.begin() + index);
  if (keys.size() == 1) { // still again
    const Json left = keys.front();
    own.erase("keys");
    for (const char *name : {"position", "look", "fov", "blur", "focus"})
      if (left.contains(name))
        own[name] = left[name];
  }
  if (!own.contains("seconds"))
    put(own, "seconds", rounded(seconds), kAfterSeconds);
  return changed({In::Shots, shot, std::max(index - 1, 0)});
}

// --- Events ----------------------------------------------------------------------------------------------------------

bool CutsceneDocument::addEvent(const std::string &type, float start, const Json &fields) {
  const std::vector<std::string> &types = cutsceneEventTypes();
  if (!isOpen() || std::find(types.begin(), types.end(), type) == types.end() || !fields.is_object() ||
      !std::isfinite(start))
    return false;
  Json event = {{"at", rounded(std::clamp(start, 0.0f, kMostSeconds))}, {"type", type}};
  for (const auto &[key, value] : fields.items())
    if (key != "at" && key != "type")
      event[key] = value;
  int index = 0; // after those that are not later
  while (index < size(In::Events) && reading().events[static_cast<size_t>(index)].at <= start)
    ++index;
  return insert(In::Events, index, event);
}

bool CutsceneDocument::setEventStart(int event, float start) {
  if (!has({In::Events, event}) || !std::isfinite(start))
    return false;
  Json &own = at({In::Events, event});
  const Json was = own;
  put(own, "at", rounded(std::clamp(start, 0.0f, kMostSeconds)), {"type"});
  return own != was && changed(m_state.selected);
}

bool CutsceneDocument::setEventSeconds(int event, float seconds) {
  if (!has({In::Events, event}) || !std::isfinite(seconds))
    return false;
  const std::string type = typeOf(event);
  if (type != "move" && type != "effect" && type != "shake")
    return false;
  Json &own = at({In::Events, event});
  const Json was = own;
  put(own, "seconds", rounded(std::clamp(seconds, 0.0f, kMostSeconds)), {"ease"});
  return own != was && changed(m_state.selected);
}

// --- Both ------------------------------------------------------------------------------------------------------------

bool CutsceneDocument::remove(const Selection &what) {
  if (what.in == In::File || !has(what))
    return false;
  auto &entries = *list(what.in).get_ptr<Json::array_t *>();
  // What followed the shot follows the one before it, or begins where it did
  const Json start = what.in == In::Shots && entries[static_cast<size_t>(what.index)].contains("at")
                         ? entries[static_cast<size_t>(what.index)]["at"]
                         : Json();
  entries.erase(entries.begin() + what.index);
  if (!start.is_null() && what.index < static_cast<int>(entries.size()) &&
      !entries[static_cast<size_t>(what.index)].contains("at")) {
    Json written = {{"at", start}};
    for (const auto &[key, value] : entries[static_cast<size_t>(what.index)].items())
      written[key] = value;
    entries[static_cast<size_t>(what.index)] = std::move(written);
  }
  return changed({what.in, std::min(what.index, static_cast<int>(entries.size()) - 1), 0});
}

CutsceneDocument::Json CutsceneDocument::copyOf(const Selection &what) const {
  if (what.in == In::File || !has(what))
    return Json();
  Json copy = json(what);
  if (what.in == In::Shots) // it may be as long as it is because of where the next one begins
    copy["seconds"] = rounded(reading().shots[static_cast<size_t>(what.index)].seconds);
  return copy;
}

bool CutsceneDocument::duplicate(const Selection &what) {
  if (what.in == In::File || !has(what))
    return false;
  Json copy = copyOf(what);
  if (what.in == In::Shots)
    return insertShot(what.index, copy, copy["seconds"].get<float>(), false);
  copy["at"] = rounded(reading().events[static_cast<size_t>(what.index)].at + 0.25f);
  return insert(what.in, what.index + 1, copy);
}

bool CutsceneDocument::paste(In in, const Json &entry, float start) {
  if (in == In::File || !entry.is_object() || !isOpen() || !std::isfinite(start))
    return false;
  if (in == In::Events)
    return entry.contains("type") && entry["type"].is_string() &&
           addEvent(entry["type"].get<std::string>(), start, entry);
  const int after = m_state.selected.in == In::Shots ? m_state.selected.index : size(In::Shots) - 1;
  const float seconds =
      entry.contains("seconds") && entry["seconds"].is_number() ? entry["seconds"].get<float>() : 3.0f;
  return insertShot(after, entry, std::isfinite(seconds) ? std::clamp(seconds, kLeast, kMostSeconds) : 3.0f, false);
}
