// Ground that costs more to walk on, or less (NavArea, TerrainLayer::navCost): the way around it, over it, and what
// happens as it changes.

#include "components/characterController.h"
#include "components/navAgent.h"
#include "components/navArea.h"
#include "components/rigidBody.h"
#include "components/terrain.h"
#include "describe.h"
#include "engine/engine.h"
#include "engine/engineEditing.h"
#include "systems/scene/navigationSystem.h"
#include "testing.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {
void floorOf(Engine &engine) {
  engine.create("Floor", Desc("box").at(0, -0.5f, 0).size(40, 1, 40).body(BodyType::Static));
}

GameEntity areaAt(Engine &engine, const char *name, const glm::vec3 &at, const glm::vec3 &size, float cost) {
  GameEntity made = engine.create(name, Desc().at(at.x, at.y, at.z));
  NavArea area;
  area.size = size;
  area.cost = cost;
  made.setNavArea(area);
  return made;
}

// Mud from z = -6 to 6, 4 wide: 20 units around it from (-8, 0) to (8, 0), 16 through it
GameEntity mud(Engine &engine, float cost = 10.0f) { return areaAt(engine, "Mud", {0, 0, 0}, {4, 1, 12}, cost); }

bool buildMap(Engine &engine, const NavigationSettings &settings = NavigationSettings()) {
  return engine.navigation().build(glm::vec3(-20, -1, -20), glm::vec3(20, 4, 20), settings);
}

// How far from the line z = 0 the way from (-8, 0) to (8, 0) goes; -1 without a way
float widest(Engine &engine, const std::optional<NavigationAgentSize> &size = std::nullopt) {
  const std::vector<glm::vec3> path = engine.navigation().findPath(glm::vec3(-8, 0, 0), glm::vec3(8, 0, 0), size);
  float most = -1.0f;
  for (const glm::vec3 &point : path)
    most = std::max(most, std::abs(point.z));
  return most;
}
} // namespace

TEST_CASE(nav_area_ways_go_around_what_costs_more) {
  floorOf(engine);
  mud(engine);
  steps.step(2, [&engine] {
    CHECK(buildMap(engine));
    CHECK(widest(engine) > 5.5f);
    CHECK(engine.navigation().isWalkable(glm::vec3(0))); // it can be walked on all the same
    // Into it, there is a way
    CHECK(!engine.navigation().findPath(glm::vec3(-8, 0, 0), glm::vec3(0)).empty());
  });
}

TEST_CASE(nav_area_a_little_more_is_not_worth_the_way_around) {
  floorOf(engine);
  mud(engine, 1.2f);
  steps.step(2, [&engine] {
    CHECK(buildMap(engine));
    CHECK_NEAR(widest(engine), 0.0f, 0.5f);
  });
}

// A road to the side, 5 units off: worth it at a tenth of the cost
TEST_CASE(nav_area_a_road_is_preferred) {
  floorOf(engine);
  areaAt(engine, "Road", {0, 0, 5}, {20, 1, 2}, 0.1f);
  steps.step(2, [&engine] {
    CHECK(buildMap(engine));
    CHECK(widest(engine) > 3.8f);
  });
}

TEST_CASE(nav_area_the_smaller_one_counts_where_two_overlap) {
  floorOf(engine);
  mud(engine);
  areaAt(engine, "Boards", {0, 0, 0}, {4, 1, 3}, 1.0f); // across the mud
  steps.step(2, [&engine] {
    CHECK(buildMap(engine));
    CHECK(widest(engine) < 2.0f);
  });
}

// The map follows an area that is added, changed, moved, disabled and removed, with no build asked for
TEST_CASE(nav_area_the_map_follows_its_changes) {
  floorOf(engine);
  steps.step(2, [&engine] {
    CHECK(buildMap(engine));
    CHECK_NEAR(widest(engine), 0.0f, 0.1f);
    mud(engine);
  });
  const auto around = [&engine] { return widest(engine) > 5.5f; };
  const auto through = [&engine] { return std::abs(widest(engine)) < 0.5f; };
  steps.until(around, "the area added", 120, [&engine] { engine.get<NavArea>(engine.find("Mud").id()).cost = 1.1f; });
  steps.until(through, "the cost changed", 120,
              [&engine] { engine.get<NavArea>(engine.find("Mud").id()).cost = 8.0f; });
  steps.until(around, "and back", 120, [&engine] { engine.find("Mud").setPosition(glm::vec3(0, 0, 14)); });
  steps.until(through, "the area moved", 120, [&engine] { engine.find("Mud").setPosition(glm::vec3(0)); });
  steps.until(around, "and back again", 120,
              [&engine] { engine.get<NavArea>(engine.find("Mud").id()).enabled = false; });
  steps.until(through, "the area disabled", 120,
              [&engine] { engine.get<NavArea>(engine.find("Mud").id()).enabled = true; });
  steps.until(around, "and enabled", 120, [&engine] { engine.find("Mud").removeNavArea(); });
  steps.until(through, "the area removed", 120, [&engine] { areaAt(engine, "Bog", {0, 0, 0}, {4, 1, 12}, 10.0f); });
  steps.until(around, "another", 120, [&engine] { engine.find("Bog").destroy(); });
  steps.until(through, "its entity destroyed", 120);
}

TEST_CASE(nav_area_agents_heed_it_unless_told_not_to) {
  floorOf(engine);
  mud(engine);
  NavAgent rash;
  rash.heedCosts = false;
  GameEntity careful = engine.create("Careful", Desc().at(-8, 0.9f, 0).character().agent());
  GameEntity careless = engine.create("Careless", Desc().at(-8, 0.9f, 2).character().agent(rash));
  auto wide = std::make_shared<glm::vec2>(0.0f);
  steps.step(3, [&engine, careful, careless]() mutable {
    CHECK(buildMap(engine));
    CHECK(careful.moveTo(glm::vec3(8, 0, 0)));
    CHECK(careless.moveTo(glm::vec3(8, 0, 2)));
  });
  steps.until(
      [careful, careless, wide] {
        if (std::abs(careful.position().x) < 1.8f)
          wide->x = std::max(wide->x, 6.0f - std::abs(careful.position().z)); // how deep in the mud
        wide->y = std::max(wide->y, std::abs(careless.position().z));
        return careful.agentState() == "arrived" && careless.agentState() == "arrived";
      },
      "both to arrive", 900,
      [wide] {
        CHECK(wide->x < 0.4f);
        CHECK(wide->y < 3.5f);
      });
}

TEST_CASE(nav_area_is_on_the_maps_of_every_size) {
  floorOf(engine);
  mud(engine);
  steps.step(2, [&engine] {
    NavigationSettings settings;
    settings.sizes = {{1.2f, 3.0f}};
    CHECK(buildMap(engine, settings));
    CHECK(widest(engine) > 5.5f);
    CHECK(widest(engine, NavigationAgentSize{1.2f, 3.0f}) > 5.5f);
  });
}

// Only the ground inside the box: not a floor above it, and as it is turned
TEST_CASE(nav_area_is_a_box_that_turns) {
  floorOf(engine);
  areaAt(engine, "Mud", {0, 3, 0}, {4, 1, 12}, 10.0f);
  steps.step(2, [&engine] {
    CHECK(buildMap(engine));
    CHECK_NEAR(widest(engine), 0.0f, 0.5f); // over their heads
    engine.find("Mud").setPosition(glm::vec3(0));
    engine.find("Mud").setRotation(glm::vec3(0, 90, 0)); // along the way now: 2 to each side
  });
  steps.until(
      [&engine] {
        const float most = widest(engine);
        return most > 1.7f && most < 3.5f;
      },
      "the way to follow the turned box", 120);
}

TEST_CASE(nav_area_absurd_values_do_no_harm) {
  floorOf(engine);
  const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
  areaAt(engine, "A", {0, 0, 0}, {4, 1, 12}, nan);
  areaAt(engine, "B", {0, 0, 0}, {4, 1, 12}, -5.0f);
  areaAt(engine, "C", {0, 0, 0}, {nan, inf, 1}, 5.0f);
  areaAt(engine, "D", {0, 0, 0}, {0, 0, 0}, 5.0f);
  areaAt(engine, "E", {3, 0, 9}, {1, 1, 1}, inf);
  areaAt(engine, "F", {0, 0, 0}, {1e6f, 1e6f, 1e6f}, 0.0f);
  for (int i = 0; i < 90; ++i) // more kinds of ground than a map holds
    areaAt(engine, "Many", {-15.0f + 0.3f * static_cast<float>(i), 0, 15}, {0.3f, 1, 1}, 2.0f + static_cast<float>(i));
  steps.step(2, [&engine] {
    CHECK(buildMap(engine));
    CHECK(widest(engine) >= 0.0f);
  });
  steps.step(30, [&engine] { CHECK(widest(engine) >= 0.0f); });
}

TEST_CASE(nav_area_terrain_paint_has_a_cost) {
  Terrain &terrain = engine.get<Terrain>(engine.editing().createTerrain("Ground", glm::vec3(0.0f), 40.0f, 20.0f, 65));
  TerrainData &data = terrain.edit();
  for (int z = 0; z < data.samples; ++z)
    for (int x = 0; x < data.samples; ++x) {
      const glm::vec2 at = (glm::vec2(x, z) / static_cast<float>(data.samples - 1) - 0.5f) * 40.0f;
      if (std::abs(at.x) < 2.0f && std::abs(at.y) < 6.0f)
        data.weights[data.at(x, z)] = glm::u8vec4(0, 255, 0, 0);
    }
  data.touch();
  const float level = engine.terrainHeight(0.0f, 0.0f).value_or(0.0f);
  const auto wide = [&engine, level] {
    float most = -1.0f;
    for (const glm::vec3 &point : engine.navigation().findPath(glm::vec3(-8, level, 0), glm::vec3(8, level, 0)))
      most = std::max(most, std::abs(point.z));
    return most;
  };
  const Entity ground = engine.find("Ground").id();
  steps.step(4, [&engine, level, wide] {
    CHECK(engine.navigation().build(glm::vec3(-20, level - 2, -20), glm::vec3(20, level + 4, 20)));
    CHECK_NEAR(wide(), 0.0f, 0.5f);
  });
  steps.step(1, [&engine, ground] { engine.get<Terrain>(ground).layers[1].navCost = 10.0f; });
  steps.until([wide] { return wide() > 5.0f; }, "the paint's cost", 240,
              [&engine, ground] { engine.get<Terrain>(ground).layers[1].navCost = 1.0f; });
  steps.until([wide] { return std::abs(wide()) < 0.5f; }, "and none again", 240);
}

TEST_CASE(nav_area_saves_and_loads) {
  NavArea area;
  area.size = glm::vec3(1, 2, 3);
  area.cost = 0.4f;
  area.enabled = false;
  engine.create("Road", Desc().at(1, 0, 0)).setNavArea(area);
  const std::string path = testing::tempDir("nav_area") + "/scene.json";
  CHECK(testing::saveWholeScene(engine, path));
  engine.loadScene(path);
  steps.step(4, [&engine, area] {
    const Entity road = engine.find("Road").id();
    CHECK(engine.entity(road).has("NavArea"));
    const NavArea *loaded = engine.tryGet<NavArea>(road);
    CHECK(loaded && *loaded == area);
  });
}

// One cheap road makes a search go through most of the map. A long way is found all the same, and is the road's
TEST_CASE(nav_area_a_road_on_a_big_map_makes_nothing_unreachable) {
  engine.create("Floor", Desc("box").at(0, -0.5f, 0).size(300, 1, 300).body(BodyType::Static));
  for (int i = 0; i < 900; ++i)
    engine.create("Block",
                  Desc("box")
                      .at(-145.0f + 10.0f * static_cast<float>(i % 30), 1, -145.0f + 10.0f * static_cast<float>(i / 30))
                      .size(3, 2, 5)
                      .body(BodyType::Static));
  areaAt(engine, "Road", {100, 0, -100}, {4, 2, 40}, 0.05f);
  auto all = std::make_shared<std::vector<GameEntity>>();
  for (int i = 0; i < 12; ++i)
    all->push_back(
        engine.create("Agent", Desc().at(-140.0f, 0.9f, -140.0f + 1.5f * static_cast<float>(i)).character().agent()));
  auto slow = std::make_shared<int>(0);
  steps.step(3, [&engine, all] {
    CHECK(engine.navigation().build(glm::vec3(-150, -1, -150), glm::vec3(150, 4, 150)));
    for (GameEntity &agent : *all)
      CHECK(agent.moveTo(glm::vec3(140, 0, 140)));
  });
  auto frame = std::make_shared<int>(0);
  steps.until(
      [&engine, all, slow, frame] {
        for (const GameEntity &agent : *all)
          CHECK_EQ(agent.agentState(), std::string("moving"));
        *slow +=
            engine.getSystemManager().getSystem<NavigationSystem>().getAgentMilliseconds() > 8.0 * testing::kSlower;
        return ++*frame >= 120;
      },
      "two seconds", 200, [slow] { CHECK(*slow < 5); }); // a frame now and then is the computer's (0.5 ms is usual)
}

// On the road all the way it goes along it, and off it at the end; a room nothing leads to is still unreachable
TEST_CASE(nav_area_agents_keep_to_a_road) {
  floorOf(engine);
  areaAt(engine, "Road", {0, 0, 5}, {20, 1, 2}, 0.1f);
  engine.create("Island", Desc("box").at(30, -0.5f, 0).size(8, 1, 8).body(BodyType::Static));
  GameEntity agent = engine.create("Agent", Desc().at(-8, 0.9f, 0).character().agent());
  auto off = std::make_shared<float>(0.0f);
  steps.step(3, [&engine, agent]() mutable {
    CHECK(engine.navigation().build(glm::vec3(-20, -1, -20), glm::vec3(36, 4, 20)));
    CHECK(agent.moveTo(glm::vec3(8, 0, 0)));
  });
  steps.until(
      [agent, off] {
        if (std::abs(agent.position().x) < 3.0f)
          *off = std::max(*off, std::abs(agent.position().z - 5.0f));
        return agent.agentState() == "arrived";
      },
      "it to arrive", 600,
      [agent, off]() mutable {
        CHECK(*off < 1.3f);
        CHECK(agent.moveTo(glm::vec3(30, 0, 0)));
      });
  steps.until([agent] { return agent.agentState() == "unreachable"; }, "the island to be out of reach", 240);
}

// A way over more polygons than an agent's corridor holds (256): it goes as far as that, and on from there
TEST_CASE(nav_area_agents_plan_a_very_long_way_in_parts) {
  engine.create("Floor", Desc("box").at(0, -0.5f, 0).size(100, 1, 14).body(BodyType::Static));
  for (int i = 0; i < 3; ++i) // four lanes, up one and down the next
    engine.create("Wall", Desc("box")
                              .at(i % 2 == 0 ? -2.0f : 2.0f, 1, -3.5f + 3.5f * static_cast<float>(i))
                              .size(96, 2, 0.5f)
                              .body(BodyType::Static));
  for (int i = 0; i < 80; ++i) // and stripes across them: each is a polygon of its own, and so is what is between two
    areaAt(engine, "Stripe", {-47.4f + 1.2f * static_cast<float>(i), 0, 0}, {0.6f, 1, 14}, 1.5f);
  NavAgent settings;
  settings.maxSpeed = 30.0f;
  settings.maxAcceleration = 300.0f;
  GameEntity agent = engine.create("Agent", Desc().at(-48, 0, -5.2f).agent(settings));
  steps.step(3, [&engine, agent]() mutable {
    CHECK(engine.navigation().build(glm::vec3(-50, -1, -7), glm::vec3(50, 4, 7)));
    int polygons = 0;
    engine.getSystemManager().getSystem<NavigationSystem>().forEachPolygon(
        glm::vec3(0), 200.0f, [&](const glm::vec3 *, int, float) { ++polygons; });
    CHECK(polygons > 600); // about 160 a lane
    CHECK(agent.moveTo(glm::vec3(-48, 0, 5.2f)));
  });
  steps.until(
      [agent] {
        CHECK(agent.agentState() != "unreachable");
        return agent.agentState() == "arrived";
      },
      "it to get to the end", 1100,
      [agent] {
        CHECK_NEAR(agent.position().x, -48.0f, 1.0f);
        CHECK_NEAR(agent.position().z, 5.2f, 1.0f);
      });
}
