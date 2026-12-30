// Model queries (see systems/physics/modelQueries.h): the box filters that keep Solid drags quick (only the corners and
// faces that can reach each other are tried) give exactly what trying every pair gives, over random poses and moves of
// a character, boxes, a sphere and a cylinder among obstacles of every kind. And so do those of a ray, which tries few
// of the triangles of a detailed mesh.

#include "components/model.h"
#include "components/transform.h"
#include "describe.h"
#include "engine/engine.h"
#include "rendering/resources/collisionBlocks.h"
#include "systems/physics/modelQueries.h"
#include "systems/render/resourceSystem.h"
#include "systems/scene/transformSystem.h"
#include "testing.h"
#include <algorithm>
#include <cstdio>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {
const std::string kKnight = "models/knight/knight.glb";

ModelQueries queriesOf(Engine &engine) {
  return ModelQueries(engine.getComponentManager(), engine.getSystemManager().getSystem<ResourceSystem>(),
                      engine.getSystemManager().getSystem<TransformSystem>());
}

const Mesh &meshOf(Engine &engine, Entity entity) {
  return engine.getSystemManager().getSystem<ResourceSystem>().getMesh(engine.get<Model>(entity).meshHandle);
}
} // namespace

TEST_CASE(model_queries_filtered_match_exhaustive) {
  auto obstacles = std::make_shared<std::vector<Entity>>();
  auto movers = std::make_shared<std::vector<Entity>>();
  steps.step(0, [&engine, obstacles, movers]() {
    // Obstacles: a floor, turned and stretched boxes, a sphere, a cylinder and a character
    obstacles->push_back(engine.create("Floor", Desc("box").at(0, -0.1f, 0).size(12, 0.2f, 12)).id());
    GameEntity wall = engine.create("Wall", Desc("box").at(2, 1, -1).size(4, 2, 0.3f));
    wall.setRotation(glm::vec3(0, 35, 0));
    obstacles->push_back(wall.id());
    GameEntity tilted = engine.create("Tilted", Desc("box").at(-2, 0.6f, 1).size(1.2f));
    tilted.setRotation(glm::vec3(20, 40, 65));
    obstacles->push_back(tilted.id());
    obstacles->push_back(engine.create("Ball", Desc("sphere").at(-1, 0.8f, -2).size(1.5f)).id());
    obstacles->push_back(engine.create("Pillar", Desc("cylinder").at(1, 1, 2).size(0.6f, 2, 0.6f)).id());
    obstacles->push_back(engine.create("Standing", Desc(kKnight).at(0, 0, 0)).id());
    // What moves (placed by each query's pose, wherever they stand)
    movers->push_back(engine.create("MovingKnight", Desc(kKnight).at(0, 0, 20)).id());
    movers->push_back(engine.create("MovingBox", Desc("box").at(3, 0, 20)).id());
    movers->push_back(engine.create("MovingBall", Desc("sphere").at(6, 0, 20)).id());
    movers->push_back(engine.create("MovingPillar", Desc("cylinder").at(9, 0, 20)).id());
  });
  steps.until(
      [&engine, obstacles, movers]() {
        for (const auto *list : {obstacles.get(), movers.get()})
          for (Entity entity : *list)
            if (engine.getSystemManager()
                    .getSystem<ResourceSystem>()
                    .getMesh(engine.get<Model>(entity).meshHandle)
                    .getCollisionIndices()
                    .empty())
              return false;
        return true;
      },
      "the models' triangles", 300);
  steps.step(1, [&engine, obstacles, movers]() {
    ModelQueries filtered = queriesOf(engine);
    ModelQueries exhaustive = queriesOf(engine);
    exhaustive.exhaustive = true;
    std::mt19937 rng(1234);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    const auto range = [&](float low, float high) { return low + (high - low) * unit(rng); };
    const auto onlyObstacles = [obstacles](Entity entity) {
      return std::find(obstacles->begin(), obstacles->end(), entity) != obstacles->end();
    };

    int sweeps = 0, blocked = 0, sweepMismatches = 0, intersections = 0, intersectMismatches = 0;
    for (Entity moving : *movers) {
      const bool character = moving == movers->front();
      // Untried, the character's and the sphere's thousands of triangles take about a second a query in Debug
      const int samples = character ? 6 : moving == (*movers)[2] ? 8 : 150;
      for (int s = 0; s < samples; ++s) {
        Transform pose(glm::vec3(range(-3.5f, 3.5f), range(-0.3f, 2.0f), range(-3.5f, 3.5f)),
                       glm::vec3(range(-180, 180), range(-180, 180), range(-180, 180)) *
                           (unit(rng) < 0.3f ? 0.0f : 1.0f),
                       glm::vec3(range(0.4f, 1.6f), range(0.4f, 1.6f), range(0.4f, 1.6f)));
        if (character)
          pose.rotation = glm::vec3(0, pose.rotation.y, 0);
        glm::vec3 delta(range(-1, 1), range(-1, 1), range(-1, 1));
        if (glm::length(delta) < 1e-3f)
          delta = glm::vec3(0, -1, 0);
        // Drags of every size: a pixel's nudge to a long throw, and straight down onto the floor
        delta = glm::normalize(delta) * (unit(rng) < 0.3f ? range(0.001f, 0.05f) : range(0.1f, 4.0f));
        if (unit(rng) < 0.2f)
          delta = glm::vec3(0, -range(0.1f, 3.0f), 0);

        const SweepResult a = filtered.sweep(moving, pose, delta, onlyObstacles);
        const SweepResult b = exhaustive.sweep(moving, pose, delta, onlyObstacles);
        ++sweeps;
        if (b.fraction < 1.0f)
          ++blocked;
        if (a.fraction != b.fraction || a.blocker != b.blocker || a.normal != b.normal) {
          ++sweepMismatches;
          testing::context().fail("sweep " + std::to_string(sweeps) + " of entity " + std::to_string(moving) +
                                  ": filtered " + std::to_string(a.fraction) + " by " + std::to_string(a.blocker) +
                                  ", exhaustive " + std::to_string(b.fraction) + " by " + std::to_string(b.blocker));
        }
        for (Entity other : *obstacles) {
          const bool x = filtered.intersects(moving, pose, other);
          const bool y = exhaustive.intersects(moving, pose, other);
          intersections += y ? 1 : 0;
          if (x != y) {
            ++intersectMismatches;
            testing::context().fail("intersects of entity " + std::to_string(moving) + " with " +
                                    std::to_string(other) + " differs");
          }
        }
      }
    }
    CHECK_EQ(sweepMismatches, 0);
    CHECK_EQ(intersectMismatches, 0);
    // Not vacuous: many of the moves are stopped, and many poses overlap something
    CHECK(blocked > sweeps / 5);
    CHECK(intersections > 50);
    std::printf("model queries: %d sweeps (%d blocked), %d intersecting pairs\n", sweeps, blocked, intersections);
  });
}

TEST_CASE(model_queries_rays_filtered_match_exhaustive) {
  auto models = std::make_shared<std::vector<Entity>>();
  steps.step(0, [&engine, models]() {
    std::mt19937 rng(77);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    const auto range = [&](float low, float high) { return low + (high - low) * unit(rng); };
    const char *kinds[] = {"box", "sphere", "cylinder", "models/knight/knight.glb"};
    for (int i = 0; i < 24; ++i) {
      GameEntity model = engine.create(
          "Model" + std::to_string(i),
          Desc(kinds[i % 4]).at(range(-6, 6), range(-2, 2), range(-6, 6)).size(range(0.3f, 2), range(0.3f, 2), 1.0f));
      model.setRotation(glm::vec3(range(-180, 180), range(-180, 180), range(-180, 180)));
      models->push_back(model.id());
    }
    for (size_t i : {0, 3})                                // a box, and a knight, whose middle is not at its origin
      engine.get<Transform>((*models)[i]).scale.x = -1.5f; // mirrored
  });
  steps.until(
      [&engine, models]() {
        return std::all_of(models->begin(), models->end(),
                           [&](Entity entity) { return !meshOf(engine, entity).getCollisionIndices().empty(); });
      },
      "the models' triangles", 300);
  steps.step(1, [&engine, models]() {
    const ModelQueries filtered = queriesOf(engine);
    ModelQueries exhaustive = queriesOf(engine);
    exhaustive.exhaustive = true;
    std::mt19937 rng(1234);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    const auto point = [&](float reach) {
      return glm::vec3(unit(rng) * 2 - 1, unit(rng) * 2 - 1, unit(rng) * 2 - 1) * reach;
    };
    int hits = 0, mismatches = 0;
    constexpr int kRays = 400;
    for (int i = 0; i < kRays; ++i) {
      // From among them and from far off, at a corner of one (where rounding matters) or at anything, short and long
      const glm::vec3 from = point(i % 5 == 0 ? 300.0f : i % 7 == 0 ? 3000.0f : 8.0f);
      glm::vec3 to = point(6.0f);
      if (i % 3 == 0) {
        const Entity at = (*models)[static_cast<size_t>(i) % models->size()];
        const auto &vertices = meshOf(engine, at).getCollisionVertices();
        const glm::mat4 matrix = TransformSystem::calculateModelMatrix(engine.get<Transform>(at));
        to = glm::vec3(matrix * glm::vec4(vertices[static_cast<size_t>(i) * 31 % vertices.size()], 1.0f));
      }
      const float limit = i % 4 == 0 ? glm::distance(from, to) * 0.9f : std::numeric_limits<float>::max();
      const auto a = filtered.raycast(from, to - from, limit), b = exhaustive.raycast(from, to - from, limit);
      hits += b ? 1 : 0;
      if (a.has_value() != b.has_value() || (a && (a->entity != b->entity || a->distance != b->distance ||
                                                   a->submesh != b->submesh || a->normal != b->normal)))
        ++mismatches;
    }
    CHECK_EQ(mismatches, 0);
    CHECK(hits > kRays / 4 && hits < kRays); // not vacuous
    const auto behind = filtered.raycast(glm::vec3(0, 50, 0), glm::vec3(0, -1, 0), -1.0f);
    CHECK(!behind.has_value());
  });
}

// Every triangle is in one block, in order; a query of a small place is given few of them
TEST_CASE(collision_blocks_give_few_triangles_for_a_small_place) {
  CollisionBlocks().visit([](const CollisionBlocks::Box &) { return true; },
                          [](size_t, size_t) { testing::context().fail("nothing has no triangles"); });
  constexpr uint32_t kSide = 101; // 20402 triangles: not a round number of blocks
  std::vector<glm::vec3> vertices;
  std::vector<uint32_t> indices;
  for (uint32_t y = 0; y <= kSide; ++y)
    for (uint32_t x = 0; x <= kSide; ++x)
      vertices.push_back(glm::vec3(x, y, 0));
  for (uint32_t y = 0; y < kSide; ++y)
    for (uint32_t x = 0; x < kSide; ++x) {
      const uint32_t a = y * (kSide + 1) + x, b = a + kSide + 1;
      indices.insert(indices.end(), {a, a + 1, b + 1, a, b + 1, b});
    }
  const CollisionBlocks blocks(vertices, indices);
  size_t next = 0;
  blocks.visit([](const CollisionBlocks::Box &) { return true; },
               [&](size_t first, size_t last) {
                 CHECK_EQ(first, next);
                 next = last;
               });
  CHECK_EQ(next, indices.size() / 3);

  const glm::vec3 place(40.3f, 77.6f, 0.0f);
  const size_t itsTriangle = (77 * kSide + 40) * 2;
  size_t given = 0;
  bool found = false;
  blocks.visit(
      [&](const CollisionBlocks::Box &box) {
        return glm::all(glm::lessThanEqual(box.min, place)) && glm::all(glm::lessThanEqual(place, box.max));
      },
      [&](size_t first, size_t last) {
        given += last - first;
        found |= first <= itsTriangle && itsTriangle < last;
      });
  CHECK(found);
  CHECK(given <= 4 * CollisionBlocks::kTriangles);
}

// A piece that is not skinned (the knight's helmet, sword, shield and cape) is stored in its node's space: a query
// meets it where the rest pose draws it, not at the model's origin
TEST_CASE(model_queries_find_the_rigid_parts_of_an_animated_model_in_place) {
  const GameEntity knight = engine.create("Knight", Desc(kKnight));
  steps.until([&engine, knight]() { return !meshOf(engine, knight.id()).getCollisionIndices().empty(); },
              "the knight's triangles", 300);
  steps.step(1, [&engine, knight]() {
    const Mesh &mesh = meshOf(engine, knight.id());
    glm::vec3 low(1e9f), high(-1e9f);
    for (const uint32_t index : mesh.getCollisionIndices()) {
      low = glm::min(low, mesh.getCollisionVertices()[index]);
      high = glm::max(high, mesh.getCollisionVertices()[index]);
    }
    CHECK_NEAR(glm::distance(low, mesh.getBoundsMin()), 0.0f, 1e-3f);
    CHECK_NEAR(glm::distance(high, mesh.getBoundsMax()), 0.0f, 1e-3f);

    const int helmet = mesh.findSubmesh("Knight_Helmet");
    CHECK(helmet >= 0);
    const auto onlyKnight = [knight](Entity entity) { return entity == knight.id(); };
    const auto hit = queriesOf(engine).raycast(glm::vec3(0, 10, 0), glm::vec3(0, -1, 0), 20.0f, onlyKnight);
    CHECK(hit.has_value());
    if (hit) {
      CHECK_EQ(hit->submesh, helmet);
      CHECK(hit->point.y > mesh.getBoundsMax().y * 0.8f);
    }
  });
}
