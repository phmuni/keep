// Hands that hold on: the other hand of a two-handed weapon (HandGrip) and hands that reach for a point or an entity,
// on the knight.

#include "components/animationStateMachine.h"
#include "components/animator.h"
#include "components/camera.h"
#include "components/handGrip.h"
#include "components/parent.h"
#include "describe.h"
#include "editor/editorUISystem.h"
#include "editorWidgets.h"
#include "engine/engine.h"
#include "systems/animation/animationSystem.h"
#include "systems/app/stateSystem.h"
#include "systems/scene/transformSystem.h"
#include "testing.h"
#include <algorithm>
#include <cmath>
#include <memory>

namespace {
const std::string kKnight = "models/knight/knight.glb";

AnimationSystem &animations(Engine &engine) { return engine.getSystemManager().getSystem<AnimationSystem>(); }

glm::vec3 palm(Engine &engine, const GameEntity &model, HandSide side) {
  const std::optional<glm::vec3> at = animations(engine).palmPosition(model.id(), side);
  return at ? *at : glm::vec3(NAN);
}

glm::vec3 pointOf(Engine &engine, const GameEntity &entity, const glm::vec3 &offset = glm::vec3(0.0f)) {
  return glm::vec3(TransformSystem::calculateModelMatrix(engine.get<Transform>(entity.id())) * glm::vec4(offset, 1.0f));
}

// How far apart two characters' poses are: the most any node of one is from the other's, in the model's space
float poseDistance(Engine &engine, const GameEntity &a, const GameEntity &b) {
  const std::vector<glm::mat4> &left = *animations(engine).getNodeGlobals(a.id());
  const std::vector<glm::mat4> &right = *animations(engine).getNodeGlobals(b.id());
  float most = left.size() == right.size() ? 0.0f : 1e9f;
  for (size_t i = 0; i < std::min(left.size(), right.size()); ++i)
    for (int column = 0; column < 4; ++column)
      most = std::max(most, glm::length(left[i][column] - right[i][column]));
  return most;
}

bool finitePose(Engine &engine, const GameEntity &model) {
  for (const glm::mat4 &node : *animations(engine).getNodeGlobals(model.id()))
    for (int column = 0; column < 4; ++column)
      if (!std::isfinite(glm::dot(node[column], node[column])))
        return false;
  return true;
}

// A knight whose right hand is brought to the front of the belly, as a stance of two hands has it (the model's clips
// are all of one), with a staff in it whose grip is `along` it
struct Bearer {
  GameEntity model, staff, stance;
  glm::vec3 grip{0.0f};
};
Bearer makeBearer(Engine &engine, const std::string &name, const glm::vec3 &at, float along = 0.3f, float size = 1.0f) {
  Bearer bearer;
  bearer.model = engine.create(name, Desc(kKnight).at(at.x, at.y, at.z).size(size));
  bearer.model.play("Idle");
  bearer.stance =
      engine.create(name + " Stance", Desc().at(at.x - size * 0.15f, at.y + size * 0.85f, at.z + size * 0.28f));
  bearer.stance.setParent(bearer.model);
  ReachOptions options;
  options.time = 0.0f;
  options.rotation = glm::vec3(-20.0f, 60.0f, 0.0f); // the staff across the body
  bearer.model.reachWith(HandSide::Right, bearer.stance, options);
  bearer.staff = engine.create(name + " Staff", Desc("box").at(at.x, at.y, at.z).size(0.05f, 1.6f, 0.05f));
  // The box is stretched, so a place on it is in parts of its length
  bearer.staff.attachTo(bearer.model, "handslot.r");
  bearer.grip = glm::vec3(0.0f, along / 1.6f, 0.0f);
  HandGrip grip;
  grip.offset = bearer.grip;
  bearer.staff.setHandGrip(grip);
  return bearer;
}

float gap(Engine &engine, const Bearer &bearer) {
  return glm::length(palm(engine, bearer.model, HandSide::Left) - pointOf(engine, bearer.staff, bearer.grip));
}
} // namespace

TEST_CASE(hand_grip_keeps_the_other_hand_on_the_weapon_through_a_clip) {
  auto bearers = std::make_shared<std::vector<Bearer>>();
  bearers->push_back(makeBearer(engine, "Short", glm::vec3(0.0f), 0.15f));
  bearers->push_back(makeBearer(engine, "Long", glm::vec3(3.0f, 0.0f, 0.0f), 0.32f));
  bearers->push_back(makeBearer(engine, "Small", glm::vec3(-3.0f, 0.5f, 1.0f), 0.2f, 0.8f));
  steps.step(1, [bearers] {
    for (Bearer &bearer : *bearers)
      bearer.model.play("Walking_A");
  });
  // Any frame of it, with the character moving and turning too
  for (int i = 0; i < 25; ++i)
    steps.step(2, [&engine, bearers, i] {
      for (Bearer &bearer : *bearers) {
        CHECK_NEAR(gap(engine, bearer), 0.0f, 2e-3f);
        CHECK(finitePose(engine, bearer.model));
        CHECK_EQ(animations(engine).handInfo(bearer.model.id(), HandSide::Left).holding, bearer.staff.id());
        CHECK(animations(engine).handInfo(bearer.model.id(), HandSide::Left).arrived);
        CHECK(!bearer.model.hasReached(HandSide::Left)); // that is for `reachWith`
        bearer.model.setPosition(bearer.model.position() + glm::vec3(0.05f, 0.0f, 0.02f));
        bearer.model.setRotation(glm::vec3(0.0f, 7.0f * static_cast<float>(i), 0.0f));
      }
    });
}

TEST_CASE(hand_grip_turns_the_hand_with_the_weapon) {
  auto bearer = std::make_shared<Bearer>(makeBearer(engine, "Knight", glm::vec3(0.0f)));
  HandGrip grip = engine.get<HandGrip>(bearer->staff.id());
  grip.turnHand = true;
  grip.rotation = glm::vec3(0.0f, 25.0f, 90.0f);
  bearer->staff.setHandGrip(grip);
  auto first = std::make_shared<glm::quat>();
  const auto relative = [&engine, bearer] {
    const std::vector<glm::mat4> &nodes = *animations(engine).getNodeGlobals(bearer->model.id());
    const std::vector<std::string> names = bearer->model.bones();
    const auto turnOf = [&](const char *name) {
      const size_t at = static_cast<size_t>(std::find(names.begin(), names.end(), name) - names.begin());
      return glm::normalize(glm::quat_cast(glm::mat3(nodes[at])));
    };
    return glm::inverse(turnOf("handslot.r")) * turnOf("hand.l");
  };
  steps.step(5, [&engine, bearer, first, relative] {
    CHECK_NEAR(gap(engine, *bearer), 0.0f, 2e-3f);
    *first = relative();
    bearer->model.play("Walking_A");
  });
  for (int i = 0; i < 10; ++i)
    steps.step(3, [&engine, bearer, first, relative] {
      CHECK_NEAR(gap(engine, *bearer), 0.0f, 2e-3f);
      CHECK_NEAR(InverseKinematics::angleOf(glm::inverse(*first) * relative()), 0.0f, 0.5f);
    });
}

// Whatever takes the weapon away lets the hand go, over the grip's time, and back to exactly the animation's pose
TEST_CASE(hand_grip_lets_go_of_a_weapon_that_is_put_away) {
  struct Case {
    std::string name;
    std::function<void(Engine &, Bearer &)> away;
  };
  auto cases = std::make_shared<std::vector<Case>>(std::vector<Case>{
      {"hidden", [](Engine &, Bearer &b) { b.staff.setVisible(false); }},
      {"disabled", [](Engine &engine, Bearer &b) { engine.get<HandGrip>(b.staff.id()).enabled = false; }},
      {"removed", [](Engine &, Bearer &b) { b.staff.removeHandGrip(); }},
      {"detached", [](Engine &, Bearer &b) { b.staff.detach(); }},
      {"destroyed", [](Engine &, Bearer &b) { b.staff.destroy(); }},
      {"other hand", [](Engine &, Bearer &b) { b.staff.attachTo(b.model, "handslot.l"); }},
      {"not a number", [](Engine &engine, Bearer &b) { engine.get<HandGrip>(b.staff.id()).offset.x = NAN; }}});
  auto bearers = std::make_shared<std::vector<Bearer>>();
  for (size_t i = 0; i < cases->size(); ++i)
    bearers->push_back(makeBearer(engine, (*cases)[i].name, glm::vec3(3.0f * static_cast<float>(i), 0, 0)));
  auto twin = std::make_shared<Bearer>(makeBearer(engine, "Twin", glm::vec3(0, 0, 5)));
  twin->staff.removeHandGrip();
  steps.step(10, [&engine, cases, bearers] {
    for (size_t i = 0; i < cases->size(); ++i) {
      CHECK_NEAR(gap(engine, (*bearers)[i]), 0.0f, 2e-3f);
      (*cases)[i].away(engine, (*bearers)[i]);
    }
  });
  steps.step(6, [&engine, bearers, twin] { // on its way, half of the 0.2 seconds
    for (Bearer &bearer : *bearers)
      CHECK(poseDistance(engine, bearer.model, twin->model) > 0.05f);
  });
  steps.step(10, [&engine, cases, bearers, twin] {
    for (size_t i = 0; i < cases->size(); ++i)
      if (const float distance = poseDistance(engine, (*bearers)[i].model, twin->model); !(distance < 1e-3f))
        testing::fail(__FILE__, __LINE__, (*cases)[i].name + ": " + std::to_string(distance) + " from the animation");
  });
}

TEST_CASE(hand_grip_is_let_go_by_a_state_a_layer_and_a_window) {
  auto bearer = std::make_shared<Bearer>(makeBearer(engine, "Knight", glm::vec3(0.0f)));
  bearer->model.setAnimator("../tests/fixtures/animators/hands.json");
  const auto holding = [&engine, bearer] {
    return animations(engine).handInfo(bearer->model.id(), HandSide::Left).holding == bearer->staff.id();
  };
  steps.step(10, [&engine, bearer, holding] {
    CHECK(holding());
    CHECK_NEAR(gap(engine, *bearer), 0.0f, 2e-3f);
    bearer->model.setParam("free", true);
  });
  steps.step(20, [&engine, bearer, holding] {
    CHECK(!holding());
    CHECK(gap(engine, *bearer) > 0.1f);
    bearer->model.setParam("free", false);
  });
  steps.step(20, [&engine, bearer, holding] {
    CHECK(holding());
    CHECK_NEAR(gap(engine, *bearer), 0.0f, 2e-3f);
    bearer->model.setParam("drink", true);
  });
  steps.step(20, [&engine, bearer, holding] {
    CHECK(!holding());
    CHECK(gap(engine, *bearer) > 0.1f);
    bearer->model.setParam("drink", false);
  });
  steps.step(30, [bearer, holding] {
    CHECK(holding());
    bearer->model.setParam("window", true);
  });
  auto seen = std::make_shared<std::string>();
  for (int i = 0; i < 70; ++i)
    steps.step(1, [bearer, holding, seen] {
      const char now = holding() ? 'h' : bearer->model.inAnimationWindow("handFree") ? 'w' : '-';
      if (seen->empty() || seen->back() != now)
        *seen += now;
    });
  steps.step(0, [seen] { CHECK(seen->find("hw") != std::string::npos && seen->find('h', 1) != std::string::npos); });
}

TEST_CASE(hand_reaches_a_point_in_its_time_and_lets_go) {
  auto model = std::make_shared<GameEntity>(engine.create("Knight", Desc(kKnight)));
  auto twin = std::make_shared<GameEntity>(engine.create("Twin", Desc(kKnight).at(3, 0, 0)));
  model->play("Idle");
  twin->play("Idle");
  const glm::vec3 lever(0.35f, 1.1f, 0.45f);
  auto start = std::make_shared<float>();
  auto last = std::make_shared<float>();
  steps.step(5, [&engine, model, twin, lever, start, last] {
    CHECK(poseDistance(engine, *model, *twin) < 1e-5f);
    *start = *last = glm::length(palm(engine, *model, HandSide::Left) - lever);
    ReachOptions options;
    options.time = 0.5f;
    model->reachWith(HandSide::Left, lever, options);
    CHECK(!model->hasReached(HandSide::Left));
  });
  for (int i = 0; i < 28; ++i)
    steps.step(1, [&engine, model, lever, last, start] {
      const float now = glm::length(palm(engine, *model, HandSide::Left) - lever);
      CHECK(!model->hasReached(HandSide::Left));
      CHECK(std::abs(now - *last) < 0.12f * *start); // no jump
      *last = now;
    });
  steps.step(4, [&engine, model, lever] {
    CHECK(model->hasReached(HandSide::Left));
    CHECK(!model->hasReached(HandSide::Right));
    CHECK_NEAR(glm::length(palm(engine, *model, HandSide::Left) - lever), 0.0f, 2e-3f);
    model->stopReach(HandSide::Left, 0.3f);
    CHECK(!model->hasReached(HandSide::Left));
  });
  steps.step(8, [&engine, model, twin] { CHECK(poseDistance(engine, *model, *twin) > 0.05f); });
  steps.step(14, [&engine, model, twin] { CHECK(poseDistance(engine, *model, *twin) < 1e-5f); });
}

TEST_CASE(hand_reaches_for_an_entity_where_its_grip_is_and_follows_it) {
  auto model = std::make_shared<GameEntity>(engine.create("Knight", Desc(kKnight)));
  model->play("Idle");
  auto lever =
      std::make_shared<GameEntity>(engine.create("Lever", Desc("box").at(0.3f, 0.8f, 0.4f).size(0.1f, 0.4f, 0.1f)));
  HandGrip handle;
  handle.offset = glm::vec3(0.0f, 0.5f, 0.0f); // its top
  lever->setHandGrip(handle);
  steps.step(20, [&engine, model, lever] {
    // Nothing holds it: a grip on a thing that nobody carries moves no hand
    CHECK_EQ(animations(engine).handInfo(model->id(), HandSide::Left).holding, -1);
    model->reachWith(HandSide::Left, *lever);
  });
  steps.step(20, [&engine, model, lever] {
    CHECK(model->hasReached(HandSide::Left));
    CHECK_NEAR(glm::length(palm(engine, *model, HandSide::Left) - glm::vec3(0.3f, 1.0f, 0.4f)), 0.0f, 2e-3f);
  });
  for (int i = 0; i < 20; ++i)
    steps.step(1, [&engine, model, lever, i] {
      if (i > 0) {
        const glm::vec3 top = pointOf(engine, *lever, glm::vec3(0.0f, 0.5f, 0.0f));
        CHECK_NEAR(glm::length(palm(engine, *model, HandSide::Left) - top), 0.0f, 0.02f); // it was moved just now
        CHECK(model->hasReached(HandSide::Left));
      }
      lever->setRotation(glm::vec3(2.0f * static_cast<float>(i), 0.0f, 0.0f));
    });
  steps.step(1, [lever] { lever->destroy(); });
  steps.step(2, [model] { CHECK(!model->hasReached(HandSide::Left)); });
  steps.step(20, [&engine, model] { CHECK(finitePose(engine, *model)); });
}

// A ladder's rungs, a hand at a time: another point is gone to as the first was, and one that moves is followed
TEST_CASE(hand_goes_from_one_point_to_another_without_a_jump) {
  auto model = std::make_shared<GameEntity>(engine.create("Knight", Desc(kKnight)));
  model->play("Idle");
  auto last = std::make_shared<glm::vec3>();
  steps.step(2, [model] { model->reachWith(HandSide::Left, glm::vec3(0.3f, 0.9f, 0.4f)); });
  steps.step(20, [&engine, model, last] {
    CHECK(model->hasReached(HandSide::Left));
    *last = palm(engine, *model, HandSide::Left);
    model->reachWith(HandSide::Left, glm::vec3(0.3f, 1.3f, 0.4f));
    CHECK(!model->hasReached(HandSide::Left));
  });
  for (int i = 0; i < 16; ++i)
    steps.step(1, [&engine, model, last] {
      const glm::vec3 now = palm(engine, *model, HandSide::Left);
      CHECK(glm::length(now - *last) < 0.08f);
      *last = now;
    });
  steps.step(1, [&engine, model] {
    CHECK(model->hasReached(HandSide::Left));
    CHECK_NEAR(palm(engine, *model, HandSide::Left).y, 1.3f, 2e-3f);
  });
  // Asked again every frame, with a point that moves
  for (int i = 0; i < 20; ++i)
    steps.step(1, [&engine, model, i] {
      const glm::vec3 point(0.3f, 1.3f - 0.02f * static_cast<float>(i), 0.4f);
      if (i > 0)
        CHECK_NEAR(palm(engine, *model, HandSide::Left).y, point.y + 0.02f, 2e-3f);
      model->reachWith(HandSide::Left, point);
    });
  // Even one that jumps every frame is got to: the hand is never held where it was
  for (int i = 0; i < 40; ++i)
    steps.step(1, [model, i] { model->reachWith(HandSide::Left, glm::vec3(i % 2 ? 0.5f : 0.2f, 0.9f, 0.4f)); });
  steps.step(1, [&engine, model] {
    const glm::vec3 now = palm(engine, *model, HandSide::Left);
    CHECK_NEAR(now.y, 0.9f, 0.1f);
    CHECK_NEAR(now.z, 0.4f, 0.1f);
  });
}

TEST_CASE(hand_does_not_go_where_the_arm_cannot) {
  auto model = std::make_shared<GameEntity>(engine.create("Knight", Desc(kKnight)));
  auto twin = std::make_shared<GameEntity>(engine.create("Twin", Desc(kKnight).at(3, 0, 0)));
  model->play("Idle");
  twin->play("Idle");
  steps.step(2, [model] { model->reachWith(HandSide::Left, glm::vec3(0.3f, 1.0f, 3.0f)); });
  steps.step(20, [&engine, model, twin] {
    CHECK(!model->hasReached(HandSide::Left));
    CHECK(poseDistance(engine, *model, *twin) < 1e-4f); // far beyond the arm: the animation's
  });
  // From within the arm's length to beyond it a little at a time: no jump on the way out
  auto last = std::make_shared<glm::vec3>(0.0f);
  for (int i = 0; i < 60; ++i)
    steps.step(1, [&engine, model, last, i] {
      const glm::vec3 now = palm(engine, *model, HandSide::Left);
      if (i > 20)
        CHECK(glm::length(now - *last) < 0.09f);
      *last = now;
      model->reachWith(HandSide::Left, glm::vec3(0.3f, 1.0f, 0.4f + 0.015f * static_cast<float>(std::max(i - 20, 0))));
    });
  // On the shoulder itself, and places that are not numbers: nothing breaks, and what it was at goes on
  steps.step(1, [&engine, model] {
    model->reachWith(HandSide::Left, pointOf(engine, *model, glm::vec3(0.21f, 1.08f, 0.0f)));
  });
  steps.step(20, [&engine, model] {
    CHECK(finitePose(engine, *model));
    model->reachWith(HandSide::Left, glm::vec3(0.3f, 1.0f, 0.4f));
  });
  steps.step(20, [model] {
    model->reachWith(HandSide::Left, glm::vec3(NAN, 1.0f, 0.4f));
    ReachOptions options;
    options.offset.y = INFINITY;
    model->reachWith(HandSide::Left, glm::vec3(0.3f, 1.0f, 0.4f), options);
    options = ReachOptions();
    options.time = options.weight = NAN;
    model->reachWith(HandSide::Right, glm::vec3(-0.3f, 1.0f, 0.4f), options);
  });
  steps.step(5, [&engine, model] {
    CHECK(finitePose(engine, *model));
    CHECK(model->hasReached(HandSide::Left));
    CHECK(model->hasReached(HandSide::Right));
  });
}

TEST_CASE(hand_calls_are_harmless_without_arms_or_a_skeleton) {
  auto tentacle = std::make_shared<GameEntity>(engine.create("Tentacle", Desc("models/tentacle/tentacle.glb")));
  auto box = std::make_shared<GameEntity>(engine.create("Box", Desc("box").at(3, 0, 0)));
  auto still = std::make_shared<GameEntity>(engine.create("Still", Desc(kKnight).at(6, 0, 0))); // plays nothing
  for (GameEntity *each : {tentacle.get(), box.get(), still.get()}) {
    each->reachWith(HandSide::Left, glm::vec3(6.35f, 1.1f, 0.35f));
    each->stopReach(HandSide::Right);
    each->setHandGrip();
    CHECK(!each->fitHandGrip()); // on no bone
  }
  GameEntity().reachWith(HandSide::Left, glm::vec3(0.0f));
  still->reachWith(HandSide::Right, GameEntity());
  steps.step(30, [&engine, tentacle, box, still] {
    CHECK(!tentacle->hasReached(HandSide::Left));
    CHECK(!box->hasReached(HandSide::Left));
    CHECK(still->hasReached(HandSide::Left)); // from its rest pose
    CHECK(finitePose(engine, *still));
    still->ragdoll(true);
  });
  steps.step(30, [&engine, still] {
    CHECK(finitePose(engine, *still));
    still->ragdoll(false);
  });
  steps.step(60, [&engine, still] { CHECK(finitePose(engine, *still)); });
}

TEST_CASE(hand_grip_is_taken_from_the_pose) {
  auto bearer = std::make_shared<Bearer>(makeBearer(engine, "Knight", glm::vec3(0.0f)));
  auto free = std::make_shared<Bearer>(makeBearer(engine, "Free", glm::vec3(4.0f, 0, 0)));
  free->staff.removeHandGrip();
  steps.step(10, [&engine, bearer, free] {
    CHECK(poseDistance(engine, bearer->model, free->model) > 0.1f);
    CHECK(bearer->staff.fitHandGrip());
    CHECK(engine.get<HandGrip>(bearer->staff.id()).turnHand);
  });
  steps.step(1, [&engine, bearer, free] {
    // The hand is where the animation has it, turned the same
    CHECK(poseDistance(engine, bearer->model, free->model) < 0.02f);
    HandGrip &grip = engine.get<HandGrip>(bearer->staff.id());
    grip.hand = HandSide::Right; // the one that carries it
    CHECK(!bearer->staff.fitHandGrip());
  });
}

TEST_CASE(hand_grip_is_saved_in_scenes) {
  const std::string scene = testing::tempDir("hands") + "/hands.json";
  makeBearer(engine, "Knight", glm::vec3(0.0f));
  HandGrip grip;
  grip.hand = HandSide::Right;
  grip.offset = glm::vec3(0.1f, 0.2f, 0.3f);
  grip.turnHand = true;
  grip.rotation = glm::vec3(10.0f, 20.0f, 30.0f);
  grip.weight = 0.5f;
  grip.time = 0.7f;
  grip.freeWindow = "drinking";
  grip.enabled = false;
  engine.create("Lever", Desc("box").at(5, 0, 0)).setHandGrip(grip);
  CHECK(testing::saveWholeScene(engine, scene));
  engine.loadScene(scene);
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.step(3, [&engine, grip] {
    const GameEntity lever = engine.find("Lever");
    CHECK(lever.has("HandGrip"));
    const HandGrip &saved = engine.get<HandGrip>(lever.id());
    CHECK(saved.hand == grip.hand && saved.offset == grip.offset && saved.turnHand && saved.rotation == grip.rotation);
    CHECK(saved.weight == grip.weight && saved.time == grip.time && saved.freeWindow == "drinking" && !saved.enabled);
    CHECK_EQ(animations(engine).handInfo(engine.find("Knight").id(), HandSide::Left).holding,
             engine.find("Knight Staff").id());
  });
}

// With time standing still, as while a scene is edited, a grip is held at once: nothing would bring the hand to it
TEST_CASE(hand_grip_is_held_at_once_in_a_frozen_game) {
  auto bearer = std::make_shared<Bearer>(makeBearer(engine, "Knight", glm::vec3(0.0f)));
  steps.step(10, [&engine] { engine.time().setPaused(true); });
  steps.step(2, [bearer] { bearer->staff.removeHandGrip(); });
  steps.step(2, [&engine, bearer] {
    CHECK(gap(engine, *bearer) > 0.1f);
    HandGrip again;
    again.offset = bearer->grip;
    bearer->staff.setHandGrip(again);
  });
  steps.step(2, [&engine, bearer] {
    CHECK_NEAR(gap(engine, *bearer), 0.0f, 2e-3f);
    animations(engine).setPreviewPose(bearer->model.id(), "Walking_A", 0.3f); // the editor's, of a clip at a time
  });
  steps.step(1, [&engine, bearer] {
    CHECK_NEAR(gap(engine, *bearer), 0.0f, 2e-3f);
    engine.time().setPaused(false);
  });
}

// Posed by several threads at once or by one, a crowd comes out the same
TEST_CASE(hand_grips_of_a_crowd_are_the_same_in_parallel) {
  auto crowd = std::make_shared<std::vector<Bearer>>();
  for (int i = 0; i < 24; ++i)
    crowd->push_back(makeBearer(engine, "Knight" + std::to_string(i),
                                glm::vec3(2.0f * static_cast<float>(i % 6), 0, 2.0f * static_cast<float>(i / 6))));
  steps.step(10, [&engine, crowd] {
    for (Bearer &bearer : *crowd) {
      CHECK_NEAR(gap(engine, bearer), 0.0f, 2e-3f);
      CHECK(poseDistance(engine, bearer.model, crowd->front().model) < 1e-3f);
    }
    animations(engine).setParallel(false);
  });
  steps.step(5, [&engine, crowd] {
    for (Bearer &bearer : *crowd)
      CHECK_NEAR(gap(engine, bearer), 0.0f, 2e-3f);
    animations(engine).setParallel(true);
  });
}

// The Hand Grip section's button, and what a machine file may say of a state
TEST_CASE(hand_grip_section_takes_the_place_from_the_pose) {
  auto bearer = std::make_shared<Bearer>(makeBearer(engine, "Knight", glm::vec3(0.0f)));
  engine.getSystemManager().getSystem<StateSystem>().setToggle(Toggle::ShowUI, true);
  steps.step(5, [&engine, bearer] {
    engine.getSystemManager().getSystem<EditorUISystem>().selectOnly(bearer->staff.id());
    CHECK(!engine.get<HandGrip>(bearer->staff.id()).turnHand);
  });
  steps.step(3, [] { testing::widgets::press("PropertiesScroll", {"Take from the pose##handgrip"}); });
  steps.step(3, [&engine, bearer] {
    const HandGrip &grip = engine.get<HandGrip>(bearer->staff.id());
    CHECK(grip.turnHand);
    CHECK(glm::length(grip.offset - bearer->grip) > 0.05f);
    engine.getSystemManager().getSystem<StateSystem>().setToggle(Toggle::ShowUI, false);
  });
  const auto parses = [](const char *state) {
    AnimationGraph graph;
    std::string error;
    const bool good = AnimationGraph::parse(
        nlohmann::json::parse(std::string("{\"states\": [{\"name\": \"a\", \"clip\": \"b\"") + state + "}]}"), graph,
        error);
    return std::make_pair(good, graph.freesHands);
  };
  CHECK(parses("") == std::make_pair(true, false));
  CHECK(parses(", \"handGrip\": true") == std::make_pair(true, false));
  CHECK(parses(", \"handGrip\": false") == std::make_pair(true, true));
  CHECK(!parses(", \"handGrip\": \"no\"").first);
}

// Lever to lever: the way takes what was asked for the second, and it is not "there" for having been at the first
TEST_CASE(hand_goes_from_one_entity_to_another_in_the_time_asked) {
  auto model = std::make_shared<GameEntity>(engine.create("Knight", Desc(kKnight)));
  model->play("Idle");
  auto first = std::make_shared<GameEntity>(engine.create("First", Desc("box").at(0.3f, 0.8f, 0.4f).size(0.05f)));
  auto second = std::make_shared<GameEntity>(engine.create("Second", Desc("box").at(0.3f, 1.3f, 0.4f).size(0.05f)));
  auto last = std::make_shared<glm::vec3>();
  steps.step(2, [model, first] {
    model->reachWith(HandSide::Left, *first);
    model->stopReach(HandSide::Left, 0.0f); // how long this one takes is no matter of the next
    model->reachWith(HandSide::Left, *first);
  });
  steps.step(20, [&engine, model, second, last] {
    CHECK(model->hasReached(HandSide::Left));
    *last = palm(engine, *model, HandSide::Left);
    ReachOptions options;
    options.time = 1.0f;
    model->reachWith(HandSide::Left, *second, options);
    CHECK(!model->hasReached(HandSide::Left));
  });
  for (int i = 0; i < 55; ++i)
    steps.step(1, [&engine, model, last] {
      const glm::vec3 now = palm(engine, *model, HandSide::Left);
      CHECK(!model->hasReached(HandSide::Left));
      CHECK(glm::length(now - *last) < 0.03f);
      *last = now;
    });
  steps.step(8, [&engine, model, second, last] {
    CHECK(model->hasReached(HandSide::Left));
    CHECK_NEAR(glm::length(palm(engine, *model, HandSide::Left) - glm::vec3(0.3f, 1.3f, 0.4f)), 0.0f, 2e-3f);
    // To a point, as well
    model->reachWith(HandSide::Left, glm::vec3(0.3f, 0.9f, 0.4f));
    CHECK(!model->hasReached(HandSide::Left));
  });
  // What it reaches for is gone: the hand goes back little by little
  steps.step(20, [&engine, model, second, last] {
    model->reachWith(HandSide::Left, *second, {});
    *last = palm(engine, *model, HandSide::Left);
  });
  steps.step(20, [&engine, model, second, last] {
    *last = palm(engine, *model, HandSide::Left);
    second->destroy();
  });
  for (int i = 0; i < 20; ++i)
    steps.step(1, [&engine, model, last] {
      const glm::vec3 now = palm(engine, *model, HandSide::Left);
      CHECK(glm::length(now - *last) < 0.15f);
      *last = now;
    });
}

// The weapon in the left hand and the right one on its grip, while the left goes to something on the body itself
TEST_CASE(hand_grip_of_a_weapon_in_the_left_hand) {
  auto model = std::make_shared<GameEntity>(engine.create("Knight", Desc(kKnight)));
  model->play("Walking_A");
  auto belt = std::make_shared<GameEntity>(engine.create("Belt", Desc().at(0.15f, 0.85f, 0.28f)));
  AttachOptions keep;
  keep.keepWorld = true;
  auto staff = std::make_shared<GameEntity>(engine.create("Staff", Desc("box").size(0.05f, 1.6f, 0.05f)));
  HandGrip grip;
  grip.hand = HandSide::Right;
  grip.offset = glm::vec3(0.0f, 0.2f / 1.6f, 0.0f);
  staff->attachTo(*model, "handslot.l");
  staff->setHandGrip(grip);
  steps.step(1, [model, belt, keep] {
    CHECK(belt->attachTo(*model, "hips", keep));
    ReachOptions options;
    options.rotation = glm::vec3(-20.0f, -60.0f, 0.0f); // the staff across the body
    model->reachWith(HandSide::Left, *belt, options);
  });
  steps.step(30, [model] { CHECK(model->hasReached(HandSide::Left)); });
  for (int i = 0; i < 20; ++i)
    steps.step(2, [&engine, model, staff, grip] {
      CHECK(animations(engine).handInfo(model->id(), HandSide::Right).arrived);
      CHECK_NEAR(glm::length(palm(engine, *model, HandSide::Right) - pointOf(engine, *staff, grip.offset)), 0.0f,
                 2e-3f);
    });
}

TEST_CASE(hand_reaches_as_far_as_its_weight_takes_it) {
  auto model = std::make_shared<GameEntity>(engine.create("Knight", Desc(kKnight)));
  auto twin = std::make_shared<GameEntity>(engine.create("Twin", Desc(kKnight)));
  model->play("Idle");
  twin->play("Idle");
  const glm::vec3 point(0.35f, 1.1f, 0.45f);
  steps.step(2, [model, point] {
    ReachOptions options;
    options.weight = 0.5f;
    model->reachWith(HandSide::Left, point, options);
    options.weight = 0.0f;
    model->reachWith(HandSide::Right, glm::vec3(-point.x, point.y, point.z), options);
  });
  steps.step(20, [&engine, model, twin, point] {
    const float now = glm::length(palm(engine, *model, HandSide::Left) - point);
    const float animated = glm::length(palm(engine, *twin, HandSide::Left) - point);
    CHECK(now > 0.1f * animated && now < 0.9f * animated);
    CHECK(model->hasReached(HandSide::Left));
    CHECK(!model->hasReached(HandSide::Right));
  });
}

// A character with a negative scale does the mirror image of what one without does
TEST_CASE(hand_of_a_mirrored_character_turns_the_other_way) {
  auto model = std::make_shared<GameEntity>(engine.create("Knight", Desc(kKnight)));
  auto mirror = std::make_shared<GameEntity>(engine.create("Mirror", Desc(kKnight).size(-1.0f, 1.0f, 1.0f)));
  model->play("Idle");
  mirror->play("Idle");
  steps.step(2, [model, mirror] {
    ReachOptions options;
    options.rotation = glm::vec3(20.0f, 40.0f, 65.0f);
    model->reachWith(HandSide::Left, glm::vec3(0.35f, 1.1f, 0.45f), options);
    options.rotation = glm::vec3(20.0f, -40.0f, -65.0f);
    mirror->reachWith(HandSide::Left, glm::vec3(-0.35f, 1.1f, 0.45f), options);
  });
  steps.step(20, [&engine, model, mirror] {
    CHECK(model->hasReached(HandSide::Left));
    CHECK(mirror->hasReached(HandSide::Left));
    CHECK(poseDistance(engine, *model, *mirror) < 1e-3f);
  });
}

// What a game asked of a character of the scene ends with it
TEST_CASE(hand_and_look_are_forgotten_at_stop) {
  engine.getEntityManager().setCreatingRuntime(false); // the scene's, as those the editor makes: Stop keeps them
  const GameEntity model = engine.create("Knight", Desc(kKnight));
  const GameEntity twin = engine.create("Twin", Desc(kKnight).at(3, 0, 0));
  engine.getEntityManager().setCreatingRuntime(true);
  GameEntity(model).play("Idle");
  GameEntity(twin).play("Idle");
  steps.step(3, [&engine] { engine.editing().play(); });
  steps.step(2, [&engine] {
    GameEntity knight = engine.find("Knight");
    knight.reachWith(HandSide::Left, glm::vec3(0.35f, 1.1f, 0.45f));
    knight.lookAt(glm::vec3(2.0f, 1.0f, 1.0f));
  });
  steps.step(20, [&engine] {
    CHECK(engine.find("Knight").hasReached(HandSide::Left));
    CHECK(poseDistance(engine, engine.find("Knight"), engine.find("Twin")) > 0.1f);
    engine.editing().stop();
  });
  steps.step(2, [&engine] {
    const GameEntity knight = engine.find("Knight");
    CHECK(!animations(engine).handInfo(knight.id(), HandSide::Left).reaching);
    CHECK(!knight.isLookingAt());
    CHECK(poseDistance(engine, knight, engine.find("Twin")) < 1e-4f);
  });
}

// One that is posed in fewer frames takes the same time
TEST_CASE(hand_of_a_distant_character_takes_the_time_asked) {
  engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0, 1, 0), glm::vec3(0, 1, -10));
  animations(engine).setDetailBySize(true);
  auto model = std::make_shared<GameEntity>(engine.create("Knight", Desc(kKnight).at(0, 0, -200)));
  model->play("Idle");
  steps.step(10, [model] {
    ReachOptions options;
    options.time = 0.5f;
    model->reachWith(HandSide::Left, glm::vec3(0.35f, 1.1f, -199.55f), options);
  });
  steps.step(24, [model] { CHECK(!model->hasReached(HandSide::Left)); });
  steps.step(16, [&engine, model] {
    CHECK(model->hasReached(HandSide::Left));
    CHECK_NEAR(glm::length(palm(engine, *model, HandSide::Left) - glm::vec3(0.35f, 1.1f, -199.55f)), 0.0f, 5e-3f);
  });
}
