// The document of the editor's Cutscene window (editor/cutsceneDocument.h), and the reading that goes on after a
// mistake (Cutscene::read)

#include "editor/cutsceneDocument.h"
#include "foundation/config.h"
#include "foundation/jsonFile.h"
#include "testing.h"
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>

namespace {
using Json = CutsceneDocument::Json;
using In = CutsceneDocument::In;
using View = CutsceneDocument::View;

std::string fileOf(const char *name) { return testing::tempDir("cutscene_document") + "/" + name; }

CutsceneDocument opened(const std::string &text, const char *name = "a.cutscene.json") {
  const std::string path = fileOf(name);
  CHECK(JsonFile::writeText(path, text));
  CutsceneDocument document;
  std::string error;
  CHECK(document.open(path, error));
  CHECK_EQ(error, std::string());
  return document;
}

// Three in a row, and a fourth that says when it begins
const char *const kShots = R"({"format": "keep-cutscene", "shots": [
  {"seconds": 2, "position": [0, 1, 5], "look": [0, 1, 0]},
  {"seconds": 1, "position": [1, 1, 5], "look": [0, 1, 0]},
  {"seconds": 1, "position": [2, 1, 5], "look": [0, 1, 0]},
  {"at": 6, "position": [3, 1, 5], "look": [0, 1, 0]}]})";

// When each begins, and how long it is
std::string times(const CutsceneDocument &document) {
  std::ostringstream text;
  for (const Cutscene::Span &span : document.reading().shots)
    text << (text.tellp() > 0 ? " " : "") << std::round(span.at * 100.0f) / 100.0f << "+"
         << std::round(span.seconds * 100.0f) / 100.0f;
  return text.str();
}
float x(const CutsceneDocument &document, int shot) { return document.key(shot, 0).position.x; }
} // namespace

TEST_CASE(cutscene_reading_goes_on_after_a_mistake) {
  const Cutscene::Reading reading = Cutscene::read(nlohmann::json::parse(R"({"blendOut": -1, "hideUI": false, "typo": 1,
    "shots": [{"seconds": 2, "position": [0, 0, 0]},
              {"seconds": 1, "position": [1, 0, 0], "look": [0, 0, 0]},
              {"seconds": "long"},
              {"position": [2, 0, 0], "look": [0, 0, 0]}],
    "events": [{"at": 1, "type": "animation", "entity": "Boss"}, {"at": 9, "type": "call", "name": "wake"},
               {"at": 0.5, "seconds": 2, "type": "dance"}]})"));
  std::string all;
  for (const Cutscene::Problem &problem : reading.problems)
    all += std::to_string(static_cast<int>(problem.in)) + ":" + std::to_string(problem.index) + " ";
  CHECK_EQ(all, std::string("0:-1 0:-1 1:2 1:0 2:0 2:2 "));
  CHECK_EQ(reading.scene.shots.size(), size_t{2}); // the right ones, each knowing where it is in the file
  CHECK_EQ(reading.scene.shots[0].source, 1);
  CHECK_EQ(reading.scene.shots[1].source, 3);
  CHECK(!reading.scene.hideUI);
  CHECK_NEAR(reading.scene.blendOut, 0.5f, 1e-6f);
  CHECK_NEAR(reading.scene.length, 9.0f, 1e-6f); // the shots end at 9 too: 2 + 1 + 3 + 3
  CHECK_EQ(reading.shots.size(), size_t{4});
  CHECK_NEAR(reading.shots[3].at, 6.0f, 1e-6f); // one that cannot be read is taken to be three seconds long
  CHECK_NEAR(reading.events[2].at, 0.5f, 1e-6f);
  CHECK_NEAR(reading.events[2].seconds, 2.0f, 1e-6f);
  // Things that are no cutscene at all
  for (const char *text : {"[]", "3", "null", R"({"shots": 3})", R"({"shots": [3], "events": [null]})"})
    CHECK(!Cutscene::read(nlohmann::json::parse(text)).problems.empty());
  // One that ends too soon is read whole, up to its last event
  const Cutscene::Reading ends =
      Cutscene::read(nlohmann::json::parse(R"({"length": 1, "events": [{"at": 4, "type": "call", "name": "a"}]})"));
  CHECK_EQ(ends.problems.size(), size_t{1});
  CHECK_NEAR(ends.scene.length, 4.0f, 1e-6f);
}

TEST_CASE(cutscene_document_opens_saves_and_keeps_what_it_does_not_know) {
  const char *text = R"({"format": "keep-cutscene", "comment": "ours", "blendOut": 1.0,
    "shots": [{"comment": "first", "position": [1.6, 2.2, 6.0], "look": [0, 1.8, 0], "seconds": 3.2}],
    "events": [{"at": 0.8, "type": "call", "name": "wake", "with": {"b": 1, "a": [1, 2]}}]})";
  CutsceneDocument document = opened(text);
  CHECK(!document.dirty());
  CHECK(document.reading().problems.empty());
  CHECK(document.setField({In::Events, 0}, "name", "rise"));
  CHECK(document.dirty());
  std::string error;
  CHECK(document.save(error));
  CHECK(!document.dirty() && !document.changedOnDisk());
  std::ifstream in(document.asset());
  std::stringstream saved;
  saved << in.rdbuf();
  Json expected = Json::parse(text);
  expected["events"][0]["name"] = "rise";
  CHECK_EQ(Json::parse(saved.str()).dump(), expected.dump());                    // the same fields in the same order
  CHECK(saved.str().find("\"position\": [1.6, 2.2, 6.0]") != std::string::npos); // and as people write them
  // What is no cutscene is refused, and the one that is open stays
  for (const char *wrong : {"", "{", "[]", R"({"format": "keep-behavior"})", R"({"shots": {}})", R"({"events": [1]})",
                            R"({"shots": [{"keys": []}]})", R"({"shots": [{"keys": [2]}]})"}) {
    CHECK(JsonFile::writeText(fileOf("wrong.json"), wrong));
    CHECK(!document.open(fileOf("wrong.json"), error));
    CHECK(!error.empty());
  }
  CHECK(!document.open(fileOf("nowhere.json"), error));
  CHECK_EQ(document.typeOf(0), std::string("call"));
}

TEST_CASE(cutscene_document_shots_follow_one_another) {
  CutsceneDocument document = opened(kShots);
  CHECK_EQ(times(document), std::string("0+2 2+1 3+1 6+3"));
  // A longer one moves along those that follow it, up to the one that says when it begins
  CHECK(document.setShotSeconds(0, 3.0f));
  CHECK_EQ(times(document), std::string("0+3 3+1 4+1 6+3"));
  CHECK(document.setShotSeconds(0, 50.0f));
  CHECK_EQ(times(document), std::string("0+4.95 4.95+1 5.95+1 6+3"));
  CHECK(document.setShotSeconds(0, -1.0f));
  CHECK_EQ(times(document), std::string("0+0.05 0.05+1 1.05+1 6+3"));
  CHECK(document.setShotSeconds(0, 2.0f));
  // One that is moved says when it begins, until it is back where the one before it ends
  CHECK(document.setShotStart(1, 2.5f));
  CHECK_EQ(times(document), std::string("0+2 2.5+1 3.5+1 6+3"));
  CHECK_EQ(document.json({In::Shots, 1}).begin().key(), std::string("at"));
  CHECK(document.setShotStart(1, 2.0f));
  CHECK(!document.json({In::Shots, 1}).contains("at"));
  CHECK(document.setShotStart(1, 0.0f)); // not past the one before
  CHECK_EQ(times(document), std::string("0+2 0.05+1 1.05+1 6+3"));
  CHECK(document.setShotStart(1, 100.0f));
  CHECK_EQ(times(document), std::string("0+2 4.95+1 5.95+1 6+3"));
  CHECK(document.setShotStart(1, 2.0f));
  CHECK(!document.setShotStart(1, 2.0f)); // nothing changed
  CHECK(!document.setShotStart(1, std::numeric_limits<float>::quiet_NaN()));
  // Changing places: the pair keeps the place it had
  CHECK(document.moveShot(3, -1));
  CHECK_EQ(times(document), std::string("0+2 2+1 3+3 6+1"));
  CHECK_NEAR(x(document, 2), 3.0f, 1e-6f);
  CHECK(!document.moveShot(3, 1) && !document.moveShot(0, -1));
  // One taken out from the middle: the next begins where it did
  CHECK(document.setShotStart(1, 2.5f));
  CHECK(document.remove({In::Shots, 1}));
  CHECK_EQ(times(document), std::string("0+2 2.5+3 5.5+1"));
  CHECK_EQ(document.selected().index, 1);
  CHECK(document.reading().problems.empty());
}

TEST_CASE(cutscene_document_adds_shots_where_there_is_room) {
  CutsceneDocument document = opened(R"({"format": "keep-cutscene"})");
  CHECK(!document.reading().problems.empty()); // nothing in it
  CHECK(document.addShot(-1, {glm::vec3(1.23456f, 0, 5), glm::vec3(0), 41.96f}));
  CHECK(document.reading().problems.empty());
  CHECK_EQ(document.json({In::Shots, 0}).dump(),
           std::string(R"({"seconds":3,"position":[1.235,0.0,5.0],"look":[0.0,0.0,0.0],"fov":42.0})"));
  CHECK(document.addShot(0, {glm::vec3(2, 0, 5), glm::vec3(0), 0.0f}));
  CHECK_EQ(times(document), std::string("0+3 3+3"));
  CHECK_EQ(document.selected().index, 1);
  document = opened(R"({"shots": [{"at": 0, "position": [0, 0, 5], "look": [0, 0, 0]},
                                  {"at": 2, "position": [1, 0, 5], "look": [0, 0, 0]}]})");
  CHECK_EQ(times(document), std::string("0+2 2+3"));
  CHECK(document.addShot(0, {glm::vec3(2, 0, 5), glm::vec3(0), 0.0f})); // no room: the next one waits for it
  CHECK_EQ(times(document), std::string("0+2 2+3 5+3"));
  document = opened(R"({"shots": [{"seconds": 1, "position": [0, 0, 5], "look": [0, 0, 0]},
                                  {"at": 2, "position": [1, 0, 5], "look": [0, 0, 0]}]})");
  CHECK(document.addShot(0, {glm::vec3(2, 0, 5), glm::vec3(0), 0.0f}));
  CHECK_EQ(times(document), std::string("0+1 1+1 2+3"));
  CHECK(!document.addShot(0, {glm::vec3(NAN), glm::vec3(0), 0.0f}));
  // Copies
  CHECK(document.duplicate({In::Shots, 0}));
  CHECK_EQ(document.size(In::Shots), 4);
  CHECK_NEAR(x(document, document.selected().index), 0.0f, 1e-6f);
  CHECK(document.reading().problems.empty());
}

// What follows the new one takes its room too, and what no longer fits moves along with it
TEST_CASE(cutscene_document_adds_shots_before_others_that_follow) {
  const View view{glm::vec3(9, 0, 5), glm::vec3(0), 0.0f};
  CutsceneDocument document = opened(R"({"shots": [{"seconds": 2, "position": [0, 0, 5], "look": [0, 0, 0]},
      {"seconds": 1, "position": [1, 0, 5], "look": [0, 0, 0]}, {"at": 5, "position": [2, 0, 5], "look": [0, 0, 0]}]})");
  CHECK(document.addShot(0, view)); // shorter than its three seconds
  CHECK_EQ(times(document), std::string("0+2 2+2.95 4.95+1 5+3"));
  CHECK(document.reading().problems.empty());
  CHECK(document.addShot(0, view)); // no room left: the last one waits
  CHECK_EQ(times(document), std::string("0+2 2+3 5+2.95 7.95+1 8+3"));
  CHECK(document.reading().problems.empty());
  document = opened(R"({"shots": [{"seconds": 2, "position": [0, 0, 5], "look": [0, 0, 0]},
      {"position": [1, 0, 5], "look": [0, 0, 0]}, {"at": 2.02, "position": [2, 0, 5], "look": [0, 0, 0]},
      {"at": 9, "position": [3, 0, 5], "look": [0, 0, 0]}]})");
  CHECK(document.addShot(0, view));
  CHECK(document.reading().problems.empty());
  for (int i = 0; i + 1 < document.size(In::Shots); ++i) // still in their order
    CHECK(document.reading().shots[static_cast<size_t>(i)].at <
          document.reading().shots[static_cast<size_t>(i) + 1].at);
}

TEST_CASE(cutscene_document_copies_are_as_long_as_the_shot) {
  // Its last view comes before the next shot does
  CutsceneDocument document = opened(R"({"shots": [
      {"keys": [{"position": [0, 0, 5], "look": [0, 0, 0]}, {"position": [1, 0, 5], "look": [1, 0, 0], "time": 2}]},
      {"at": 3, "position": [2, 0, 5], "look": [0, 0, 0]}]})");
  CHECK(document.duplicate({In::Shots, 0}));
  CHECK_EQ(times(document), std::string("0+3 3+3 6+3"));
  CHECK(document.reading().problems.empty());
  // As long as there was until the next
  const char *const kUntilNext = R"({"shots": [{"position": [0, 0, 5], "look": [0, 0, 0]},
      {"at": 8, "position": [1, 0, 5], "look": [0, 0, 0]}]})";
  document = opened(kUntilNext);
  CHECK(document.duplicate({In::Shots, 0}));
  CHECK_EQ(times(document), std::string("0+8 8+8 16+3"));
  document = opened(kUntilNext);
  const Json copied = document.copyOf({In::Shots, 0});
  document.select({In::Shots, 1, 0});
  CHECK(document.paste(In::Shots, copied, 0.0f));
  CHECK_EQ(times(document), std::string("0+8 8+3 11+8"));
  document = opened(kUntilNext);
  CHECK(document.moveShot(0, 1));
  CHECK_EQ(times(document), std::string("0+3 3+8"));
}

// Nothing is written when nothing changes
TEST_CASE(cutscene_document_view_time_that_stays_is_no_edit) {
  CutsceneDocument document = opened(R"({"shots": [
      {"keys": [{"position": [0, 0, 5], "look": [0, 0, 0]}, {"position": [1, 0, 5], "look": [1, 0, 0], "time": 2}]},
      {"at": 3, "position": [2, 0, 5], "look": [0, 0, 0]}]})");
  const unsigned revision = document.revision();
  CHECK(!document.setKeyTime(0, 1, 2.0f));
  CHECK_EQ(document.revision(), revision);
  CHECK(!document.dirty());
}

TEST_CASE(cutscene_document_views_of_a_shot) {
  CutsceneDocument document = opened(R"({"shots": [{"position": [0, 0, 5], "look": [0, 1, 0], "fov": 50}]})");
  CHECK_EQ(document.keyCount(0), 1);
  CHECK(!document.removeKey(0, 0));
  CHECK(document.addKey(0, 0, {glm::vec3(4, 0, 5), glm::vec3(0, 1, 0), 0.0f}));
  CHECK_EQ(document.selected().key, 1);
  CHECK(document.addKey(0, 0, {glm::vec3(2, 0, 5), glm::vec3(0, 1, 0), 0.0f})); // between the two
  CHECK_EQ(document.keyCount(0), 3);
  CHECK_NEAR(document.key(0, 1).position.x, 2.0f, 1e-6f);
  CHECK_NEAR(document.key(0, 0).fov, 50.0f, 1e-6f);
  CHECK_NEAR(document.keyTime(0, 1), 1.5f, 1e-5f); // evenly over the three seconds
  CHECK_NEAR(document.keyTime(0, 2), 3.0f, 1e-5f);
  // Its own time, between its neighbours'
  CHECK(document.setKeyTime(0, 1, 0.5f));
  CHECK_NEAR(document.keyTime(0, 1), 0.5f, 1e-5f);
  CHECK(document.setKeyTime(0, 1, 9.0f));
  CHECK_NEAR(document.keyTime(0, 1), 2.99f, 1e-5f);
  CHECK(document.setKeyTime(0, 1, 1.0f));
  CHECK(document.setKeyTime(0, 2, 2.0f)); // the end of the shot stays
  CHECK_EQ(times(document), std::string("0+3"));
  CHECK(document.setShotSeconds(0, 6.0f)); // each at the same part of it
  CHECK_NEAR(document.keyTime(0, 1), 2.0f, 1e-5f);
  CHECK_NEAR(document.keyTime(0, 2), 4.0f, 1e-5f);
  CHECK(document.reading().problems.empty());
  // With a target, what a view looks at may be left out
  CHECK(document.setField({In::Shots, 0}, "target", "Boss"));
  CHECK(document.setKey(0, 1, {glm::vec3(3, 0, 5), glm::vec3(0), 30.0f}));
  CHECK_EQ(document.json({In::Shots, 0})["keys"][1].dump(),
           std::string(R"({"position":[3.0,0.0,5.0],"fov":30.0,"time":2.0})"));
  // Down to one: a still shot again, as long as it was
  CHECK(document.removeKey(0, 0) && document.removeKey(0, 1));
  CHECK(!document.json({In::Shots, 0}).contains("keys"));
  CHECK_NEAR(document.key(0, 0).position.x, 3.0f, 1e-6f);
  CHECK_EQ(times(document), std::string("0+6"));
}

TEST_CASE(cutscene_document_focus_of_a_view) {
  CutsceneDocument document =
      opened(R"({"shots": [{"seconds": 3, "position": [0, 0, 5], "look": [0, 1, 0], "blur": 0.5, "focus": "Boss"}]})");
  View view = document.key(0, 0);
  CHECK_NEAR(view.blur, 0.5f, 1e-6f);
  CHECK_EQ(view.focusOn, std::string("Boss"));
  CHECK(!document.setKey(0, 0, view)); // nothing changed
  View another = view;
  another.focusOn.clear();
  another.focus = 4.0f;
  CHECK(document.addKey(0, 0, another)); // the first keeps its own, and it goes back when one is left
  CHECK_EQ(document.json({In::Shots, 0})["keys"].dump(),
           std::string(R"([{"position":[0.0,0.0,5.0],"look":[0.0,1.0,0.0],"blur":0.5,"focus":"Boss"},)"
                       R"({"position":[0.0,0.0,5.0],"look":[0.0,1.0,0.0],"blur":0.5,"focus":4.0}])"));
  CHECK(document.reading().problems.empty());
  CHECK(document.removeKey(0, 0));
  CHECK_NEAR(document.key(0, 0).focus, 4.0f, 1e-6f);
  CHECK(!document.json({In::Shots, 0}).contains("keys"));
  // What it looks at, and all sharp: neither is written
  another.focus = another.blur = 0.0f;
  CHECK(document.setKey(0, 0, another));
  CHECK(!document.json({In::Shots, 0}).contains("focus") && !document.json({In::Shots, 0}).contains("blur"));
  another.blur = std::numeric_limits<float>::quiet_NaN();
  CHECK(!document.setKey(0, 0, another));
}

TEST_CASE(cutscene_document_events_and_their_fields) {
  CutsceneDocument document = opened(R"({"events": [{"at": 1, "type": "sound", "path": "a.wav"},
                                                    {"at": 3, "type": "call", "name": "wake"}]})");
  CHECK(document.addEvent("shake", 2.0f));
  CHECK_EQ(document.selected().index, 1); // in the file by time
  CHECK_EQ(document.json({In::Events, 1}).dump(), std::string(R"({"at":2.0,"type":"shake"})"));
  CHECK(!document.addEvent("dance", 2.0f));
  // One that needs more is there, with what is wrong with it
  CHECK(document.addEvent("animation", 0.0f, {{"entity", "Boss"}}));
  CHECK_EQ(document.reading().problems.size(), size_t{1});
  CHECK_EQ(document.reading().problems[0].index, 0);
  CHECK(document.setField({In::Events, 0}, "clip", "Roar"));
  CHECK(document.reading().problems.empty());
  // A field at its first value is not written; one that is needed always is
  CHECK(document.setField({In::Events, 0}, "loop", false));
  CHECK(document.setField({In::Events, 0}, "loop", true));
  CHECK(!document.json({In::Events, 0}).contains("loop"));
  CHECK(document.setField({In::Events, 0}, "clip", ""));
  CHECK_EQ(document.reading().problems.size(), size_t{1});
  CHECK(!document.setField({In::Events, 0}, "type", "call"));
  CHECK(!document.setField({In::Events, 9}, "clip", "a"));
  CHECK(document.setEventStart(0, -4.0f) == false); // it is at 0
  CHECK(document.setEventStart(0, 1.23456f));
  CHECK_NEAR(document.reading().events[0].at, 1.235f, 1e-6f);
  CHECK(document.setEventSeconds(2, 1.5f));
  CHECK(!document.setEventSeconds(1, 1.5f)); // a sound is as long as it is
  CHECK(document.setField({}, "skippable", false));
  CHECK_EQ(document.state().data.begin().key(), std::string("skippable")); // before the lists
  const CutsceneDocument::State before = document.state();
  CHECK(document.duplicate({In::Events, 2}));
  CHECK_EQ(document.size(In::Events), 5);
  document.restore(before);
  CHECK_EQ(document.size(In::Events), 4);
  CHECK(document.paste(In::Events, document.json({In::Events, 3}), 0.1f));
  CHECK_EQ(document.typeOf(document.selected().index), std::string("call"));
  CHECK(!document.paste(In::Events, Json(3), 0.0f) && !document.paste(In::Events, Json::object(), 0.0f));
}

// The inspector's fields are those the game reads, and the values they begin with are the ones it takes
TEST_CASE(cutscene_document_fields_are_the_ones_the_game_reads) {
  const auto valueOf = [](const CutsceneField &field) -> nlohmann::json {
    using Kind = CutsceneField::Kind;
    switch (field.kind) {
    case Kind::Number:
      return field.name == std::string("length") ? 30 : 0.25;
    case Kind::Flag:
      return !field.initial.get<bool>(); // (what it begins with is left out of the file)
    case Kind::Ease:
      return "easeOutQuad";
    case Kind::Vector:
    case Kind::Color:
      return {0.25, 0.5, 0.75};
    case Kind::Value:
      return {{"a", 1}};
    default:
      return "Something";
    }
  };
  for (const std::string &type : cutsceneEventTypes()) {
    CutsceneDocument document = opened("{}");
    CHECK(document.addEvent(type, 1.0f));
    const std::vector<CutsceneField> fields = document.fields({In::Events, 0});
    CHECK(!fields.empty());
    for (const CutsceneField &field : fields) {
      CHECK(document.setField({In::Events, 0}, field.name, valueOf(field)));
      CHECK(document.json({In::Events, 0}).contains(field.name));
    }
    for (const Cutscene::Problem &problem : document.reading().problems)
      CHECK_EQ(type + ": " + problem.text, std::string());
    for (const CutsceneField &field : fields) // and the values they begin with say the same as leaving them out
      if (!field.required && !field.initial.is_null()) {
        nlohmann::json data = document.state().data;
        data["events"][0][field.name] = field.initial;
        CHECK(Cutscene::read(data).problems.empty());
      }
  }
  CutsceneDocument document = opened(kShots);
  for (const CutsceneDocument::Selection &what : {CutsceneDocument::Selection{}, {In::Shots, 0, 0}})
    for (const CutsceneField &field : document.fields(what))
      CHECK(document.setField(what, field.name, valueOf(field)));
  for (const Cutscene::Problem &problem : document.reading().problems)
    CHECK_EQ(problem.text, std::string());
}
