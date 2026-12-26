// RigidBody::continuous: a small and fast body does not jump over what is thinner than its step.

#include "components/rigidBody.h"
#include "describe.h"
#include "engine/engine.h"
#include "testing.h"
#include <memory>
#include <string>
#include <vector>

namespace {
constexpr float kSpeed = 60.0f; // a unit per step

struct Shot {
  int hits = 0;
};
struct Mark {
  int unused = 0;
};
void registerKinds(Engine &engine) {
  engine.registerComponent<Shot>("Shot").field("hits", &Shot::hits);
  engine.registerComponent<Mark>("Mark").field("unused", &Mark::unused);
}

// A ball of radius 0.05 that flies straight along x; from x = -5.5 its steps end half a unit to each side of x = 0
GameEntity shoot(Engine &engine, const std::string &name, float z, bool continuous, float y = 5.0f, float x = -5.5f) {
  Desc desc("sphere");
  desc.at(x, y, z).size(0.05f).body(BodyType::Dynamic, BodyShape::Sphere, 0.1f).components({"Shot"});
  EntityDesc entity = desc;
  entity.continuous = continuous;
  GameEntity shot = engine.create(name, entity);
  RigidBody &body = engine.get<RigidBody>(shot.id());
  body.gravityScale = body.linearDamping = 0.0f;
  shot.setVelocity(glm::vec3(kSpeed, 0, 0));
  return shot;
}

GameEntity wall(Engine &engine, const char *name, float z, BodyShape shape = BodyShape::Box) {
  return engine.create(name,
                       Desc("box").at(0, 5, z).size(0.1f, 4, 4).body(BodyType::Static, shape).components({"Mark"}));
}

// Adds up the contacts of the shots; for the condition of a step that waits
void countHits(Engine &engine) {
  engine.physics().forEachContact<Shot, Mark>([](Entity, Shot &shot, Entity, Mark &) { ++shot.hits; });
}
void fly(Engine &engine, testing::Steps &steps, int frames) {
  auto left = std::make_shared<int>(frames);
  steps.until(
      [&engine, left] {
        countHits(engine);
        return --*left <= 0;
      },
      "the shots to fly", frames + 5);
}
} // namespace

TEST_CASE(continuous_body_does_not_jump_over_a_thin_wall) {
  registerKinds(engine);
  wall(engine, "Wall", 0.0f);
  wall(engine, "Triangles", 10.0f, BodyShape::Mesh);
  GameEntity plain = shoot(engine, "Plain", -1.0f, false), fast = shoot(engine, "Fast", 1.0f, true);
  GameEntity atMesh = shoot(engine, "AtMesh", 10.0f, true);
  // Wherever its steps end
  std::vector<GameEntity> others;
  for (int i = 0; i < 10; ++i)
    others.push_back(shoot(engine, "Other" + std::to_string(i), 0.0f, true, 3.5f + 0.3f * static_cast<float>(i),
                           -5.0f - 0.1f * static_cast<float>(i)));
  fly(engine, steps, 30);
  steps.step(0, [&engine, plain, fast, atMesh, others] {
    CHECK(plain.position().x > 10.0f); // what this is for
    CHECK_EQ(engine.get<Shot>(plain.id()).hits, 0);
    CHECK(fast.position().x < 0.0f);
    CHECK_EQ(engine.get<Shot>(fast.id()).hits, 1);
    CHECK(atMesh.position().x < 0.0f);
    CHECK_EQ(engine.get<Shot>(atMesh.id()).hits, 1);
    for (const GameEntity &other : others) {
      CHECK(other.position().x < 0.0f);
      CHECK_EQ(engine.get<Shot>(other.id()).hits, 1);
    }
  });
}

// What it hits need not stand still, nor be a wall
TEST_CASE(continuous_body_hits_characters_and_other_bodies) {
  registerKinds(engine);
  engine.create("Floor", Desc("box").at(0, -0.5f, 0).size(30, 1, 30).body(BodyType::Static));
  engine.create("Hero", Desc().at(0, 0.9f, 0).character().components({"Mark"}));
  GameEntity plate = engine.create(
      "Plate",
      Desc("box").at(0, 5, 5).size(0.1f, 1, 1).body(BodyType::Dynamic, BodyShape::Box, 0.5f).components({"Mark"}));
  engine.get<RigidBody>(plate.id()).gravityScale = 0.0f;
  const float quick = 400.0f; // over six units a step, past the whole capsule
  GameEntity atHero = shoot(engine, "AtHero", 0.0f, true, 1.0f), missed = shoot(engine, "Missed", 0.0f, false, 1.2f);
  atHero.setVelocity(glm::vec3(quick, 0, 0));
  missed.setVelocity(glm::vec3(quick, 0, 0));
  GameEntity atPlate = shoot(engine, "AtPlate", 5.0f, true);
  fly(engine, steps, 20);
  steps.step(0, [&engine, atHero, missed, atPlate, plate] {
    CHECK_EQ(engine.get<Shot>(atHero.id()).hits, 1);
    CHECK(atHero.position().x < 0.0f);
    CHECK(missed.position().x > 10.0f);
    CHECK_EQ(engine.get<Shot>(atPlate.id()).hits, 1);
    CHECK(plate.velocity().x > 1.0f); // and pushes it
  });
}

TEST_CASE(continuous_body_passes_what_it_should_pass) {
  registerKinds(engine);
  GameEntity zone = wall(engine, "Zone", 0.0f);
  engine.get<RigidBody>(zone.id()).sensor = true;
  engine.physics().layers().setCollide("projectile", "enemy", false);
  wall(engine, "Friend", 10.0f).setLayer("enemy");
  GameEntity through = shoot(engine, "Through", 0.0f, true), beyond = shoot(engine, "Beyond", 10.0f, true);
  beyond.setLayer("projectile");
  steps.step(30, [through, beyond] {
    CHECK(through.position().x > 10.0f);
    CHECK_NEAR(through.velocity().x, kSpeed, 0.1f);
    CHECK(beyond.position().x > 10.0f);
  });
}

// Turned on and off on a body that is flying: it keeps its motion, and static and kinematic ones do not mind
TEST_CASE(continuous_body_changes_at_once) {
  registerKinds(engine);
  GameEntity target = wall(engine, "Wall", 0.0f);
  GameEntity on = shoot(engine, "On", -1.0f, false), off = shoot(engine, "Off", 1.0f, true);
  GameEntity lift = engine.create("Lift", Desc("box").at(0, 0, 20).body(BodyType::Kinematic));
  steps.step(2, [&engine, on, off, target, lift] {
    engine.get<RigidBody>(on.id()).continuous = true;
    engine.get<RigidBody>(off.id()).continuous = false;
    engine.get<RigidBody>(target.id()).continuous = true;
    engine.get<RigidBody>(lift.id()).continuous = true;
  });
  steps.step(1, [on, off] {
    CHECK_NEAR(on.velocity().x, kSpeed, 0.1f);
    CHECK_NEAR(off.velocity().x, kSpeed, 0.1f);
  });
  steps.step(27, [on, off] {
    CHECK(on.position().x < 0.0f);
    CHECK(off.position().x > 10.0f);
  });
}

// Built again (another size, another type and back), or woken by the shot itself, it still looks
TEST_CASE(continuous_body_survives_being_built_again) {
  registerKinds(engine);
  wall(engine, "Wall", 0.0f);
  GameEntity resized = shoot(engine, "Resized", -1.0f, true), retyped = shoot(engine, "Retyped", 0.0f, true);
  GameEntity rested = shoot(engine, "Rested", 1.0f, false);
  for (GameEntity shot : {resized, retyped, rested})
    shot.setVelocity(glm::vec3(0));
  steps.step(2, [&engine, resized, retyped] {
    engine.get<RigidBody>(resized.id()).mass = 0.2f;
    engine.get<RigidBody>(retyped.id()).type = BodyType::Static;
  });
  steps.step(2, [&engine, retyped] { engine.get<RigidBody>(retyped.id()).type = BodyType::Dynamic; });
  steps.step(90, [&engine, rested] { engine.get<RigidBody>(rested.id()).continuous = true; }); // asleep by now
  steps.step(2, [resized, retyped, rested] {
    for (GameEntity shot : {resized, retyped, rested})
      shot.setVelocity(glm::vec3(kSpeed, 0, 0));
  });
  steps.step(30, [resized, retyped, rested] {
    for (GameEntity shot : {resized, retyped, rested})
      CHECK(shot.position().x > -5.6f && shot.position().x < 0.0f);
  });
}

// Two that meet head on see each other when both are continuous; one that is a sensor is stopped by nothing
TEST_CASE(continuous_body_meets_another_and_a_sensor_does_not_look) {
  registerKinds(engine);
  wall(engine, "Wall", 10.0f);
  GameEntity left = shoot(engine, "Left", 0.0f, true), right = shoot(engine, "Right", 0.0f, true, 5.0f, 5.25f);
  right.setVelocity(glm::vec3(-kSpeed, 0, 0));
  GameEntity ghost = shoot(engine, "Ghost", 10.0f, true);
  engine.get<RigidBody>(ghost.id()).sensor = true;
  ghost.setVelocity(glm::vec3(kSpeed, 0, 0));
  steps.step(30, [left, right, ghost] {
    CHECK(left.position().x < right.position().x);
    CHECK(ghost.position().x > 10.0f);
  });
}

TEST_CASE(continuous_body_is_kept_in_the_scene) {
  registerKinds(engine);
  const std::string file = testing::tempDir("continuous_body") + "/scene.json";
  shoot(engine, "Fast", 0.0f, true);
  shoot(engine, "Plain", 5.0f, false);
  CHECK(testing::saveWholeScene(engine, file));
  engine.loadScene(file);
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene", 300);
  steps.step(1, [&engine] {
    CHECK(engine.get<RigidBody>(engine.find("Fast").id()).continuous);
    CHECK(!engine.get<RigidBody>(engine.find("Plain").id()).continuous);
  });
}
