// Reading a cutscene, and the path of its shots: see cutscene.h.

#include "engine/cutscene.h"

#include "components/componentJson.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string_view>

namespace {
using json = nlohmann::json;

constexpr float kMostSeconds = 36000.0f; // ten hours: beyond any cutscene, and exact enough in a float

// What is wrong, with where: thrown while reading and turned into parse()'s error
struct Wrong : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// The fields of one object, each checked as it is read
class Fields {
public:
  Fields(const json &data, std::string where, const std::vector<std::string_view> &known)
      : m_data(&data), m_where(std::move(where)) {
    if (!data.is_object())
      fail("must be an object");
    for (const auto &[key, value] : data.items())
      if (key != "comment" && std::find(known.begin(), known.end(), key) == known.end())
        fail("has no field \"" + key + "\"");
  }

  [[noreturn]] void fail(const std::string &what) const { throw Wrong(m_where + " " + what); }
  bool has(const char *key) const { return m_data->contains(key); }
  const json &operator[](const char *key) const { return m_data->at(key); }

  float number(const char *key, float otherwise, float least, float most) const {
    if (!has(key))
      return otherwise;
    const json &value = m_data->at(key);
    const float read = value.is_number() ? value.get<float>() : NAN;
    if (!(read >= least && read <= most)) // (NaN is neither)
      fail(std::string("needs a \"") + key + "\" from " + shown(least) + " to " + shown(most));
    return read;
  }
  float seconds(const char *key, float otherwise) const { return number(key, otherwise, 0.0f, kMostSeconds); }
  bool boolean(const char *key, bool otherwise) const {
    if (!has(key))
      return otherwise;
    if (!m_data->at(key).is_boolean())
      fail(std::string("needs a \"") + key + "\" that is true or false");
    return m_data->at(key).get<bool>();
  }
  std::string text(const char *key) const {
    if (!has(key))
      return {};
    if (!m_data->at(key).is_string())
      fail(std::string("needs a \"") + key + "\" that is text");
    return m_data->at(key).get<std::string>();
  }
  std::string neededText(const char *key) const {
    std::string read = text(key);
    if (read.empty())
      fail(std::string("needs a \"") + key + "\"");
    return read;
  }
  std::optional<glm::vec3> vector(const char *key) const {
    if (!has(key))
      return std::nullopt;
    const json &value = m_data->at(key);
    const json *numbers = value.is_object() && value.contains("$vec3") ? &value.at("$vec3") : &value; // from Lua
    glm::vec3 read(NAN);
    if (numbers->is_array() && numbers->size() == 3)
      for (int i = 0; i < 3; ++i)
        read[i] = (*numbers)[i].is_number() ? (*numbers)[i].get<float>() : NAN;
    if (!std::isfinite(read.x) || !std::isfinite(read.y) || !std::isfinite(read.z))
      fail(std::string("needs a \"") + key + "\" of three numbers");
    return read;
  }
  Ease ease(const char *key) const {
    if (!has(key))
      return Ease::Linear;
    const std::string name = text(key);
    const std::optional<Ease> found = easeByName(name);
    if (!found)
      fail("has an unknown ease, \"" + name + "\"");
    return *found;
  }
  // The entries of a list, each named for the errors: "shot 2"
  template <typename Read> void each(const char *key, const char *one, Read &&read) const {
    if (!has(key))
      return;
    if (!m_data->at(key).is_array())
      fail(std::string("needs a \"") + key + "\" that is a list");
    size_t number = 0;
    for (const json &entry : m_data->at(key))
      read(entry, (m_where == "it" ? std::string() : m_where + ", ") + one + " " + std::to_string(++number));
  }

private:
  static std::string shown(float value) { return json(value).dump(); }
  const json *m_data; // (not a reference: a Draft moves about in a list)
  std::string m_where;
};

// Runs a part of the reading; what it finds wrong goes to the list, and the reading goes on
template <typename Read>
bool attempt(std::vector<Cutscene::Problem> &problems, Cutscene::Problem::In in, int index, Read &&read) {
  try {
    read();
    return true;
  } catch (const std::exception &wrong) { // (nlohmann's too: a number too large for a float...)
    problems.push_back({in, index, wrong.what()});
    return false;
  }
}

const std::vector<std::string_view> kKeyFields = {"position", "look", "fov", "blur", "focus", "time"};

// The view of a key: its place, what it looks at, how wide and what is in focus
void readView(const Fields &fields, const Cutscene::Shot &shot, Cutscene::Key &key) {
  const std::optional<glm::vec3> position = fields.vector("position"), look = fields.vector("look");
  if (!position)
    fields.fail("needs a \"position\"");
  if (!look && shot.target.empty())
    fields.fail("needs a \"look\" (or the shot a \"target\")");
  key.position = *position;
  key.look = look.value_or(glm::vec3(0.0f));
  key.fov = fields.number("fov", 0.0f, 1.0f, 179.0f);
  key.blur = fields.number("blur", 0.0f, 0.0f, 1.0f);
  if (fields.has("focus") && fields["focus"].is_string())
    key.focusOn = fields.neededText("focus");
  else if (fields.has("focus") && !fields["focus"].is_number())
    fields.fail("needs a \"focus\" that is a distance or the name of an entity");
  else
    key.focus = fields.number("focus", 0.0f, 0.01f, 1.0e6f);
}

// Times for the keys that say none: the first at the beginning, the last at the end, the others evenly between
void spreadTimes(const Fields &fields, Cutscene::Shot &shot, std::vector<bool> &timed) {
  std::vector<Cutscene::Key> &keys = shot.keys;
  if (!timed.front())
    keys.front().time = 0.0f;
  if (!timed.back())
    keys.back().time = keys.size() > 1 ? shot.seconds : 0.0f;
  timed.front() = timed.back() = true;
  for (size_t i = 1, before = 0; i < keys.size(); ++i) {
    if (!timed[i])
      continue;
    for (size_t between = before + 1; between < i; ++between)
      keys[between].time = glm::mix(keys[before].time, keys[i].time,
                                    static_cast<float>(between - before) / static_cast<float>(i - before));
    before = i;
  }
  for (size_t i = 1; i < keys.size(); ++i)
    if (!(keys[i].time > keys[i - 1].time))
      fields.fail("needs keys whose times rise");
  if (keys.back().time > shot.seconds)
    fields.fail("has a key after its end");
}

// A shot as it is written; how long it is may depend on when the next begins, and its keys' times on that
struct Draft {
  Cutscene::Shot shot;
  Fields fields;
  bool timed; // says how long it is
};

Draft readShot(const json &data, const std::string &where, float begins) {
  Draft draft{{},
              Fields(data, where,
                     {"at", "seconds", "blend", "ease", "target", "around", "keys", "position", "look", "fov", "blur",
                      "focus"}),
              false};
  const Fields &fields = draft.fields;
  Cutscene::Shot &shot = draft.shot;
  shot.at = fields.seconds("at", begins);
  draft.timed = fields.has("seconds");
  // One that does not say lasts until its last key, or a little while, unless the next one begins
  const json *last =
      fields.has("keys") && fields["keys"].is_array() && !fields["keys"].empty() ? &fields["keys"].back() : nullptr;
  if (last && last->is_object() && last->contains("time"))
    shot.seconds = Fields(*last, where, kKeyFields).seconds("time", shot.seconds);
  shot.seconds = fields.seconds("seconds", shot.seconds);
  shot.blend = fields.seconds("blend", 0.0f);
  shot.ease = fields.ease("ease");
  shot.target = fields.text("target");
  shot.around = fields.text("around");
  return draft;
}

void readKeys(Draft &draft) {
  const Fields &fields = draft.fields;
  Cutscene::Shot &shot = draft.shot;
  if (!fields.has("keys")) {
    readView(fields, shot, shot.keys.emplace_back());
    return;
  }
  if (fields.has("position") || fields.has("look") || fields.has("fov") || fields.has("blur") || fields.has("focus"))
    fields.fail("has both \"keys\" and a view of its own");
  std::vector<bool> timed;
  fields.each("keys", "key", [&](const json &entry, const std::string &where) {
    const Fields one(entry, where, kKeyFields);
    readView(one, shot, shot.keys.emplace_back());
    shot.keys.back().time = one.seconds("time", 0.0f);
    timed.push_back(one.has("time"));
  });
  if (shot.keys.empty())
    fields.fail("needs at least one key");
  spreadTimes(fields, shot, timed);
}

void readShots(const Fields &all, Cutscene::Reading &reading) {
  using In = Cutscene::Problem::In;
  std::vector<Draft> drafts;
  float begins = 0.0f; // of a shot that does not say: where the one before it ends
  all.each("shots", "shot", [&](const json &entry, const std::string &where) {
    const int index = static_cast<int>(reading.shots.size());
    Cutscene::Span span{begins, Cutscene::Shot().seconds};
    if (attempt(reading.problems, In::Shots, index, [&] { drafts.push_back(readShot(entry, where, begins)); })) {
      drafts.back().shot.source = index;
      span = {drafts.back().shot.at, drafts.back().shot.seconds};
    }
    reading.shots.push_back(span);
    begins = span.at + span.seconds;
  });
  std::stable_sort(drafts.begin(), drafts.end(), [](const Draft &a, const Draft &b) { return a.shot.at < b.shot.at; });
  for (size_t i = 0; i < drafts.size(); ++i) {
    Draft &draft = drafts[i];
    const int index = draft.shot.source;
    if (!draft.timed && i + 1 < drafts.size())
      draft.shot.seconds = drafts[i + 1].shot.at - draft.shot.at;
    reading.shots[static_cast<size_t>(index)].seconds = draft.shot.seconds;
    attempt(reading.problems, In::Shots, index, [&] {
      if (i > 0 && draft.shot.at == drafts[i - 1].shot.at)
        draft.fields.fail("begins at the same time as another");
      readKeys(draft);
      reading.scene.shots.push_back(draft.shot);
    });
  }
}

ColorGrading readEffect(const Fields &fields) {
  json grading = json::object();
  for (const char *key : {"saturation", "contrast", "temperature", "tint", "vignette"})
    if (fields.has(key))
      grading[key] = fields.number(key, 0.0f, -1000.0f, 1000.0f);
  for (const char *key : {"shadows", "midtones", "highlights", "vignetteColor"})
    if (const std::optional<glm::vec3> color = fields.vector(key))
      grading[key] = {color->x, color->y, color->z};
  return grading.get<ColorGrading>().clamped();
}

Cutscene::Event readEvent(const json &data, const std::string &where) {
  using Type = Cutscene::Event::Type;
  std::string type;
  if (data.is_object() && data.contains("type") && data["type"].is_string())
    type = data["type"].get<std::string>();
  const auto fieldsWith = [&](std::vector<std::string_view> known) {
    known.insert(known.end(), {"at", "type", "whenSkipped", "entity"});
    return Fields(data, where + " (" + (type.empty() ? "no type" : type) + ")", known);
  };
  Cutscene::Event event;
  // What all of them have, then what is the type's own
  const auto common = [&](const Fields &fields) {
    event.at = fields.seconds("at", 0.0f);
    event.whenSkipped = fields.boolean("whenSkipped", true);
    event.entity = fields.text("entity");
  };
  if (type == "animation") {
    const Fields fields = fieldsWith({"clip", "fade", "loop"});
    common(fields);
    event.type = Type::Animation;
    fields.neededText("entity");
    event.name = fields.neededText("clip");
    event.seconds = fields.seconds("fade", 0.2f);
    event.loop = fields.boolean("loop", true);
  } else if (type == "trigger") {
    const Fields fields = fieldsWith({"name"});
    common(fields);
    event.type = Type::Trigger;
    fields.neededText("entity");
    event.name = fields.neededText("name");
  } else if (type == "sound") {
    const Fields fields = fieldsWith({"path", "volume", "voice"});
    common(fields);
    event.type = Type::Sound;
    event.whenSkipped = false;
    event.name = fields.neededText("path");
    event.strength = fields.number("volume", 1.0f, 0.0f, 10.0f);
    event.voice = fields.boolean("voice", false);
  } else if (type == "move") {
    const Fields fields = fieldsWith({"position", "rotation", "scale", "seconds", "ease"});
    common(fields);
    event.type = Type::Move;
    fields.neededText("entity");
    event.position = fields.vector("position");
    event.rotation = fields.vector("rotation");
    event.scale = fields.vector("scale");
    if (!event.position && !event.rotation && !event.scale)
      fields.fail("needs a \"position\", a \"rotation\" or a \"scale\"");
    event.seconds = fields.seconds("seconds", 0.0f);
    event.ease = fields.ease("ease");
  } else if (type == "effect") {
    const Fields fields = fieldsWith({"name", "seconds", "saturation", "contrast", "temperature", "tint", "shadows",
                                      "midtones", "highlights", "vignette", "vignetteColor"});
    common(fields);
    event.type = Type::Effect;
    event.name = fields.text("name");
    event.seconds = fields.seconds("seconds", 0.0f);
    event.effect = readEffect(fields);
  } else if (type == "shake") {
    const Fields fields = fieldsWith({"degrees", "seconds"});
    common(fields);
    event.type = Type::Shake;
    event.whenSkipped = false;
    event.strength = fields.number("degrees", 1.0f, 0.0f, 45.0f);
    event.seconds = fields.seconds("seconds", 0.3f);
  } else if (type == "call") {
    const Fields fields = fieldsWith({"name", "with"});
    common(fields);
    event.type = Type::Call;
    event.name = fields.neededText("name");
    if (fields.has("with"))
      event.with = fields["with"];
  } else {
    throw Wrong(where + " needs a \"type\": animation, trigger, sound, move, effect, shake or call" +
                (type.empty() ? "" : ", not \"" + type + "\""));
  }
  return event;
}
} // namespace

Cutscene::Shot::Between Cutscene::Shot::between(float into) const {
  if (seconds > 0.0f)
    into = applyEase(ease, into / seconds) * seconds;
  const size_t last = keys.size() - 1;
  if (last == 0 || !(into > keys.front().time))
    return {0, 0, 0.0f, keys.front().time};
  if (into >= keys.back().time)
    return {last, last, 0.0f, keys.back().time};
  size_t next = 1;
  while (keys[next].time <= into)
    ++next;
  return {next - 1, next, (into - keys[next - 1].time) / (keys[next].time - keys[next - 1].time), into};
}

Cutscene::Key Cutscene::Shot::sample(float into, float otherwiseFov) const {
  const auto widened = [&](Key key) {
    key.fov = key.fov > 0.0f ? key.fov : otherwiseFov;
    return key;
  };
  const Between place = between(into);
  if (place.from == place.to)
    return widened(keys[place.from]);
  const size_t next = place.to;
  const Key from = widened(keys[next - 1]), to = widened(keys[next]);
  const float span = to.time - from.time, t = place.share;

  // A curve through the keys (a cubic Hermite spline): at each, it goes the way from the one before to the one after,
  // and stands still where two in a row are the same place, so a camera that waits does not drift
  const auto along = [&](auto value) {
    const auto speedAt = [&](size_t i) {
      const size_t before = i > 0 ? i - 1 : i, after = i + 1 < keys.size() ? i + 1 : i;
      if ((before != i && value(keys[before]) == value(keys[i])) ||
          (after != i && value(keys[after]) == value(keys[i])))
        return glm::vec3(0.0f);
      return (value(keys[after]) - value(keys[before])) / (keys[after].time - keys[before].time);
    };
    const float t2 = t * t, t3 = t2 * t;
    return value(from) * (2.0f * t3 - 3.0f * t2 + 1.0f) + speedAt(next - 1) * span * (t3 - 2.0f * t2 + t) +
           value(to) * (3.0f * t2 - 2.0f * t3) + speedAt(next) * span * (t3 - t2);
  };
  Key result;
  result.position = along([](const Key &key) { return key.position; });
  result.look = along([](const Key &key) { return key.look; });
  result.fov = glm::mix(from.fov, to.fov, t);
  result.time = place.time;
  result.blur = glm::mix(from.blur, to.blur, t);
  return result;
}

bool Cutscene::prepare(std::string &error) {
  const auto isTime = [](float seconds) { return seconds >= 0.0f && seconds <= kMostSeconds; }; // (NaN is not)
  const auto isPlace = [](const glm::vec3 &v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
  };
  const auto refuse = [&error](const std::string &what) {
    error = what;
    return false;
  };
  if (shots.empty() && events.empty())
    return refuse("has neither shots nor events");
  if (!isTime(length) || !isTime(blendOut))
    return refuse("has a length or a blendOut that is no time");
  float end = 0.0f;
  for (size_t i = 0; i < shots.size(); ++i) {
    const Shot &shot = shots[i];
    const std::string name = "has a shot " + std::to_string(i + 1);
    if (!isTime(shot.at) || !isTime(shot.seconds) || !isTime(shot.blend))
      return refuse(name + " with a time that is none");
    if (shot.keys.empty())
      return refuse(name + " without keys");
    for (size_t k = 0; k < shot.keys.size(); ++k) {
      const Key &key = shot.keys[k];
      if (!isPlace(key.position) || !isPlace(key.look) || !(key.fov >= 0.0f && key.fov <= 179.0f) ||
          !isTime(key.time) || !(key.blur >= 0.0f && key.blur <= 1.0f) ||
          !(key.focus >= 0.0f && std::isfinite(key.focus)))
        return refuse(name + " with a key that is no view");
      if (k > 0 && !(key.time > shot.keys[k - 1].time))
        return refuse(name + " with keys whose times do not rise");
    }
    end = std::max(end, shot.at + shot.seconds);
  }
  for (size_t i = 0; i < events.size(); ++i) {
    const Event &event = events[i];
    if (!isTime(event.at) || !isTime(event.seconds))
      return refuse("has an event " + std::to_string(i + 1) + " with a time that is none");
    if (length > 0.0f && event.at > length)
      return refuse("ends before event " + std::to_string(i + 1));
    end = std::max(end, event.at + (event.type == Event::Type::Move ? event.seconds : 0.0f));
  }
  if (length <= 0.0f)
    length = end;
  std::stable_sort(shots.begin(), shots.end(), [](const Shot &a, const Shot &b) { return a.at < b.at; });
  std::stable_sort(events.begin(), events.end(), [](const Event &a, const Event &b) { return a.at < b.at; });
  return true;
}

const std::vector<std::string> &cutsceneEventTypes() {
  static const std::vector<std::string> types = {"animation", "trigger", "sound", "move", "effect", "shake", "call"};
  return types;
}

Cutscene::Reading Cutscene::read(const json &data) {
  using In = Problem::In;
  Reading reading;
  std::vector<Problem> &problems = reading.problems;
  Cutscene &scene = reading.scene;
  static const std::vector<std::string_view> known = {"format",     "length", "blendOut", "skippable", "skipAction",
                                                      "blockInput", "hideUI", "shots",    "events"};
  if (!attempt(problems, In::File, -1, [&] { Fields(data, "it", known); }) && !data.is_object())
    return reading;
  std::vector<std::string_view> all = known; // the rest of one with a field that is none is read too
  for (const auto &[key, value] : data.items())
    all.push_back(key);
  const Fields fields(data, "it", all);
  const auto part = [&](auto &&read) { attempt(problems, In::File, -1, read); };
  part([&] {
    if (fields.has("format") && fields.text("format") != "keep-cutscene")
      fields.fail("is not a \"keep-cutscene\"");
  });
  part([&] { scene.blendOut = fields.seconds("blendOut", scene.blendOut); });
  part([&] { scene.skippable = fields.boolean("skippable", scene.skippable); });
  part([&] { scene.skipAction = fields.text("skipAction"); });
  part([&] { scene.blockInput = fields.boolean("blockInput", scene.blockInput); });
  part([&] { scene.hideUI = fields.boolean("hideUI", scene.hideUI); });
  part([&] { readShots(fields, reading); });
  part([&] {
    fields.each("events", "event", [&](const json &entry, const std::string &where) {
      const int index = static_cast<int>(reading.events.size());
      Span &span = reading.events.emplace_back();
      if (attempt(problems, In::Events, index, [&] { scene.events.push_back(readEvent(entry, where)); })) {
        scene.events.back().source = index;
        span = {scene.events.back().at, scene.events.back().seconds};
      } else if (entry.is_object()) {
        const auto number = [&](const char *key) {
          const auto found = entry.find(key);
          const float value = found != entry.end() && found->is_number() ? found->get<float>() : 0.0f;
          return value >= 0.0f && value <= kMostSeconds ? value : 0.0f;
        };
        span = {number("at"), number("seconds")};
      }
    });
  });
  part([&] { scene.length = fields.seconds("length", 0.0f); });
  // Of one with mistakes, what is right is put in order all the same
  std::string reason;
  const bool whole = problems.empty();
  if (!scene.prepare(reason)) {
    if (whole)
      problems.push_back({In::File, -1, "it " + reason});
    if (scene.length > 0.0f) { // it ends before something in it
      scene.length = 0.0f;
      scene.prepare(reason);
    }
  }
  return reading;
}

std::optional<Cutscene> Cutscene::parse(const json &data, std::string &error) {
  Reading reading = read(data);
  if (!reading.problems.empty()) {
    error = reading.problems.front().text;
    return std::nullopt;
  }
  return std::move(reading.scene);
}
