// Navigation agents (NavAgent): walking the navigation map around walls and each other, over stairs and ramps, through
// tiles built again, and the sight check enemies use.

#include "components/characterController.h"
#include "components/navAgent.h"
#include "components/rigidBody.h"
#include "describe.h"
#include "engine/engine.h"
#include "systems/scene/navigationSystem.h"
#include "testing.h"
#include "uiHelpers.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <vector>

namespace {
// A level's floor: top at y = 0
GameEntity floorOf(Engine &engine, float width, float depth) {
  return engine.create("Floor", Desc("box").at(0, -0.5f, 0).size(width, 1, depth).body(BodyType::Static));
}

// A walking character with a NavAgent, standing on the floor at (x, z)
GameEntity walker(Engine &engine, const char *name, float x, float z, const NavAgent &settings = NavAgent()) {
  return engine.create(name, Desc().at(x, 0.9f, z).character().agent(settings));
}

bool buildMap(Engine &engine, float half = 20.0f) {
  return engine.navigation().build(glm::vec3(-half, -1, -half), glm::vec3(half, 6, half));
}

float flatDistance(const glm::vec3 &a, const glm::vec3 &b) { return glm::length(glm::vec2(a.x - b.x, a.z - b.z)); }

// Written by a per-frame check (the condition of Steps::until runs every frame)
struct Track {
  float closest = std::numeric_limits<float>::max();
  float inWall = 0.0f;
  float highest = -1000.0f;
  glm::vec3 last{0.0f};
  int frames = 0;
};
} // namespace

TEST_CASE(nav_agent_reaches_a_target_around_a_wall) {
  floorOf(engine, 30, 30);
  engine.create("Wall", Desc("box").at(0, 1, 0).size(1, 2, 10).body(BodyType::Static));
  GameEntity agent = walker(engine, "Agent", -5, 0);
  auto track = std::make_shared<Track>();
  steps.step(3, [&engine, agent]() mutable {
    CHECK(buildMap(engine));
    CHECK_EQ(agent.agentState(), std::string("idle"));
    CHECK(agent.moveTo(glm::vec3(5, 0, 0)));
    CHECK_EQ(agent.agentState(), std::string("moving"));
  });
  steps.until(
      [agent, track]() {
        const glm::vec3 at = agent.position();
        if (std::abs(at.x) < 0.5f && std::abs(at.z) < 5.0f)
          track->inWall += 1.0f;
        track->highest = std::max(track->highest, std::abs(at.z));
        return agent.agentState() == "arrived";
      },
      "the agent to arrive", 900);
  steps.step(5, [agent, track]() {
    CHECK(flatDistance(agent.position(), glm::vec3(5, 0, 0)) < 0.7f);
    CHECK_EQ(track->inWall, 0.0f);
    CHECK(track->highest > 5.0f); // it went round an end of the wall
    CHECK(glm::length(agent.agentVelocity()) < 0.5f);
    CHECK(agent.onGround());
  });
}

TEST_CASE(nav_agent_two_agents_crossing_do_not_overlap) {
  floorOf(engine, 30, 30);
  GameEntity a = walker(engine, "A", -6, 0.05f);
  GameEntity b = walker(engine, "B", 6, -0.05f);
  auto track = std::make_shared<Track>();
  steps.step(3, [&engine, a, b]() mutable {
    CHECK(buildMap(engine));
    CHECK(a.moveTo(glm::vec3(6, 0, 0)));
    CHECK(b.moveTo(glm::vec3(-6, 0, 0)));
  });
  steps.until(
      [a, b, track]() {
        track->closest = std::min(track->closest, flatDistance(a.position(), b.position()));
        return a.agentState() == "arrived" && b.agentState() == "arrived";
      },
      "both agents to arrive", 900);
  steps.step(2, [a, b, track]() {
    // Together 0.7 wide: they pass each other without ever being closer than that, less a little for their softness
    CHECK(track->closest > 0.7f - 0.15f);
    CHECK(flatDistance(a.position(), glm::vec3(6, 0, 0)) < 0.7f);
    CHECK(flatDistance(b.position(), glm::vec3(-6, 0, 0)) < 0.7f);
  });
}

// Three steps of 0.3 up to a platform: the character climbs them (its step height), stays on the ground there, and
// goes back down
TEST_CASE(nav_agent_follows_stairs_and_ramps_and_is_not_left_floating) {
  floorOf(engine, 40, 20);
  for (int i = 1; i <= 3; ++i) {
    const float top = 0.3f * static_cast<float>(i);
    engine.create(
        "Step",
        Desc("box").at(2.0f + 1.5f * static_cast<float>(i), top * 0.5f, 0).size(1.5f, top, 4).body(BodyType::Static));
  }
  engine.create("Platform", Desc("box").at(10, 0.45f, 0).size(7, 0.9f, 4).body(BodyType::Static));
  // A ramp up to a second platform to the west: 1.2 high over 6 (11 degrees)
  GameEntity ramp = engine.create("Ramp", Desc("box").at(-8, 0.5f, -8).size(6.1f, 0.2f, 4).body(BodyType::Static));
  ramp.setRotation(glm::vec3(0, 0, -11.3f)); // rising to the west
  engine.create("Top", Desc("box").at(-14, 0.6f, -8).size(7, 1.2f, 4).body(BodyType::Static));
  GameEntity agent = walker(engine, "Agent", -2, 0);
  GameEntity climber = walker(engine, "Climber", -4, -8);
  auto track = std::make_shared<Track>();
  steps.step(3, [&engine, agent, climber]() mutable {
    CHECK(buildMap(engine, 30.0f));
    CHECK(agent.moveTo(glm::vec3(11, 0.9f, 0)));
    CHECK(climber.moveTo(glm::vec3(-14, 1.2f, -8)));
  });
  steps.until(
      [agent, climber, track]() { return agent.agentState() == "arrived" && climber.agentState() == "arrived"; },
      "both climbers to arrive", 900);
  steps.step(30, [agent, climber]() {
    CHECK_NEAR(agent.position().y, 0.9f + 0.9f, 0.12f); // a capsule's middle above the platform's top
    CHECK(agent.onGround());
    CHECK_NEAR(climber.position().y, 0.9f + 1.2f, 0.12f);
    CHECK(climber.onGround());
  });
}

TEST_CASE(nav_agent_unreachable_stop_and_a_target_off_the_map) {
  floorOf(engine, 40, 40);
  // A closed room: ground inside, no way in
  engine.create("W1", Desc("box").at(10, 1, 7).size(6, 2, 0.5f).body(BodyType::Static));
  engine.create("W2", Desc("box").at(10, 1, 13).size(6, 2, 0.5f).body(BodyType::Static));
  engine.create("W3", Desc("box").at(7, 1, 10).size(0.5f, 2, 6).body(BodyType::Static));
  engine.create("W4", Desc("box").at(13, 1, 10).size(0.5f, 2, 6).body(BodyType::Static));
  GameEntity agent = walker(engine, "Agent", -5, -5);
  auto before = std::make_shared<glm::vec3>(0.0f);
  steps.step(3, [&engine, agent]() mutable {
    CHECK(buildMap(engine, 30.0f));
    CHECK(!agent.moveTo(glm::vec3(100, 0, 100))); // no ground within reach: refused, nothing changes
    CHECK_EQ(agent.agentState(), std::string("idle"));
    CHECK(agent.moveTo(glm::vec3(10, 0, 10)));
  });
  steps.until([agent]() { return agent.agentState() == "unreachable"; }, "the target to be reported unreachable", 120);
  steps.step(600, [agent]() {
    // It went to the nearest point it could reach and stays reported so
    CHECK_EQ(agent.agentState(), std::string("unreachable"));
    CHECK(flatDistance(agent.position(), glm::vec3(10, 0, 10)) < 8.0f);
    CHECK(flatDistance(agent.position(), glm::vec3(-5, 0, -5)) > 3.0f);
  });
  // Another target: it goes there, and stopMoving stops it
  steps.step(1, [agent, before]() mutable {
    CHECK(agent.moveTo(glm::vec3(-15, 0, -15)));
    CHECK_EQ(agent.agentState(), std::string("moving"));
    *before = agent.position();
  });
  steps.step(20, [agent, before]() mutable {
    CHECK(glm::length(agent.position() - *before) > 0.3f);
    agent.stopMoving();
    CHECK_EQ(agent.agentState(), std::string("idle"));
    *before = agent.position();
  });
  steps.step(30, [agent, before, &engine]() {
    CHECK(glm::length(agent.position() - *before) < 0.05f);
    CHECK_EQ(engine.get<CharacterController>(agent.id()).move, glm::vec3(0.0f));
    CHECK_EQ(agent.agentState(), std::string("idle"));
  });
}

// Tiles made again under a walking agent: the way goes on, and a wall that closes the straight way makes it go round
TEST_CASE(nav_agent_keeps_walking_through_a_rebuilt_map) {
  floorOf(engine, 60, 20);
  GameEntity agent = walker(engine, "Agent", -25, 0);
  auto track = std::make_shared<Track>();
  steps.step(3, [&engine, agent]() mutable {
    CHECK(engine.navigation().build(glm::vec3(-30, -1, -10), glm::vec3(30, 6, 10)));
    CHECK(agent.moveTo(glm::vec3(25, 0, 0)));
  });
  // Under it, with nothing changed
  steps.step(60, [&engine, agent]() {
    const glm::vec3 at = agent.position();
    CHECK(at.x > -23.0f);
    CHECK(engine.navigation().rebuild(at - glm::vec3(3, 1, 3), at + glm::vec3(3, 2, 3)));
  });
  // A wall across its way, ahead of it: x in [-0.5, 0.5], z in [-7, 7]; the map is made again there
  steps.step(30, [&engine, agent]() {
    engine.create("Wall", Desc("box").at(0, 1, 0).size(1, 2, 14).body(BodyType::Static));
    engine.getSystemManager().getSystem<NavigationSystem>().queueRebuild(glm::vec3(-3, -1, -9), glm::vec3(3, 3, 9));
    CHECK(agent.agentState() == "moving");
  });
  steps.until(
      [agent, track]() {
        const glm::vec3 at = agent.position();
        if (std::abs(at.x) < 0.4f && std::abs(at.z) < 7.0f)
          track->inWall += 1.0f;
        track->highest = std::max(track->highest, std::abs(at.z));
        return agent.agentState() == "arrived";
      },
      "the agent to arrive after the wall", 1500);
  steps.step(2, [agent, track]() {
    CHECK(flatDistance(agent.position(), glm::vec3(25, 0, 0)) < 0.7f);
    CHECK_EQ(track->inWall, 0.0f);
    CHECK(track->highest > 7.0f); // round the end of the wall
  });
}

// The whole map made again (a new crowd with it) while an agent walks: it joins the new one and goes on to its target
TEST_CASE(nav_agent_keeps_its_target_across_a_new_build) {
  floorOf(engine, 60, 20);
  GameEntity agent = walker(engine, "Agent", -20, 0);
  steps.step(3, [&engine, agent]() mutable {
    CHECK(engine.navigation().build(glm::vec3(-30, -1, -10), glm::vec3(30, 6, 10)));
    CHECK(agent.moveTo(glm::vec3(20, 0, 0)));
  });
  steps.step(60, [&engine, agent]() {
    CHECK(agent.position().x > -18.0f);
    CHECK(engine.navigation().build(glm::vec3(-30, -1, -10), glm::vec3(30, 6, 10)));
  });
  steps.step(30, [&engine, agent]() {
    CHECK_EQ(engine.getSystemManager().getSystem<NavigationSystem>().agentCount(), size_t(1));
    CHECK_EQ(agent.agentState(), std::string("moving"));
  });
  steps.until([agent]() { return agent.agentState() == "arrived"; }, "the agent to arrive", 900);
  steps.step(2, [agent]() { CHECK(flatDistance(agent.position(), glm::vec3(20, 0, 0)) < 0.7f); });
}

TEST_CASE(nav_agent_leaves_the_crowd_with_its_entity_or_component) {
  floorOf(engine, 30, 30);
  GameEntity a = walker(engine, "A", -5, 0);
  GameEntity b = walker(engine, "B", 5, 0);
  GameEntity c = walker(engine, "C", 0, 5);
  steps.step(3, [&engine]() mutable { CHECK(buildMap(engine)); });
  steps.step(3, [&engine, a, b, c]() mutable {
    CHECK_EQ(engine.getSystemManager().getSystem<NavigationSystem>().agentCount(), size_t(3));
    CHECK(a.moveTo(glm::vec3(10, 0, 0)));
    b.destroy();
    engine.removeComponent<NavAgent>(c.id());
  });
  steps.step(5, [&engine, a, c]() {
    CHECK_EQ(engine.getSystemManager().getSystem<NavigationSystem>().agentCount(), size_t(1));
    CHECK_EQ(c.agentState(), std::string("idle"));
    CHECK(a.agentState() == "moving"); // the others leaving did not stop it
  });
}

TEST_CASE(nav_agent_without_a_character_moves_the_transform_on_the_ground) {
  floorOf(engine, 30, 30);
  engine.create("Step", Desc("box").at(0, 0.1f, 0).size(4, 0.2f, 40).body(BodyType::Static)); // a low rise to cross
  GameEntity agent = engine.create("Agent", Desc().at(-8, 0, 0).agent());
  steps.step(3, [&engine, agent]() mutable {
    CHECK(buildMap(engine));
    CHECK(agent.moveTo(glm::vec3(8, 0, 0)));
  });
  auto topped = std::make_shared<float>(0.0f);
  steps.until(
      [agent, topped]() {
        *topped = std::max(*topped, agent.position().y);
        return agent.agentState() == "arrived";
      },
      "the agent to arrive", 600);
  steps.step(2, [agent, topped]() {
    CHECK(flatDistance(agent.position(), glm::vec3(8, 0, 0)) < 0.7f);
    CHECK_NEAR(agent.position().y, 0.0f, 0.05f); // at its feet, on the floor again
    CHECK_NEAR(*topped, 0.2f, 0.06f);            // and it was on the rise when it crossed it
    CHECK_NEAR(agent.forward().x, 1.0f, 0.1f);   // facing where it went
  });
}

TEST_CASE(nav_agent_scenes_keep_its_settings) {
  const std::string file = testing::tempDir("nav_agent_scene") + "/scene.json";
  NavAgent settings;
  settings.radius = 0.5f;
  settings.maxSpeed = 2.25f;
  settings.stoppingDistance = 1.5f;
  settings.avoidance = AgentAvoidance::High;
  settings.separation = 0.0f;
  settings.faceMovement = false;
  settings.turnSpeed = 90.0f;
  settings.heedCosts = false;
  settings.unstick = false;
  floorOf(engine, 30, 30);
  GameEntity agent = walker(engine, "Marked", -5, 0, settings);
  steps.step(3, [&engine, agent, file]() mutable {
    CHECK(buildMap(engine));
    CHECK(agent.moveTo(glm::vec3(5, 0, 0))); // where it goes is not part of the scene
    CHECK(testing::saveWholeScene(engine, file));
    std::ifstream in(file);
    const nlohmann::json scene = nlohmann::json::parse(in);
    bool found = false;
    for (const auto &saved : scene["entities"])
      if (saved["name"] == "Marked") {
        found = true;
        const auto &json = saved["components"]["NavAgent"];
        CHECK_EQ(json["avoidance"].get<std::string>(), std::string("high"));
        CHECK_EQ(json.size(), size_t(12)); // the settings only
      }
    CHECK(found);
    agent.destroy();
    engine.loadScene(file);
  });
  steps.until([&engine]() { return !engine.isLoadingScene(); }, "the scene to load", 300);
  steps.step(3, [&engine, settings]() {
    GameEntity loaded = engine.find("Marked");
    CHECK(loaded.valid());
    const NavAgent &now = engine.get<NavAgent>(loaded.id());
    CHECK(now == settings);
    CHECK_EQ(loaded.agentState(), std::string("idle"));
  });
}

TEST_CASE(nav_agent_can_see_in_the_open_not_behind_a_wall_nor_out_of_view) {
  floorOf(engine, 40, 40);
  GameEntity viewer = engine.create("Viewer", Desc().at(0, 0.9f, 0).character()); // faces -Z
  GameEntity ahead = engine.create("Ahead", Desc().at(0, 0.9f, -6).character());
  GameEntity behind = engine.create("Behind", Desc().at(0, 0.9f, 6).character());
  GameEntity side = engine.create("Side", Desc().at(6, 0.9f, -1).character());
  GameEntity far = engine.create("Far", Desc().at(0, 0.9f, -30).character());
  steps.step(3, [viewer, ahead, behind, side, far]() {
    CHECK(viewer.canSee(ahead));
    CHECK(!viewer.canSee(behind)); // outside the 120 degrees
    CHECK(!viewer.canSee(side));   // 80 degrees off the front
    CHECK(!viewer.canSee(far));    // past the default range of 20
    SightOptions narrow;
    narrow.angle = 20.0f;
    CHECK(viewer.canSee(ahead, narrow));
    narrow.angle = 360.0f;
    CHECK(viewer.canSee(behind, narrow)); // all around
    SightOptions near;
    near.range = 5.0f;
    CHECK(!viewer.canSee(ahead, near));
    near.range = 7.0f;
    CHECK(viewer.canSee(ahead, near));
    CHECK_NEAR(viewer.distanceTo(ahead), 6.0f, 1e-3f);
  });
  // A trigger zone between the two does not block the view; a wall does
  steps.step(1, [&engine]() {
    GameEntity zone = engine.create("Zone", Desc("box").at(0, 1, -3).size(4, 2, 1).body(BodyType::Static));
    engine.get<RigidBody>(zone.id()).sensor = true;
  });
  steps.step(3, [&engine, viewer, ahead]() {
    CHECK(viewer.canSee(ahead));
    engine.create("Wall", Desc("box").at(0, 1, -3).size(4, 2, 0.5f).body(BodyType::Static));
  });
  steps.step(3, [viewer, ahead, behind]() {
    CHECK(!viewer.canSee(ahead));
    SightOptions all;
    all.angle = 360.0f;
    CHECK(viewer.canSee(behind, all)); // the wall is not in that line
    CHECK(!ahead.canSee(viewer));      // facing -Z, the viewer is behind it
  });
}

// ---- The enemy knights of the character scene (scripts/enemy_knight.lua) against the player (scripts/knight.lua) ----

namespace {
void pushKey(SDL_Scancode scancode, bool down) {
  SDL_Event event{};
  event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
  event.key.windowID = testing::ui::windowId();
  event.key.scancode = scancode;
  event.key.down = down;
  SDL_PushEvent(&event);
}

void pushButton(int which, bool down) {
  SDL_Event event{};
  event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
  event.button.windowID = testing::ui::windowId();
  event.button.button = static_cast<Uint8>(which);
  event.button.down = down;
  SDL_PushEvent(&event);
}

// The scene loaded, the other enemies out of the way, the probe in, and Enemy 1 on the +X side of the knight, facing it
// from `distance` away. The knight faces +X (its way to the enemy), where nothing stands between them.
void setUpDuel(Engine &engine, testing::Steps &steps, float distance) {
  engine.loadGameLayer("../assets/games/knight/game.json");
  engine.loadScene("../assets/games/knight/scenes/character.json");
  steps.until([&engine]() { return !engine.isLoadingScene() && engine.find("Enemy 1 Model").valid(); },
              "the scene to load", 300);
  steps.step(10, [&engine, distance]() {
    for (const char *name : {"Enemy 2", "Enemy 2 Model", "Enemy 3", "Enemy 3 Model"})
      engine.find(name).destroy();
    EntityDesc probe;
    probe.script = "../tests/fixtures/knight_probe.lua";
    engine.create("Probe", probe);
    GameEntity knight = engine.find("Knight");
    knight.setRotation(glm::vec3(0, 270, 0)); // forward is +X
    GameEntity enemy = engine.find("Enemy 1");
    enemy.setPosition(glm::vec3(distance, 0.95f, 0));
    enemy.setRotation(glm::vec3(0, 90, 0)); // facing -X, at the knight
  });
  steps.step(5, [&engine]() {
    CHECK_EQ(engine.find("Probe").position().x, 100.0f); // the full health the knight has
  });
}
} // namespace

// An enemy that sees the knight comes for it around the level, swings when it is in reach, and the knight loses health:
// 20 a blow, when the blade of its swing (a Hitbox on its sword hand) passes through the knight. The dummy of the scene
// stays out of it.
TEST_CASE(knight_example_enemy_notices_chases_and_hurts_the_player_input) {
  setUpDuel(engine, steps, 8.0f);
  auto closest = std::make_shared<float>(1000.0f);
  auto swung = std::make_shared<bool>(false);
  engine.onAnimationStateChanged(
      [swung](const GameEntity &entity, const std::string &, const std::string &to, const std::string &layer) {
        if (entity.name() == "Enemy 1 Model" && layer == "upper" && to == "attack")
          *swung = true;
      });
  steps.step(30, [&engine]() {
    GameEntity enemy = engine.find("Enemy 1");
    CHECK_EQ(enemy.agentState(), std::string("moving")); // it noticed and is coming
    CHECK(glm::length(enemy.agentVelocity()) > 0.5f);
    CHECK(engine.find("Enemy 1 Model").param("speed") > 0.5f); // and its legs run
  });
  steps.until(
      [&engine, closest]() {
        *closest = std::min(*closest, engine.find("Enemy 1").distanceTo(engine.find("Knight")));
        return engine.find("Probe").position().y >= 1.0f;
      },
      "the knight to be hurt", 900);
  steps.step(2, [&engine, closest, swung]() {
    CHECK(*swung);
    CHECK(*closest > 0.7f && *closest < 1.6f); // it stopped in reach of the sword, not inside the knight
    CHECK_EQ(engine.find("Probe").position().x, 80.0f);
    CHECK_EQ(engine.find("Probe").position().z, 0.0f); // nothing was blocked
    CHECK_EQ(engine.find("Knight Model").animationLayerState("hit"), std::string("flinch"));
  });
  // The blade is inside the knight for several frames of the window, and still it is one blow: the sweep reports each
  // target once per swing (the next swing is 1.2 s away)
  steps.step(20, [&engine]() { CHECK_EQ(engine.find("Probe").position().y, 1.0f); });
  // It goes on swinging at it, and the knight finally falls and gets up again
  steps.until([&engine]() { return engine.find("Knight Model").isRagdoll(); }, "the knight to fall", 1500);
  steps.step(2, [&engine]() { CHECK_EQ(engine.find("Probe").position().x, 0.0f); });
  steps.until([&engine]() { return !engine.find("Knight Model").isRagdoll(); }, "the knight to get up", 600);
  steps.step(5, [&engine]() { CHECK_EQ(engine.find("Probe").position().x, 100.0f); });
}

// Facing the enemy with the shield up, its swings do no harm; the one it lands from behind does
TEST_CASE(knight_example_blocks_the_enemys_swings_facing_it_input) {
  setUpDuel(engine, steps, 7.0f);
  steps.step(1, []() { pushButton(SDL_BUTTON_RIGHT, true); });
  steps.until([&engine]() { return engine.find("Probe").position().z >= 2.0f; }, "two swings to be blocked", 900);
  steps.step(3, [&engine]() {
    CHECK_EQ(engine.find("Probe").position().x, 100.0f); // no damage
    CHECK_EQ(engine.find("Probe").position().y, 0.0f);
    const glm::vec3 apart = engine.find("Enemy 1").position() - engine.find("Knight").position();
    CHECK(apart.x > 0.5f && apart.x < 1.7f); // at the shield
    CHECK_EQ(engine.find("Knight Model").animationLayerState("upper"), std::string("blocking"));
    // Turned away, the same blow is a hit: the shield only covers what is in front of it
    engine.find("Knight").setRotation(glm::vec3(0, 90, 0));
  });
  steps.until([&engine]() { return engine.find("Probe").position().y >= 1.0f; }, "a swing to land from behind", 600);
  steps.step(2, [&engine]() {
    CHECK_EQ(engine.find("Probe").position().x, 80.0f);
    pushButton(SDL_BUTTON_RIGHT, false);
  });
}

namespace {
// The enemy raises its sword, `framesLater` frames on the knight dodges, and the swing runs its course. The dodge keeps
// the knight unhurtable for about a quarter of a second (`invulnerable` in animators/knight.json) and the sword's
// damage window opens half a second after it is raised: a dodge 24 frames in covers it, one 10 frames in is over
// before.
void dodgeAfterTheSwordRises(Engine &engine, testing::Steps &steps, int framesLater, bool expectDodged) {
  setUpDuel(engine, steps, 7.0f);
  auto raised = std::make_shared<bool>(false);
  engine.onAnimationStateChanged(
      [raised](const GameEntity &entity, const std::string &, const std::string &to, const std::string &layer) {
        if (entity.name() == "Enemy 1 Model" && layer == "upper" && to == "attack")
          *raised = true;
      });
  steps.until([raised]() { return *raised; }, "the enemy to raise its sword", 900);
  steps.step(framesLater, []() { pushKey(SDL_SCANCODE_Q, true); });
  steps.step(2, []() { pushKey(SDL_SCANCODE_Q, false); });
  steps.until([&engine]() { return engine.find("Enemy 1 Model").animationLayerState("upper") == "none"; },
              "the swing to end", 120);
  steps.step(3, [&engine, expectDodged]() {
    const GameEntity probe = engine.find("Probe");
    CHECK_EQ(probe.scale().x, expectDodged ? 1.0f : 0.0f); // the blow found it, and was dodged or not
    CHECK_EQ(probe.position().y, expectDodged ? 0.0f : 1.0f);
    CHECK_EQ(probe.position().x, expectDodged ? 100.0f : 80.0f);
  });
}
} // namespace

// A dodge started at the right moment is over the swing's blow: it lands on a knight that cannot be hurt
TEST_CASE(knight_example_dodges_the_enemys_swing_input) { dodgeAfterTheSwordRises(engine, steps, 24, true); }

// ...and one too early is over before the blow, which hurts
TEST_CASE(knight_example_dodging_too_early_is_hurt_input) { dodgeAfterTheSwordRises(engine, steps, 10, false); }

// Thirty agents sent after the knight over the character scene: all of them get there without standing on one another,
// and the crowd's step stays cheap (its times are printed: they are timings, not checks)
TEST_CASE(nav_agent_thirty_chasers_surround_a_target_without_overlapping) {
  engine.loadGameLayer("../assets/games/knight/game.json");
  engine.loadScene("../assets/games/knight/scenes/character.json");
  steps.until([&engine]() { return !engine.isLoadingScene() && engine.find("Knight Model").valid(); },
              "the scene to load", 300);
  auto chasers = std::make_shared<std::vector<GameEntity>>();
  auto spent = std::make_shared<double>(0.0);
  auto frames = std::make_shared<int>(0);
  auto closest = std::make_shared<float>(1000.0f);
  auto worst = std::make_shared<double>(0.0);
  steps.step(20, [&engine, chasers]() {
    for (const char *name :
         {"Enemy 1", "Enemy 1 Model", "Enemy 2", "Enemy 2 Model", "Enemy 3", "Enemy 3 Model", "Dummy", "Dummy Model"})
      engine.find(name).destroy();
    NavAgent settings;
    settings.maxSpeed = 3.0f;
    for (int i = 0; i < 30; ++i) {
      const float x = -15.0f + 3.0f * static_cast<float>(i % 10), z = 14.0f + 1.6f * static_cast<float>(i / 10);
      chasers->push_back(walker(engine, "Chaser", x, z, settings));
    }
  });
  steps.step(
      5, [&engine]() { CHECK_EQ(engine.getSystemManager().getSystem<NavigationSystem>().agentCount(), size_t(30)); });
  steps.until(
      [&engine, chasers, spent, frames, closest, worst]() {
        const glm::vec3 target = engine.find("Knight").position();
        for (GameEntity &chaser : *chasers) {
          if (*frames % 15 == 0)
            chaser.moveTo(target);
        }
        // While they walk (the first 5 seconds), and the worst frame of all
        if (*frames > 30 && *frames <= 330)
          *spent += engine.getSystemManager().getSystem<NavigationSystem>().getAgentMilliseconds();
        *worst = std::max(*worst, static_cast<double>(
                                      engine.getSystemManager().getSystem<NavigationSystem>().getAgentMilliseconds()));
        if (*frames > 200) {
          for (size_t i = 0; i < chasers->size(); ++i)
            for (size_t j = i + 1; j < chasers->size(); ++j)
              *closest = std::min(*closest, flatDistance((*chasers)[i].position(), (*chasers)[j].position()));
        }
        if (*frames == 150) {
          int moving = 0;
          for (const GameEntity &chaser : *chasers)
            moving += chaser.agentState() == "moving" ? 1 : 0;
          CHECK(moving >= 25); // most are still on their way, so the timing is of a crowd at work
        }
        return ++*frames >= 900;
      },
      "the chase to run", 1000);
  steps.step(1, [&engine, chasers, spent, closest, worst]() {
    float farthest = 0.0f;
    for (const GameEntity &chaser : *chasers) {
      CHECK(chaser.position().y > 0.5f && chaser.position().y < 1.5f); // on the floor, none flung or fallen
      farthest = std::max(farthest, flatDistance(chaser.position(), engine.find("Knight").position()));
    }
    CHECK(farthest < 6.0f); // all around it
    CHECK(*closest > 0.7f - 0.2f);
    std::printf("nav_agent: 30 chasers, crowd step %.3f ms per frame on average while walking, %.3f ms at worst, "
                "closest pair %.2f\n",
                *spent / 300.0, *worst, static_cast<double>(*closest));
  });
}

// Lock-on in the example (scripts/knight.lua): Tab locks the camera on the dummy in front, the knight keeps facing it
// while it strafes, and Tab again lets go
TEST_CASE(knight_example_locks_on_and_strafes_facing_the_target_input) {
  engine.loadGameLayer("../assets/games/knight/game.json");
  engine.loadScene("../assets/games/knight/scenes/character.json");
  steps.until([&engine]() { return !engine.isLoadingScene() && engine.find("Dummy").valid(); }, "the scene to load",
              300);
  steps.step(30, []() { pushKey(SDL_SCANCODE_TAB, true); });
  steps.step(2, [&engine]() {
    pushKey(SDL_SCANCODE_TAB, false);
    CHECK(engine.camera().lockTarget() == engine.find("Dummy"));
    CHECK(engine.find("Lock Marker").valid());
    pushKey(SDL_SCANCODE_D, true); // strafes to the right of the camera
  });
  steps.step(60, [&engine]() {
    pushKey(SDL_SCANCODE_D, false);
    GameEntity knight = engine.find("Knight");
    glm::vec3 toward = engine.find("Dummy").position() - knight.position();
    toward.y = 0.0f;
    CHECK(knight.position().x > 0.8f);                                // it went right
    CHECK(glm::dot(glm::normalize(toward), knight.forward()) > 0.9f); // still facing the dummy
    pushKey(SDL_SCANCODE_TAB, true);
  });
  steps.step(2, [&engine]() {
    pushKey(SDL_SCANCODE_TAB, false);
    CHECK(!engine.camera().lockTarget().valid());
  });
}

// ---- Agents of several sizes

namespace {
constexpr float kTrollRadius = 1.2f, kTrollHeight = 3.5f;
const NavigationAgentSize kTroll{kTrollRadius, kTrollHeight};

GameEntity troll(Engine &engine, const char *name, float x, float z) {
  NavAgent settings;
  settings.radius = kTrollRadius;
  settings.height = kTrollHeight;
  GameEntity entity = engine.create(name, Desc().at(x, kTrollHeight * 0.5f, z).character().agent(settings));
  CharacterController &body = engine.get<CharacterController>(entity.id());
  body.radius = kTrollRadius;
  body.height = kTrollHeight;
  return entity;
}

bool buildBothMaps(Engine &engine) {
  NavigationSettings settings;
  settings.sizes = {kTroll};
  return engine.navigation().build(glm::vec3(-20, -1, -20), glm::vec3(20, 6, 20), settings);
}

// A wall along x = 0 with a door 1.4 wide at z = 0 and a gate 4 wide at z = 9
void wallWithADoorAndAGate(Engine &engine) {
  floorOf(engine, 30, 30);
  const auto wall = [&](float from, float to) {
    engine.create("Wall", Desc("box").at(0, 2, (from + to) * 0.5f).size(1, 4, to - from).body(BodyType::Static));
  };
  wall(-15.0f, -0.7f);
  wall(0.7f, 7.0f);
  wall(11.0f, 15.0f);
}
} // namespace

TEST_CASE(nav_sizes_each_agent_takes_the_way_it_fits_through) {
  wallWithADoorAndAGate(engine);
  GameEntity guard = walker(engine, "Guard", -6, -1);
  GameEntity big = troll(engine, "Troll", -6, 3);
  auto guardAt = std::make_shared<float>(100.0f), bigAt = std::make_shared<float>(100.0f);
  steps.step(3, [&engine, guard, big]() mutable {
    CHECK(buildBothMaps(engine));
    const auto widest = [](const std::vector<glm::vec3> &path) {
      float z = 0.0f;
      for (const glm::vec3 &point : path)
        z = std::max(z, point.z);
      return z;
    };
    const glm::vec3 from(-6, 0, 0), to(6, 0, 0);
    const auto direct = engine.navigation().findPath(from, to), large = engine.navigation().findPath(from, to, kTroll);
    CHECK(!direct.empty() && widest(direct) < 1.0f);
    CHECK(!large.empty() && widest(large) > 7.0f);
    CHECK(engine.navigation().isWalkable(glm::vec3(0, 0, 0)));
    CHECK(!engine.navigation().isWalkable(glm::vec3(0, 0, 0), kTroll));
    CHECK(engine.navigation().isWalkable(glm::vec3(0, 0, 9), kTroll));
    const auto nearest = engine.navigation().nearestWalkable(glm::vec3(-0.9f, 0, 4), 2.0f, kTroll);
    CHECK(nearest && nearest->x < -1.5f); // half the wall, and its radius
    // A size there is no map of: the next one up, and the widest past that
    CHECK(engine.navigation().isWalkable(glm::vec3(0, 0, 0), NavigationAgentSize{0.2f, 1.0f}));
    CHECK(!engine.navigation().isWalkable(glm::vec3(0, 0, 0), NavigationAgentSize{0.6f, 1.8f}));
    CHECK(!engine.navigation().isWalkable(glm::vec3(0, 0, 0), NavigationAgentSize{3.0f, 9.0f}));
    CHECK(guard.moveTo(glm::vec3(6, 0, -1)));
    CHECK(big.moveTo(glm::vec3(6, 0, 3)));
  });
  steps.until(
      [=]() {
        if (std::abs(guard.position().x) < 0.3f)
          *guardAt = guard.position().z;
        if (std::abs(big.position().x) < 0.3f)
          *bigAt = big.position().z;
        return guard.agentState() == "arrived" && big.agentState() == "arrived";
      },
      "both to arrive", 1500);
  steps.step(1, [=]() {
    CHECK(std::abs(*guardAt) < 0.7f);       // by the door
    CHECK(*bigAt > 7.0f && *bigAt < 11.0f); // by the gate
    CHECK(flatDistance(big.position(), glm::vec3(6, 0, 3)) < 0.8f);
  });
}

// The way between a low ceiling and the floor is for those it is high enough for
TEST_CASE(nav_sizes_tall_agents_keep_out_from_under_low_ceilings) {
  floorOf(engine, 30, 30);
  engine.create("Ceiling", Desc("box").at(0, 2.7f, 0).size(6, 0.4f, 30).body(BodyType::Static)); // 2.5 above the floor
  steps.step(3, [&engine]() {
    CHECK(buildBothMaps(engine));
    const glm::vec3 from(-8, 0, 0), to(8, 0, 0);
    CHECK(!engine.navigation().findPath(from, to).empty());
    CHECK(engine.navigation().findPath(from, to, kTroll).empty());
    CHECK(engine.navigation().findPath(from, to, NavigationAgentSize{0.35f, 3.0f}).empty());
  });
}

TEST_CASE(nav_sizes_a_target_where_it_does_not_fit) {
  floorOf(engine, 30, 30);
  // A corridor 1.6 wide, from x = 3 on
  engine.create("Left", Desc("box").at(8, 2, -1.8f).size(10, 4, 2).body(BodyType::Static));
  engine.create("Right", Desc("box").at(8, 2, 1.8f).size(10, 4, 2).body(BodyType::Static));
  GameEntity big = troll(engine, "Troll", -6, 0);
  steps.step(3, [&engine, big]() mutable {
    CHECK(buildBothMaps(engine));
    CHECK(big.moveTo(glm::vec3(5, 0.9f, 0))); // a player's middle, two units in
    CHECK_EQ(big.agentState(), std::string("unreachable"));
  });
  steps.step(400, [big]() mutable {
    CHECK_EQ(big.agentState(), std::string("unreachable"));
    CHECK(flatDistance(big.position(), glm::vec3(5, 0, 0)) < 5.0f); // before the corridor, or beside it
    CHECK(glm::length(big.agentVelocity()) < 0.3f);
    CHECK(big.moveTo(glm::vec3(-6, 0, 0))); // and it goes on from there
    CHECK_EQ(big.agentState(), std::string("moving"));
    CHECK(!big.moveTo(glm::vec3(60, 0, 0))); // off every map
  });
  steps.until([big]() { return big.agentState() == "arrived"; }, "the troll to be back", 900);
}

// They are in crowds of their own, and do not walk through each other all the same
TEST_CASE(nav_sizes_agents_of_different_sizes_go_around_each_other) {
  floorOf(engine, 30, 30);
  GameEntity big = troll(engine, "Troll", 0, 0);
  GameEntity guard = walker(engine, "Guard", -7, 0.05f);
  auto closest = std::make_shared<float>(100.0f), aside = std::make_shared<float>(0.0f);
  steps.step(3, [&engine, guard]() mutable {
    CHECK(buildBothMaps(engine));
    CHECK(guard.moveTo(glm::vec3(7, 0, 0)));
  });
  steps.until(
      [=]() {
        *closest = std::min(*closest, flatDistance(guard.position(), big.position()));
        *aside = std::max(*aside, std::abs(guard.position().z));
        return guard.agentState() == "arrived";
      },
      "the guard to get past the troll", 900);
  steps.step(1, [=]() mutable {
    CHECK(*closest > kTrollRadius + 0.35f - 0.15f);
    CHECK(*aside > 1.2f);
    CHECK(flatDistance(big.position(), glm::vec3(0)) < 0.5f); // it was not pushed along
    *closest = 100.0f;
    CHECK(guard.moveTo(glm::vec3(-7, 0, 0))); // and head-on, both walking
    CHECK(big.moveTo(glm::vec3(5, 0, 0)));
  });
  steps.until(
      [=]() {
        *closest = std::min(*closest, flatDistance(guard.position(), big.position()));
        return guard.agentState() == "arrived" && big.agentState() == "arrived";
      },
      "both to pass", 1200);
  steps.step(1, [=]() { CHECK(*closest > kTrollRadius + 0.35f - 0.15f); });
}

// A crowd around its target pushes it, and it arrives all the same
TEST_CASE(nav_sizes_a_big_agent_arrives_among_small_ones) {
  floorOf(engine, 30, 30);
  GameEntity big = troll(engine, "Troll", -8, 0);
  for (const glm::vec2 at : {glm::vec2(4.2f, 0.0f), glm::vec2(3.0f, 2.4f), glm::vec2(3.0f, -2.4f)})
    walker(engine, "Guard", at.x, at.y);
  steps.step(3, [&engine, big]() mutable {
    CHECK(buildBothMaps(engine));
    CHECK(big.moveTo(glm::vec3(2, 0, 0)));
  });
  steps.until([big]() { return big.agentState() == "arrived"; }, "the troll to arrive", 700);
}

TEST_CASE(nav_sizes_an_agent_that_grows_changes_maps) {
  wallWithADoorAndAGate(engine);
  GameEntity guard = walker(engine, "Guard", -6, 0);
  auto farthest = std::make_shared<float>(0.0f);
  steps.step(3, [&engine, guard]() mutable {
    CHECK(buildBothMaps(engine));
    CHECK(guard.moveTo(glm::vec3(6, 0, 0)));
  });
  steps.step(20, [&engine, guard]() {
    engine.get<NavAgent>(guard.id()).radius = kTrollRadius;
    engine.navigation().markDirty(); // the maps are made again meanwhile
  });
  steps.until(
      [=]() {
        *farthest = std::max(*farthest, guard.position().z);
        return guard.agentState() == "arrived";
      },
      "it to arrive", 1500);
  steps.step(1, [&engine, farthest]() {
    CHECK(*farthest > 7.0f); // by the gate
    CHECK_EQ(engine.navigation().settings().sizes.size(), size_t(1));
  });
}

TEST_CASE(nav_sizes_every_map_is_rebuilt_and_has_the_links) {
  wallWithADoorAndAGate(engine);
  // Across the wall where there is no opening, for whoever has ground 0.6 from its ends
  GameEntity link = engine.create("Link", Desc().at(-1.0f, 0, -8));
  NavLink over;
  over.to = glm::vec3(2, 0, 0);
  link.setNavLink(over);
  Engine *game = &engine;
  const auto path = [game](const std::optional<NavigationAgentSize> &size, float z) {
    return game->navigation().findPath(glm::vec3(-6, 0, z), glm::vec3(6, 0, z), size);
  };
  const auto crosses = [](const std::vector<glm::vec3> &points, float low, float high) {
    for (size_t i = 1; i < points.size(); ++i)
      if (points[i - 1].x < 0.0f && points[i].x >= 0.0f) {
        const float z =
            glm::mix(points[i - 1].z, points[i].z, -points[i - 1].x / std::max(points[i].x - points[i - 1].x, 1e-3f));
        return z > low && z < high;
      }
    return false;
  };
  steps.step(3, [=] {
    CHECK(buildBothMaps(*game));
    CHECK(crosses(path({}, -8), -8.5f, -7.5f));
    CHECK(crosses(path(kTroll, -8), 7.0f, 11.0f)); // its ground is 1.7 from the wall's middle: the link is out of reach
    NavLink wide = game->get<NavLink>(game->find("Link").id());
    wide.radius = 1.5f;
    game->find("Link").setNavLink(wide);
  });
  steps.step(60, [=] { CHECK(crosses(path(kTroll, -8), -9.0f, -7.0f)); });
  steps.step(0, [=] {
    game->find("Link").removeNavLink();
    // The gate is walled up
    game->create("Gate", Desc("box").at(0, 2, 9).size(1, 4, 4).body(BodyType::Static));
    CHECK(game->navigation().rebuild(glm::vec3(-0.5f, 0, 7), glm::vec3(0.5f, 4, 11)));
  });
  steps.step(60, [=] {
    CHECK(path(kTroll, 0).empty());
    CHECK(crosses(path({}, 0), -0.7f, 0.7f));
  });
}

// A rat's map has ground where the first one has none: that is where it goes, not to the guard's nearest
TEST_CASE(nav_sizes_a_small_agent_gets_into_a_crawlspace) {
  floorOf(engine, 30, 30);
  // A block 8 wide on x, off the floor by 0.8: only the rat gets under it, and the guards on top of it do not count
  engine.create("Block", Desc("box").at(4, 2.8f, 0).size(8, 4, 30).body(BodyType::Static));
  const NavigationAgentSize rat{0.2f, 0.5f};
  NavAgent settings;
  settings.radius = rat.radius;
  settings.height = rat.height;
  GameEntity small = engine.create("Rat", Desc().at(-5, 0, 0).agent(settings));
  GameEntity guard = walker(engine, "Guard", -5, 4);
  steps.step(3, [&engine, small, guard, rat]() mutable {
    NavigationSettings both;
    both.sizes = {rat};
    CHECK(engine.navigation().build(glm::vec3(-20, -1, -20), glm::vec3(20, 8, 20), both));
    for (const float x : {0.5f, 4.0f}) { // within a unit of the guard's ground, and far from it
      const glm::vec3 under(x, 0, 0);
      CHECK(!engine.navigation().isWalkable(under));
      CHECK(engine.navigation().isWalkable(under, rat));
      const auto nearest = engine.navigation().nearestWalkable(under, 1.0f, rat);
      CHECK(nearest && flatDistance(*nearest, under) < 0.05f);
      const auto path = engine.navigation().findPath(glm::vec3(-5, 0, 0), under, rat);
      CHECK(!path.empty() && flatDistance(path.back(), under) < 0.05f);
    }
    CHECK(small.moveTo(glm::vec3(0.5f, 0, 0)));
    CHECK(guard.moveTo(glm::vec3(4, 0, 4))); // as near as it gets
    CHECK_EQ(guard.agentState(), std::string("unreachable"));
  });
  steps.until([small]() { return small.agentState() == "arrived"; }, "the rat to be under the block", 600);
  steps.step(1, [small, guard]() {
    CHECK(flatDistance(small.position(), glm::vec3(0.5f, 0, 0)) < 0.5f); // its stoppingDistance is 0.4
    CHECK(guard.position().x < 0.0f);
  });
}

// On the way to a place with no ground for its new size anywhere near: it stops, and says so
TEST_CASE(nav_sizes_an_agent_that_grows_with_nowhere_to_go_stops) {
  floorOf(engine, 60, 60);
  // A field of pillars from x = 0 on, with 1.5 between them
  for (int x = 0; x < 14; ++x)
    for (int z = -8; z <= 8; ++z)
      engine.create("Pillar",
                    Desc("box").at(1.0f + 2.0f * x, 2, 2.0f * z + 1.0f).size(0.5f, 4, 0.5f).body(BodyType::Static));
  GameEntity guard = walker(engine, "Guard", -6, 0);
  steps.step(3, [&engine, guard]() mutable {
    NavigationSettings settings;
    settings.sizes = {kTroll};
    CHECK(engine.navigation().build(glm::vec3(-15, -1, -17), glm::vec3(28, 6, 17), settings));
    CHECK(guard.moveTo(glm::vec3(16, 0, 0)));
    CHECK_EQ(guard.agentState(), std::string("moving"));
  });
  steps.step(20, [&engine, guard]() { engine.get<NavAgent>(guard.id()).radius = kTrollRadius; });
  steps.step(60, [&engine, guard]() mutable {
    CHECK_EQ(guard.agentState(), std::string("unreachable"));
    CHECK(glm::length(guard.agentVelocity()) < 0.1f);
    CHECK(guard.position().x < 0.0f);
    engine.get<NavAgent>(guard.id()).radius = 0.35f;
    CHECK(guard.moveTo(glm::vec3(3, 0, 0)));
  });
  steps.until([guard]() { return guard.agentState() == "arrived"; }, "it to arrive, small again", 900);
}

// Grown where its new size has no ground within a unit: it walks out, and not at a crawl
TEST_CASE(nav_sizes_an_agent_that_grows_beside_a_wall_walks_away) {
  floorOf(engine, 30, 30);
  engine.create("Left", Desc("box").at(-6, 2, -1.6f).size(6, 4, 2).body(BodyType::Static)); // a corridor 1.2 wide
  engine.create("Right", Desc("box").at(-6, 2, 1.6f).size(6, 4, 2).body(BodyType::Static));
  GameEntity guard = walker(engine, "Guard", -4.2f, 0);
  steps.step(3, [&engine]() { CHECK(buildBothMaps(engine)); });
  steps.step(5, [&engine, guard]() mutable {
    engine.get<NavAgent>(guard.id()).radius = kTrollRadius; // the body stays as thin as it was
    CHECK(guard.moveTo(glm::vec3(6, 0, 0)));
  });
  steps.until([guard]() { return guard.agentState() == "arrived"; }, "it to arrive", 600);
}

namespace {
const NavigationAgentSize kGiant{5.0f, 9.0f};

GameEntity giant(Engine &engine, const char *name, float x, float z) {
  NavAgent settings;
  settings.radius = kGiant.radius;
  settings.height = kGiant.height;
  settings.maxSpeed = 5.0f;
  return engine.create(name, Desc().at(x, 0, z).agent(settings));
}

bool buildForGiants(Engine &engine) {
  NavigationSettings settings;
  settings.sizes = {kGiant};
  return engine.navigation().build(glm::vec3(-40, -1, -40), glm::vec3(40, 12, 40), settings);
}
} // namespace

// Two giants meet head-on: each sees the other before they touch, whatever their size
TEST_CASE(nav_sizes_giants_see_each_other) {
  floorOf(engine, 80, 80);
  GameEntity one = giant(engine, "One", -14, 0.2f), two = giant(engine, "Two", 14, -0.2f);
  auto closest = std::make_shared<float>(100.0f);
  steps.step(3, [&engine, one, two]() mutable {
    CHECK(buildForGiants(engine));
    CHECK(one.moveTo(glm::vec3(18, 0, 0)));
    CHECK(two.moveTo(glm::vec3(-18, 0, 0)));
  });
  steps.until(
      [=]() {
        *closest = std::min(*closest, flatDistance(one.position(), two.position()));
        return one.position().x > 8.0f && two.position().x < -8.0f;
      },
      "the giants to pass", 1000);
  steps.step(1, [=]() { CHECK(*closest > 9.5f); });
}

TEST_CASE(nav_sizes_a_person_sees_a_giant) {
  floorOf(engine, 80, 80);
  GameEntity big = giant(engine, "Giant", 0, 0);
  GameEntity guard = walker(engine, "Guard", -10, 0.2f);
  auto closest = std::make_shared<float>(100.0f);
  steps.step(3, [&engine, guard]() mutable {
    CHECK(buildForGiants(engine));
    CHECK(guard.moveTo(glm::vec3(10, 0, 0)));
  });
  steps.until(
      [=]() {
        *closest = std::min(*closest, flatDistance(big.position(), guard.position()));
        return guard.agentState() == "arrived";
      },
      "the guard to get around the giant", 1000);
  steps.step(1, [=]() { CHECK(*closest > 5.0f); });
}

// Tiles made on the other thread: every map gets its turn, also while more keep coming, and the map may go meanwhile
TEST_CASE(nav_sizes_tiles_in_the_background_go_to_every_map) {
  floorOf(engine, 60, 60);
  steps.step(3, [&engine]() {
    NavigationSystem &navigation = engine.getSystemManager().getSystem<NavigationSystem>();
    const glm::vec3 low(-30, -1, -30), high(30, 8, 30);
    NavigationSettings settings;
    settings.sizes = {kTroll};
    const auto updateUntil = [&](const std::function<bool()> &done) {
      for (int i = 0; i < 4000 && !done(); ++i) {
        navigation.update(true);
        SDL_Delay(1);
      }
      return done();
    };
    const auto idle = [&] { return navigation.pendingTiles() == 0; };
    CHECK(navigation.build(low, high, settings));
    GameEntity wall = engine.create("Wall", Desc("box").at(0, 1, 0).size(1, 2, 40).body(BodyType::Static));
    CHECK(navigation.queueRebuild(low, high));
    CHECK(updateUntil(idle));
    CHECK(!navigation.isWalkable(glm::vec3(0)));
    CHECK(!navigation.isWalkable(glm::vec3(0), kTroll));
    CHECK(navigation.isWalkable(glm::vec3(1.2f, 0, 0)));
    CHECK(!navigation.isWalkable(glm::vec3(1.2f, 0, 0), kTroll));

    // The whole level is queued again before every step, so the first map is never done
    wall.destroy();
    CHECK(updateUntil([&] {
      navigation.queueRebuild(low, high);
      return navigation.isWalkable(glm::vec3(0), kTroll);
    }));
    CHECK(updateUntil(idle));

    // The maps go, or are others, while tiles of either are being made
    for (int steps = 1; steps <= 4; ++steps) {
      CHECK(navigation.queueRebuild(low, high));
      for (int i = 0; i < steps; ++i) {
        navigation.update(true);
        SDL_Delay(4);
      }
      CHECK(navigation.build(low, high)); // one map: it was the second one's turn, maybe
      CHECK_EQ(navigation.pendingTiles(), size_t(0));
      navigation.update(true);
      CHECK(navigation.build(low, high, settings));
    }
    CHECK(navigation.queueRebuild(low, high));
    navigation.update(true);
    navigation.clear();
    navigation.update(true);
    CHECK_EQ(navigation.pendingTiles(), size_t(0));
  });
}

// A link wide enough for it: the troll itself goes over, and one that grows on the way is on its new map after it
TEST_CASE(nav_sizes_a_big_agent_crosses_a_link) {
  floorOf(engine, 30, 30);
  engine.create("Wall", Desc("box").at(0, 0.5f, 0).size(1, 1, 30).body(BodyType::Static));
  NavLink over;
  over.to = glm::vec3(4, 0, 0);
  over.radius = 1.0f;
  for (const float z : {-5.0f, 5.0f})
    engine.create("Link", Desc().at(-2, 0, z)).setNavLink(over);
  GameEntity big = troll(engine, "Troll", -7, 5);
  GameEntity guard = walker(engine, "Guard", -7, -5);
  auto grown = std::make_shared<bool>(false);
  steps.step(3, [&engine, big, guard]() mutable {
    CHECK(buildBothMaps(engine));
    CHECK(big.moveTo(glm::vec3(7, 0, 5)));
    CHECK(guard.moveTo(glm::vec3(7, 0, -5)));
  });
  steps.until(
      [&engine, big, guard, grown]() {
        if (!*grown && std::abs(guard.position().x) < 0.8f) { // over the wall
          engine.get<NavAgent>(guard.id()).radius = kTrollRadius;
          *grown = true;
        }
        return big.agentState() == "arrived" && guard.agentState() == "arrived";
      },
      "both to be across", 1500);
  steps.step(1, [big, guard, grown]() {
    CHECK(*grown);
    CHECK(flatDistance(big.position(), glm::vec3(7, 0, 5)) < 0.8f);
    CHECK(flatDistance(guard.position(), glm::vec3(7, 0, -5)) < 0.8f);
  });
}

// The limit of agents is that of all the maps together: the others of a map always fit in each crowd
TEST_CASE(nav_sizes_the_agents_of_all_the_maps_count_together) {
  floorOf(engine, 80, 80);
  for (int i = 0; i < 280; ++i) {
    NavAgent settings;
    if (i % 2) {
      settings.radius = kTrollRadius;
      settings.height = kTrollHeight;
    }
    engine.create("Agent",
                  Desc()
                      .at(-34.0f + 4.0f * static_cast<float>(i % 18), 0, -32.0f + 4.0f * static_cast<float>(i / 18))
                      .agent(settings));
  }
  steps.step(3, [&engine]() {
    NavigationSettings settings;
    settings.sizes = {kTroll};
    CHECK(engine.navigation().build(glm::vec3(-40, -1, -40), glm::vec3(40, 6, 40), settings));
  });
  steps.step(
      5, [&engine]() { CHECK_EQ(engine.getSystemManager().getSystem<NavigationSystem>().agentCount(), size_t(256)); });
}

TEST_CASE(nav_sizes_absurd_ones_are_refused) {
  floorOf(engine, 10, 10);
  steps.step(3, [&engine]() {
    const auto builds = [&engine](NavigationAgentSize size) {
      NavigationSettings settings;
      settings.sizes = {size};
      return engine.navigation().build(settings);
    };
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(!builds({nan, 2.0f}));
    CHECK(!builds({1.0f, std::numeric_limits<float>::infinity()}));
    CHECK(!builds({-1.0f, 2.0f}));
    CHECK(!builds({500.0f, 2.0f}));
    CHECK(!engine.navigation().isBuilt());
    CHECK(builds({8.0f, 2.0f})); // no room for it here, which is not the others' trouble
    CHECK(engine.navigation().isWalkable(glm::vec3(0)));
    CHECK(!engine.navigation().isWalkable(glm::vec3(0), NavigationAgentSize{8.0f, 2.0f}));
    CHECK(builds({0.35f, 1.8f})); // the same as the first: one map
  });
}
