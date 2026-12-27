// Cutscenes (engine/cutscene.h, engine/gameCutscene.h): reading one, what the camera shows, the timeline, skipping it,
// and what the game may do meanwhile. Frames are a sixtieth of a second. The Lua side is in tests/lua/cutscene.lua.

#include "components/animator.h"
#include "components/camera.h"
#include "describe.h"
#include "engine/engine.h"
#include "engine/gameCutscene.h"
#include "engine/menu.h"
#include "engine/pauseMenu.h"
#include "engine/streamingSystem.h"
#include "picture.h"
#include "systems/app/cameraSystem.h"
#include "testing.h"
#include <SDL3/SDL.h>
#include <cmath>
#include <fstream>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {
using nlohmann::json;

Cutscene made(const std::string &text) {
  std::string error;
  const std::optional<Cutscene> scene = Cutscene::parse(json::parse(text), error);
  CHECK_EQ(error, std::string());
  return scene.value_or(Cutscene());
}
std::string wrong(const std::string &text) {
  std::string error;
  CHECK(!Cutscene::parse(json::parse(text), error));
  return error;
}
bool says(const std::string &error, const std::string &part) { return error.find(part) != std::string::npos; }

// The game's camera: at (0, 0, 10), looking down -Z
void gameCamera(Engine &engine) {
  engine.camera().lookAt(glm::vec3(0, 0, 10), glm::vec3(0));
  engine.camera().setFov(60.0f);
}

// What the picture is seen with
Camera seen(Engine &engine) {
  const Camera *camera = engine.getSystemManager().getSystem<CameraSystem>().viewCamera();
  return camera ? *camera : Camera();
}

const char *kStill = R"({"shots": [{"seconds": 1, "position": [5, 1, 0], "look": [0, 1, 0], "fov": 40}]})";
} // namespace

// Reading ----------------------------------------------------------------------------------------------------------

TEST_CASE(cutscene_file_is_read_with_its_defaults) {
  const Cutscene scene = made(R"({"format": "keep-cutscene", "comment": "for people",
    "shots": [{"seconds": 2, "position": [1, 2, 3], "look": [0, 0, 0]},
              {"position": [4, 5, 6], "target": "Boss", "blend": 0.5}],
    "events": [{"at": 3, "type": "call", "name": "late", "with": {"a": [1, 2]}},
               {"type": "trigger", "entity": "Boss", "name": "roar"}]})");
  CHECK_EQ(scene.shots.size(), size_t{2});
  CHECK_NEAR(scene.shots[1].at, 2.0f, 1e-6f); // where the first ends
  CHECK_NEAR(scene.length, 5.0f, 1e-6f);      // the last lasts three seconds when it does not say
  CHECK_NEAR(scene.blendOut, 0.5f, 1e-6f);
  CHECK(scene.skippable && scene.blockInput && scene.hideUI);
  CHECK_EQ(scene.events[0].name, std::string("roar")); // by time
  CHECK_EQ(scene.events[1].with.dump(), std::string("{\"a\":[1,2]}"));
  // As long as the last move, and as it says when it does
  CHECK_NEAR(made(R"({"events": [{"at": 1, "type": "move", "entity": "A", "scale": [1, 1, 1], "seconds": 3}]})").length,
             4.0f, 1e-6f);
  CHECK_NEAR(made(R"({"length": 9, "events": [{"type": "shake"}]})").length, 9.0f, 1e-6f);
  // Shots written out of order, one held until the next
  const Cutscene mixed = made(R"({"shots": [{"at": 4, "position": [1, 0, 0], "look": [0, 0, 0]},
                                            {"at": 0, "position": [2, 0, 0], "look": [0, 0, 0]}]})");
  CHECK_NEAR(mixed.shots[0].keys[0].position.x, 2.0f, 1e-6f);
  CHECK_NEAR(mixed.shots[0].seconds, 4.0f, 1e-6f);
}

TEST_CASE(cutscene_file_errors_say_where_and_what) {
  CHECK(says(wrong("[]"), "must be an object"));
  CHECK(says(wrong("{}"), "neither shots nor events"));
  CHECK(says(wrong(R"({"format": "keep-scene", "shots": []})"), "keep-cutscene"));
  CHECK(says(wrong(R"({"shot": []})"), "no field \"shot\""));
  CHECK(says(wrong(R"({"shots": 3})"), "\"shots\" that is a list"));
  CHECK(says(wrong(R"({"shots": [{"look": [0, 0, 0]}]})"), "shot 1 needs a \"position\""));
  CHECK(says(wrong(R"({"shots": [{"position": [0, 0, 0]}]})"), "\"look\""));
  CHECK(says(wrong(R"({"shots": [{"position": [0, 0], "look": [0, 0, 0]}]})"), "three numbers"));
  CHECK(says(wrong(R"({"shots": [{"position": [0, 0, 1e60], "look": [0, 0, 0]}]})"), "three numbers"));
  CHECK(says(wrong(R"({"shots": [{"position": [0, 0, 0], "look": [0, 0, 1], "fov": 200}]})"), "\"fov\""));
  CHECK(says(wrong(R"({"shots": [{"position": [0, 0, 0], "look": [0, 0, 1], "ease": "fast"}]})"), "\"fast\""));
  CHECK(says(wrong(R"({"shots": [{"keys": []}]})"), "at least one key"));
  CHECK(says(wrong(R"({"shots": [{"seconds": 1, "keys": [{"position": [0, 0, 0], "look": [0, 0, 1], "time": 2}]}]})"),
             "after its end"));
  CHECK(says(wrong(R"({"shots": [{"seconds": 4, "keys": [{"position": [0, 0, 0], "look": [0, 0, 1], "time": 2},
                                           {"position": [0, 0, 0], "look": [0, 0, 1], "time": 2}]}]})"),
             "times rise"));
  CHECK(says(wrong(R"({"shots": [{"seconds": 0, "position": [0, 0, 0], "look": [0, 0, 1]},
                                 {"position": [0, 0, 0], "look": [0, 0, 1]}]})"),
             "same time"));
  CHECK(says(wrong(R"({"events": [{"at": -1, "type": "shake"}]})"), "event 1 (shake) needs a \"at\""));
  CHECK(says(wrong(R"({"events": [{"type": "shake"}, {"type": "dance"}]})"), "event 2 needs a \"type\""));
  CHECK(says(wrong(R"({"events": [{"type": "animation", "clip": "Roar"}]})"), "\"entity\""));
  CHECK(says(wrong(R"({"events": [{"type": "animation", "entity": "A", "clop": "Roar"}]})"), "\"clop\""));
  CHECK(says(wrong(R"({"events": [{"type": "move", "entity": "A"}]})"), "\"position\""));
  CHECK(says(wrong(R"({"length": 1, "events": [{"at": 2, "type": "shake"}]})"), "ends before event 1"));
  CHECK(says(wrong(R"({"events": [3]})"), "event 1"));
  CHECK(!engine.cutscene().play("cutscenes/none.json"));
  CHECK(!engine.cutscene().play(Cutscene()));
  Cutscene keyless;
  keyless.shots.emplace_back();
  CHECK(!engine.cutscene().play(keyless));
  CHECK(!engine.cutscene().isPlaying());
}

TEST_CASE(cutscene_focus_is_read) {
  const Cutscene scene = made(R"({"shots": [
    {"seconds": 2, "position": [0, 0, 0], "look": [0, 0, -4], "blur": 0.5, "focus": 7},
    {"seconds": 2, "keys": [{"position": [0, 0, 0], "look": [0, 0, -4], "blur": 1, "focus": "Boss"},
                            {"position": [0, 0, 0], "look": [0, 0, -4], "blur": 0.5}]}]})");
  CHECK_NEAR(scene.shots[0].keys[0].blur, 0.5f, 1e-6f);
  CHECK_NEAR(scene.shots[0].keys[0].focus, 7.0f, 1e-6f);
  CHECK_EQ(scene.shots[1].keys[0].focusOn, std::string("Boss"));
  CHECK_NEAR(scene.shots[1].keys[1].focus, 0.0f, 1e-6f);
  CHECK_NEAR(scene.shots[1].sample(1.0f, 60.0f).blur, 0.75f, 1e-5f);
  const auto refused = [](const std::string &fields) {
    return wrong(R"({"shots": [{"position": [0, 0, 0], "look": [0, 0, 1], )" + fields + "}]}");
  };
  CHECK(says(refused(R"("blur": 2)"), "\"blur\""));
  CHECK(says(refused(R"("blur": "much")"), "\"blur\""));
  CHECK(says(refused(R"("focus": -1)"), "\"focus\""));
  CHECK(says(refused(R"("focus": "")"), "\"focus\""));
  CHECK(says(refused(R"("focus": [1])"), "the name of an entity"));
  CHECK(says(wrong(R"({"shots": [{"blur": 1, "keys": [{"position": [0, 0, 0], "look": [0, 0, 1]}]}]})"), "both"));
  Cutscene code = scene;
  code.shots[0].keys[0].blur = std::numeric_limits<float>::quiet_NaN();
  CHECK(!engine.cutscene().play(code));
}

TEST_CASE(cutscene_shot_goes_through_its_keys) {
  const Cutscene scene = made(R"({"shots": [{"seconds": 4, "keys": [
      {"position": [0, 0, 0], "look": [0, 0, -1], "fov": 40}, {"position": [2, 0, 0], "look": [0, 0, -1]},
      {"position": [2, 0, 0], "look": [0, 0, -1], "time": 3}, {"position": [2, 4, 0], "look": [0, 0, -1]}]}]})");
  const Cutscene::Shot &shot = scene.shots[0];
  CHECK_NEAR(shot.keys[1].time, 1.5f, 1e-6f); // halfway to the next that says
  CHECK_NEAR(shot.keys[3].time, 4.0f, 1e-6f);
  CHECK_NEAR(shot.sample(-1.0f, 60.0f).position, glm::vec3(0), 1e-6f);
  CHECK_NEAR(shot.sample(1.5f, 60.0f).position, glm::vec3(2, 0, 0), 1e-5f);
  CHECK_NEAR(shot.sample(0.75f, 60.0f).fov, 50.0f, 1e-4f); // a key without one: the game's
  for (float t = 1.5f; t <= 3.0f; t += 0.1f)               // two keys in one place: it waits, without drifting
    CHECK_NEAR(shot.sample(t, 60.0f).position, glm::vec3(2, 0, 0), 1e-5f);
  CHECK_NEAR(shot.sample(99.0f, 60.0f).position, glm::vec3(2, 4, 0), 1e-6f);
  // No jump anywhere
  glm::vec3 last = shot.sample(0.0f, 60.0f).position;
  for (float t = 0.0f; t <= 4.0f; t += 0.01f) {
    const glm::vec3 now = shot.sample(t, 60.0f).position;
    CHECK(glm::length(now - last) < 0.09f);
    last = now;
  }
  // The ease is over the whole, and one that overshoots stays on the path
  const Cutscene eased = made(R"({"shots": [{"seconds": 2, "ease": "easeInQuad", "keys": [
      {"position": [0, 0, 0], "look": [0, 0, -1]}, {"position": [4, 0, 0], "look": [0, 0, -1]}]}]})");
  CHECK_NEAR(eased.shots[0].sample(1.0f, 60.0f).position.x, 1.0f, 1e-4f);
}

// The camera ---------------------------------------------------------------------------------------------------------

TEST_CASE(cutscene_shows_its_view_and_gives_the_camera_back) {
  gameCamera(engine);
  Engine *game = &engine;
  auto ended = std::make_shared<int>(0);
  steps.step(1, [game, ended] {
    CutsceneOptions options;
    options.onEnd = [ended](bool skipped) { *ended += skipped ? 100 : 1; };
    CHECK(game->cutscene().play(made(kStill), options));
    CHECK(game->cutscene().isPlaying());
    CHECK_NEAR(game->cutscene().length(), 1.0f, 1e-6f);
  });
  steps.step(30, [game, ended] {
    CHECK_NEAR(seen(*game).position, glm::vec3(5, 1, 0), 1e-4f);
    CHECK_NEAR(seen(*game).front, glm::vec3(-1, 0, 0), 1e-4f);
    CHECK_NEAR(seen(*game).fov, 40.0f, 1e-4f);
    CHECK_NEAR(game->cutscene().time(), 0.5f, 0.03f);
    CHECK_EQ(*ended, 0);
  });
  steps.until([ended] { return *ended == 1; }, "it ends by itself", 40,
              [game] { CHECK(!game->cutscene().isPlaying()); });
  steps.step(15, [game] { // half of the half second it takes to go back
    const glm::vec3 at = seen(*game).position;
    CHECK(at.x > 0.5f && at.x < 4.5f && at.z > 0.5f && at.z < 9.5f);
  });
  steps.step(25, [game, ended] {
    CHECK_NEAR(seen(*game).position, glm::vec3(0, 0, 10), 1e-5f);
    CHECK_NEAR(seen(*game).front, glm::vec3(0, 0, -1), 1e-5f);
    CHECK_NEAR(seen(*game).fov, 60.0f, 1e-5f);
    CHECK_EQ(*ended, 1);
  });
}

TEST_CASE(cutscene_cuts_and_blends_between_shots) {
  gameCamera(engine);
  Engine *game = &engine;
  steps.step(1, [game] {
    game->cutscene().play(made(R"({"blendOut": 0, "shots": [
        {"at": 0.5, "seconds": 0.5, "position": [0, 0, 20], "look": [0, 0, 0], "blend": 0.5},
        {"at": 1, "seconds": 0.5, "position": [20, 0, 0], "look": [0, 0, 0]},
        {"at": 1.5, "seconds": 1, "position": [0, 0, -20], "look": [0, 0, 0], "blend": 0.5}]})"));
  });
  steps.step(20, [game] { // the game's camera until the first
    CHECK_NEAR(seen(*game).position, glm::vec3(0, 0, 10), 1e-5f);
  });
  steps.step(26, [game] { // coming from it
    const float z = seen(*game).position.z;
    CHECK(z > 11.0f && z < 19.0f);
  });
  steps.step(18, [game] { CHECK_NEAR(seen(*game).position, glm::vec3(20, 0, 0), 1e-4f); });
  steps.step(42, [game] { // turning, level all the way
    CHECK_NEAR(glm::normalize(seen(*game).up), glm::vec3(0, 1, 0), 1e-4f);
    CHECK(std::abs(seen(*game).front.x) > 0.05f && std::abs(seen(*game).front.z) > 0.05f);
  });
  steps.step(25, [game] { CHECK_NEAR(seen(*game).position, glm::vec3(0, 0, -20), 1e-4f); });
  steps.step(28, [game] { // no blend out: at once
    CHECK(!game->cutscene().isPlaying());
    CHECK_NEAR(seen(*game).position, glm::vec3(0, 0, 10), 1e-5f);
  });
}

TEST_CASE(cutscene_shot_keeps_to_its_entities) {
  gameCamera(engine);
  Engine *game = &engine;
  auto boss = std::make_shared<GameEntity>(engine.create("Boss", Desc("box").at(10, 0, 0)));
  steps.step(1, [game, boss] {
    boss->setRotation(glm::vec3(0, 90, 0)); // it faces -X
    game->cutscene().play(made(R"({"shots": [{"seconds": 9, "around": "Boss", "target": "Boss",
                                              "position": [0, 1, -4], "look": [0, 1, 0]}]})"));
  });
  steps.step(3, [game, boss] { // in front of its face, at its head
    CHECK_NEAR(seen(*game).position, glm::vec3(6, 1, 0), 1e-3f);
    CHECK_NEAR(seen(*game).front, glm::vec3(1, 0, 0), 1e-3f);
    boss->setPosition(glm::vec3(0, 5, 0));
  });
  steps.step(2, [game, boss] {
    CHECK_NEAR(seen(*game).position, glm::vec3(-4, 6, 0), 1e-3f);
    boss->destroy();
  });
  steps.step(3, [game] { // gone: it goes on where it was
    CHECK_NEAR(seen(*game).position, glm::vec3(-4, 6, 0), 1e-3f);
    // One that never was: what was seen stays
    game->cutscene().play(made(R"({"shots": [{"position": [9, 9, 9], "target": "Nobody"}]})"));
  });
  steps.step(3, [game] {
    CHECK(game->cutscene().isPlaying());
    CHECK_NEAR(seen(*game).position, glm::vec3(-4, 6, 0), 1e-3f);
  });
}

// What it looks at unless a view says another, going over from one to the next, and back to the game's at the end
TEST_CASE(cutscene_focus_goes_from_one_to_another) {
  gameCamera(engine);
  Engine *game = &engine;
  auto near = std::make_shared<GameEntity>(engine.create("Near", Desc("").at(0, 0, -4)));
  engine.create("Far", Desc("box").at(3, 0, -20)); // to the side: how far ahead is what counts
  steps.step(1, [game] {
    CHECK(game->cutscene().play(made(R"({"blendOut": 0.5, "shots": [{"seconds": 2, "ease": "linear", "keys": [
        {"position": [0, 0, 0], "look": [0, 0, -9], "blur": 1, "focus": "Near"},
        {"position": [0, 0, 0], "look": [0, 0, -9], "blur": 0.5, "focus": "Far"}]},
      {"seconds": 1, "position": [0, 0, 0], "look": [0, 0, -9], "blur": 0.5},
      {"seconds": 1, "position": [0, 0, 0], "look": [0, 0, -9], "blur": 0.5, "focus": 3},
      {"seconds": 1, "position": [0, 0, 0], "look": [0, 0, -9], "blur": 0.5, "focus": "Nobody"}]})")));
  });
  steps.step(2, [game] {
    CHECK_NEAR(seen(*game).focus.distance, 4.0f, 0.6f);
    CHECK_NEAR(seen(*game).focus.blur, 1.0f, 0.03f);
  });
  steps.step(58, [game, near] { // half way
    CHECK_NEAR(seen(*game).focus.distance, 12.0f, 0.6f);
    CHECK_NEAR(seen(*game).focus.blur, 0.75f, 0.03f);
    near->setPosition(glm::vec3(0, 0, -8)); // it follows them
  });
  steps.step(2, [game] { CHECK_NEAR(seen(*game).focus.distance, 14.2f, 0.6f); });
  steps.step(88, [game] { CHECK_NEAR(seen(*game).focus.distance, 9.0f, 1e-3f); });
  steps.step(60, [game] { CHECK_NEAR(seen(*game).focus.distance, 3.0f, 1e-3f); });
  steps.step(60, [game] { CHECK_NEAR(seen(*game).focus.distance, 9.0f, 1e-3f); }); // not there: what it looks at
  steps.until([game] { return !game->cutscene().isPlaying(); }, "its end", 60);
  steps.step(15, [game] {
    const CameraFocus focus = seen(*game).focus;
    CHECK(focus.blur > 0.05f && focus.blur < 0.45f);
    CHECK_NEAR(focus.distance, 9.0f, 1e-3f); // the game's is all sharp: nothing to go to
    CHECK_NEAR(game->activeCamera()->focus.blur, 0.0f, 1e-6f);
  });
  steps.step(30, [game] { CHECK_NEAR(seen(*game).focus.blur, 0.0f, 1e-6f); });
}

// The game's own camera goes on under it: what follows an entity, and what a script sets meanwhile
TEST_CASE(cutscene_leaves_the_games_camera_to_the_game) {
  gameCamera(engine);
  Engine *game = &engine;
  auto player = std::make_shared<GameEntity>(engine.create("Player", Desc("box")));
  steps.step(1, [game, player] {
    CameraRig rig;
    rig.offset = glm::vec3(0, 2, 6);
    rig.positionSmoothing = rig.rotationSmoothing = 0.0f;
    game->camera().follow(*player, rig);
    game->cutscene().play(
        made(R"({"blendOut": 0, "shots": [{"seconds": 0.5, "position": [50, 0, 0], "look": [0, 0, 0]}]})"));
  });
  steps.step(10, [game, player] {
    CHECK_NEAR(seen(*game).position, glm::vec3(50, 0, 0), 1e-4f);
    CHECK_NEAR(game->camera().position(), glm::vec3(0, 2, 6), 1e-3f); // what the game asks about is its own
    player->setPosition(glm::vec3(3, 0, 0));
    game->camera().setFov(75.0f);
  });
  steps.step(2, [game] { CHECK_NEAR(seen(*game).position, glm::vec3(50, 0, 0), 1e-4f); });
  steps.step(25, [game] {
    CHECK_NEAR(seen(*game).position, glm::vec3(3, 2, 6), 1e-3f);
    CHECK_NEAR(seen(*game).fov, 75.0f, 1e-5f);
    game->camera().stopFollow();
    game->cutscene().play(made(kStill));
  });
  steps.step(3, [game] { game->camera().lookAt(glm::vec3(0, 0, 30), glm::vec3(0)); });
  steps.step(1, [game] {
    CHECK_NEAR(seen(*game).position, glm::vec3(5, 1, 0), 1e-4f);
    game->cutscene().stop();
  });
  steps.step(2, [game] { CHECK_NEAR(seen(*game).position, glm::vec3(0, 0, 30), 1e-4f); });
}

TEST_CASE(cutscene_is_not_saved_with_the_scenes_camera) {
  const std::string dir = testing::tempDir("cutscene_save");
  gameCamera(engine);
  Engine *game = &engine;
  const auto same = [game, dir] {
    CHECK(testing::saveWholeScene(*game, dir + "/scene.json"));
    std::ifstream file(dir + "/scene.json");
    const json scene = json::parse(file);
    int cameras = 0;
    for (const json &entity : scene["entities"])
      if (entity["components"].contains("Camera")) {
        const json &camera = entity["components"]["Camera"];
        CHECK_NEAR(camera["position"][2].get<float>(), 10.0f, 1e-4f);
        CHECK_NEAR(camera["fov"].get<float>(), 60.0f, 1e-4f);
        ++cameras;
      }
    CHECK_EQ(cameras, 1);
  };
  steps.step(1, [game] { game->cutscene().play(made(kStill)); });
  steps.step(10, [game, same] {
    CHECK_NEAR(seen(*game).position, glm::vec3(5, 1, 0), 1e-4f);
    same();
  });
  steps.until([game] { return !game->cutscene().isPlaying(); }, "it ends", 80);
  steps.step(10, [game, same] { // on its way back
    CHECK(seen(*game).position.x > 0.5f);
    same();
  });
}

// A shot of another place does not take the ground from under the player, and nothing of it is left once it stops
TEST_CASE(cutscene_leaves_streaming_where_the_game_is) {
  gameCamera(engine);
  Engine *game = &engine;
  steps.step(1, [game] { game->cutscene().play(made(kStill)); });
  steps.step(5, [game] {
    glm::vec3 center(0.0f);
    CHECK(game->getSystemManager().getSystem<StreamingSystem>().focusPosition(center));
    CHECK_NEAR(center, glm::vec3(0, 0, 10), 1e-4f);
    CHECK_NEAR(seen(*game).position, glm::vec3(5, 1, 0), 1e-4f);
    game->cutscene().stop();
    CHECK_NEAR(seen(*game).position, glm::vec3(0, 0, 10), 1e-4f); // at once
  });
}

TEST_CASE(cutscene_view_is_in_the_world_whatever_the_camera) {
  gameCamera(engine);
  Engine *game = &engine;
  const Entity first = engine.getSystemManager().getSystem<CameraSystem>().getActiveCamera();
  auto lost = std::make_shared<GameEntity>(engine.create("Lost", Desc("box").at(0, 1, 0)));
  steps.step(1, [game, first] { // a camera placed from its entity
    game->entity(first).setPosition(glm::vec3(100, 0, 0));
    game->activeCamera()->isRelative = true;
    game->cutscene().play(made(R"({"blendOut": 0.5, "shots": [
        {"seconds": 1, "position": [5, 1, 0], "look": [0, 1, 0]},
        {"seconds": 1, "position": [5, 1, 0], "target": "Lost"}]})"));
  });
  steps.step(10, [game] {
    const CameraSystem &cameras = game->getSystemManager().getSystem<CameraSystem>();
    const glm::mat4 placed = glm::inverse(cameras.getViewMatrix(*cameras.viewCamera()));
    CHECK_NEAR(glm::vec3(placed[3]), glm::vec3(5, 1, 0), 1e-3f);
  });
  steps.step(60, [lost] { lost->setPosition(glm::vec3(std::numeric_limits<float>::quiet_NaN())); });
  steps.step(3, [game, lost] { // nowhere to look at: as it was
    CHECK_NEAR(seen(*game).position, glm::vec3(5, 1, 0), 1e-4f);
    CHECK_NEAR(seen(*game).front, glm::vec3(-1, 0, 0), 1e-3f);
    lost->setPosition(glm::vec3(5, 1, -9));
  });
  steps.step(3, [game, first] {
    CHECK_NEAR(seen(*game).front, glm::vec3(0, 0, -1), 1e-3f);
    game->entity(first).destroy(); // nothing to see the world with
  });
  steps.step(120, [game] { CHECK(!game->cutscene().isPlaying()); });
}

// The timeline -------------------------------------------------------------------------------------------------------

namespace {
struct Heard {
  std::vector<std::string> lines;
  std::string all() const {
    std::string text;
    for (const std::string &line : lines)
      text += (text.empty() ? "" : " ") + line;
    return text;
  }
};
CutsceneOptions hearing(const std::shared_ptr<Heard> &heard) {
  CutsceneOptions options;
  options.onEvent = [heard](const std::string &name, const json &with, bool skipped) {
    heard->lines.push_back(name + (with.is_null() ? "" : with.dump()) + (skipped ? "!" : ""));
  };
  options.onEnd = [heard](bool skipped) { heard->lines.push_back(skipped ? "END!" : "END"); };
  return options;
}

const char *kDoor = R"({"length": 3, "events": [
    {"at": 0.2, "type": "call", "name": "first", "with": 7},
    {"at": 0.5, "type": "move", "entity": "Door", "position": [0, 4, 0], "rotation": [0, 90, 0], "seconds": 1},
    {"at": 1, "type": "effect", "name": "dark", "saturation": 0.2, "vignetteColor": [1, 0, 0]},
    {"at": 2, "type": "call", "name": "second"},
    {"at": 2.2, "type": "call", "name": "seenOnly", "whenSkipped": false},
    {"at": 2.5, "type": "move", "entity": "Door", "position": [0, 6, 0]}]})";
} // namespace

TEST_CASE(cutscene_events_happen_in_their_time) {
  Engine *game = &engine;
  auto heard = std::make_shared<Heard>();
  auto door = std::make_shared<GameEntity>(engine.create("Door", Desc("box")));
  steps.step(1, [game, heard] { game->cutscene().play(made(kDoor), hearing(heard)); });
  steps.step(20, [heard] { CHECK_EQ(heard->all(), std::string("first7")); });
  steps.step(40, [door] { // a second in
    CHECK_NEAR(door->position().y, 2.0f, 0.2f);
    CHECK_NEAR(door->rotation().y, 45.0f, 4.0f);
  });
  steps.step(10, [game] { CHECK_NEAR(game->graphics().screenEffect("cutscene:dark").saturation, 0.2f, 1e-5f); });
  steps.step(86, [door, heard] {
    CHECK_NEAR(door->position().y, 6.0f, 1e-4f);
    CHECK_EQ(heard->all(), std::string("first7 second seenOnly"));
  });
  steps.step(35, [game, heard] {
    CHECK_EQ(heard->all(), std::string("first7 second seenOnly END"));
    CHECK_NEAR(game->graphics().screenEffect("cutscene:dark").saturation, 1.0f, 1e-5f);
  });
}

TEST_CASE(cutscene_skipped_leaves_everything_as_at_its_end) {
  Engine *game = &engine;
  auto heard = std::make_shared<Heard>();
  auto door = std::make_shared<GameEntity>(engine.create("Door", Desc("box")));
  steps.step(1, [game, heard] { game->cutscene().play(made(kDoor), hearing(heard)); });
  steps.step(50, [game, door, heard] { // the first move under way
    game->cutscene().skip();
    CHECK(!game->cutscene().isPlaying());
    CHECK_NEAR(door->position().y, 6.0f, 1e-5f);
    CHECK_NEAR(door->rotation().y, 90.0f, 1e-4f);
    CHECK_EQ(heard->all(), std::string("first7 second! END!"));
    CHECK_NEAR(game->graphics().screenEffect("cutscene:dark").saturation, 1.0f, 1e-5f);
    door->setPosition(glm::vec3(0));
    game->cutscene().skip(); // nothing plays
  });
  steps.step(10, [door, heard] { // no tween of it is left
    CHECK_NEAR(door->position().y, 0.0f, 1e-5f);
    CHECK_EQ(heard->lines.size(), size_t{3});
  });
}

TEST_CASE(cutscene_animations_play_and_are_skipped_to_their_last_pose) {
  const std::string model = "models/tentacle/tentacle.glb"; // clips of two seconds: Sway and Twist
  Engine *game = &engine;
  auto body = std::make_shared<GameEntity>(engine.create("Boss", Desc("box")));
  auto arm = std::make_shared<GameEntity>(engine.create("Arm", Desc(model)));
  arm->setParent(*body); // the animated model is a child
  const std::string clips = R"({"length": 5, "events": [
      {"type": "animation", "entity": "Boss", "clip": "Sway"},
      {"at": 1, "type": "animation", "entity": "Boss", "clip": "Sway", "loop": false},
      {"at": 3, "type": "animation", "entity": "Boss", "clip": "Twist", "loop": false}]})";
  steps.step(1, [game, clips] { game->cutscene().play(made(clips)); });
  steps.step(20, [game, arm] {
    const Animator *animator = game->tryGet<Animator>(arm->id());
    CHECK(animator && animator->clip == "Sway" && animator->loop && animator->time > 0.1f);
    game->cutscene().skip();
  });
  steps.step(3, [game, arm, clips] {
    const Animator *animator = game->tryGet<Animator>(arm->id());
    CHECK_EQ(animator->clip, std::string("Twist"));
    CHECK_NEAR(animator->time, 2.0f, 0.05f);
    CHECK(!animator->playing);
    game->cutscene().play(made(clips));
  });
  steps.step(200, [game, arm] { // in the last clip already: to its end too
    CHECK_EQ(game->tryGet<Animator>(arm->id())->clip, std::string("Twist"));
    game->cutscene().skip();
  });
  steps.step(2, [game, arm] { CHECK_NEAR(game->tryGet<Animator>(arm->id())->time, 2.0f, 0.05f); });
}

TEST_CASE(cutscene_waits_for_a_pause_and_slows_with_the_game) {
  gameCamera(engine);
  Engine *game = &engine;
  auto at = std::make_shared<float>(0.0f);
  steps.step(1, [game] { game->cutscene().play(made(kStill)); });
  steps.step(10, [game, at] {
    game->time().setPaused(true);
    *at = game->cutscene().time();
  });
  steps.step(20, [game, at] {
    CHECK_NEAR(game->cutscene().time(), *at, 1e-6f);
    CHECK_NEAR(seen(*game).position, glm::vec3(5, 1, 0), 1e-4f); // still shown
    game->time().setPaused(false);
    game->time().setScale(0.5f);
  });
  steps.step(20, [game, at] { CHECK_NEAR(game->cutscene().time() - *at, 1.0f / 6.0f, 0.02f); });
}

// Input and the UI
// -----------------------------------------------------------------------------------------------------

TEST_CASE(cutscene_keeps_the_input_and_gives_it_back_without_a_press) {
  Engine *game = &engine;
  engine.input().bindAction("go", {InputBinding::keyboard(SDL_SCANCODE_W)});
  auto presses = std::make_shared<int>(0);
  steps.step(1, [game] { game->cutscene().play(made(kStill)); });
  steps.step(2, [game] { game->input().simulateKey("W", true); });
  for (int i = 0; i < 40; ++i)
    steps.step(1, [game] {
      CHECK(!game->input().isKeyDown("W") && !game->input().wasKeyPressed("W"));
      CHECK(!game->input().isActionDown("go") && !game->input().wasActionPressed("go"));
      CHECK(!game->input().wasActionReleased("go"));
    });
  steps.until([game] { return !game->cutscene().isPlaying(); }, "it ends", 60);
  for (int i = 0; i < 5; ++i)
    steps.step(
        1, [game, presses] { *presses += game->input().wasActionPressed("go") || game->input().wasKeyPressed("W"); });
  steps.step(0, [game, presses] {
    CHECK_EQ(*presses, 0);
    CHECK(game->input().isActionDown("go")); // the player holds it: they walk
    game->input().simulateKey("W", false);
  });
  steps.step(2, [game] { // left on when it says so
    game->cutscene().play(made(R"({"blockInput": false, "length": 1, "events": [{"type": "shake"}]})"));
    game->input().simulateKey("W", true);
  });
  steps.step(1, [game] { CHECK(game->input().wasActionPressed("go")); });
}

TEST_CASE(cutscene_is_skipped_by_the_player) {
  Engine *game = &engine;
  engine.input().bindAction("jump", {InputBinding::keyboard(SDL_SCANCODE_SPACE)});
  engine.input().bindAction("leave", {InputBinding::keyboard(SDL_SCANCODE_X)});
  const std::string scene = R"({"length": 5, "events": [{"type": "shake"}])";
  const auto tap = [game](const char *key) {
    game->input().simulateKey(key, true);
    game->input().simulateKey(key, false);
  };
  steps.step(1, [game, scene, tap] {
    game->cutscene().play(made(scene + "}"));
    tap("Space");
  });
  steps.step(3, [game] { CHECK(game->cutscene().isPlaying()); }); // too soon to mean it
  steps.step(40, [tap] { tap("A"); });
  steps.step(2, [game, tap] {
    CHECK(game->cutscene().isPlaying());
    tap("Space");
  });
  for (int i = 0; i < 4; ++i)
    steps.step(1, [game] { CHECK(!game->input().wasActionPressed("jump")); }); // the press was the cutscene's
  steps.step(0, [game, scene] {
    CHECK(!game->cutscene().isPlaying());
    game->cutscene().play(made(scene + "}"));
  });
  steps.step(40, [game] { game->input().simulateGamepad("south", 1.0f); });
  steps.step(2, [game, scene] {
    game->input().simulateGamepad("south", 0.0f);
    CHECK(!game->cutscene().isPlaying());
    game->cutscene().play(made(scene + R"(, "skipAction": "leave"})"));
  });
  steps.step(40, [tap] { tap("Space"); });
  steps.step(2, [game] {
    CHECK(game->cutscene().isPlaying());
    game->input().simulateKey("X", true);
  });
  steps.step(2, [game, scene] {
    game->input().simulateKey("X", false);
    CHECK(!game->cutscene().isPlaying());
    game->cutscene().play(made(scene + R"(, "skippable": false})"));
  });
  steps.step(40, [tap] { tap("Space"); });
  steps.step(2, [game] {
    CHECK(game->cutscene().isPlaying());
    game->cutscene().skip(); // the game itself still may
    CHECK(!game->cutscene().isPlaying());
  });
}

TEST_CASE(cutscene_hides_the_games_documents_but_not_a_menu) {
  const std::string dir = testing::tempDir("cutscene_ui");
  std::ofstream(dir + "/hud.rml") << "<rml><head><style>body { width: 100%; height: 100%; background-color: #ff0000; }"
                                     "</style></head><body></body></rml>";
  Engine *game = &engine;
  const std::string scene = R"({"length": 9, "events": [{"type": "shake", "degrees": 0}])";
  auto &menus = engine.getSystemManager().getSystem<MenuSystem>();
  PauseMenuOptions options;
  options.document = "../tests/fixtures/ui/pause_menu.rml";
  menus.pauseMenu().configure(options);
  const auto look = [game, dir, &steps](bool red) {
    steps.step(0, [game, dir] { game->captureScreenshot(dir + "/shot.bmp", 0.0f, false); });
    steps.step(2, [dir, red] {
      const glm::vec3 corner = readPicture(dir + "/shot.bmp").at(0.98f, 0.98f);
      CHECK_EQ(corner.r > 100.0f && corner.g < 60.0f, red);
    });
  };
  steps.step(1, [game, dir] {
    game->graphics().setSkyColor(glm::vec3(0.0f));
    CHECK(game->ui().load(dir + "/hud.rml"));
  });
  steps.step(2, [] {});
  look(true);
  steps.step(0, [game, scene] { game->cutscene().play(made(scene + "}")); });
  steps.step(2, [] {});
  look(false);
  steps.step(40, [game] { game->input().simulateKey("Escape", true); });
  auto at = std::make_shared<float>(0.0f);
  steps.step(2, [game, &menus, at] {
    game->input().simulateKey("Escape", false);
    CHECK(menus.anyOpen());
    *at = game->cutscene().time();
  });
  look(true);
  steps.step(0, [game] { // the menu's, not a skip
    game->input().simulateGamepad("south", 1.0f);
    game->input().simulateKey("Space", true);
  });
  steps.step(2, [game, &menus, at] {
    game->input().simulateGamepad("south", 0.0f);
    game->input().simulateKey("Space", false);
    CHECK(game->cutscene().isPlaying());
    CHECK_NEAR(game->cutscene().time(), *at, 1e-5f);
    menus.closeAll();
  });
  steps.step(3, [] {});
  look(false);
  steps.step(0, [game, scene] {
    CHECK(game->cutscene().isPlaying());
    game->cutscene().play(made(scene + R"(, "hideUI": false})"));
  });
  steps.step(2, [] {});
  look(true);
}

// What ends it, and callbacks that play others
// -------------------------------------------------------------------------

TEST_CASE(cutscene_ends_with_its_scene_and_with_stop) {
  gameCamera(engine);
  Engine *game = &engine;
  auto heard = std::make_shared<Heard>();
  auto door = std::make_shared<GameEntity>(engine.create("Door", Desc("box")));
  steps.step(1, [game, heard] { game->cutscene().play(made(kDoor), hearing(heard)); });
  steps.step(70, [game, heard, door] {
    game->cutscene().stop();
    CHECK(!game->cutscene().isPlaying());
    CHECK_NEAR(game->graphics().screenEffect("cutscene:dark").saturation, 1.0f, 1e-5f);
    CHECK_EQ(heard->all(), std::string("first7"));
    CHECK(door->position().y > 1.0f && door->position().y < 3.9f); // where it was
    game->cutscene().play(made(kDoor), hearing(heard));
  });
  steps.step(2, [game] { game->editing().newScene(); });
  steps.step(2, [game, heard] {
    CHECK(!game->cutscene().isPlaying());
    CHECK(!game->getSystemManager().getSystem<InputSystem>().isGameInputBlocked());
    CHECK_EQ(heard->all(), std::string("first7"));
    game->editing().play();
  });
  steps.step(2, [game] {
    gameCamera(*game);
    game->cutscene().play(made(kStill));
  });
  steps.step(5, [game] {
    CHECK_NEAR(seen(*game).position, glm::vec3(5, 1, 0), 1e-4f);
    game->editing().stop();
  });
  steps.step(3, [game] {
    CHECK(!game->cutscene().isPlaying());
    CHECK(glm::length(seen(*game).position - glm::vec3(5, 1, 0)) > 0.1f);
  });
}

TEST_CASE(cutscene_callbacks_may_play_skip_and_stop) {
  Engine *game = &engine;
  auto heard = std::make_shared<Heard>();
  const std::string call = R"({"length": 1, "events": [{"at": 0.1, "type": "call", "name": "now"},
                                                       {"at": 0.5, "type": "call", "name": "later"}]})";
  steps.step(1, [game, heard, call] { // its end plays another
    CutsceneOptions options = hearing(heard);
    options.onEnd = [game, heard, call](bool) {
      heard->lines.push_back("next");
      CHECK(game->cutscene().play(made(call), hearing(heard)));
    };
    game->cutscene().play(made(call), options);
    game->cutscene().skip();
    CHECK_EQ(heard->all(), std::string("now! later! next"));
    CHECK(game->cutscene().isPlaying());
  });
  steps.step(80, [game, heard, call] {
    CHECK_EQ(heard->all(), std::string("now! later! next now later END"));
    heard->lines.clear();
    // Another over one that would play its own: the one asked for plays
    CutsceneOptions greedy = hearing(heard);
    greedy.onEnd = [game, heard, call](bool) { CHECK(!game->cutscene().play(made(call), hearing(heard))); };
    game->cutscene().play(made(call), greedy);
    CHECK(game->cutscene().play(made(kStill), hearing(heard)));
    CHECK_NEAR(game->cutscene().length(), 1.0f, 1e-6f);
    CHECK_EQ(heard->all(), std::string("now! later!"));
    game->cutscene().stop();
    // One that stops, and one that skips itself, from a call
    CutsceneOptions stopping = hearing(heard);
    stopping.onEvent = [game](const std::string &, const json &, bool) { game->cutscene().stop(); };
    heard->lines.clear();
    game->cutscene().play(made(call), stopping);
  });
  steps.step(20, [game, heard, call] {
    CHECK(!game->cutscene().isPlaying());
    CHECK(heard->lines.empty());
    CutsceneOptions skipping = hearing(heard);
    skipping.onEvent = [game, heard](const std::string &name, const json &, bool skipped) {
      heard->lines.push_back(name + (skipped ? "!" : ""));
      game->cutscene().skip();
    };
    game->cutscene().play(made(call), skipping);
  });
  steps.step(20, [game, heard] {
    CHECK(!game->cutscene().isPlaying());
    CHECK_EQ(heard->all(), std::string("now later! END!"));
  });
}

TEST_CASE(cutscene_calls_may_stop_a_skip_and_not_the_one_that_follows) {
  Engine *game = &engine;
  auto heard = std::make_shared<Heard>();
  auto door = std::make_shared<GameEntity>(engine.create("Door", Desc("box")));
  CutsceneOptions stopping = hearing(heard);
  stopping.onEvent = [game, heard](const std::string &name, const json &, bool) {
    heard->lines.push_back(name);
    game->cutscene().stop();
  };
  steps.step(1, [game, heard, door, stopping] {
    CHECK(game->cutscene().play(made(kDoor), stopping));
    game->cutscene().skip();
    CHECK(!game->cutscene().isPlaying());
    CHECK_EQ(heard->all(), std::string("first")); // and nothing after it, its end neither
    CHECK_NEAR(door->position().y, 0.0f, 1e-5f);
    heard->lines.clear();
    // Stopped or skipped by a call of the one before it, the new one plays
    game->cutscene().play(made(kDoor), stopping);
    CHECK(game->cutscene().play(made(kStill), hearing(heard)));
    CHECK(game->cutscene().isPlaying());
    CHECK_EQ(heard->all(), std::string("first"));
    CutsceneOptions skipping = hearing(heard);
    skipping.onEvent = [game](const std::string &, const json &, bool) { game->cutscene().skip(); };
    game->cutscene().play(made(kDoor), skipping);
    CHECK(game->cutscene().play(made(kStill), hearing(heard)));
    CHECK_NEAR(game->cutscene().length(), 1.0f, 1e-6f);
  });
  steps.step(10, [game] { CHECK_NEAR(seen(*game).position, glm::vec3(5, 1, 0), 1e-4f); });
}

TEST_CASE(cutscene_made_in_code_is_put_in_order) {
  Engine *game = &engine;
  auto heard = std::make_shared<Heard>();
  Cutscene scene;
  for (const float at : {0.4f, 0.1f}) {
    Cutscene::Event event;
    event.at = at;
    event.name = at > 0.2f ? "late" : "early";
    scene.events.push_back(event);
  }
  Cutscene::Shot shot;
  shot.at = 0.2f;
  shot.seconds = 0.4f;
  shot.keys = {{glm::vec3(1, 0, 0), glm::vec3(0), 0.0f, 0.0f}, {glm::vec3(2, 0, 0), glm::vec3(0), 0.0f, 0.4f}};
  scene.shots.push_back(shot);
  steps.step(1, [game, heard, scene] {
    CHECK(game->cutscene().play(scene, hearing(heard)));
    CHECK_NEAR(game->cutscene().length(), 0.6f, 1e-5f);
    // What cannot play is refused, and leaves the one that plays alone
    Cutscene bad = scene;
    bad.shots[0].keys[1].time = 0.0f;
    CHECK(!game->cutscene().play(bad));
    bad = scene;
    bad.shots[0].keys[0].position.x = std::numeric_limits<float>::quiet_NaN();
    CHECK(!game->cutscene().play(bad));
    bad = scene;
    bad.events[0].at = std::numeric_limits<float>::infinity();
    CHECK(!game->cutscene().play(bad));
    bad = scene;
    bad.length = 0.3f;
    CHECK(!game->cutscene().play(bad));
    CHECK(game->cutscene().isPlaying());
  });
  steps.step(60, [heard] { CHECK_EQ(heard->all(), std::string("early late END")); });
}

TEST_CASE(cutscene_moves_are_over_when_it_ends_and_when_it_calls) {
  Engine *game = &engine;
  auto door = std::make_shared<GameEntity>(engine.create("Door", Desc("box")));
  auto heights = std::make_shared<std::vector<float>>();
  CutsceneOptions options;
  options.onEvent = [door, heights](const std::string &, const json &, bool) {
    heights->push_back(door->position().y);
  };
  options.onEnd = [door, heights](bool) { heights->push_back(door->position().y); };
  steps.step(1, [game, options] {
    game->cutscene().play(made(R"({"events": [{"at": 0.11, "type": "move", "entity": "Door", "position": [0, 3, 0]},
        {"at": 0.11, "type": "call", "name": "there"},
        {"at": 0.123, "type": "move", "entity": "Door", "position": [0, 5, 0], "seconds": 0.2}]})"),
                          options);
  });
  steps.step(40, [heights] {
    CHECK_EQ(heights->size(), size_t{2});
    if (heights->size() == 2) {
      CHECK_NEAR((*heights)[0], 3.0f, 1e-5f);
      CHECK_NEAR((*heights)[1], 5.0f, 1e-5f);
    }
  });
}

TEST_CASE(cutscene_finds_an_entity_that_comes_later) {
  Engine *game = &engine;
  steps.step(1, [game] {
    game->cutscene().play(made(R"({"shots": [{"seconds": 9, "position": [0, 0, 5], "target": "Late"}],
                                   "events": [{"type": "move", "entity": "Late", "position": [0, 0, 0]}]})"));
  });
  steps.step(5, [game] { game->create("Late", Desc("box").at(5, 0, 5)); });
  steps.step(2, [game] { CHECK_NEAR(seen(*game).front, glm::vec3(1, 0, 0), 1e-4f); });
}

TEST_CASE(cutscene_names_that_answer_to_nothing_do_no_harm) {
  Engine *game = &engine;
  engine.create("Box", Desc("box"));
  auto heard = std::make_shared<Heard>();
  steps.step(1, [game, heard] {
    CHECK(game->cutscene().play(made(R"({"length": 0.3, "events": [
        {"type": "animation", "entity": "Box", "clip": "Roar"}, {"type": "animation", "entity": "Nobody", "clip": "Roar"},
        {"type": "trigger", "entity": "Box", "name": "roar"}, {"type": "sound", "path": "sounds/none.wav"},
        {"type": "move", "entity": "Nobody", "position": [0, 0, 0]}, {"type": "call", "name": "fn", "entity": "Box"},
        {"type": "call", "name": "fn", "entity": "Nobody"}]})"),
                                hearing(heard)));
  });
  steps.step(30, [heard] { CHECK_EQ(heard->all(), std::string("END")); });
  steps.step(1, [game] { // no camera to show it with
    game->entity(game->getSystemManager().getSystem<CameraSystem>().getActiveCamera()).destroy();
    game->cutscene().play(made(kStill));
  });
  steps.step(100, [game] { CHECK(!game->cutscene().isPlaying()); });
}

TEST_CASE(cutscene_is_read_from_a_file) {
  const std::string dir = testing::tempDir("cutscene_file");
  std::ofstream(dir + "/still.json") << kStill;
  std::ofstream(dir + "/broken.json") << "{ \"shots\": [";
  std::ofstream(dir + "/wrong.json") << R"({"shots": [{}]})";
  CHECK(!engine.cutscene().play(dir + "/broken.json"));
  CHECK(!engine.cutscene().play(dir + "/wrong.json"));
  CHECK(engine.cutscene().play(dir + "/still.json"));
  CHECK(engine.cutscene().play("cutscenes/guardian.json")); // the example's
}
