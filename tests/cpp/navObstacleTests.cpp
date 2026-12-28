// Agents and what the navigation map does not know of (NavAgent::unstick): a crate, a wall put up later, somebody who
// stands in the way or comes the other way.

#include "components/characterController.h"
#include "components/navAgent.h"
#include "components/rigidBody.h"
#include "describe.h"
#include "engine/engine.h"
#include "systems/scene/navigationSystem.h"
#include "testing.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {
GameEntity box(Engine &engine, const char *name, const glm::vec3 &at, const glm::vec3 &size,
               BodyType type = BodyType::Static, float mass = 1.0f) {
  GameEntity made = engine.create(name, Desc("box").at(at.x, at.y, at.z).size(size.x, size.y, size.z).body(type));
  engine.get<RigidBody>(made.id()).mass = mass;
  return made;
}

void floorOf(Engine &engine) { box(engine, "Floor", {0, -0.5f, 0}, {40, 1, 40}); }

// A wall across the floor at x = 0, `thick` deep, with a door 1.2 wide in its middle
void wallWithDoor(Engine &engine, float thick) {
  box(engine, "Left", {0, 1, -10.6f}, {thick, 2, 20});
  box(engine, "Right", {0, 1, 10.6f}, {thick, 2, 20});
}

GameEntity walker(Engine &engine, const char *name, float x, float z, const NavAgent &settings = NavAgent()) {
  return engine.create(name, Desc().at(x, 0.9f, z).character().agent(settings));
}

bool buildMap(Engine &engine) { return engine.navigation().build(glm::vec3(-20, -1, -20), glm::vec3(20, 4, 20)); }

// The states an agent went through, each as many frames as it was in it
struct Seen {
  int stuck = 0, frames = 0;
  float widest = 0.0f; // the farthest from the line z = 0
};

// Walks from (-5, 0) to (5, 0) and arrives, and says what it went through
void arrives(Engine &engine, testing::Steps &steps, GameEntity agent, int frames,
             const std::function<void(const Seen &)> &check, const std::function<void()> &onceBuilt = {}) {
  steps.step(3, [&engine, agent, onceBuilt]() mutable {
    CHECK(buildMap(engine));
    if (onceBuilt)
      onceBuilt();
    CHECK(agent.moveTo(glm::vec3(5, 0, 0)));
  });
  auto seen = std::make_shared<Seen>();
  steps.until(
      [agent, seen] {
        ++seen->frames;
        seen->stuck += agent.agentState() == "stuck";
        seen->widest = std::max(seen->widest, std::abs(agent.position().z));
        return agent.agentState() == "arrived";
      },
      "the agent to arrive", frames,
      [agent, seen, check] {
        CHECK_NEAR(agent.position().x, 5.0f, 0.7f);
        CHECK(agent.position().y > 0.8f && agent.position().y < 1.1f);
        check(*seen);
      });
}
} // namespace

TEST_CASE(nav_unstick_goes_around_a_heavy_crate) {
  floorOf(engine);
  box(engine, "Crate", {0, 0.75f, 0}, {1.5f, 1.5f, 1.5f}, BodyType::Dynamic, 2000.0f);
  arrives(engine, steps, walker(engine, "Agent", -5, 0), 420, [&engine](const Seen &seen) {
    CHECK(seen.widest > 0.9f);
    CHECK_EQ(seen.stuck, 0);
    CHECK_NEAR(engine.find("Crate").position().x, 0.0f, 0.5f); // not by pushing it all the way
  });
}

TEST_CASE(nav_unstick_pushes_a_light_crate_as_ever) {
  floorOf(engine);
  box(engine, "Crate", {0, 0.75f, 0}, {1.5f, 1.5f, 1.5f}, BodyType::Dynamic, 5.0f);
  arrives(engine, steps, walker(engine, "Agent", -5, 0), 300, [](const Seen &seen) { CHECK_EQ(seen.stuck, 0); });
}

TEST_CASE(nav_unstick_goes_around_a_wall_put_up_after_the_map) {
  floorOf(engine);
  arrives(
      engine, steps, walker(engine, "Agent", -5, 0), 480, [](const Seen &seen) { CHECK(seen.widest > 2.0f); },
      [&engine] { box(engine, "Wall", {0, 1, 0}, {0.5f, 2, 4}); });
}

TEST_CASE(nav_unstick_goes_around_somebody_who_stands_there) {
  floorOf(engine);
  engine.create("Player", Desc().at(0, 0.9f, 0).character());
  arrives(engine, steps, walker(engine, "Agent", -5, 0), 420, [&engine](const Seen &seen) {
    CHECK(seen.widest > 0.5f);
    CHECK_NEAR(engine.find("Player").position().x, 0.0f, 0.1f);
  });
}

// A sensor stops nobody: no reason to go around it, and none to call a way through it shut
TEST_CASE(nav_unstick_sees_past_a_sensor) {
  floorOf(engine);
  box(engine, "Crate", {0, 0.75f, 0}, {1.5f, 1.5f, 1.5f}, BodyType::Dynamic, 2000.0f);
  GameEntity zone = box(engine, "Zone", {0, 1, 0}, {10, 2, 20});
  engine.get<RigidBody>(zone.id()).sensor = true;
  arrives(engine, steps, walker(engine, "Agent", -5, 0), 420, [](const Seen &seen) { CHECK_EQ(seen.stuck, 0); });
}

TEST_CASE(nav_unstick_two_head_on_in_a_door_get_by) {
  floorOf(engine);
  wallWithDoor(engine, 3.0f);
  GameEntity first = walker(engine, "First", -5, 0), second = walker(engine, "Second", 5, 0);
  steps.step(3, [&engine, first, second]() mutable {
    CHECK(buildMap(engine));
    CHECK(first.moveTo(glm::vec3(5, 0, 0)));
    CHECK(second.moveTo(glm::vec3(-5, 0, 0)));
  });
  steps.until([first, second] { return first.agentState() == "arrived" && second.agentState() == "arrived"; },
              "both to get to the other side", 900,
              [first, second] {
                CHECK_NEAR(first.position().x, 5.0f, 0.7f);
                CHECK_NEAR(second.position().x, -5.0f, 0.7f);
              });
}

// Neither makes room when it is off for both: they stand there and say they are moving, as before
TEST_CASE(nav_unstick_off_is_as_it_was) {
  floorOf(engine);
  wallWithDoor(engine, 3.0f);
  NavAgent off;
  off.unstick = false;
  GameEntity first = walker(engine, "First", -5, 0, off), second = walker(engine, "Second", 5, 0, off);
  auto other = std::make_shared<int>(0);
  steps.step(3, [&engine, first, second]() mutable {
    CHECK(buildMap(engine));
    CHECK(first.moveTo(glm::vec3(5, 0, 0)));
    CHECK(second.moveTo(glm::vec3(-5, 0, 0)));
  });
  auto frame = std::make_shared<int>(0);
  steps.until(
      [first, second, other, frame] {
        *other += first.agentState() != "moving" || second.agentState() != "moving";
        return ++*frame >= 480;
      },
      "eight seconds", 600,
      [&engine, first, second, other] {
        CHECK_EQ(*other, 0);
        CHECK(first.position().x < 0.0f && second.position().x > 0.0f);
        // Switched on, they find a way
        engine.get<NavAgent>(first.id()).unstick = true;
        engine.get<NavAgent>(second.id()).unstick = true;
      });
  steps.until([first, second] { return first.agentState() == "arrived" && second.agentState() == "arrived"; },
              "both to get by once it is on", 900);
}

TEST_CASE(nav_unstick_says_stuck_and_goes_on_when_the_way_is_free) {
  floorOf(engine);
  wallWithDoor(engine, 1.0f);
  GameEntity agent = walker(engine, "Agent", -5, 0);
  steps.step(3, [&engine, agent]() mutable {
    CHECK(buildMap(engine));
    box(engine, "Shut", {0, 1, 0}, {0.5f, 2, 1.2f}); // the map has the door open
    CHECK(agent.moveTo(glm::vec3(5, 0, 0)));
  });
  steps.until([agent] { return agent.agentState() == "stuck"; }, "it to say so", 360);
  steps.step(240, [agent] {
    CHECK_EQ(agent.agentState(), std::string("stuck")); // and it stays so, at the door
    CHECK_NEAR(agent.position().x, -0.6f, 0.6f);
    CHECK(std::abs(agent.position().z) < 1.0f);
  });
  steps.step(1, [&engine] { engine.find("Shut").destroy(); });
  steps.until([agent] { return agent.agentState() == "arrived"; }, "it to go through once open", 420);
}

// Sent elsewhere, or stopped, it is not stuck any more
TEST_CASE(nav_unstick_is_over_with_another_target) {
  floorOf(engine);
  wallWithDoor(engine, 1.0f);
  GameEntity agent = walker(engine, "Agent", -5, 0);
  const auto again = [agent] { CHECK(GameEntity(agent).moveTo(glm::vec3(5, 0, 0))); };
  steps.step(3, [&engine, again] {
    CHECK(buildMap(engine));
    box(engine, "Shut", {0, 1, 0}, {0.5f, 2, 1.2f});
    again();
  });
  const auto stuck = [agent] { return agent.agentState() == "stuck"; };
  steps.until(stuck, "it to be stuck", 360);
  steps.step(1, [agent]() mutable {
    agent.stopMoving();
    CHECK_EQ(agent.agentState(), std::string("idle"));
  });
  steps.step(30, again);
  steps.until(stuck, "it to be stuck again", 360);
  steps.step(1, [agent]() mutable { CHECK(agent.moveTo(glm::vec3(-8, 0, 3))); });
  steps.until([agent] { return agent.agentState() == "arrived"; }, "it to walk back", 420,
              [agent] { CHECK_NEAR(agent.position().x, -8.0f, 0.7f); });
}

// Those who crowd around one target wait for each other: they are not stuck, and do not run about
TEST_CASE(nav_unstick_a_crowd_around_one_target_is_not_stuck) {
  floorOf(engine);
  engine.create("Player", Desc().at(6, 0.9f, 0).character());
  auto all = std::make_shared<std::vector<GameEntity>>();
  NavAgent settings;
  settings.stoppingDistance = 1.2f;
  for (int i = 0; i < 24; ++i)
    all->push_back(walker(engine, "Chaser", -12.0f + 1.5f * static_cast<float>(i / 6),
                          -4.0f + 1.6f * static_cast<float>(i % 6), settings));
  auto stuck = std::make_shared<int>(0);
  auto frame = std::make_shared<int>(0);
  steps.step(3, [&engine] { CHECK(buildMap(engine)); });
  steps.until(
      [all, stuck, frame] {
        for (GameEntity &chaser : *all) {
          if (*frame % 20 == 0)
            chaser.moveTo(glm::vec3(6, 0, 0));
          *stuck += chaser.agentState() == "stuck";
        }
        return ++*frame >= 720;
      },
      "twelve seconds", 800,
      [all, stuck] {
        CHECK_EQ(*stuck, 0);
        for (const GameEntity &chaser : *all)
          CHECK(glm::distance(chaser.position(), glm::vec3(6, 0.9f, 0)) < 6.0f);
      });
}

// Sizes that are none, from a script or a file: it looks for a way as anybody, and nothing hangs
TEST_CASE(nav_unstick_an_agent_of_no_size) {
  floorOf(engine);
  wallWithDoor(engine, 1.0f);
  const float nan = std::numeric_limits<float>::quiet_NaN();
  auto all = std::make_shared<std::vector<GameEntity>>();
  float z = -3.0f;
  for (const float radius : {0.0f, -1.0f, nan}) {
    NavAgent settings;
    settings.radius = radius;
    settings.height = radius;
    all->push_back(engine.create("Agent", Desc().at(-5, 0, z).agent(settings)));
    all->push_back(walker(engine, "Agent", -7, z += 2.0f, settings));
  }
  steps.step(3, [&engine, all] {
    CHECK(buildMap(engine));
    box(engine, "Shut", {0, 1, 0}, {0.5f, 2, 1.2f});
    for (GameEntity &agent : *all)
      agent.moveTo(glm::vec3(5, 0, 0));
  });
  steps.step(360, [all] {
    for (const GameEntity &agent : *all)
      CHECK(!agent.agentState().empty());
  });
}

// The one that is let by stops being an agent, or goes, while the other waits beside its way
TEST_CASE(nav_unstick_the_one_let_by_is_no_more) {
  floorOf(engine);
  wallWithDoor(engine, 3.0f);
  GameEntity first = walker(engine, "First", -5, 0), second = walker(engine, "Second", 5, 0);
  steps.step(3, [&engine, first, second]() mutable {
    CHECK(buildMap(engine));
    CHECK(first.moveTo(glm::vec3(5, 0, 0)));
    CHECK(second.moveTo(glm::vec3(-5, 0, 0)));
  });
  steps.until([second] { return second.position().x > 1.8f && std::abs(second.position().z) > 0.8f; },
              "the second to stand beside the door", 420,
              [&engine, first] { engine.removeComponent<NavAgent>(first.id()); });
  steps.step(10, [first]() mutable { first.setPosition(glm::vec3(-8, 0.9f, 6)); });
  steps.until([second] { return second.agentState() == "arrived"; }, "the second to go on", 600);
}

// A chase of somebody who runs asks for another place all the time; what is in the way is gone around all the same
TEST_CASE(nav_unstick_while_the_target_runs) {
  floorOf(engine);
  box(engine, "Crate", {-8, 0.75f, 0}, {1.5f, 1.5f, 1.5f}, BodyType::Dynamic, 2000.0f);
  GameEntity agent = walker(engine, "Agent", -12, 0);
  auto frame = std::make_shared<int>(0);
  steps.step(3, [&engine] { CHECK(buildMap(engine)); });
  steps.until(
      [agent, frame]() mutable {
        if (*frame % 30 == 0) // 4 units a second, back and forth far ahead
          agent.moveTo(glm::vec3(10.0f + ((*frame / 30) % 2 == 0 ? -2.0f : 2.0f), 0, 0));
        ++*frame;
        return agent.position().x > -5.0f;
      },
      "it to get past the crate", 360);
}

// Many at a shut door at once: each says so, though only a few look for a way in one frame
TEST_CASE(nav_unstick_many_at_once) {
  floorOf(engine);
  auto all = std::make_shared<std::vector<GameEntity>>();
  for (int i = 0; i < 60; ++i) {
    const glm::vec3 at(-17.0f + 3.4f * static_cast<float>(i % 10), 0.9f, -12.0f + 4.5f * static_cast<float>(i / 10));
    all->push_back(walker(engine, "Agent", at.x, at.z));
  }
  steps.step(3, [&engine, all] {
    CHECK(buildMap(engine));
    for (GameEntity &agent : *all) { // each in a cage of its own
      const glm::vec3 at = agent.position();
      for (const float side : {-0.7f, 0.7f}) {
        box(engine, "Cage", {at.x + side, 1, at.z}, {0.2f, 2, 1.6f});
        box(engine, "Cage", {at.x, 1, at.z + side}, {1.6f, 2, 0.2f});
      }
      CHECK(agent.moveTo(glm::vec3(at.x > 0 ? -18.0f : 18.0f, 0, at.z)));
    }
  });
  auto slow = std::make_shared<int>(0); // frames: one alone may be the machine's
  auto frame = std::make_shared<int>(0);
  steps.until(
      [&engine, slow, frame] {
        *slow +=
            engine.getSystemManager().getSystem<NavigationSystem>().getAgentMilliseconds() > 8.0 * testing::kSlower;
        return ++*frame >= 300;
      },
      "five seconds", 400,
      [all, slow] {
        int stuck = 0;
        for (const GameEntity &agent : *all)
          stuck += agent.agentState() == "stuck";
        CHECK_EQ(stuck, 60);
        CHECK(*slow < 5);
      });
}
