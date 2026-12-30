// What makes a scene count as changed (the editor's "*"): an edit, and not what the engine works out by itself once the
// scene is open (a state machine starting its Animator and parameters, what follows a bone, a still mouse).

#include "components/animator.h"
#include "components/camera.h"
#include "describe.h"
#include "editor/assetHistory.h"
#include "engine/engine.h"
#include "foundation/config.h"
#include "systems/app/cameraSystem.h"
#include "testing.h"
#include <filesystem>
#include <memory>

namespace {
const char *kScene = "../tests/fixtures/scenes/derived_state.json";

// An edit as the editor makes one: between checkpoints, which tell the dirty state to look again
template <typename F> void edit(Engine &engine, F change) {
  engine.editing().beginCheckpoint();
  change();
  engine.editing().endCheckpoint();
}
} // namespace

TEST_CASE(scene_dirty_ignores_what_the_engine_derives) {
  engine.loadScene(kScene);
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene to load", 300);
  // The knight's model loads in the background: the machine starts (and makes its Animator) once it is there
  steps.until([&engine] { return engine.tryGet<Animator>(engine.find("Hero").id()) != nullptr; },
              "the state machine to start", 600);
  steps.step(10, [&engine] {
    CHECK(!engine.editing()
               .isSceneDirty()); // the Animator, the parameters at their initial values, the sword on the hand bone
    CHECK(engine.editing().dirtyScenes().empty());
  });
}

// What an opened scene was is only worked out when it is asked for: changes made before that are still changes, and one
// taken back is none
TEST_CASE(scene_dirty_knows_the_scene_as_it_was_opened) {
  engine.loadScene(kScene);
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene to load", 300);
  auto before = std::make_shared<glm::vec3>(0.0f);
  auto made = std::make_shared<Entity>(-1);
  steps.step(5, [&engine, before, made] {
    CHECK(!engine.editing().showsUnsaved());
    *before = engine.find("Hero").position();
    edit(engine, [&engine] { engine.find("Hero").setPosition(glm::vec3(9.0f, 0.0f, 0.0f)); });
    CHECK(engine.editing().showsUnsaved());
    edit(engine, [&engine, made] {
      engine.getEntityManager().setCreatingRuntime(false);
      *made = engine.create("New", Desc("box")).id();
      engine.getEntityManager().setCreatingRuntime(true);
    });
    CHECK(engine.editing().isSceneDirty()); // the first time what it was is needed, two entities apart
    CHECK_NEAR(engine.find("Hero").position().x, 9.0f, 1e-5f);
    CHECK(engine.getEntityManager().isAlive(*made));
    edit(engine, [&engine, made] { engine.entity(*made).destroy(); });
    edit(engine, [&engine, before] { engine.find("Hero").setPosition(*before); });
    CHECK(!engine.editing().isSceneDirty());
  });
}

// One that no checkpoint tells of, right after it opened
TEST_CASE(scene_dirty_sees_a_change_made_as_the_scene_opened) {
  engine.loadScene(kScene);
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.step(0, [&engine] {
    engine.find("Hero").setPosition(glm::vec3(9.0f, 0.0f, 0.0f));
    CHECK(engine.editing().isSceneDirty());
  });
}

// Which camera is the active one is the camera system's, not the entities': what it was is compared all the same
TEST_CASE(scene_dirty_sees_another_active_camera_as_the_scene_opened) {
  engine.loadScene("../tests/fixtures/additive_a.json"); // with a camera of its own
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.step(0, [&engine] {
    CameraSystem &cameras = engine.getSystemManager().getSystem<CameraSystem>();
    const Entity active = cameras.getActiveCamera();
    CHECK(engine.getEntityManager().sceneOf(active) != -1);
    edit(engine, [&cameras] { cameras.removeActiveCamera(); });
    CHECK(engine.editing().isSceneDirty());
    CHECK(cameras.getActiveCamera() == -1);
    edit(engine, [&cameras, active] { cameras.setActiveCamera(active); });
    CHECK(!engine.editing().isSceneDirty());
  });
}

TEST_CASE(scene_dirty_still_sees_edits_of_derived_components) {
  engine.loadScene(kScene);
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.until([&engine] { return engine.tryGet<Animator>(engine.find("Hero").id()) != nullptr; },
              "the state machine to start", 600);
  steps.step(2, [&engine] {
    CHECK(!engine.editing().isSceneDirty());
    edit(engine, [&engine] { engine.find("Hero").setParam("block", true); }); // away from its initial value
    CHECK(engine.editing().isSceneDirty());
    edit(engine, [&engine] { engine.find("Hero").setParam("block", false); }); // back where the file has it
    CHECK(!engine.editing().isSceneDirty());
    edit(engine, [&engine] { engine.find("Hero").setPosition(glm::vec3(1.0f, 0.0f, 0.0f)); }); // an ordinary edit
    CHECK(engine.editing().isSceneDirty());
  });
}

// The free camera's look turns with the mouse; a still mouse leaves the angles as they were (-30 is not rewritten as
// 330, which would be the same view but a change to the scene)
TEST_CASE(camera_still_mouse_keeps_its_angles) {
  auto &cameraSystem = engine.getSystemManager().getSystem<CameraSystem>();
  Camera *camera = engine.tryGet<Camera>(cameraSystem.getActiveCamera());
  CHECK(camera != nullptr);
  if (!camera)
    return;
  camera->yaw = -27.9f;
  camera->pitch = -20.0f;
  engine.setToggle(Toggle::FreeCamera, true); // navigating: the camera reads the mouse each frame
  engine.setToggle(Toggle::CursorLock, true);
  steps.step(5, [&engine, &cameraSystem] {
    const Camera *camera = engine.tryGet<Camera>(cameraSystem.getActiveCamera());
    CHECK_NEAR(camera->yaw, -27.9f, 1e-4f);
    CHECK_NEAR(camera->pitch, -20.0f, 1e-4f);
    engine.setToggle(Toggle::CursorLock, false);
  });
}

// Still clamped, though: a pitch past straight up would turn the view over
TEST_CASE(camera_still_mouse_still_clamps_the_pitch) {
  auto &cameraSystem = engine.getSystemManager().getSystem<CameraSystem>();
  Camera *camera = engine.tryGet<Camera>(cameraSystem.getActiveCamera());
  CHECK(camera != nullptr);
  if (!camera)
    return;
  camera->pitch = 95.0f;
  engine.setToggle(Toggle::FreeCamera, true);
  engine.setToggle(Toggle::CursorLock, true);
  steps.step(3, [&engine, &cameraSystem] {
    CHECK_NEAR(engine.tryGet<Camera>(cameraSystem.getActiveCamera())->pitch, 89.9f, 1e-4f);
    engine.setToggle(Toggle::CursorLock, false);
  });
}

// The sword follows the hand bone, so its Transform is left out of the comparison: moving it is still an edit, through
// its place on the bone (Parent's local, which the Transform system works out from the move by the end of the frame,
// before the editor closes the edit on a later one)
TEST_CASE(scene_dirty_sees_a_bone_child_moved) {
  engine.loadScene(kScene);
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.until([&engine] { return engine.tryGet<Animator>(engine.find("Hero").id()) != nullptr; },
              "the state machine to start", 600);
  steps.step(2, [&engine] {
    CHECK(!engine.editing().isSceneDirty());
    engine.editing().beginCheckpoint();
    GameEntity sword = engine.find("Sword");
    sword.setPosition(sword.position() + glm::vec3(0.0f, 0.5f, 0.0f));
  });
  steps.step(1, [&engine] {
    engine.editing().endCheckpoint();
    CHECK(engine.editing().isSceneDirty());
    CHECK(engine.editing().canUndo()); // a step of its own
  });
}

// With no machine file to run, nothing drives the Animator: it is the scene's own, and an edit of it counts
TEST_CASE(scene_dirty_sees_the_animator_of_a_machine_without_a_file) {
  engine.loadScene("../tests/fixtures/scenes/derived_state_no_machine_file.json");
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.step(5, [&engine] {
    CHECK(!engine.editing().isSceneDirty());
    const Entity hero = engine.find("Hero").id();
    edit(engine, [&engine, hero] { engine.get<Animator>(hero).speed = 2.0f; });
    CHECK(engine.editing().isSceneDirty());
  });
}

namespace {
// The editor's own way to end an edit: the scene is copied at once and compared over the next frames
template <typename F> void editSoon(Engine &engine, F change) {
  engine.editing().beginCheckpoint();
  change();
  engine.editing().endCheckpointSoon();
}
} // namespace

TEST_CASE(checkpoint_compared_later_is_the_same_step) {
  engine.loadScene(kScene);
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.until([&engine] { return engine.tryGet<Animator>(engine.find("Hero").id()) != nullptr; },
              "the state machine to start", 600);
  steps.step(2, [&engine] {
    EngineEditing &editing = engine.editing();
    CHECK(!editing.isSceneDirty());
    editSoon(engine, [] {}); // a click that changes nothing
    CHECK(editing.isComparing());
    CHECK(!editing.canUndo()); // asking finishes the comparison
    CHECK(!editing.isComparing());
    CHECK(!editing.isSceneDirty());
    // Two edits before either is compared: a step each, in order
    editSoon(engine, [&engine] { engine.find("Hero").setPosition(glm::vec3(1.0f, 0.0f, 0.0f)); });
    editSoon(engine, [&engine] { engine.find("Hero").setPosition(glm::vec3(2.0f, 0.0f, 0.0f)); });
    CHECK(editing.isComparing());
    CHECK_EQ(engine.find("Hero").position().x, 2.0f); // comparing leaves the scene alone
    CHECK_EQ(editing.newestUndoSequence(), uint64_t(2));
    CHECK(editing.showsUnsaved());
    CHECK(editing.isSceneDirty());
    CHECK_EQ(engine.find("Hero").position().x, 2.0f);
    editSoon(engine, [&engine] { engine.find("Hero").setPosition(glm::vec3(3.0f, 0.0f, 0.0f)); });
    editing.undo(); // with the last one still to compare
  });
  steps.step(1, [&engine] {
    CHECK_EQ(engine.find("Hero").position().x, 2.0f);
    engine.editing().undo();
  });
  steps.step(1, [&engine] {
    CHECK_EQ(engine.find("Hero").position().x, 1.0f);
    CHECK(engine.editing().canRedo());
    engine.editing().undo();
  });
  steps.step(1, [&engine] {
    CHECK(!engine.editing().isSceneDirty()); // back to the file
    CHECK(engine.editing().canRedo());
    editSoon(engine, [] {});
    CHECK(engine.editing().canRedo()); // an empty click keeps what can be redone
  });
}

TEST_CASE(checkpoint_compared_later_finishes_by_itself) {
  engine.loadScene(kScene);
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene to load", 300);
  auto made = std::make_shared<Entity>(-1);
  steps.step(30, [&engine, made] {
    CHECK(!engine.editing().isSceneDirty());
    editSoon(engine, [&engine, made] {
      engine.getEntityManager().setCreatingRuntime(false);
      *made = engine.create("New", Desc("box")).id();
      engine.getEntityManager().setCreatingRuntime(true);
    });
  });
  steps.until([&engine] { return !engine.editing().isComparing(); }, "the comparison to finish", 300);
  steps.step(1, [&engine, made] {
    CHECK(engine.editing().showsUndo());
    CHECK(engine.editing().showsUnsaved());
    editSoon(engine, [&engine, made] { engine.entity(*made).setParent(engine.find("Hero")); });
    CHECK_EQ(engine.editing().newestUndoSequence(), uint64_t(2)); // hanging it from another is a change
    // Saving takes in an edit still to be compared
    editSoon(engine, [&engine, made] { engine.entity(*made).destroy(); });
    CHECK(engine.editing().saveScene("test_compared_later.json"));
    CHECK(!engine.editing().isSceneDirty());
    CHECK_EQ(engine.editing().newestUndoSequence(), uint64_t(3));
    std::error_code error;
    std::filesystem::remove(EngineConfig::resolveAsset("test_compared_later.json"), error);
  });
}

TEST_CASE(checkpoint_compared_later_keeps_order_and_scenes) {
  engine.loadScene(kScene);
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.step(30, [&engine] {
    EngineEditing &editing = engine.editing();
    // Empty clicks faster than they are compared, a real edit among them: one step
    for (int i = 0; i < 12; ++i)
      editSoon(engine, [&engine, i] {
        if (i == 5)
          engine.find("Hero").setPosition(glm::vec3(1.0f, 0.0f, 0.0f));
      });
    CHECK_EQ(editing.newestUndoSequence(), uint64_t(1));

    // An asset's step taken between two scene edits is undone between them
    AssetHistory history;
    editSoon(engine, [&engine] { engine.find("Hero").setPosition(glm::vec3(2.0f, 0.0f, 0.0f)); });
    AssetHistory::Step step;
    step.kind = "test";
    history.push(step, editing.undoSequence());
    CHECK(history.nextUndo(editing.newestUndoSequence()) == AssetHistory::Next::Asset);
    editSoon(engine, [&engine] { engine.find("Hero").setPosition(glm::vec3(3.0f, 0.0f, 0.0f)); });
    CHECK(history.nextUndo(editing.newestUndoSequence()) == AssetHistory::Next::Scene);
    CHECK_EQ(editing.newestUndoSequence(), uint64_t(3));

    // What a scene says besides its entities
    EntityManager &entities = engine.getEntityManager();
    editSoon(engine, [&entities] {
      SceneWorld world = entities.findScene(entities.activeScene())->world;
      world.focus = "Hero";
      entities.setSceneWorld(entities.activeScene(), world);
    });
    CHECK_EQ(editing.newestUndoSequence(), uint64_t(4));
    editSoon(engine, [&engine, &entities] { // to another scene
      const int other = entities.openScene("", "test other scene");
      entities.setSceneOf(engine.find("Hero").id(), other);
    });
    CHECK_EQ(editing.newestUndoSequence(), uint64_t(5));
  });
}
