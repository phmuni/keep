// Particles: emission, lifetimes, spawn shapes, motion, attraction, scene files and drawing. Most tests call
// ParticleSystem::update themselves inside one frame, so a step's length is the test's choice and nothing else runs.

#include "components/camera.h"
#include "components/gravityLens.h"
#include "components/light.h"
#include "components/particleEmitter.h"
#include "components/transform.h"
#include "describe.h"
#include "engine/engine.h"
#include "engine/gameTime.h"
#include "foundation/config.h"
#include "picture.h"
#include "rendering/renderer.h"
#include "systems/render/particleSystem.h"
#include "systems/render/renderSystem.h"
#include "systems/render/resourceSystem.h"
#include "systems/scene/sceneSerializer.h"
#include "testing.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <vector>

namespace {
ParticleSystem &particles(Engine &engine) { return engine.getSystemManager().getSystem<ParticleSystem>(); }

// An emitter that only does what the test asks: no emission of its own, particles that stand still, keep their size and
// last long
ParticleEmitter &still(GameEntity &entity) {
  ParticleEmitter &emitter = *entity.addParticles();
  emitter.emitRate = 0.0f;
  emitter.particleLifetime = 1000.0f;
  emitter.speed = emitter.speedVariance = 0.0f;
  emitter.sizeDecay = 0.0f;
  emitter.gravity = glm::vec3(0.0f);
  emitter.spread = 0.0f;
  emitter.maxParticles = 1000;
  return emitter;
}

void run(Engine &engine, float seconds, float fps = 60.0f) {
  const int frames = static_cast<int>(std::lround(seconds * fps));
  for (int i = 0; i < frames; ++i)
    particles(engine).update(1.0f / fps);
}

int count(const ParticleEmitter &emitter) { return static_cast<int>(emitter.particles.size()); }

int drawn(Engine &engine) {
  return engine.getSystemManager().getSystem<RenderSystem>().getRenderer().getLastFrameStats().particles;
}

// The average color (0 to 255) of a few pixels at the middle of the screenshot, where the test camera looks
glm::vec3 centerOf(const std::string &bmpPath) {
  SDL_Surface *loaded = SDL_LoadBMP(bmpPath.c_str());
  SDL_Surface *rgba = loaded ? SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32) : nullptr;
  SDL_DestroySurface(loaded);
  if (!rgba) {
    testing::context().fail("cannot read the screenshot " + bmpPath);
    return glm::vec3(-1.0f);
  }
  glm::vec3 sum(0.0f);
  for (int dy = -1; dy <= 1; ++dy)
    for (int dx = -1; dx <= 1; ++dx) {
      const uint8_t *pixel =
          static_cast<const uint8_t *>(rgba->pixels) + (rgba->h / 2 + dy) * rgba->pitch + (rgba->w / 2 + dx) * 4;
      sum += glm::vec3(pixel[0], pixel[1], pixel[2]);
    }
  SDL_DestroySurface(rgba);
  return sum / 9.0f;
}

// A picture of 2 x 2 squares of one color each: red and green above, blue and white below
std::string writeSheet(const std::string &path) {
  constexpr int kSide = 32;
  SDL_Surface *surface = SDL_CreateSurface(kSide * 2, kSide * 2, SDL_PIXELFORMAT_RGBA32);
  const Uint8 colors[4][3] = {{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 255}};
  for (int i = 0; i < 4; ++i) {
    const SDL_Rect square{(i % 2) * kSide, (i / 2) * kSide, kSide, kSide};
    SDL_FillSurfaceRect(surface, &square, SDL_MapSurfaceRGBA(surface, colors[i][0], colors[i][1], colors[i][2], 255));
  }
  CHECK(SDL_SaveBMP(surface, path.c_str()));
  SDL_DestroySurface(surface);
  return std::filesystem::absolute(path).string();
}

// One pixel of a screenshot, `dx` and `dy` from its middle (dy down)
glm::vec3 pixelOf(const std::string &bmpPath, int dx, int dy) {
  SDL_Surface *loaded = SDL_LoadBMP(bmpPath.c_str());
  Uint8 r = 0, g = 0, b = 0;
  CHECK(loaded && SDL_ReadSurfacePixel(loaded, loaded->w / 2 + dx, loaded->h / 2 + dy, &r, &g, &b, nullptr));
  SDL_DestroySurface(loaded);
  return glm::vec3(r, g, b);
}

// Adds steps that take a screenshot and hand its middle to `check`
void look(Engine &engine, testing::Steps &steps, const std::string &file, std::function<void(glm::vec3)> check) {
  steps.step(3, [&engine, file] { engine.captureScreenshot(file, 0.0f, false); });
  steps.step(2, [file, check] { check(centerOf(file)); });
}

void aim(Engine &engine) {
  engine.get<Camera>(engine.find("TestCamera").id()).lookAt(glm::vec3(0.0f, 0.0f, 8.0f), glm::vec3(0.0f));
}
} // namespace

// ---- Emission and lifetime

TEST_CASE(particles_emit_at_the_rate_at_any_frame_rate) {
  for (float fps : {30.0f, 60.0f, 144.0f, 1000.0f}) {
    GameEntity fx = engine.create("Fx");
    ParticleEmitter &emitter = still(fx);
    emitter.emitRate = 50.0f;
    run(engine, 2.0f, fps);
    CHECK_NEAR(float(count(emitter)), 100.0f, 1.0f);
    fx.destroy();
  }
}

TEST_CASE(particles_inactive_emits_nothing_and_lets_the_rest_live) {
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.emitRate = 60.0f;
  run(engine, 0.5f);
  const int made = count(emitter);
  CHECK(made >= 29);
  emitter.active = false;
  run(engine, 1.0f);
  CHECK_EQ(count(emitter), made);
  // The time it was off is not owed when it comes back
  emitter.active = true;
  run(engine, 0.5f);
  CHECK_NEAR(float(count(emitter)), float(made + 30), 1.0f);
}

TEST_CASE(particles_die_after_their_lifetime) {
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.particleLifetime = 1.0f; // each within 20% of it
  fx.burst(200);
  for (const Particle &particle : emitter.particles)
    CHECK(particle.maxLife >= 0.8f && particle.maxLife <= 1.2f);
  run(engine, 0.75f);
  CHECK_EQ(count(emitter), 200);
  run(engine, 0.25f); // half way through the spread of lifetimes: some, not all
  CHECK(count(emitter) > 0 && count(emitter) < 200);
  run(engine, 0.3f);
  CHECK_EQ(count(emitter), 0);
}

// Those that live on stay in the order they were made in, each as it would be without the others
TEST_CASE(particles_that_live_on_keep_their_order) {
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.gravity = glm::vec3(0.0f, -2.0f, 0.0f);
  emitter.spinVariance = 1.0f; // (their spin is set below)
  fx.burst(30);
  for (int i = 0; i < 30; ++i) {
    Particle &particle = emitter.particles[static_cast<size_t>(i)];
    particle.position = glm::vec3(static_cast<float>(i), 0.0f, 0.0f);
    particle.velocity = glm::vec3(0.0f, static_cast<float>(i), 0.0f);
    particle.life = particle.maxLife = i % 3 == 0 ? 0.05f : 10.0f;
    particle.angle = 3.0f;
    particle.spin = 1.0f;
  }
  particles(engine).update(0.1f); // a third of them die, all over the list
  particles(engine).update(0.1f);
  CHECK_EQ(count(emitter), 20);
  int number = 0;
  for (const Particle &particle : emitter.particles) {
    while (number % 3 == 0)
      ++number;
    const float up = static_cast<float>(number); // the speed it began with
    CHECK_NEAR(particle.position, glm::vec3(up, (up - 0.2f) * 0.1f + (up - 0.4f) * 0.1f, 0.0f), 1e-4f);
    CHECK_NEAR(particle.life, 9.8f, 1e-4f);
    CHECK_NEAR(particle.angle, 3.2f - glm::two_pi<float>(), 1e-4f); // a turn is taken off past the half
    ++number;
  }
}

TEST_CASE(particles_no_lifetime_never_lives) {
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.particleLifetime = 0.0f;
  emitter.emitRate = 60.0f;
  run(engine, 1.0f);
  CHECK_EQ(count(emitter), 0);
}

TEST_CASE(particles_full_emitter_refills_as_they_die) {
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.emitRate = 100.0f;
  emitter.particleLifetime = 1.0f;
  emitter.maxParticles = 20;
  for (int i = 0; i < 300; ++i) {
    particles(engine).update(1.0f / 60.0f);
    CHECK(count(emitter) <= 20);
  }
  CHECK(count(emitter) >= 15); // full but for the ones that just died
  emitter.maxParticles = 0;
  CHECK_EQ(particles(engine).burst(fx.id(), 5), 0);
  emitter.maxParticles = -3;
  CHECK_EQ(particles(engine).burst(fx.id(), 5), 0);
  emitter.maxParticles = 1000;
  CHECK_EQ(particles(engine).burst(fx.id(), -5), 0);
}

TEST_CASE(particles_emitters_are_independent) {
  GameEntity a = engine.create("A"), b = engine.create("B");
  still(a).emitRate = 60.0f;
  still(b).emitRate = 30.0f;
  run(engine, 1.0f);
  CHECK_NEAR(float(count(*a.particles())), 60.0f, 1.0f);
  CHECK_NEAR(float(count(*b.particles())), 30.0f, 1.0f);
  a.clearParticles();
  CHECK_EQ(count(*a.particles()), 0);
  CHECK(count(*b.particles()) > 0);
  a.destroy();
  run(engine, 1.0f);
  CHECK_NEAR(float(count(*b.particles())), 60.0f, 1.0f);
}

// ---- Where they start and which way they go

TEST_CASE(particles_cone_follows_the_direction) {
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.speed = 3.0f;
  emitter.emitDirection = glm::vec3(5.0f, 0.0f, 0.0f); // any length: only where it points counts
  fx.burst(50);
  for (const Particle &particle : emitter.particles)
    CHECK_NEAR(particle.velocity, glm::vec3(3.0f, 0.0f, 0.0f), 1e-4f);

  fx.clearParticles();
  emitter.emitDirection = glm::vec3(0.0f); // none: up
  fx.burst(1);
  CHECK_EQ(count(emitter), 1);
  CHECK_NEAR(emitter.particles.front().velocity, glm::vec3(0.0f, 3.0f, 0.0f), 1e-4f);

  fx.clearParticles();
  emitter.spread = 0.5f;
  emitter.speedVariance = 1.0f;
  fx.burst(300);
  float slowest = 10.0f, fastest = 0.0f, widest = 1.0f;
  for (const Particle &particle : emitter.particles) {
    const float speed = glm::length(particle.velocity);
    CHECK(speed >= 1.999f && speed <= 4.001f);
    CHECK(particle.velocity.y > 0.0f);
    slowest = std::min(slowest, speed);
    fastest = std::max(fastest, speed);
    widest = std::min(widest, particle.velocity.y / speed);
  }
  CHECK(slowest < 2.2f && fastest > 3.8f); // the whole range is used
  CHECK(widest < 0.95f);                   // and they do spread
}

TEST_CASE(particles_sphere_fills_it_or_covers_its_surface) {
  GameEntity fx = engine.create("Fx", Desc().at(10.0f, 0.0f, 0.0f));
  ParticleEmitter &emitter = still(fx);
  emitter.emissionShape = EmissionShape::Sphere;
  emitter.sphereRadius = 2.0f;
  emitter.speed = 1.0f;
  const glm::vec3 center(10.0f, 0.0f, 0.0f);
  fx.burst(500);
  int inner = 0;
  glm::vec3 low(100.0f), high(-100.0f);
  for (const Particle &particle : emitter.particles) {
    const glm::vec3 out = particle.position - center;
    CHECK(glm::length(out) <= 2.001f);
    inner += glm::length(out) < 1.0f;
    CHECK_NEAR(particle.velocity, glm::normalize(out), 1e-2f); // outward
    low = glm::min(low, out);
    high = glm::max(high, out);
  }
  CHECK(inner > 30 && inner < 100); // even by volume: an eighth of it is within half the radius
  CHECK(std::max({low.x, low.y, low.z}) < -1.5f && std::min({high.x, high.y, high.z}) > 1.5f);

  fx.clearParticles();
  emitter.sphereSurfaceOnly = true;
  fx.burst(100);
  for (const Particle &particle : emitter.particles)
    CHECK_NEAR(glm::length(particle.position - center), 2.0f, 1e-3f);
}

TEST_CASE(particles_ring_is_a_flat_annulus) {
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.emissionShape = EmissionShape::Ring;
  emitter.ringInnerRadius = 3.0f;
  emitter.ringOuterRadius = 5.0f;
  emitter.ringThickness = 0.5f;
  fx.burst(400);
  float nearest = 100.0f, farthest = 0.0f, highest = 0.0f;
  for (const Particle &particle : emitter.particles) {
    const float radius = glm::length(glm::vec2(particle.position.x, particle.position.z));
    CHECK(radius >= 2.999f && radius <= 5.001f);
    CHECK(std::fabs(particle.position.y) <= 0.501f);
    nearest = std::min(nearest, radius);
    farthest = std::max(farthest, radius);
    highest = std::max(highest, particle.position.y);
  }
  CHECK(nearest < 3.2f && farthest > 4.8f && highest > 0.4f);

  // Radii the wrong way around: the outer one gives way
  fx.clearParticles();
  emitter.ringOuterRadius = 1.0f;
  fx.burst(20);
  for (const Particle &particle : emitter.particles)
    CHECK_NEAR(glm::length(glm::vec2(particle.position.x, particle.position.z)), 3.0f, 1e-3f);
}

TEST_CASE(particles_box_fills_its_extents) {
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.emissionShape = EmissionShape::Box;
  emitter.boxHalfExtents = glm::vec3(1.0f, 2.0f, 3.0f);
  fx.burst(500);
  glm::vec3 low(100.0f), high(-100.0f);
  for (const Particle &particle : emitter.particles) {
    low = glm::min(low, particle.position);
    high = glm::max(high, particle.position);
  }
  CHECK_NEAR(low, glm::vec3(-1.0f, -2.0f, -3.0f), 0.2f);
  CHECK_NEAR(high, glm::vec3(1.0f, 2.0f, 3.0f), 0.2f);
  for (int axis = 0; axis < 3; ++axis)
    CHECK(low[axis] >= -emitter.boxHalfExtents[axis] && high[axis] <= emitter.boxHalfExtents[axis]);
}

// New particles start where the emitter is now; the ones already out stay in the world where they were
TEST_CASE(particles_stay_behind_a_moving_emitter) {
  GameEntity fx = engine.create("Fx", Desc().at(1.0f, 2.0f, 3.0f));
  ParticleEmitter &emitter = still(fx);
  emitter.offset = glm::vec3(0.0f, 1.0f, 0.0f);
  fx.burst(1);
  engine.get<Transform>(fx.id()).position = glm::vec3(-5.0f, 0.0f, 0.0f);
  run(engine, 0.5f);
  fx.burst(1);
  CHECK_EQ(count(emitter), 2);
  if (count(emitter) != 2)
    return;
  CHECK_NEAR(emitter.particles[0].position, glm::vec3(1.0f, 3.0f, 3.0f), 1e-4f);
  CHECK_NEAR(emitter.particles[1].position, glm::vec3(-5.0f, 1.0f, 0.0f), 1e-4f);
}

// ---- How they change

TEST_CASE(particles_fall_with_gravity) {
  for (float fps : {30.0f, 144.0f}) {
    GameEntity fx = engine.create("Fx");
    ParticleEmitter &emitter = still(fx);
    emitter.gravity = glm::vec3(0.0f, -10.0f, 0.0f);
    emitter.speed = 4.0f;
    emitter.emitDirection = glm::vec3(1.0f, 0.0f, 0.0f);
    fx.burst(1);
    run(engine, 1.0f, fps);
    CHECK_NEAR(emitter.particles.front().velocity, glm::vec3(4.0f, -10.0f, 0.0f), 0.01f);
    CHECK_NEAR(emitter.particles.front().position, glm::vec3(4.0f, -5.0f, 0.0f), 0.2f); // up to a step off
    fx.destroy();
  }
}

TEST_CASE(particles_fade_from_the_start_color_to_the_end_color) {
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.particleLifetime = 1.0f;
  emitter.startColor = glm::vec4(1.0f, 0.0f, 0.5f, 1.0f);
  emitter.endColor = glm::vec4(0.0f, 1.0f, 0.5f, 0.0f);
  fx.burst(20);
  run(engine, 0.5f);
  CHECK_EQ(count(emitter), 20);
  for (const Particle &particle : emitter.particles) {
    const float age = 0.5f / particle.maxLife;
    CHECK_NEAR(particle.color.r, 1.0f - age, 0.01f);
    CHECK_NEAR(particle.color.g, age, 0.01f);
    CHECK_NEAR(particle.color.b, 0.5f, 0.01f);
    CHECK_NEAR(particle.color.a, 1.0f - age, 0.01f);
  }
}

TEST_CASE(particles_shrink_with_size_decay) {
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.size = 2.0f;
  fx.burst(50);
  for (const Particle &particle : emitter.particles)
    CHECK(particle.size >= 1.399f && particle.size <= 2.601f); // within 30%
  const float before = emitter.particles.front().size;
  run(engine, 1.0f);
  CHECK_EQ(emitter.particles.front().size, before); // none: as they were
  emitter.sizeDecay = 1.0f;
  run(engine, 1.0f);
  CHECK_NEAR(emitter.particles.front().size, before * std::exp(-1.0f), before * 0.01f);
  emitter.sizeDecay = 500.0f; // more than all of it in a step: never negative
  run(engine, 0.1f);
  CHECK_NEAR(emitter.particles.front().size, 0.001f, 1e-5f);
}

// ---- Attraction

TEST_CASE(particles_attract_pulls_toward_the_point) {
  GameEntity fx = engine.create("Fx", Desc().at(10.0f, 0.0f, 0.0f));
  ParticleEmitter &emitter = still(fx);
  emitter.attractMode = true;
  emitter.attractStrength = 4.0f;
  emitter.gravity = glm::vec3(0.0f, -100.0f, 0.0f); // not for particles that are attracted
  emitter.attractPoint = glm::vec3(0.0f);
  fx.burst(1);
  run(engine, 1.0f / 60.0f);
  // strength / distance^2, for one step
  CHECK_NEAR(emitter.particles.front().velocity, glm::vec3(-0.04f / 60.0f, 0.0f, 0.0f), 1e-5f);

  // Relative: from the entity
  fx.clearParticles();
  emitter.attractPointRelative = true;
  emitter.attractPoint = glm::vec3(0.0f, 2.0f, 0.0f);
  fx.burst(1);
  run(engine, 1.0f / 60.0f);
  CHECK_NEAR(emitter.particles.front().velocity, glm::vec3(0.0f, 1.0f / 60.0f, 0.0f), 1e-5f);
}

TEST_CASE(particles_friction_slows_the_same_at_any_frame_rate) {
  for (float fps : {30.0f, 144.0f}) {
    GameEntity fx = engine.create("Fx");
    ParticleEmitter &emitter = still(fx);
    emitter.attractMode = true; // friction is part of it
    emitter.friction = 1.0f;
    emitter.speed = 10.0f;
    fx.burst(1);
    run(engine, 1.0f, fps);
    CHECK_NEAR(emitter.particles.front().velocity.y, 10.0f * std::exp(-1.0f), 0.01f);
    fx.destroy();
  }
}

TEST_CASE(particles_at_the_center_die_or_are_recycled) {
  GameEntity fx = engine.create("Fx", Desc().at(0.5f, 0.0f, 0.0f));
  ParticleEmitter &emitter = still(fx);
  emitter.attractMode = true;
  emitter.resetRadius = 1.0f;
  emitter.colorRadius = 6.0f;
  emitter.enableRecycling = false;
  fx.burst(10);
  run(engine, 1.0f / 60.0f);
  CHECK_EQ(count(emitter), 0);

  emitter.enableRecycling = true;
  fx.burst(10);
  for (Particle &particle : emitter.particles)
    particle.life = 1.0f; // of 800 or more: recycled ones get the whole of it again
  run(engine, 1.0f / 60.0f);
  CHECK_EQ(count(emitter), 10);
  for (const Particle &particle : emitter.particles) {
    CHECK_NEAR(glm::length(particle.position), 6.0f, 0.05f); // a ring at the color radius
    CHECK_EQ(particle.life, particle.maxLife);
  }

  // Just outside the radius that resets when the color radius is inside it
  emitter.colorRadius = 0.5f;
  fx.clearParticles();
  fx.burst(10);
  run(engine, 1.0f / 60.0f);
  for (const Particle &particle : emitter.particles)
    CHECK_NEAR(glm::length(particle.position), 2.0f, 0.05f);
}

TEST_CASE(particles_emitted_tangentially_orbit) {
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.emissionShape = EmissionShape::Ring;
  emitter.ringInnerRadius = emitter.ringOuterRadius = 5.0f;
  emitter.attractMode = true;
  emitter.attractStrength = 125.0f;
  emitter.emitTangentially = true;
  emitter.tangentStrength = 1.0f;
  fx.burst(20);
  for (const Particle &particle : emitter.particles) {
    CHECK_NEAR(glm::length(particle.velocity), 5.0f, 0.01f); // sqrt(strength / radius)
    CHECK_NEAR(glm::dot(particle.velocity, particle.position), 0.0f, 0.01f);
  }
  run(engine, 2.0f * 3.14159f, 60.0f); // once around
  for (const Particle &particle : emitter.particles)
    CHECK_NEAR(glm::length(particle.position), 5.0f, 0.25f);
}

TEST_CASE(particles_colored_by_distance) {
  GameEntity fx = engine.create("Fx", Desc().at(2.0f, 0.0f, 0.0f));
  ParticleEmitter &emitter = still(fx);
  emitter.distBasedColor = true;
  emitter.colorRadius = 4.0f;
  emitter.startColor = glm::vec4(1.0f); // at the radius and beyond
  emitter.endColor = glm::vec4(0.0f);   // at the point
  fx.burst(1);
  run(engine, 1.0f / 60.0f);
  CHECK_NEAR(emitter.particles.front().color.r, 0.5f, 0.01f);

  // No radius, with a particle right on the point: still a color, not 0/0
  emitter.colorRadius = 0.0f;
  emitter.attractPoint = glm::vec3(2.0f, 0.0f, 0.0f);
  run(engine, 1.0f / 60.0f);
  CHECK_EQ(emitter.particles.front().color.r, 0.0f);
}

// ---- With the rest of the engine

TEST_CASE(particles_stand_still_while_paused) {
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.emitRate = 600.0f;
  emitter.speed = 1.0f;
  Engine *game = &engine;
  auto mark = std::make_shared<int>(0);
  auto where = std::make_shared<glm::vec3>(0.0f);
  auto note = [&emitter, mark, where] {
    *mark = count(emitter);
    CHECK(*mark > 0);
    *where = *mark ? emitter.particles.front().position : glm::vec3(0.0f);
  };
  auto same = [&emitter, mark, where] {
    CHECK_EQ(count(emitter), *mark);
    CHECK(!emitter.particles.empty() && emitter.particles.front().position == *where);
  };
  steps.step(10, [game] { game->time().setScale(0.0f); });
  steps.step(2, note);
  steps.step(10, [=] {
    same();
    game->time().setScale(1.0f);
  });
  steps.step(5, [=, &emitter] {
    CHECK(count(emitter) > *mark);
    CHECK(emitter.particles.front().position != *where);
    game->setToggle(Toggle::Paused, true);
  });
  steps.step(2, note);
  steps.step(10, [=] {
    same();
    game->setToggle(Toggle::Paused, false);
  });
  steps.step(5, [=, &emitter] { CHECK(count(emitter) > *mark); });
}

TEST_CASE(particles_scene_keeps_the_emitter) {
  const std::string path = testing::tempDir("particles_scene") + "/scene.json";
  GameEntity fx = engine.create("Fx", Desc().at(1.0f, 2.0f, 3.0f));
  ParticleEmitter &emitter = still(fx);
  emitter.emitRate = 33.0f;
  emitter.emissionShape = EmissionShape::Ring;
  emitter.ringOuterRadius = 7.0f;
  emitter.startColor = glm::vec4(0.1f, 0.2f, 0.3f, 0.4f);
  emitter.offset = glm::vec3(0.0f, 5.0f, 0.0f);
  emitter.maxParticles = 77;
  emitter.active = false;
  emitter.additiveBlending = false;
  emitter.attractPoint = glm::vec3(9.0f, 8.0f, 7.0f);
  emitter.friction = 0.25f;
  emitter.texture = "textures/decals/soot.png";
  emitter.columns = 4;
  emitter.rows = 2;
  emitter.frameRate = 12.0f;
  emitter.randomFrame = true;
  emitter.angleVariance = 180.0f;
  emitter.spinVariance = 45.0f;
  emitter.lit = true;
  emitter.glow = 2.5f;
  emitter.softness = 0.75f;
  fx.burst(5);
  CHECK(testing::saveWholeScene(engine, path));
  steps.step(0, [&engine, path] { engine.loadScene(path); });
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene loads", 300);
  steps.step(1, [&engine] {
    const ParticleEmitter *loaded = engine.find("Fx").particles();
    CHECK(loaded != nullptr);
    if (!loaded)
      return;
    CHECK_EQ(loaded->emitRate, 33.0f);
    CHECK_EQ(loaded->emissionShape, EmissionShape::Ring);
    CHECK_EQ(loaded->ringOuterRadius, 7.0f);
    CHECK(loaded->startColor == glm::vec4(0.1f, 0.2f, 0.3f, 0.4f));
    CHECK_EQ(loaded->offset, glm::vec3(0.0f, 5.0f, 0.0f));
    CHECK_EQ(loaded->maxParticles, 77);
    CHECK(!loaded->active);
    CHECK(!loaded->additiveBlending);
    CHECK_EQ(loaded->attractPoint, glm::vec3(9.0f, 8.0f, 7.0f));
    CHECK_EQ(loaded->friction, 0.25f);
    CHECK_EQ(loaded->texture, std::string("textures/decals/soot.png"));
    CHECK_EQ(loaded->columns, 4);
    CHECK_EQ(loaded->rows, 2);
    CHECK_EQ(loaded->frameRate, 12.0f);
    CHECK(loaded->randomFrame);
    CHECK_EQ(loaded->angleVariance, 180.0f);
    CHECK_EQ(loaded->spinVariance, 45.0f);
    CHECK(loaded->lit);
    CHECK_EQ(loaded->glow, 2.5f);
    CHECK_EQ(loaded->softness, 0.75f);
    CHECK(loaded->particles.empty()); // the ones in the air are not part of the scene
  });
}

TEST_CASE(particles_drawn_count) {
  GameEntity fx = engine.create("Fx");
  still(fx);
  fx.burst(40);
  GameEntity other = engine.create("Other");
  still(other).additiveBlending = false;
  other.burst(10);
  Engine *game = &engine;
  steps.step(3, [=]() mutable {
    CHECK_EQ(drawn(*game), 50);
    fx.setVisible(false); // hidden as the rest of the entity is; its particles go on living
  });
  steps.step(3, [=]() mutable {
    CHECK_EQ(drawn(*game), 10);
    CHECK_EQ(count(*fx.particles()), 40);
    fx.setVisible(true);
  });
  steps.step(3, [=]() mutable {
    CHECK_EQ(drawn(*game), 50);
    fx.destroy();
  });
  steps.step(3, [=]() mutable {
    CHECK_EQ(drawn(*game), 10);
    other.clearParticles();
  });
  steps.step(3, [=] { CHECK_EQ(drawn(*game), 0); });
}

// Two particles of one color on each other: additive blending sums them, alpha blending covers one with the other
TEST_CASE(particles_blending_on_screen) {
  const std::string dir = testing::tempDir("particles_blending");
  aim(engine);
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.size = 4.0f; // well over a pixel even at 30% less
  emitter.startColor = emitter.endColor = glm::vec4(0.3f, 0.0f, 0.0f, 1.0f);
  auto background = std::make_shared<glm::vec3>(0.0f);
  look(engine, steps, dir + "/none.bmp", [=](glm::vec3 color) mutable {
    *background = color;
    fx.burst(1);
  });
  look(engine, steps, dir + "/one.bmp", [=](glm::vec3 color) mutable {
    CHECK_NEAR(color.r, background->r + 0.3f * 255.0f, 4.0f);
    CHECK_NEAR(color.g, background->g, 2.0f);
    fx.burst(1);
  });
  look(engine, steps, dir + "/additive.bmp", [=](glm::vec3 color) {
    CHECK_NEAR(color.r, background->r + 0.6f * 255.0f, 4.0f);
    fx.particles()->additiveBlending = false;
  });
  look(engine, steps, dir + "/alpha.bmp", [=](glm::vec3 color) mutable {
    CHECK_NEAR(color.r, 0.3f * 255.0f, 4.0f); // the particle's own color, whatever is behind
    CHECK_NEAR(color.g, 0.0f, 2.0f);
    fx.setVisible(false);
  });
  look(engine, steps, dir + "/hidden.bmp", [=](glm::vec3 color) { CHECK_NEAR(color, *background, 2.0f); });
}

TEST_CASE(particles_hide_behind_objects) {
  const std::string dir = testing::tempDir("particles_depth");
  aim(engine);
  engine.create("Wall", Desc("box").at(0.0f, 0.0f, 2.0f).size(6, 6, 0.2f).color(0.0f, 0.0f, 0.0f));
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.size = 2.0f;
  emitter.startColor = emitter.endColor = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
  fx.burst(1);
  Engine *game = &engine;
  look(engine, steps, dir + "/behind.bmp", [=](glm::vec3 color) {
    CHECK(color.r < 100.0f);
    game->get<Transform>(game->find("Wall").id()).position.z = -2.0f;
  });
  look(engine, steps, dir + "/front.bmp", [](glm::vec3 color) { CHECK(color.r > 240.0f); });
}

TEST_CASE(particles_fade_out_in_fog) {
  const std::string dir = testing::tempDir("particles_fog");
  aim(engine);
  Fog fog;
  fog.enabled = true;
  fog.matchSky = false;
  fog.mode = FogMode::Linear;
  fog.color = glm::vec3(0.0f);
  fog.start = 2.0f;
  fog.finish = 6.0f; // the particle is 8 away
  engine.graphics().setFog(fog);
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.size = 4.0f;
  emitter.startColor = emitter.endColor = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
  fx.burst(1);
  Engine *game = &engine;
  look(engine, steps, dir + "/lost.bmp", [=](glm::vec3 color) {
    CHECK(color.r < 100.0f);
    Fog thin = fog;
    thin.start = 20.0f;
    thin.finish = 40.0f;
    game->graphics().setFog(thin);
  });
  look(engine, steps, dir + "/near.bmp", [](glm::vec3 color) { CHECK(color.r > 240.0f); });
}

// The first visible lens bends the particles behind it; a hidden one bends nothing
TEST_CASE(particles_gravity_lens_bends_them_away) {
  const std::string path = testing::tempDir("particles_lens") + "/bent.bmp";
  aim(engine);
  Engine *game = &engine;
  const Entity lens =
      engine.entities().create("Lens").withTransform(glm::vec3(0.0f)).withComponent<GravityLens>(1.0f).build();
  // Almost right behind the lens: its two images are bent far to the sides, so the middle, where it would be, is empty
  GameEntity fx = engine.create("Fx", Desc().at(0.05f, 0.0f, -8.0f));
  ParticleEmitter &emitter = still(fx);
  emitter.size = 1.0f;
  emitter.startColor = emitter.endColor = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
  fx.burst(1);
  look(engine, steps, path, [](glm::vec3 color) { CHECK(color.r < 100.0f); });
  steps.step(0, [game, lens] { game->entity(lens).setVisible(false); });
  look(engine, steps, path + "2.bmp", [](glm::vec3 color) { CHECK(color.r > 240.0f); });
}

// With nothing to draw over it the scene goes to the screen in one pass: the same picture as by way of the display
// target, which particles draw into. Those that come later are still hidden by what is in front of them.
TEST_CASE(particles_change_nothing_in_the_picture_around_them) {
  auto emitter = std::make_shared<GameEntity>();
  const std::string dir = testing::tempDir("particles_picture");
  steps.step(0, [&engine, emitter]() {
    engine.setWindowSize(641, 359);
    Camera &camera = engine.get<Camera>(engine.find("TestCamera").id());
    camera.lookAt(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f));
    GameEntity ball = engine.create("Ball", Desc("models/sphere/sphere.obj").at(0, 0, -5));
    ball.setColor(glm::vec3(0.2f, 0.4f, 0.8f));
    ball.setEmission(glm::vec3(1.0f, 0.5f, 0.2f), 3.0f); // for the bloom
    *emitter = engine.create("Emitter");
    still(*emitter);
  });
  steps.step(4, [&engine, dir]() { engine.captureScreenshot(dir + "/alone.bmp", 0.0f, false); });
  steps.step(2, [&engine, emitter]() {
    CHECK(!particles(engine).seen().any());
    Particle particle;
    particle.position = glm::vec3(0.0f, 0.0f, -20.0f); // behind the ball
    particle.life = particle.maxLife = 1000.0f;
    particle.size = 0.5f;
    engine.get<ParticleEmitter>(emitter->id()).particles.push_back(particle);
  });
  steps.step(3, [&engine, dir]() {
    CHECK(particles(engine).seen().any());
    CHECK_EQ(drawn(engine), 1);
    engine.captureScreenshot(dir + "/particle.bmp", 0.0f, false);
  });
  steps.step(2, [dir]() {
    SDL_Surface *images[2];
    const char *names[] = {"/alone.bmp", "/particle.bmp"};
    for (int i = 0; i < 2; ++i) {
      SDL_Surface *loaded = SDL_LoadBMP((dir + names[i]).c_str());
      images[i] = loaded ? SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32) : nullptr;
      SDL_DestroySurface(loaded);
    }
    CHECK(images[0] && images[1]);
    if (images[0] && images[1]) {
      CHECK_EQ(images[0]->w, images[1]->w);
      CHECK_EQ(images[0]->h, images[1]->h);
      int worst = 0, brightest = 0;
      for (int y = 0; y < std::min(images[0]->h, images[1]->h); ++y)
        for (int x = 0; x < std::min(images[0]->w, images[1]->w) * 4; ++x) {
          const int a = static_cast<uint8_t *>(images[0]->pixels)[y * images[0]->pitch + x];
          const int b = static_cast<uint8_t *>(images[1]->pixels)[y * images[1]->pitch + x];
          worst = std::max(worst, std::abs(a - b));
          brightest = std::max(brightest, x % 4 == 3 ? 0 : a);
        }
      CHECK(worst <= 2);
      CHECK(brightest > 200);
    }
    SDL_DestroySurface(images[0]);
    SDL_DestroySurface(images[1]);
  });
}

TEST_CASE(particles_play_the_frames_of_a_sheet) {
  ParticleEmitter emitter;
  Particle particle;
  particle.maxLife = 2.0f;
  const auto at = [&](float age) {
    particle.life = particle.maxLife - age;
    return ParticleSystem::frameOf(emitter, particle);
  };
  CHECK_EQ(at(1.0f), 0); // one picture
  emitter.columns = 4;
  emitter.rows = 2;
  // Once in its life, whatever its length
  CHECK_EQ(at(0.0f), 0);
  CHECK_EQ(at(0.3f), 1);
  CHECK_EQ(at(1.0f), 4);
  CHECK_EQ(at(1.99f), 7);
  CHECK_EQ(at(2.0f), 7); // not past the last
  // Over and over
  emitter.frameRate = 10.0f;
  CHECK_EQ(at(0.35f), 3);
  CHECK_EQ(at(0.95f), 1);
  particle.firstFrame = 6;
  CHECK_EQ(at(0.35f), 1);
  // A frame of its own, kept
  emitter.frameRate = 0.0f;
  emitter.randomFrame = true;
  CHECK_EQ(at(0.0f), 6);
  CHECK_EQ(at(1.9f), 6);
  // A sheet made smaller, and values that make no sense
  emitter.columns = 2;
  CHECK_EQ(at(1.0f), 2);
  emitter.columns = -3;
  emitter.rows = 0;
  CHECK_EQ(at(1.0f), 0);
  emitter.columns = 1000000;
  emitter.rows = 1000000;
  emitter.frameRate = std::numeric_limits<float>::infinity();
  const int most = ParticleEmitter::kMaxSheetSide * ParticleEmitter::kMaxSheetSide;
  CHECK(at(1.0f) >= 0 && at(1.0f) < most);
  emitter.frameRate = std::numeric_limits<float>::quiet_NaN();
  CHECK(at(1.0f) >= 0 && at(1.0f) < most);
}

TEST_CASE(particles_start_turned_and_on_frames_of_their_own) {
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  fx.burst(50);
  for (const Particle &particle : emitter.particles) {
    CHECK_EQ(particle.angle, 0.0f);
    CHECK_EQ(particle.spin, 0.0f);
    CHECK_EQ(particle.firstFrame, 0);
  }
  fx.clearParticles();
  emitter.angleVariance = 90.0f;
  emitter.spinVariance = 180.0f;
  emitter.columns = 3;
  emitter.randomFrame = true;
  fx.burst(200);
  float least = 0.0f, most = 0.0f;
  int seen[3] = {};
  for (const Particle &particle : emitter.particles) {
    least = std::min(least, particle.angle);
    most = std::max(most, particle.angle);
    CHECK(std::abs(particle.spin) <= glm::radians(180.0f));
    CHECK(particle.firstFrame >= 0 && particle.firstFrame < 3);
    if (particle.firstFrame >= 0 && particle.firstFrame < 3)
      ++seen[particle.firstFrame];
  }
  CHECK(least < -1.2f && least >= glm::radians(-90.0f));
  CHECK(most > 1.2f && most <= glm::radians(90.0f));
  CHECK(seen[0] > 0 && seen[1] > 0 && seen[2] > 0);
  const float angle = emitter.particles[0].angle, spin = emitter.particles[0].spin;
  particles(engine).update(0.1f);
  CHECK_NEAR(std::remainder(emitter.particles[0].angle - (angle + spin * 0.1f), 6.2831853f), 0.0f, 1e-4f);
}

TEST_CASE(particles_show_their_texture) {
  const std::string dir = testing::tempDir("particles_texture");
  const std::string sheet = writeSheet(dir + "/sheet.bmp");
  aim(engine);
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.size = 4.0f;
  emitter.additiveBlending = false;
  emitter.startColor = emitter.endColor = glm::vec4(1.0f);
  emitter.texture = sheet;
  fx.burst(1);
  emitter.particles[0].size = 4.0f;
  // It is 150 pixels wide: 300 / the 8 units it is away, times its size
  constexpr int kIn = 40, kEdge = 73;
  const glm::vec3 red(255, 0, 0), green(0, 255, 0), blue(0, 0, 255), white(255);
  const auto corners = [=](const std::string &file, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d) {
    CHECK_NEAR(pixelOf(file, -kIn, -kIn), a, 6.0f);
    CHECK_NEAR(pixelOf(file, kIn, -kIn), b, 6.0f);
    CHECK_NEAR(pixelOf(file, -kIn, kIn), c, 6.0f);
    CHECK_NEAR(pixelOf(file, kIn, kIn), d, 6.0f);
  };
  look(engine, steps, dir + "/whole.bmp", [=](glm::vec3) {
    corners(dir + "/whole.bmp", red, green, blue, white);
    fx.particles()->particles[0].angle = 3.14159265f;
  });
  look(engine, steps, dir + "/turned.bmp", [=](glm::vec3) {
    corners(dir + "/turned.bmp", white, blue, green, red);
    ParticleEmitter &now = *fx.particles();
    now.particles[0].angle = 1.57079633f; // a quarter, counterclockwise
  });
  look(engine, steps, dir + "/quarter.bmp", [=](glm::vec3) {
    corners(dir + "/quarter.bmp", green, white, red, blue);
    ParticleEmitter &now = *fx.particles();
    now.particles[0].angle = 0.0f;
    now.columns = now.rows = 2;
    now.randomFrame = true;
  });
  const glm::vec3 frames[] = {red, green, blue, white};
  for (int i = 0; i < 4; ++i) {
    steps.step(0, [=] { fx.particles()->particles[0].firstFrame = i; });
    const std::string file = dir + "/frame" + std::to_string(i) + ".bmp";
    look(engine, steps, file, [=](glm::vec3) {
      corners(file, frames[i], frames[i], frames[i], frames[i]);
      // Up to its edges, with nothing of the frames beside it
      CHECK_NEAR(pixelOf(file, -kEdge, 0), frames[i], 6.0f);
      CHECK_NEAR(pixelOf(file, kEdge, 0), frames[i], 6.0f);
      CHECK_NEAR(pixelOf(file, 0, -kEdge), frames[i], 6.0f);
      CHECK_NEAR(pixelOf(file, 0, kEdge), frames[i], 6.0f);
    });
  }
  // Far smaller than the picture: a small level of it, still of one frame alone
  steps.step(0, [=] {
    fx.particles()->particles[0].firstFrame = 1;
    fx.particles()->particles[0].size = 0.1f;
  });
  look(engine, steps, dir + "/small.bmp", [=](glm::vec3 color) {
    CHECK_NEAR(color, green, 6.0f);
    fx.particles()->texture.clear(); // the soft disc again
    fx.particles()->particles[0].size = 4.0f;
  });
  look(engine, steps, dir + "/disc.bmp", [=](glm::vec3 color) { CHECK_NEAR(color, white, 2.0f); });
}

// Read ahead with the scene, and let go of once no scene uses it
TEST_CASE(particles_texture_comes_and_goes_with_its_scene) {
  const std::string dir = testing::tempDir("particles_scene_texture");
  const std::string sheet = writeSheet(dir + "/sheet.bmp");
  const SceneSerializer::json scene = {
      {"format", "keep-scene"},
      {"version", 4},
      {"entities",
       {{{"name", "Fx"}, {"components", {{"ParticleEmitter", {{"texture", sheet}, {"emitRate", 0.0f}}}}}}}}};
  const SceneSerializer::Needs needs = SceneSerializer::needsOf(scene);
  CHECK_EQ(needs.textures.size(), size_t(1));
  if (!needs.textures.empty()) {
    CHECK_EQ(needs.textures[0].first, EngineConfig::resolveAsset(sheet));
    CHECK(needs.textures[0].second == TextureKind::Color);
  }
  const auto write = [](const std::string &path, const SceneSerializer::json &content) {
    std::ofstream(path) << content.dump();
  };
  write(dir + "/with.json", scene);
  write(dir + "/without.json",
        {{"format", "keep-scene"}, {"version", 4}, {"entities", SceneSerializer::json::array()}});
  const auto held = [&engine] {
    int count = 0;
    particles(engine).forEachTexture([&](gpu::Texture) { ++count; });
    return count;
  };
  auto loaded = std::make_shared<size_t>(0);
  const auto textures = [&engine] { return engine.getSystemManager().getSystem<ResourceSystem>().getTextureCount(); };
  steps.step(0, [&engine, dir] { engine.loadScene(dir + "/with.json"); });
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene loads", 300);
  steps.step(3, [=, &engine] {
    CHECK_EQ(held(), 1);
    *loaded = textures();
    engine.loadScene(dir + "/without.json");
  });
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the empty scene loads", 300);
  steps.step(5, [=] {
    CHECK_EQ(held(), 0);
    CHECK(textures() < *loaded);
  });
}

// The next scene uses the same picture: it stays, and is still one that can be drawn
TEST_CASE(particles_texture_outlives_a_scene_when_the_next_one_uses_it) {
  const std::string dir = testing::tempDir("particles_kept_texture");
  const std::string sheet = writeSheet(dir + "/sheet.bmp");
  for (const char *name : {"/a.json", "/b.json"}) {
    const SceneSerializer::json scene = {
        {"format", "keep-scene"},
        {"version", 4},
        {"entities",
         {{{"name", "Fx"}, {"components", {{"ParticleEmitter", {{"texture", sheet}, {"emitRate", 0.0f}}}}}}}}};
    std::ofstream(dir + name) << scene.dump();
  }
  const auto check = [&engine, sheet] {
    std::vector<gpu::Texture> held;
    particles(engine).forEachTexture([&](gpu::Texture texture) { held.push_back(texture); });
    CHECK_EQ(held.size(), size_t(1));
    if (held.size() == 1) {
      auto &resources = engine.getSystemManager().getSystem<ResourceSystem>();
      CHECK_EQ(resources.getTexturePath(held[0]), EngineConfig::resolveAsset(sheet)); // known still: not freed
      CHECK_EQ(gpu::descOf(held[0]).width, 64);
    }
  };
  for (const char *name : {"/a.json", "/b.json"}) {
    steps.step(0, [&engine, path = dir + name] { engine.loadScene(path); });
    steps.until([&engine] { return !engine.isLoadingScene(); }, "the scene loads", 300);
    steps.step(5, check);
  }
}

TEST_CASE(particles_texture_changes_while_they_live) {
  const std::string dir = testing::tempDir("particles_other_texture");
  const std::string sheet = writeSheet(dir + "/sheet.bmp");
  aim(engine);
  GameEntity fx = engine.create("Fx");
  ParticleEmitter &emitter = still(fx);
  emitter.additiveBlending = false;
  emitter.startColor = emitter.endColor = glm::vec4(1.0f);
  emitter.texture = "textures/decals/soot.png";
  fx.burst(1);
  emitter.particles[0].size = 4.0f;
  const auto held = [&engine] {
    std::vector<std::string> paths;
    particles(engine).forEachTexture([&](gpu::Texture texture) {
      paths.push_back(engine.getSystemManager().getSystem<ResourceSystem>().getTexturePath(texture));
    });
    return paths;
  };
  steps.step(3, [=] {
    CHECK_EQ(held().size(), size_t(1));
    fx.particles()->texture = sheet;
  });
  look(engine, steps, dir + "/other.bmp", [=](glm::vec3) {
    CHECK_NEAR(pixelOf(dir + "/other.bmp", -40, -40), glm::vec3(255, 0, 0), 6.0f);
    CHECK_EQ(held().size(), size_t(1));
    CHECK(!held().empty() && held()[0].find("sheet.bmp") != std::string::npos);
  });
}

// ---- In the scene: lit, glowing, soft and in order

namespace {
// One particle that covers what is behind it, 150 pixels wide at 8 units (4 * 300 / 8), of the color it is given
GameEntity puff(Engine &engine, glm::vec3 at, glm::vec4 color, bool additive = false, float size = 4.0f) {
  GameEntity fx = engine.create("Puff", Desc().at(at.x, at.y, at.z));
  ParticleEmitter &emitter = still(fx);
  emitter.size = size;
  emitter.additiveBlending = additive;
  emitter.startColor = emitter.endColor = color;
  fx.burst(1);
  emitter.particles[0].size = size;
  return fx;
}

Entity shine(Engine &engine, const char *name, glm::vec3 at, const Light &light) {
  return engine.entities().create(name).withTransform(at).withLight(light).build();
}

// Nothing but what a test puts in: no sky, no light from everywhere
void dark(Engine &engine) {
  engine.graphics().setSkyColor(glm::vec3(0.0f));
  engine.graphics().setAmbient(glm::vec3(0.0f), 0.0f);
}
} // namespace

TEST_CASE(particles_lit_take_the_light_of_lamps) {
  const std::string dir = testing::tempDir("particles_lit");
  aim(engine);
  dark(engine);
  GameEntity fx = puff(engine, glm::vec3(0.0f), glm::vec4(1.0f));
  fx.particles()->lit = true;
  Engine *game = &engine;
  Light red = Light::point(glm::vec3(1.0f, 0.0f, 0.0f), 0.0f);
  red.range = 6.0f;
  const Entity lamp = shine(engine, "Lamp", glm::vec3(0.0f, 0.0f, 2.0f), red);
  look(engine, steps, dir + "/dark.bmp", [=](glm::vec3 color) {
    CHECK_NEAR(color, glm::vec3(0.0f), 3.0f);
    game->get<Light>(lamp).intensity = 15.0f;
  });
  look(engine, steps, dir + "/lit.bmp", [=](glm::vec3 color) {
    CHECK(color.r > 80.0f);
    CHECK(color.g < 0.5f * color.r);
    game->get<Light>(lamp).intensity = 30.0f;
    game->get<Transform>(lamp).position = glm::vec3(2.0f, 0.0f, 0.0f);
  });
  // From its right, that side is the brighter one; from above, the upper one
  look(engine, steps, dir + "/right.bmp", [=](glm::vec3) {
    CHECK(pixelOf(dir + "/right.bmp", 30, 0).r > pixelOf(dir + "/right.bmp", -30, 0).r + 15.0f);
    game->get<Transform>(lamp).position = glm::vec3(0.0f, 2.0f, 0.0f);
  });
  look(engine, steps, dir + "/above.bmp", [=](glm::vec3) {
    CHECK(pixelOf(dir + "/above.bmp", 0, -30).r > pixelOf(dir + "/above.bmp", 0, 30).r + 15.0f);
    game->get<Transform>(lamp).position = glm::vec3(0.0f, 0.0f, 9.0f); // farther than it reaches
  });
  look(engine, steps, dir + "/far.bmp", [=](glm::vec3 color) { CHECK_NEAR(color, glm::vec3(0.0f), 3.0f); });
}

// Lamps are looked up by where on the screen a thing is: one that reaches little is found in each corner of it
TEST_CASE(particles_lit_find_the_lamp_beside_them) {
  const std::string dir = testing::tempDir("particles_lit_corners");
  aim(engine);
  dark(engine);
  const glm::vec3 corners[] = {{-3.0f, 2.0f, 0.0f}, {3.0f, 2.0f, 0.0f}, {-3.0f, -2.0f, 0.0f}, {3.0f, -2.0f, 0.0f}};
  Light light = Light::point(glm::vec3(1.0f), 60.0f);
  light.range = 1.5f;
  const Entity lamp = shine(engine, "Lamp", glm::vec3(0.0f), light);
  for (const glm::vec3 &corner : corners)
    puff(engine, corner, glm::vec4(1.0f), false, 1.0f).particles()->lit = true;
  Engine *game = &engine;
  for (int lit = 0; lit < 4; ++lit) {
    const std::string file = dir + "/" + std::to_string(lit) + ".bmp";
    steps.step(0, [=] { game->get<Transform>(lamp).position = corners[lit] + glm::vec3(0.0f, 0.0f, 0.7f); });
    look(engine, steps, file, [=](glm::vec3) {
      const Camera &camera = game->get<Camera>(game->find("TestCamera").id());
      const Picture picture = readPicture(file);
      const float up = std::tan(glm::radians(camera.fov) * 0.5f) * 8.0f;
      const float across = up * static_cast<float>(picture.width) / static_cast<float>(picture.height);
      for (int i = 0; i < 4; ++i) {
        const float seen = picture.at(0.5f + 0.5f * corners[i].x / across, 0.5f - 0.5f * corners[i].y / up).r;
        CHECK(i == lit ? seen > 60.0f : seen < 10.0f);
      }
    });
  }
}

TEST_CASE(particles_lit_are_dark_in_a_shadow) {
  const std::string dir = testing::tempDir("particles_shadow");
  aim(engine);
  dark(engine);
  puff(engine, glm::vec3(0.0f), glm::vec4(1.0f)).particles()->lit = true;
  Engine *game = &engine;
  const Entity lamp =
      shine(engine, "Lamp", glm::vec3(0.0f, 4.0f, 0.0f), Light::point(glm::vec3(1.0f), 25.0f).withShadows());
  engine.create("Roof", Desc("box").at(0.0f, 20.0f, 0.0f).size(6.0f, 0.2f, 6.0f));
  auto open = std::make_shared<float>(0.0f);
  const auto under = [=](float y) { game->get<Transform>(game->find("Roof").id()).position.y = y; };
  look(engine, steps, dir + "/lamp.bmp", [=](glm::vec3 color) {
    *open = color.r;
    CHECK(color.r > 60.0f);
    under(2.6f);
  });
  look(engine, steps, dir + "/lamp_roof.bmp", [=](glm::vec3 color) {
    CHECK(color.r < 0.2f * *open);
    game->get<Light>(lamp) = Light::directional(glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(1.0f), 2.0f);
    under(-20.0f);
  });
  look(engine, steps, dir + "/sun.bmp", [=](glm::vec3 color) {
    *open = color.r;
    CHECK(color.r > 60.0f);
    under(2.6f);
  });
  look(engine, steps, dir + "/sun_roof.bmp", [=](glm::vec3 color) { CHECK(color.r < 0.2f * *open); });
}

TEST_CASE(particles_glow_blooms) {
  const std::string dir = testing::tempDir("particles_glow");
  aim(engine);
  dark(engine);
  GameEntity fx = puff(engine, glm::vec3(0.0f), glm::vec4(0.5f, 0.25f, 0.0f, 1.0f));
  fx.particles()->glow = 1.0f;
  Engine *game = &engine;
  steps.step(0, [game] { game->setToggle(Toggle::Bloom, true); });
  look(engine, steps, dir + "/one.bmp", [=](glm::vec3 color) {
    CHECK_NEAR(color, glm::vec3(127.5f, 63.75f, 0.0f), 4.0f); // its color as it is
    CHECK_NEAR(pixelOf(dir + "/one.bmp", 90, 0), glm::vec3(0.0f), 2.0f);
    fx.particles()->glow = 40.0f;
  });
  look(engine, steps, dir + "/more.bmp", [=](glm::vec3 color) {
    CHECK(color.r > 200.0f);
    CHECK(pixelOf(dir + "/more.bmp", 90, 0).r > 10.0f);             // past its edge, which is at 75
    fx.particles()->glow = std::numeric_limits<float>::quiet_NaN(); // as 0
  });
  look(engine, steps, dir + "/none.bmp",
       [=](glm::vec3 color) { CHECK_NEAR(color, glm::vec3(127.5f, 63.75f, 0.0f), 4.0f); });
}

// The farthest are drawn first, whichever was made first and whatever they are made of
TEST_CASE(particles_that_cover_are_drawn_in_order) {
  const std::string dir = testing::tempDir("particles_order");
  const std::string sheet = writeSheet(dir + "/sheet.bmp");
  aim(engine);
  dark(engine);
  GameEntity blue = puff(engine, glm::vec3(0.0f, 0.0f, 1.0f), glm::vec4(0.0f, 0.0f, 1.0f, 1.0f));
  GameEntity red = puff(engine, glm::vec3(0.0f), glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
  const glm::vec3 onlyRed(255, 0, 0), onlyBlue(0, 0, 255);
  const auto move = [](GameEntity fx, float z) { fx.particles()->particles[0].position.z = z; };
  look(engine, steps, dir + "/blue.bmp", [=](glm::vec3 color) {
    CHECK_NEAR(color, onlyBlue, 3.0f);
    move(red, 2.0f);
  });
  look(engine, steps, dir + "/red.bmp", [=](glm::vec3 color) mutable {
    CHECK_NEAR(color, onlyRed, 3.0f);
    // The same of one emitter's own, and with a picture on one of the two
    blue.setVisible(false);
    ParticleEmitter &emitter = *red.particles();
    emitter.particles.push_back(emitter.particles[0]);
    emitter.particles[1].position.z = 0.0f;
    emitter.distBasedColor = false;
    emitter.particles[0].size = 1.0f;
  });
  look(engine, steps, dir + "/own.bmp", [=](glm::vec3 color) mutable {
    CHECK_NEAR(color, onlyRed, 3.0f);
    red.particles()->particles.pop_back();
    red.particles()->particles[0].size = 4.0f;
    blue.setVisible(true);
    blue.particles()->texture = sheet;
    blue.particles()->columns = blue.particles()->rows = 2;
    blue.particles()->randomFrame = true;
    blue.particles()->startColor = blue.particles()->endColor = glm::vec4(1.0f);
    blue.particles()->particles[0].firstFrame = 2; // the blue one
  });
  look(engine, steps, dir + "/picture_behind.bmp", [=](glm::vec3 color) {
    CHECK_NEAR(color, onlyRed, 3.0f);
    move(red, 0.0f);
  });
  look(engine, steps, dir + "/picture.bmp", [=](glm::vec3 color) {
    CHECK_NEAR(color, onlyBlue, 6.0f);
    // One that adds: seen before what covers, and hidden behind it
    red.particles()->additiveBlending = true;
    move(red, 2.0f);
  });
  look(engine, steps, dir + "/adds.bmp", [=](glm::vec3 color) {
    CHECK_NEAR(color, glm::vec3(255, 0, 255), 6.0f);
    move(red, 0.0f);
  });
  look(engine, steps, dir + "/adds_behind.bmp", [=](glm::vec3 color) { CHECK_NEAR(color, onlyBlue, 6.0f); });
}

// Many, at random: the order in which they are drawn is that of their distance
TEST_CASE(particles_many_are_drawn_in_order) {
  const std::string dir = testing::tempDir("particles_many");
  aim(engine);
  dark(engine);
  GameEntity fx = puff(engine, glm::vec3(0.0f), glm::vec4(1.0f));
  ParticleEmitter &emitter = *fx.particles();
  emitter.distBasedColor = true; // by how far from the camera's axis... of the point below: red far away, green near it
  emitter.attractPoint = glm::vec3(0.0f, 0.0f, 6.0f);
  emitter.colorRadius = 30.0f;
  emitter.startColor = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
  emitter.endColor = glm::vec4(0.0f, 1.0f, 0.0f, 1.0f);
  emitter.particles.resize(500, emitter.particles[0]);
  for (size_t i = 0; i < emitter.particles.size(); ++i)
    emitter.particles[i].position.z = 5.0f - 0.05f * static_cast<float>((i * 211) % 500); // each place once
  look(engine, steps, dir + "/many.bmp", [](glm::vec3 color) {
    CHECK_NEAR(color, glm::vec3(255.0f / 30.0f, 255.0f * 29.0f / 30.0f, 0.0f), 4.0f); // the nearest, a unit from it
  });
}

// From right before the camera to a thousand times as far, which is more than two rounds of the sort tell apart
TEST_CASE(particles_near_and_very_far_are_drawn_in_order) {
  const std::string dir = testing::tempDir("particles_far");
  aim(engine); // from z = 8
  dark(engine);
  GameEntity fx = puff(engine, glm::vec3(0.0f), glm::vec4(1.0f));
  ParticleEmitter &emitter = *fx.particles();
  emitter.distBasedColor = true; // green right at the nearest one, red from a unit away
  emitter.attractPoint = glm::vec3(0.0f, 0.0f, 7.5f);
  emitter.colorRadius = 1.0f;
  emitter.startColor = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
  emitter.endColor = glm::vec4(0.0f, 1.0f, 0.0f, 1.0f);
  emitter.particles.resize(200, emitter.particles[0]);
  for (size_t i = 0; i < emitter.particles.size(); ++i)
    emitter.particles[i].position.z = 8.0f - 0.5f * std::pow(1000.0f, static_cast<float>((i * 77) % 200) / 199.0f);
  look(engine, steps, dir + "/far.bmp", [](glm::vec3 color) { CHECK_NEAR(color, glm::vec3(0, 255, 0), 4.0f); });
}

// An emitter none of whose particles is in the picture is not drawn, nor begins a pass; one that only reaches into it
// is
TEST_CASE(particles_out_of_the_picture_are_not_drawn) {
  const std::string dir = testing::tempDir("particles_out");
  aim(engine); // from z = 8 to the origin
  dark(engine);
  const auto set = [](GameEntity fx, const glm::vec3 &place) { fx.particles()->particles[0].position = place; };
  GameEntity fx = puff(engine, glm::vec3(0.0f, 0.0f, 20.0f), glm::vec4(1.0f)); // behind the camera
  fx.particles()->lit = true;
  Engine *game = &engine;
  steps.step(3, [=] {
    CHECK_EQ(drawn(*game), 0);
    CHECK(!particles(*game).seen().any());
    set(fx, glm::vec3(100.0f, 0.0f, 0.0f)); // far to the side
  });
  steps.step(3, [=] {
    CHECK_EQ(drawn(*game), 0);
    fx.particles()->particles.push_back(fx.particles()->particles[0]);
    set(fx, glm::vec3(0.0f)); // one of the two is seen
  });
  steps.step(3, [=] {
    CHECK_EQ(drawn(*game), 2);
    CHECK(particles(*game).seen().scene && particles(*game).seen().lit);
    fx.particles()->particles.pop_back();
    fx.particles()->lit = false;
    fx.particles()->texture = writeSheet(dir + "/sheet.bmp"); // a square, turned: its corner reaches the farthest
    // Its middle is past the picture's right edge, by less than its corner reaches
    const Camera &camera = game->get<Camera>(game->find("TestCamera").id());
    Particle &particle = fx.particles()->particles[0];
    particle.angle = glm::radians(45.0f);
    const float half = 8.0f * std::tan(glm::radians(camera.fov * 0.5f)) * camera.aspectRatio;
    const glm::ivec2 pixels = game->getSystemManager().getSystem<RenderSystem>().getRenderer().renderSize();
    const float unit = 0.5f * static_cast<float>(pixels.x) / half; // pixels
    const float reach = std::sqrt(2.0f) * 0.5f * std::min(particle.size * 300.0f / 8.0f, 511.0f) / unit;
    set(fx, glm::vec3(half + 0.8f * reach, 0.0f, 0.0f));
  });
  steps.step(3, [=] {
    CHECK_EQ(drawn(*game), 1);
    game->captureScreenshot(dir + "/edge.bmp", 0.0f, false);
  });
  steps.step(2, [=] {
    SDL_Surface *loaded = SDL_LoadBMP((dir + "/edge.bmp").c_str());
    Uint8 r = 0, g = 0, b = 0;
    CHECK(loaded && SDL_ReadSurfacePixel(loaded, loaded->w - 1, loaded->h / 2, &r, &g, &b, nullptr));
    SDL_DestroySurface(loaded);
    CHECK(r + g + b > 60);
    // A lens may bend into the picture what is out of it
    set(fx, glm::vec3(300.0f, 0.0f, -50.0f));
  });
  steps.step(3, [=] {
    CHECK_EQ(drawn(*game), 0);
    game->entities().create("Lens").withTransform(glm::vec3(0.0f)).withComponent<GravityLens>(1.0f).build();
  });
  steps.step(3, [=] {
    CHECK_EQ(drawn(*game), 1);
    game->find("Lens").setVisible(false); // and then it bends nothing
  });
  steps.step(3, [=] { CHECK_EQ(drawn(*game), 0); });
}

// Those as far as each other: the last one made covers the others
TEST_CASE(particles_as_far_as_each_other_keep_their_order) {
  const std::string dir = testing::tempDir("particles_ties");
  aim(engine);
  dark(engine);
  puff(engine, glm::vec3(0.0f), glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
  puff(engine, glm::vec3(0.0f), glm::vec4(0.0f, 0.0f, 1.0f, 1.0f));
  look(engine, steps, dir + "/alone.bmp", [&engine](glm::vec3 color) {
    CHECK_NEAR(color, glm::vec3(0, 0, 255), 3.0f);
    puff(engine, glm::vec3(0.0f, 0.0f, -30.0f), glm::vec4(0.0f, 1.0f, 0.0f, 1.0f)); // one far behind changes nothing
  });
  look(engine, steps, dir + "/three.bmp", [](glm::vec3 color) { CHECK_NEAR(color, glm::vec3(0, 0, 255), 3.0f); });
}

TEST_CASE(particles_soft_fade_where_they_meet_a_surface) {
  const std::string dir = testing::tempDir("particles_soft");
  aim(engine);
  dark(engine);
  engine.create("Wall",
                Desc("box").at(0.0f, 0.0f, -1.1f).size(20.0f, 20.0f, 0.2f).color(0.0f, 0.0f, 0.0f)); // to z = -1
  shine(engine, "Off", glm::vec3(0.0f), Light::point(glm::vec3(1.0f), 0.0f)); // no light, rather than that of no lights
  GameEntity fx = puff(engine, glm::vec3(0.0f, 0.0f, -0.75f), glm::vec4(1.0f));
  Engine *game = &engine;
  // Over the picture, then in the scene, where half the light looks like more than half the brightness
  for (const bool inScene : {false, true}) {
    const std::string name = dir + (inScene ? "/scene_" : "/display_");
    steps.step(0, [=] {
      fx.particles()->glow = inScene ? 0.7f : 0.0f;
      fx.particles()->softness = 0.0f;
      fx.particles()->particles[0].position.z = -0.75f;
    });
    auto whole = std::make_shared<float>(0.0f);
    look(engine, steps, name + "hard.bmp", [=](glm::vec3 color) {
      *whole = color.r;
      CHECK(color.r > 150.0f);
      fx.particles()->softness = 0.5f;
    });
    look(engine, steps, name + "half.bmp", [=](glm::vec3 color) {
      CHECK_NEAR(color.r, *whole * (inScene ? std::pow(0.5f, 1.0f / 2.2f) : 0.5f), 8.0f);
      fx.particles()->particles[0].position.z = 0.0f; // away from it: as it is
    });
    look(engine, steps, name + "away.bmp", [=](glm::vec3 color) {
      CHECK_NEAR(color.r, *whole, 4.0f);
      fx.particles()->particles[0].position.z = -2.0f; // behind the wall
    });
    look(engine, steps, name + "behind.bmp", [=](glm::vec3 color) { CHECK(color.r < 4.0f); });
  }
  steps.step(0, [=] { CHECK(particles(*game).seen().scene); });
}

// Part of the scene, they take the fog's color as the rest of it does
TEST_CASE(particles_in_the_scene_mix_toward_the_fog) {
  const std::string dir = testing::tempDir("particles_scene_fog");
  aim(engine);
  dark(engine);
  Fog fog;
  fog.enabled = true;
  fog.matchSky = false;
  fog.mode = FogMode::Linear;
  fog.color = glm::vec3(0.0f, 0.5f, 0.0f);
  fog.start = 2.0f;
  fog.finish = 6.0f; // the particle is 8 away
  engine.graphics().setFog(fog);
  GameEntity fx = puff(engine, glm::vec3(0.0f), glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
  fx.particles()->glow = 1.0f;
  look(engine, steps, dir + "/covers.bmp", [=](glm::vec3 color) {
    CHECK(color.r < 4.0f);
    CHECK_NEAR(color.g, 127.5f, 8.0f);
    fx.particles()->additiveBlending = true;
  });
  // (the sky behind has no fog: one that adds has nothing left to add)
  look(engine, steps, dir + "/adds.bmp", [=](glm::vec3 color) { CHECK_NEAR(color, glm::vec3(0.0f), 4.0f); });
}

// What is drawn over the picture TAA gathers does not go into it: a still particle looks the same, frame after frame
TEST_CASE(particles_in_the_scene_do_not_gather_in_taa) {
  const std::string dir = testing::tempDir("particles_taa");
  aim(engine);
  dark(engine);
  GameEntity fx = puff(engine, glm::vec3(0.0f), glm::vec4(0.5f, 0.5f, 0.5f, 0.3f));
  fx.particles()->glow = 1.0f;
  Engine *game = &engine;
  auto without = std::make_shared<glm::vec3>(0.0f);
  look(engine, steps, dir + "/off.bmp", [=](glm::vec3 color) {
    *without = color;
    CHECK(color.r > 40.0f);
    game->graphics().setTaa(true);
  });
  for (const float scale : {1.0f, 0.5f}) { // (at half the size it also enlarges)
    steps.step(20, [=] { game->graphics().setRenderScale(scale); });
    steps.step(20, [] {});
    const std::string file = dir + "/on" + std::to_string(scale) + ".bmp";
    look(engine, steps, file, [=](glm::vec3 color) { CHECK_NEAR(color, *without, 3.0f); });
  }
}

TEST_CASE(particles_keep_the_shape_of_their_picture) {
  const std::string dir = testing::tempDir("particles_shape");
  SDL_Surface *surface = SDL_CreateSurface(64, 32, SDL_PIXELFORMAT_RGBA32);
  SDL_FillSurfaceRect(surface, nullptr, SDL_MapSurfaceRGBA(surface, 255, 0, 0, 255));
  CHECK(SDL_SaveBMP(surface, (dir + "/wide.bmp").c_str()));
  SDL_DestroySurface(surface);
  aim(engine);
  dark(engine);
  GameEntity fx = puff(engine, glm::vec3(0.0f), glm::vec4(1.0f));
  fx.particles()->texture = std::filesystem::absolute(dir + "/wide.bmp").string();
  const auto red = [](const std::string &file, int dx, int dy) { return pixelOf(file, dx, dy).r > 200.0f; };
  look(engine, steps, dir + "/across.bmp", [=](glm::vec3) {
    const std::string file = dir + "/across.bmp";
    CHECK(red(file, 70, 0) && red(file, -70, 0) && red(file, 0, 33) && red(file, 0, -33));
    CHECK(!red(file, 0, 42) && !red(file, 0, -42));
    fx.particles()->particles[0].angle = 1.57079633f;
  });
  look(engine, steps, dir + "/up.bmp", [=](glm::vec3) {
    const std::string file = dir + "/up.bmp";
    CHECK(red(file, 0, 70) && red(file, 0, -70) && red(file, 33, 0) && !red(file, 42, 0));
    fx.particles()->particles[0].angle = 0.0f;
    fx.particles()->columns = 4; // frames of 16 by 32: the longer side is now the upright one
  });
  look(engine, steps, dir + "/frame.bmp", [=](glm::vec3) {
    const std::string file = dir + "/frame.bmp";
    CHECK(red(file, 0, 70) && red(file, 33, 0) && !red(file, 42, 0));
  });
}

// A texture a script put in the place of another: the other goes when the scene closes, though no scene file has it
TEST_CASE(particles_replaced_texture_goes_with_the_scene) {
  const std::string dir = testing::tempDir("particles_replaced");
  const std::string first = writeSheet(dir + "/first.bmp"), second = writeSheet(dir + "/second.bmp");
  std::ofstream(dir + "/empty.json") << SceneSerializer::json({{"format", "keep-scene"},
                                                               {"version", 4},
                                                               {"entities", SceneSerializer::json::array()}})
                                            .dump();
  aim(engine);
  auto before = std::make_shared<size_t>(0);
  const auto textures = [&engine] { return engine.getSystemManager().getSystem<ResourceSystem>().getTextureCount(); };
  auto fx = std::make_shared<GameEntity>();
  steps.step(0, [&engine, dir] { engine.loadScene(dir + "/empty.json"); });
  steps.until([&engine] { return !engine.isLoadingScene(); }, "a scene to close loads", 300);
  steps.step(3, [=, &engine] {
    *before = textures();
    *fx = puff(engine, glm::vec3(0.0f), glm::vec4(1.0f));
    fx->particles()->texture = first;
  });
  steps.step(3, [=] {
    CHECK_EQ(textures(), *before + 1);
    fx->particles()->texture = second;
  });
  steps.step(3, [=, &engine] {
    CHECK_EQ(textures(), *before + 2); // still there, in case it comes back
    engine.loadScene(dir + "/empty.json");
  });
  steps.until([&engine] { return !engine.isLoadingScene(); }, "the empty scene loads", 300);
  steps.step(5, [=] { CHECK(textures() <= *before); });
}

// What the lit tests above leave out: light with no direction, MSAA, a smaller render size, and both kinds at once
TEST_CASE(particles_in_the_scene_with_the_rest_of_the_picture) {
  const std::string dir = testing::tempDir("particles_both");
  aim(engine);
  dark(engine);
  shine(engine, "Off", glm::vec3(0.0f), Light::point(glm::vec3(1.0f), 0.0f));
  GameEntity fx = puff(engine, glm::vec3(0.0f), glm::vec4(1.0f));
  fx.particles()->lit = true;
  Engine *game = &engine;
  steps.step(0, [=] { game->graphics().setAmbient(glm::vec3(0.0f, 1.0f, 0.0f), 0.25f); });
  look(engine, steps, dir + "/ambient.bmp", [=](glm::vec3 color) {
    CHECK_NEAR(color, glm::vec3(0.0f, 255.0f * std::pow(0.25f, 1.0f / 2.2f), 0.0f), 6.0f);
    // One over the picture, that adds: both show, whichever is nearer
    puff(*game, glm::vec3(0.0f, 0.0f, -1.0f), glm::vec4(0.5f, 0.0f, 0.0f, 1.0f), true);
  });
  const auto both = [](glm::vec3 color) {
    CHECK_NEAR(color.r, 127.5f, 6.0f);
    CHECK_NEAR(color.g, 255.0f * std::pow(0.25f, 1.0f / 2.2f), 8.0f);
  };
  look(engine, steps, dir + "/both.bmp", both);
  steps.step(0, [=] {
    game->graphics().setMsaa(4);
    for (GameEntity each : game->findAll("Puff"))
      each.particles()->softness = 0.5f; // nothing is near
  });
  look(engine, steps, dir + "/msaa.bmp", both);
  steps.step(0, [=] {
    game->graphics().setMsaa(1);
    game->graphics().setTaa(true);
    game->graphics().setRenderScale(0.5f);
  });
  steps.step(20, [] {});
  look(engine, steps, dir + "/taau.bmp", both);
}

TEST_CASE(particles_with_absurd_values_do_not_spoil_the_picture) {
  const std::string dir = testing::tempDir("particles_absurd");
  aim(engine);
  dark(engine);
  const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
  GameEntity fx = puff(engine, glm::vec3(0.0f), glm::vec4(-1.0f, 0.5f, -1e30f, 1.0f));
  fx.particles()->glow = 1.0f;
  Engine *game = &engine;
  steps.step(0, [game] { game->setToggle(Toggle::Bloom, true); });
  look(engine, steps, dir + "/negative.bmp", [=](glm::vec3 color) {
    CHECK_NEAR(color, glm::vec3(0.0f, 127.5f, 0.0f), 4.0f);
    fx.particles()->glow = inf; // as bright as it gets, not dark
    fx.particles()->softness = nan;
  });
  look(engine, steps, dir + "/bright.bmp", [=](glm::vec3 color) {
    CHECK(color.g > 240.0f);
    fx.particles()->startColor = fx.particles()->endColor = glm::vec4(inf, inf, 1e38f, 1.0f);
    fx.particles()->softness = inf;
  });
  look(engine, steps, dir + "/huge.bmp", [=](glm::vec3) mutable { fx.setVisible(false); });
  look(engine, steps, dir + "/after.bmp", [=](glm::vec3 color) { CHECK_NEAR(color, glm::vec3(0.0f), 2.0f); });
}

// A far one that covers has two images beside a lens; the second is behind what is nearer too
TEST_CASE(particles_lens_images_are_drawn_in_order) {
  const std::string dir = testing::tempDir("particles_lens_order");
  aim(engine);
  dark(engine);
  engine.entities().create("Lens").withTransform(glm::vec3(0.0f)).withComponent<GravityLens>(1.0f).build();
  puff(engine, glm::vec3(0.0f, 0.0f, 3.0f), glm::vec4(0.0f, 0.0f, 1.0f, 1.0f), false, 12.0f); // before the lens
  puff(engine, glm::vec3(0.05f, 0.0f, -8.0f), glm::vec4(1.0f, 0.0f, 0.0f, 1.0f), false, 6.0f);
  look(engine, steps, dir + "/covered.bmp", [=](glm::vec3) {
    const Picture picture = readPicture(dir + "/covered.bmp");
    for (float x = 0.38f; x <= 0.62f; x += 0.02f) // (where the near one is not see-through yet)
      CHECK(picture.at(x, 0.5f).r < 8.0f);
    CHECK(picture.at(0.5f, 0.5f).b > 240.0f);
  });
}
