// The editor's Cutscene window (editor/cutsceneWindow.h): what is dragged on its timeline, undo, its files, the preview
// of the cutscene in the scene that stands still (engine/cutscenePreview.h), and the views taken and dragged there

#include "components/camera.h"
#include "components/parent.h"
#include "components/transform.h"
#include "describe.h"
#include "editor/editorUISystem.h"
#include "editorMouse.h"
#include "editorWidgets.h"
#include "engine/cutscenePreview.h"
#include "engine/engine.h"
#include "foundation/jsonFile.h"
#include "frozenSteps.h"
#include "picture.h"
#include "systems/animation/animationSystem.h"
#include "systems/app/cameraSystem.h"
#include "systems/app/stateSystem.h"
#include "testing.h"
#include <SDL3/SDL.h>
#include <filesystem>
#include <memory>

using testing::mouse::mouseEvent;

namespace {
using In = CutsceneWindow::In;
using Selection = CutsceneWindow::Selection;

EditorUISystem &editorOf(Engine &engine) { return engine.getSystemManager().getSystem<EditorUISystem>(); }
CutsceneWindow &windowOf(Engine &engine) { return editorOf(engine).cutsceneWindow(); }
CutsceneDocument &documentOf(Engine &engine) { return windowOf(engine).document(); }
CameraSystem &cameras(Engine &engine) { return engine.getSystemManager().getSystem<CameraSystem>(); }

const char *const kScene = R"({"format": "keep-cutscene", "shots": [
  {"seconds": 2, "position": [0, 0, 10], "look": [0, 0, 0], "fov": 40},
  {"seconds": 2, "keys": [{"position": [4, 0, 10], "look": [4, 0, 0]}, {"position": [6, 0, 10], "look": [6, 0, 0]},
                          {"position": [8, 0, 10], "look": [8, 0, 0]}]}],
 "events": [{"at": 1, "type": "move", "entity": "Gate", "position": [0, 4, 0], "seconds": 1},
            {"at": 3, "type": "call", "name": "awake"}]})";

std::string openScene(Engine &engine, testing::Steps &steps, const char *name, const std::string &text = kScene) {
  const std::string path = testing::tempDir(name) + "/a.cutscene.json";
  CHECK(JsonFile::writeText(path, text));
  engine.setWindowSize(1600, 1000);
  engine.getSystemManager().getSystem<StateSystem>().setToggle(Toggle::ShowUI, true);
  steps.step(2, [&engine, path] { editorOf(engine).openCutscene(path); });
  steps.step(6, [&engine, path] {
    CHECK(windowOf(engine).shown());
    CHECK_EQ(documentOf(engine).asset(), path);
  });
  return path;
}

// As ImGui reads it: by the key, not by where it is on the keyboard
void pressDelete(bool down) {
  SDL_Event event{};
  event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
  event.key.windowID = testing::ui::windowId();
  event.key.scancode = SDL_SCANCODE_DELETE;
  event.key.key = SDLK_DELETE;
  event.key.down = down;
  SDL_PushEvent(&event);
}

// Freezes the game for editing, runs the steps and lets it go again
void whileEditing(Engine &engine, testing::Steps &steps, const std::shared_ptr<testing::FrozenSteps> &frozen) {
  frozen->step([&engine] { engine.editing().resume(); });
  steps.step(3, [&engine, frozen] {
    engine.editing().pause();
    testing::FrozenSteps::start(frozen);
  });
  steps.until([frozen] { return frozen->done(); }, "the steps of the frozen game", 900);
}

// A camera of the scene at (0, 0, 10) looking down -Z, with a lens of 60 degrees
void sceneCamera(Engine &engine) {
  engine.camera().lookAt(glm::vec3(0, 0, 10), glm::vec3(0));
  engine.camera().setFov(60.0f);
}
void fly(Engine &engine, const glm::vec3 &from, const glm::vec3 &to) {
  Camera *view = cameras(engine).movableView();
  CHECK(view != nullptr);
  if (view)
    view->lookAt(from, to);
}
Camera seen(Engine &engine) {
  const Camera *camera = cameras(engine).viewCamera();
  CHECK(camera != nullptr);
  return camera ? *camera : Camera();
}
// Where a point of the world is in the window
glm::vec2 onScreen(Engine &engine, const glm::vec3 &world) {
  const Camera view = seen(engine);
  const glm::vec4 clip =
      cameras(engine).getProjectionMatrix(view) * cameras(engine).getViewMatrix(view) * glm::vec4(world, 1.0f);
  const ImVec2 at = EditorView{editorOf(engine).gameViewRect()}.fromClip(clip);
  return {at.x, at.y};
}
// Its color in a picture of the window
glm::vec3 colorAt(Engine &engine, const Picture &picture, const glm::vec3 &world) {
  const glm::vec2 at = onScreen(engine, world) / glm::vec2(engine.windowSize());
  return picture.at(at.x, at.y);
}
bool isRed(const glm::vec3 &color) { return color.x > 90.0f && color.x > color.y * 2.0f; }
bool isGreen(const glm::vec3 &color) { return color.y > 90.0f && color.y > color.x * 2.0f; }
} // namespace

// --- The timeline ----------------------------------------------------------------------------------------------------

TEST_CASE(cutscene_window_drags_shots_and_events_input) {
  openScene(engine, steps, "cutscene_window");
  Engine *game = &engine;
  const Selection first{In::Shots, 0, 0}, second{In::Shots, 1, 0}, move{In::Events, 0, 0}, call{In::Events, 1, 0};
  const auto drag = [&](std::function<glm::vec2()> from, std::function<glm::vec2()> to) {
    auto at = std::make_shared<std::pair<glm::vec2, glm::vec2>>();
    steps.step(3, [=] {
      *at = {from(), to()};
      mouseEvent(at->first, SDL_EVENT_MOUSE_MOTION);
    });
    steps.step(3, [=] { mouseEvent(at->first, SDL_EVENT_MOUSE_BUTTON_DOWN); });
    steps.step(2, [=] { mouseEvent(glm::mix(at->first, at->second, 0.5f), SDL_EVENT_MOUSE_MOTION); });
    steps.step(2, [=] { mouseEvent(at->second, SDL_EVENT_MOUSE_MOTION); });
    steps.step(3, [=] { mouseEvent(at->second, SDL_EVENT_MOUSE_BUTTON_UP); });
  };
  const auto timeOf = [game](const Selection &what) {
    const Cutscene::Reading &read = documentOf(*game).reading();
    return (what.in == In::Shots ? read.shots : read.events)[static_cast<size_t>(what.index)];
  };
  const auto later = [game](std::function<glm::vec2()> from, float seconds) {
    return
        [=] { return from() + glm::vec2(windowOf(*game).rulerAt(seconds).x - windowOf(*game).rulerAt(0.0f).x, 0.0f); };
  };
  const auto on = [game](const Selection &what) { return [=] { return windowOf(*game).onScreen(what); }; };
  const auto end = [game](const Selection &what) { return [=] { return windowOf(*game).endOnScreen(what); }; };

  drag(on(call), later(on(call), 0.5f));
  steps.step(3, [=] {
    CHECK(documentOf(*game).selected() == call);
    CHECK_NEAR(timeOf(call).at, 3.5f, 1e-3f);
    CHECK(windowOf(*game).ownsKeys());
    CHECK_EQ(editorOf(*game).unsavedChanges(*game).size(), size_t(1));
    editorOf(*game).undoOrRedo(*game, false); // one step
  });
  steps.step(3, [=] {
    CHECK_NEAR(timeOf(call).at, 3.0f, 1e-3f);
    CHECK(!documentOf(*game).dirty());
    editorOf(*game).undoOrRedo(*game, true);
  });
  steps.step(3, [=] { CHECK_NEAR(timeOf(call).at, 3.5f, 1e-3f); });

  drag(end(first), later(end(first), 1.0f)); // the shot after it follows
  steps.step(3, [=] {
    CHECK_NEAR(timeOf(first).seconds, 3.0f, 1e-3f);
    CHECK_NEAR(timeOf(second).at, 3.0f, 1e-3f);
    CHECK_NEAR(timeOf(second).seconds, 2.0f, 1e-3f);
  });
  drag(end(move), later(end(move), 0.4f));
  steps.step(3, [=] {
    CHECK_NEAR(timeOf(move).at, 1.0f, 1e-3f);
    CHECK_NEAR(timeOf(move).seconds, 1.4f, 1e-3f);
  });
  // The mark of its middle view, in the shot
  const Selection middle{In::Shots, 1, 1};
  drag(on(middle), later(on(middle), -0.4f));
  steps.step(3, [=] {
    CHECK(documentOf(*game).selected() == middle);
    CHECK_NEAR(documentOf(*game).keyTime(1, 1), 0.6f, 1e-3f);
    CHECK_NEAR(timeOf(second).at, 3.0f, 1e-3f);
  });
  // The ruler: the playhead, and no edit
  drag([=] { return windowOf(*game).rulerAt(0.5f); }, [=] { return windowOf(*game).rulerAt(2.0f); });
  steps.step(3, [=] { CHECK_NEAR(windowOf(*game).playhead(), 2.0f, 0.051f); });

  // Delete takes what is selected, once; an undo while something is held lets go of it
  steps.step(3, [=] { mouseEvent(windowOf(*game).onScreen(call), SDL_EVENT_MOUSE_MOTION); });
  steps.step(3, [=] { mouseEvent(windowOf(*game).onScreen(call), SDL_EVENT_MOUSE_BUTTON_DOWN); });
  steps.step(3, [=] { mouseEvent(windowOf(*game).onScreen(call), SDL_EVENT_MOUSE_BUTTON_UP); });
  steps.step(3, [] { pressDelete(true); });
  steps.step(3, [] { pressDelete(false); });
  steps.step(3, [=] {
    CHECK_EQ(documentOf(*game).size(In::Events), 1);
    CHECK_EQ(documentOf(*game).typeOf(0), std::string("move"));
    mouseEvent(windowOf(*game).onScreen(move), SDL_EVENT_MOUSE_MOTION);
  });
  auto held = std::make_shared<glm::vec2>();
  steps.step(3, [=] {
    *held = windowOf(*game).onScreen(move);
    mouseEvent(*held, SDL_EVENT_MOUSE_BUTTON_DOWN);
  });
  steps.step(3, [=] { editorOf(*game).undoOrRedo(*game, false); });
  steps.step(3, [=] { mouseEvent(*held + glm::vec2(90, 0), SDL_EVENT_MOUSE_MOTION); });
  steps.step(3, [=] { mouseEvent(*held + glm::vec2(90, 0), SDL_EVENT_MOUSE_BUTTON_UP); });
  steps.step(3, [=] {
    CHECK_EQ(documentOf(*game).size(In::Events), 2);
    CHECK_NEAR(timeOf(move).at, 1.0f, 1e-3f);
  });
}

TEST_CASE(cutscene_window_makes_files_and_asks_before_leaving_edits) {
  const std::string folder = testing::tempDir("cutscene_window_new");
  const std::string first = CutsceneWindow::createFile(folder), second = CutsceneWindow::createFile(folder);
  CHECK_EQ(std::filesystem::path(first).filename().string(), std::string("New Cutscene.cutscene.json"));
  CHECK_EQ(std::filesystem::path(second).filename().string(), std::string("New Cutscene 2.cutscene.json"));
  using Kind = AssetBrowser::Kind;
  CHECK(AssetBrowser::classify(first) == Kind::Cutscene);
  CHECK(AssetBrowser::classify("cutscenes/guardian.json") == Kind::Cutscene);
  CHECK(AssetBrowser::classify("scenes/intro.cutscene.json") == Kind::Cutscene);
  CHECK(AssetBrowser::classify("scenes/cutscene.json") == Kind::Scene);
  Engine *game = &engine;
  engine.setWindowSize(1600, 1000);
  engine.getSystemManager().getSystem<StateSystem>().setToggle(Toggle::ShowUI, true);
  steps.step(2, [=] { editorOf(*game).openCutscene(first); });
  steps.step(4, [=] {
    CHECK(windowOf(*game).addShotFromView(*game));
    CHECK(documentOf(*game).dirty());
    editorOf(*game).openCutscene(second);
  });
  steps.step(4, [=] {
    CHECK_EQ(documentOf(*game).asset(), first);
    testing::widgets::press("Unsaved cutscene", {std::string("Don't save")});
  });
  steps.step(5, [=] {
    CHECK_EQ(documentOf(*game).asset(), second);
    CHECK(!documentOf(*game).dirty());
    CHECK(windowOf(*game).addShotFromView(*game));
    CHECK(windowOf(*game).addEvent(*game, "sound", 1.0f)); // of no file yet: it is saved all the same
    CHECK_EQ(documentOf(*game).reading().problems.size(), size_t(1));
    CHECK(editorOf(*game).saveChanges(*game));
    CHECK(!documentOf(*game).dirty());
    CutsceneDocument again;
    std::string error;
    CHECK(again.open(second, error));
    CHECK_EQ(again.size(In::Shots), 1);
    windowOf(*game).toggle();
    CHECK(!windowOf(*game).shown());
  });
}

// Another program's version is shown at once, unless there are edits here
TEST_CASE(cutscene_window_follows_its_file) {
  const std::string path = openScene(engine, steps, "cutscene_window_disk");
  Engine *game = &engine;
  const auto write = [path](const char *text, int seconds) {
    CHECK(JsonFile::writeText(path, text));
    const auto file = std::filesystem::u8path(path);
    std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::seconds(seconds));
  };
  auto edited = std::make_shared<std::string>();
  steps.step(1, [=] { write(R"({"shots": [{"position": [1, 2, 3]}]})", 5); });
  steps.until([game] { return documentOf(*game).size(In::Events) == 0; }, "the file read again", 240);
  steps.step(1, [=] {
    CHECK(documentOf(*game).addEvent("shake", 0.0f));
    *edited = documentOf(*game).json({}).dump();
    write(kScene, 10);
  });
  steps.realTime(1200); // two looks at the file
  steps.step(0, [=] {
    CHECK_EQ(documentOf(*game).json({}).dump(), *edited); // not over the edits
    CHECK(documentOf(*game).dirty());
  });
}

// --- The preview -----------------------------------------------------------------------------------------------------

// The scene as it is in the middle of the cutscene, only in the picture
TEST_CASE(cutscene_preview_shows_it_and_leaves_the_scene_alone) {
  sceneCamera(engine);
  GameEntity gate = engine.create("Gate", Desc("box").color(1, 0, 0));
  GameEntity knob = engine.create("Knob", Desc("box").at(0, 0, 0.6f).size(0.4f).color(0, 1, 0));
  knob.setParent(gate);
  GameEntity light = engine.create("Lamp", Desc("").at(0, 2, 30));
  engine.graphics().setAmbient(glm::vec3(1.0f), 1.0f);
  const std::string folder = testing::tempDir("cutscene_preview"), path = folder + "/a.bmp", other = folder + "/b.bmp";
  openScene(engine, steps, "cutscene_preview", R"({"shots": [
      {"seconds": 4, "position": [0, 2, 12], "look": [0, 2, 0], "fov": 40}],
    "events": [{"at": 1, "type": "move", "entity": "Gate", "position": [0, 4, 0], "seconds": 1},
               {"at": 2, "type": "effect", "name": "grey", "saturation": 0}]})");
  Engine *game = &engine;
  auto kept = std::make_shared<std::pair<Transform, Transform>>();
  auto steppedAt = std::make_shared<uint64_t>(0);
  const auto untouched = [=] {
    CHECK(game->get<Transform>(gate.id()).position == kept->first.position);
    CHECK(game->get<Transform>(knob.id()).position == kept->second.position);
    CHECK_EQ(game->editing().undoSequence(), *steppedAt);
  };
  const auto frozen = testing::FrozenSteps::make();
  frozen->step([=] {
    *kept = {game->get<Transform>(gate.id()), game->get<Transform>(knob.id())};
    *steppedAt = game->editing().undoSequence();
    windowOf(*game).seek(1.5f); // half way up
  });
  frozen->step([=] {
    CHECK(windowOf(*game).looksThrough());
    CHECK(game->editing().cutscenePreview().isShown());
    CHECK_NEAR(seen(*game).position, glm::vec3(0, 2, 12), 1e-4f);
    CHECK_NEAR(seen(*game).fov, 40.0f, 1e-4f);
    CHECK_NEAR(game->activeCamera()->position, glm::vec3(0, 0, 10), 1e-4f);
    untouched();
    game->captureScreenshot(path);
  });
  frozen->step([=] {
    const Picture picture = readPicture(path);
    CHECK(isRed(colorAt(*game, picture, glm::vec3(0.4f, 2.4f, 0.5f))));
    CHECK(isGreen(colorAt(*game, picture, glm::vec3(0, 2, 0.8f)))); // what hangs from it went along
    CHECK(!isRed(colorAt(*game, picture, glm::vec3(0.4f, 0.4f, 0.5f))));
    windowOf(*game).seek(3.0f);
  });
  frozen->step([=] {
    untouched();
    game->captureScreenshot(other);
  });
  frozen->step([=] {
    const glm::vec3 color = colorAt(*game, readPicture(other), glm::vec3(0.4f, 4.4f, 0.5f));
    CHECK(color.x > 20.0f); // the gate, up there, without its color
    CHECK_NEAR(color.x, color.y, 6.0f);
    windowOf(*game).showPreview(false, true);
  });
  frozen->step([=] {
    CHECK(!game->editing().cutscenePreview().isShown());
    CHECK_NEAR(seen(*game).position, glm::vec3(0, 0, 10), 1e-4f); // the editor's again
    game->captureScreenshot(path);
  });
  frozen->step([=] {
    const Picture picture = readPicture(path);
    CHECK(isRed(colorAt(*game, picture, glm::vec3(0.4f, 0.4f, 0.5f))));
    untouched();
  });
  whileEditing(engine, steps, frozen);
  (void)light;
}

// Edits of the scene, Play and what is destroyed while the preview has something moved
TEST_CASE(cutscene_preview_never_reaches_an_edit_or_the_game) {
  testing::resumesAfterStop() = false;
  sceneCamera(engine);
  engine.getEntityManager().setCreatingRuntime(false); // the scene's own: they are in its undo and Stop keeps them
  GameEntity gate = engine.create("Gate", Desc("box"));
  GameEntity knob = engine.create("Knob", Desc("box").at(0, 0, 1));
  knob.setParent(gate);
  engine.getEntityManager().setCreatingRuntime(true);
  const std::string path = openScene(engine, steps, "cutscene_preview_edits");
  Engine *game = &engine;
  auto dirty = std::make_shared<bool>(false);
  const auto home = [=] {
    const GameEntity now = game->find("Gate"), child = game->find("Knob");
    CHECK_NEAR(now.position(), glm::vec3(0), 1e-6f);
    CHECK_NEAR(child.position(), glm::vec3(0, 0, 1), 1e-6f);
  };
  const auto frozen = testing::FrozenSteps::make();
  frozen->step([=] {
    *dirty = game->editing().isSceneDirty();
    windowOf(*game).seek(2.0f);
  });
  frozen->step([=] { game->editing().beginCheckpoint(); }); // a click on the editor
  frozen->step([=] { game->editing().endCheckpoint(); });
  frozen->step([=] {
    CHECK(game->editing().cutscenePreview().isShown());
    CHECK_EQ(game->editing().undoSequence(), uint64_t(0));
    CHECK_EQ(game->editing().isSceneDirty(), *dirty);
    home();
    game->editing().play();
  });
  frozen->step([=] {
    CHECK(game->editing().isTesting());
    CHECK(!game->editing().cutscenePreview().isShown());
    home();
    CHECK_NEAR(seen(*game).position, glm::vec3(0, 0, 10), 1e-4f);
    game->editing().stop();
  });
  frozen->step([=] {
    home();
    CHECK_EQ(game->editing().isSceneDirty(), *dirty);
    windowOf(*game).seek(2.0f);
  });
  frozen->step([=] {
    CHECK(game->editing().cutscenePreview().isShown());
    game->find("Gate").destroy();
  });
  frozen->step([=] { // it goes on without it, and so does the window
    CHECK(!game->find("Gate").valid());
    CHECK(windowOf(*game).previews());
  });
  whileEditing(engine, steps, frozen);
  (void)path;
}

// After Revert there is nothing of the edits to undo, and an undo selects what the edit was of
TEST_CASE(cutscene_window_undo_after_revert_and_of_a_delete) {
  openScene(engine, steps, "cutscene_window_revert");
  Engine *game = &engine;
  const std::string side = "##cutsceneSide";
  steps.step(1, [=] { documentOf(*game).select({In::Shots, 1, 1}); });
  steps.step(
      3, [=] { testing::widgets::press(side.c_str(), {static_cast<int>(In::Shots), 1, std::string("Remove view")}); });
  steps.step(4, [=] {
    CHECK_EQ(documentOf(*game).keyCount(1), 2);
    documentOf(*game).select({In::Shots, 0, 0});
  });
  steps.step(4, [=] { editorOf(*game).undoOrRedo(*game, false); });
  steps.step(3, [=] {
    CHECK_EQ(documentOf(*game).keyCount(1), 3);
    CHECK_EQ(documentOf(*game).selected().index, 1);
    CHECK_EQ(documentOf(*game).selected().key, 1);
    editorOf(*game).undoOrRedo(*game, true);
  });
  steps.step(3, [=] {
    CHECK(documentOf(*game).dirty());
    testing::widgets::press("Cutscene", {std::string("Revert")});
  });
  steps.step(4, [=] {
    CHECK(!documentOf(*game).dirty());
    CHECK_EQ(documentOf(*game).keyCount(1), 3);
    editorOf(*game).undoOrRedo(*game, false);
  });
  steps.step(3, [=] {
    CHECK(!documentOf(*game).dirty());
    CHECK_EQ(documentOf(*game).keyCount(1), 3);
  });
}

// Flying away goes on from what the cutscene's camera saw, with its lens, and the window no longer looks through it
TEST_CASE(cutscene_preview_is_left_by_flying) {
  sceneCamera(engine);
  openScene(engine, steps, "cutscene_preview_left");
  Engine *game = &engine;
  const auto frozen = testing::FrozenSteps::make();
  frozen->step([=] { windowOf(*game).seek(1.0f); });
  frozen->step([=] {
    CHECK_NEAR(seen(*game).fov, 40.0f, 1e-4f);
    Camera *view = cameras(*game).movableView();
    CHECK_NEAR(view->position, glm::vec3(0, 0, 10), 1e-4f);
    view->position.x += 3.0f;
  });
  frozen->step([=] {
    CHECK(windowOf(*game).previews());
    CHECK(!windowOf(*game).looksThrough());
    CHECK_NEAR(seen(*game).position, glm::vec3(3, 0, 10), 1e-4f);
    CHECK_NEAR(seen(*game).fov, 40.0f, 1e-4f);
    CHECK_NEAR(game->activeCamera()->position, glm::vec3(0, 0, 10), 1e-4f);
    windowOf(*game).seek(3.0f); // time goes by, and the editor stays where it flew
  });
  frozen->step([=] { windowOf(*game).showPreview(true, false); });
  frozen->step([=] { windowOf(*game).showPreview(false, true); });
  frozen->step([=] { CHECK_NEAR(seen(*game).fov, 60.0f, 1e-4f); }); // its own lens again
  whileEditing(engine, steps, frozen);
}

// A blend is shown as the game shows it, and Play goes to the end by itself
TEST_CASE(cutscene_preview_blends_and_plays) {
  sceneCamera(engine);
  openScene(engine, steps, "cutscene_preview_blend", R"({"shots": [
    {"seconds": 0.5, "position": [0, 0, 20], "look": [0, 0, 0]},
    {"seconds": 0.5, "blend": 0.4, "position": [10, 0, 20], "look": [10, 0, 0]}]})");
  Engine *game = &engine;
  const auto frozen = testing::FrozenSteps::make();
  frozen->step([=] { windowOf(*game).seek(0.7f); });
  frozen->step([=] {
    CHECK_NEAR(seen(*game).position, glm::vec3(5, 0, 20), 1e-3f); // half way
    windowOf(*game).seek(0.0f);
    windowOf(*game).play(*game);
  });
  for (int i = 0; i < 16; ++i)
    frozen->step([] { SDL_Delay(90); }); // by the clock, a tenth of a second a frame at most
  frozen->step([=] {
    CHECK_NEAR(windowOf(*game).playhead(), 1.0f, 1e-3f);
    CHECK_NEAR(seen(*game).position, glm::vec3(10, 0, 20), 1e-3f);
  });
  whileEditing(engine, steps, frozen);
}

// A character is in the pose its clip has then, and in its own again after
TEST_CASE(cutscene_preview_poses_the_characters) {
  sceneCamera(engine);
  const std::string model = "models/tentacle/tentacle.glb"; // clips of two seconds: Sway and Twist
  GameEntity body = engine.create("Boss", Desc(""));
  GameEntity arm = engine.create("Arm", Desc(model));
  arm.setParent(body);
  openScene(engine, steps, "cutscene_preview_pose", R"({"length": 4, "events": [
      {"at": 1, "type": "animation", "entity": "Boss", "clip": "Sway", "loop": false}]})");
  Engine *game = &engine;
  auto tip = std::make_shared<std::vector<glm::vec3>>();
  const auto note = [=] {
    const std::vector<glm::mat4> *nodes =
        game->getSystemManager().getSystem<AnimationSystem>().getNodeGlobals(arm.id());
    CHECK(nodes && !nodes->empty());
    float most = 0.0f; // the node farthest from the root: the tip
    glm::vec3 at(0.0f);
    if (nodes)
      for (const glm::mat4 &node : *nodes)
        if (const float far = glm::length(glm::vec3(node[3])); far > most) {
          most = far;
          at = glm::vec3(node[3]);
        }
    tip->push_back(at);
  };
  const auto frozen = testing::FrozenSteps::make();
  frozen->step([=] {
    note(); // as it stands
    windowOf(*game).seek(0.5f);
  });
  frozen->step([=] {
    note(); // before the clip begins
    windowOf(*game).seek(1.5f);
  });
  frozen->step([=] {
    note();
    windowOf(*game).showPreview(false, true);
  });
  frozen->step([=] { note(); });
  frozen->step([=] {
    CHECK_NEAR((*tip)[1], (*tip)[0], 1e-3f);
    CHECK(glm::distance((*tip)[2], (*tip)[0]) > 0.02f);
    CHECK_NEAR((*tip)[3], (*tip)[0], 1e-3f);
  });
  whileEditing(engine, steps, frozen);
}

// --- Views from the scene --------------------------------------------------------------------------------------------

TEST_CASE(cutscene_window_takes_views_from_the_scene) {
  sceneCamera(engine);
  engine.create("Boss", Desc("box").at(0, 1, 0).size(1, 2, 1));
  openScene(engine, steps, "cutscene_window_views", R"({"shots": []})");
  Engine *game = &engine;
  const auto frozen = testing::FrozenSteps::make();
  frozen->step([=] {
    fly(*game, glm::vec3(1, 2, 8), glm::vec3(1, 2, 0));
    testing::widgets::press("Cutscene", {std::string("+ Shot")});
  });
  frozen->step([=] {
    const CutsceneDocument::View view = documentOf(*game).key(0, 0);
    CHECK_NEAR(view.position, glm::vec3(1, 2, 8), 1e-3f);
    CHECK_NEAR(glm::normalize(view.look - view.position), glm::vec3(0, 0, -1), 1e-3f);
    CHECK_NEAR(view.fov, 60.0f, 0.05f);
    fly(*game, glm::vec3(-4, 2, 8), glm::vec3(-4, 2, 0));
    testing::widgets::press("##cutsceneSide", {static_cast<int>(In::Shots), 0, std::string("+ View from here")});
  });
  frozen->step([=] {
    CHECK_EQ(documentOf(*game).keyCount(0), 2);
    CHECK_NEAR(documentOf(*game).key(0, 1).position, glm::vec3(-4, 2, 8), 1e-3f);
    CHECK_EQ(documentOf(*game).selected().key, 1);
    editorOf(*game).undoOrRedo(*game, false);
  });
  frozen->step([=] {
    CHECK_EQ(documentOf(*game).keyCount(0), 1); // each is a step
    editorOf(*game).undoOrRedo(*game, false);
  });
  frozen->step([=] {
    CHECK_EQ(documentOf(*game).size(In::Shots), 0);
    editorOf(*game).undoOrRedo(*game, true);
  });
  // An entity to look at, from the list beside the field: its middle, wherever it is
  frozen->step([=] {
    documentOf(*game).select({In::Shots, 0, 0});
    // A list only stays open beside a field in sight
    if (ImGuiWindow *side = testing::widgets::window("##cutsceneSide"))
      ImGui::SetScrollY(side, side->ScrollMax.y);
  });
  frozen->step([=] {
    testing::widgets::press("##cutsceneSide",
                            {static_cast<int>(In::Shots), 0, std::string("target"), std::string("##choose")});
  });
  frozen->step([=] { testing::widgets::press("##Combo_", {std::string("Boss")}); });
  frozen->step([=] {
    CHECK_EQ(documentOf(*game).json({In::Shots, 0}).value("target", std::string()), std::string("Boss"));
    CHECK_NEAR(documentOf(*game).key(0, 0).look, glm::vec3(0), 1e-3f); // the box's middle is where it is
    CHECK_NEAR(documentOf(*game).key(0, 0).position, glm::vec3(1, 2, 8), 1e-3f);
    // From elsewhere: the point nearest to it that the view passes
    fly(*game, glm::vec3(0, 2, 6), glm::vec3(0, 2, 0));
    CHECK(windowOf(*game).setKeyFromView(*game));
    CHECK_NEAR(documentOf(*game).key(0, 0).position, glm::vec3(0, 2, 6), 1e-3f);
    CHECK_NEAR(documentOf(*game).key(0, 0).look, glm::vec3(0, 1, 0), 1e-3f);
    // One that is not in the scene: nothing is taken
    CHECK(documentOf(*game).setField({In::Shots, 0, 0}, "target", "Nobody"));
    CHECK(!windowOf(*game).setKeyFromView(*game));
  });
  whileEditing(engine, steps, frozen);
}

// What a view has in focus: chosen in the window, seen in the preview, and kept when the view is taken again
TEST_CASE(cutscene_window_sets_what_is_in_focus) {
  sceneCamera(engine);
  engine.create("Boss", Desc("box").at(0, 0, 4));
  openScene(engine, steps, "cutscene_window_focus",
            R"({"shots": [{"seconds": 2, "position": [0, 0, 10], "look": [0, 0, 0], "fov": 60, "blur": 0.5}]})");
  Engine *game = &engine;
  const auto frozen = testing::FrozenSteps::make();
  frozen->step([=] {
    documentOf(*game).select({In::Shots, 0, 0});
    windowOf(*game).seek(1.0f);
  });
  frozen->step([=] {
    CHECK_NEAR(seen(*game).focus.blur, 0.5f, 1e-4f);
    CHECK_NEAR(seen(*game).focus.distance, 10.0f, 1e-3f); // what it looks at
    CHECK_NEAR(game->activeCamera()->focus.blur, 0.0f, 1e-6f);
    // A list only opens from a field in sight
    if (ImGuiWindow *side = testing::widgets::window("##cutsceneSide"))
      ImGui::SetScrollY(side, side->ScrollMax.y * 0.7f);
  });
  frozen->step(
      [=] { testing::widgets::press("##cutsceneSide", {static_cast<int>(In::Shots), 0, std::string("In focus")}); });
  frozen->step([=] { testing::widgets::press("##Combo_", {std::string("entity"), std::string("Boss")}); });
  frozen->step([=] {
    CHECK_EQ(documentOf(*game).key(0, 0).focusOn, std::string("Boss"));
    CHECK_NEAR(seen(*game).focus.distance, 6.0f, 1e-3f);
    windowOf(*game).showPreview(false, true);
  });
  frozen->step([=] {
    CHECK_NEAR(seen(*game).focus.blur, 0.0f, 1e-6f); // the editor's own view is sharp
    fly(*game, glm::vec3(1, 0, 12), glm::vec3(1, 0, 0));
    CHECK(windowOf(*game).setKeyFromView(*game));
    CHECK(windowOf(*game).addKeyFromView(*game));
    for (int key : {0, 1}) {
      CHECK_NEAR(documentOf(*game).key(0, key).blur, 0.5f, 1e-6f);
      CHECK_EQ(documentOf(*game).key(0, key).focusOn, std::string("Boss"));
    }
  });
  whileEditing(engine, steps, frozen);
}

// The handle on a view, over the scene: it follows the drag, in the space of what the shot moves with, as one step
TEST_CASE(cutscene_window_drags_a_view_in_the_scene_input) {
  sceneCamera(engine);
  GameEntity cart = engine.create("Cart", Desc("").at(1, 0, 0));
  openScene(engine, steps, "cutscene_window_handles", R"({"shots": [
    {"around": "Cart", "position": [1, 1, 0], "look": [1, 1, -4]}]})");
  Engine *game = &engine;
  auto at = std::make_shared<glm::vec2>();
  auto before = std::make_shared<CutsceneDocument::State>();
  const auto frozen = testing::FrozenSteps::make();
  frozen->step([=] {
    documentOf(*game).select({In::Shots, 0, 0});
    windowOf(*game).editInView(true);
    editorOf(*game).setGizmoSnap(false);
  });
  frozen->step([=] {
    CHECK(windowOf(*game).editsInView(*game));
    *before = documentOf(*game).state();
    *at = onScreen(*game, glm::vec3(2, 1, 0)); // the cart's place and its own
    mouseEvent(*at, SDL_EVENT_MOUSE_MOTION);
  });
  frozen->step([=] { mouseEvent(*at, SDL_EVENT_MOUSE_BUTTON_DOWN); });
  frozen->step([=] { mouseEvent(*at + glm::vec2(30, 0), SDL_EVENT_MOUSE_MOTION); });
  frozen->step([=] { mouseEvent(*at + glm::vec2(60, 0), SDL_EVENT_MOUSE_MOTION); });
  frozen->step([=] { mouseEvent(*at + glm::vec2(60, 0), SDL_EVENT_MOUSE_BUTTON_UP); });
  frozen->step([=] {
    const CutsceneDocument::View view = documentOf(*game).key(0, 0);
    CHECK(view.position.x > 1.3f);
    CHECK_NEAR(view.position.y, 1.0f, 0.05f);
    CHECK_NEAR(view.look, glm::vec3(1, 1, -4), 1e-3f);
    CHECK_NEAR(cart.position(), glm::vec3(1, 0, 0), 1e-6f);
    editorOf(*game).undoOrRedo(*game, false);
  });
  frozen->step([=] {
    CHECK(documentOf(*game).state() == *before);
    editorOf(*game).selectOnly(cart.id()); // another selection takes the gizmo back
    CHECK(!windowOf(*game).viewEditOn());
  });
  whileEditing(engine, steps, frozen);
}

// With the game running it plays there, from the window
TEST_CASE(cutscene_window_plays_in_the_running_game) {
  sceneCamera(engine);
  GameEntity gate = engine.create("Gate", Desc("box"));
  openScene(engine, steps, "cutscene_window_game", R"({"length": 0.5, "blendOut": 0, "events": [
    {"at": 0.1, "type": "move", "entity": "Gate", "position": [0, 4, 0], "seconds": 0.2}]})");
  Engine *game = &engine;
  steps.step(1, [=] { windowOf(*game).play(*game); });
  steps.step(6, [=] {
    CHECK(game->cutscene().isPlaying());
    CHECK(windowOf(*game).playhead() > 0.0f);
  });
  steps.step(60, [=] {
    CHECK(!game->cutscene().isPlaying());
    CHECK_NEAR(gate.position(), glm::vec3(0, 4, 0), 1e-3f); // for real
  });
}
