
// Particle system implementation for managing particle emitters, updating particle states, and rendering them.

#include "systems/render/particleSystem.h"
#include "components/gravityLens.h"
#include "components/hidden.h"
#include "components/transform.h"
#include "foundation/config.h"
#include "foundation/random.h"
#include "rendering/cubemaps.h"
#include "systems/render/resourceSystem.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/gtc/constants.hpp>
#include <random>

namespace {
std::mt19937 &rng = Random::generator();
std::uniform_real_distribution<float> dist01(0.0f, 1.0f);
std::uniform_real_distribution<float> distSym(-1.0f, 1.0f);

glm::vec3 safeNormalize(const glm::vec3 &v, const glm::vec3 &fallback = glm::vec3(0.0f, 1.0f, 0.0f)) {
  float len = glm::length(v);
  if (len < 0.0001f)
    return fallback;
  return v / len;
}

// More than any effect needs; a script's typo (1e9) would otherwise allocate gigabytes
constexpr int kMaxParticlesPerEmitter = 100000;

// How many frames across and down an emitter's sheet has; a file or a script may say anything
glm::ivec2 sheetOf(const ParticleEmitter &emitter) {
  return glm::clamp(glm::ivec2(emitter.columns, emitter.rows), 1, ParticleEmitter::kMaxSheetSide);
}

glm::vec3 randomUnitVector() {
  float z = distSym(rng);
  float a = dist01(rng) * glm::two_pi<float>();
  float r = std::sqrt(glm::max(0.0f, 1.0f - z * z));
  return glm::vec3(r * std::cos(a), z, r * std::sin(a));
}

glm::vec3 randomSpreadDirection(const glm::vec3 &baseDir, float spread) {
  glm::vec3 randomOffset(distSym(rng), distSym(rng), distSym(rng));
  return safeNormalize(baseDir + randomOffset * spread, baseDir);
}
} // namespace

void ParticleSystem::emitParticles(ParticleEmitter &emitter, Entity entity, const glm::vec3 &origin, float deltaTime) {
  if (!emitter.active)
    return;

  emitter.emitAccumulator += emitter.emitRate * deltaTime;
  // Never more than an emitter can hold (a huge rate or a NaN would not fit an int)
  if (!(emitter.emitAccumulator >= 0.0f))
    emitter.emitAccumulator = 0.0f;
  emitter.emitAccumulator = std::min(emitter.emitAccumulator, static_cast<float>(kMaxParticlesPerEmitter) + 1.0f);
  int toEmit = static_cast<int>(emitter.emitAccumulator);
  emitter.emitAccumulator -= static_cast<float>(toEmit);

  spawnParticles(emitter, entity, origin, toEmit);
}

int ParticleSystem::spawnParticles(ParticleEmitter &emitter, Entity entity, const glm::vec3 &origin, int toEmit) {
  int available = std::min(emitter.maxParticles, kMaxParticlesPerEmitter) - static_cast<int>(emitter.particles.size());
  toEmit = std::max(std::min(toEmit, available), 0);

  glm::vec3 worldAttractPoint = emitter.attractPoint;
  if (emitter.attractPointRelative) {
    auto *transform = m_componentManager.tryGet<Transform>(entity);
    if (transform) {
      worldAttractPoint += transform->position;
    }
  }

  for (int i = 0; i < toEmit; ++i) {
    Particle p;

    glm::vec3 spawnPos = origin;
    glm::vec3 emitDir = safeNormalize(emitter.emitDirection);

    switch (emitter.emissionShape) {
    case EmissionShape::Cone: {
      emitDir = randomSpreadDirection(emitDir, emitter.spread);
      break;
    }
    case EmissionShape::Sphere: {
      glm::vec3 unit = randomUnitVector();
      float radius = glm::max(emitter.sphereRadius, 0.0f);
      float radial = emitter.sphereSurfaceOnly ? radius : radius * std::cbrt(dist01(rng));
      spawnPos = origin + unit * radial;
      emitDir = unit;
      break;
    }
    case EmissionShape::Ring: {
      float inner = glm::max(emitter.ringInnerRadius, 0.0f);
      float outer = glm::max(emitter.ringOuterRadius, inner);
      // sqrt keeps the density uniform over the annulus area
      float radial = std::sqrt(glm::mix(inner * inner, outer * outer, dist01(rng)));
      float angle = dist01(rng) * glm::two_pi<float>();
      glm::vec3 unit(std::cos(angle), 0.0f, std::sin(angle));
      spawnPos = origin + unit * radial + glm::vec3(0.0f, distSym(rng) * emitter.ringThickness, 0.0f);
      emitDir = unit;
      break;
    }
    case EmissionShape::Box: {
      glm::vec3 e(glm::max(emitter.boxHalfExtents.x, 0.0f), glm::max(emitter.boxHalfExtents.y, 0.0f),
                  glm::max(emitter.boxHalfExtents.z, 0.0f));
      spawnPos += glm::vec3(distSym(rng) * e.x, distSym(rng) * e.y, distSym(rng) * e.z);
      emitDir = randomSpreadDirection(emitDir, emitter.spread);
      break;
    }
    }

    p.position = spawnPos;

    if (emitter.emitTangentially && emitter.attractMode) {
      glm::vec3 toCenter = worldAttractPoint - p.position;
      float d = glm::length(toCenter);

      glm::vec3 inward = toCenter / (d + 0.0001f);
      glm::vec3 up = glm::vec3(0.0f, 1.0f, 0.0f);
      // Straight above or below the center (or on it) the tangent is any sideways direction
      glm::vec3 tangDir = safeNormalize(glm::cross(inward, up), glm::vec3(1.0f, 0.0f, 0.0f));

      float orbSpeed = glm::sqrt(glm::max(emitter.attractStrength, 0.0f) / glm::max(d, 0.0001f));
      float variance = 1.0f + distSym(rng) * emitter.tangentVariance;
      p.velocity = tangDir * (orbSpeed * emitter.tangentStrength * variance);

    } else {
      float speed = emitter.speed + distSym(rng) * emitter.speedVariance;
      p.velocity = emitDir * speed;
    }

    p.maxLife = emitter.particleLifetime + distSym(rng) * emitter.particleLifetime * 0.2f;
    p.life = p.maxLife;
    p.size = emitter.size + distSym(rng) * emitter.size * 0.3f;
    p.color = emitter.startColor;
    // (only what is asked for draws a random number: the other emitters' particles stay the ones they were)
    if (emitter.angleVariance != 0.0f && std::isfinite(emitter.angleVariance))
      p.angle = glm::radians(distSym(rng) * emitter.angleVariance);
    if (emitter.spinVariance != 0.0f && std::isfinite(emitter.spinVariance))
      p.spin = glm::radians(distSym(rng) * emitter.spinVariance);
    if (emitter.randomFrame) {
      const glm::ivec2 sheet = sheetOf(emitter);
      p.firstFrame =
          std::min(static_cast<int>(dist01(rng) * static_cast<float>(sheet.x * sheet.y)), sheet.x * sheet.y - 1);
    }

    emitter.particles.push_back(p);
  }
  return toEmit;
}

int ParticleSystem::burst(Entity entity, int count) {
  auto *emitter = m_componentManager.tryGet<ParticleEmitter>(entity);
  if (!emitter)
    return 0;
  auto *transform = m_componentManager.tryGet<Transform>(entity);
  const glm::vec3 origin = (transform ? transform->position : glm::vec3(0.0f)) + emitter->offset;
  return spawnParticles(*emitter, entity, origin, count);
}

void ParticleSystem::clear(Entity entity) {
  if (auto *emitter = m_componentManager.tryGet<ParticleEmitter>(entity)) {
    emitter->particles.clear();
    emitter->emitAccumulator = 0.0f;
  }
}

void ParticleSystem::updateParticles(ParticleEmitter &emitter, Entity entity, float deltaTime) {
  glm::vec3 worldAttractPoint = emitter.attractPoint;
  if (emitter.attractPointRelative) {
    auto *transform = m_componentManager.tryGet<Transform>(entity);
    if (transform) {
      worldAttractPoint += transform->position;
    }
  }

  // Constant for the whole frame; computing it per particle made expf a hotspot
  const float frictionFactor = std::exp(-emitter.friction * deltaTime);

  for (auto &p : emitter.particles) {
    p.life -= deltaTime;

    glm::vec3 toCenter = worldAttractPoint - p.position;
    float distSq = glm::dot(toCenter, toCenter);
    float dist = glm::sqrt(distSq);

    if (emitter.attractMode) {
      if (dist > 0.0001f) {
        glm::vec3 inward = toCenter / dist;

        float softening = 0.0001f;
        float gravityForce = emitter.attractStrength / (distSq + softening);

        p.velocity += inward * gravityForce * deltaTime;
      }

      p.velocity *= frictionFactor;

      if (dist < emitter.resetRadius) {
        if (emitter.enableRecycling && emitter.resetRadius > 0.0f && emitter.maxParticles > 0) {
          float angle = dist01(rng) * glm::two_pi<float>();

          float spawnRadius = glm::max(emitter.colorRadius, emitter.resetRadius + 1.0f);

          glm::vec3 relPos =
              glm::vec3(std::cos(angle) * spawnRadius, distSym(rng) * 0.1f, std::sin(angle) * spawnRadius);
          p.position = worldAttractPoint + relPos;

          glm::vec3 inwardRecycle = glm::normalize(relPos);
          glm::vec3 up = glm::vec3(0.0f, 1.0f, 0.0f);
          glm::vec3 tangDir = glm::normalize(glm::cross(inwardRecycle, up));

          float orbSpeed = glm::sqrt(glm::max(emitter.attractStrength, 0.0f) / spawnRadius);

          p.velocity = tangDir * orbSpeed * emitter.tangentStrength;

          p.life = p.maxLife;
          p.size = emitter.size;
        } else {

          p.life = 0.0f;
          p.velocity = glm::vec3(0.0f);
        }
      }
    } else {
      p.velocity += emitter.gravity * deltaTime;
    }

    p.position += p.velocity * deltaTime;
    if (p.spin != 0.0f)
      p.angle = std::remainder(p.angle + p.spin * deltaTime, glm::two_pi<float>());

    if (emitter.distBasedColor) {
      float distUpdated = glm::length(worldAttractPoint - p.position);
      float t = glm::clamp(distUpdated / glm::max(emitter.colorRadius, 0.0001f), 0.0f, 1.0f);
      p.color = glm::mix(emitter.endColor, emitter.startColor, t);
    } else {
      float t = 1.0f - (p.life / p.maxLife);
      p.color = glm::mix(emitter.startColor, emitter.endColor, t);
    }

    if (emitter.sizeDecay != 0.0f) {
      p.size *= (1.0f - emitter.sizeDecay * deltaTime);
      p.size = glm::max(p.size, 0.001f);
    }
  }

  emitter.particles.erase(std::remove_if(emitter.particles.begin(), emitter.particles.end(),
                                         [](const Particle &p) { return !(p.life > 0.0f); }), // NaN too
                          emitter.particles.end());
}

void ParticleSystem::update(float deltaTime) {
  m_componentManager.forEachComponent<ParticleEmitter>([&](Entity entity, ParticleEmitter &emitter) {
    auto *transform = m_componentManager.tryGet<Transform>(entity);
    glm::vec3 origin = (transform ? transform->position : glm::vec3(0.0f)) + emitter.offset;

    emitParticles(emitter, entity, origin, deltaTime);
    updateParticles(emitter, entity, deltaTime);
  });
}

int ParticleSystem::frameOf(const ParticleEmitter &emitter, const Particle &particle) {
  const glm::ivec2 sheet = sheetOf(emitter);
  const int frames = sheet.x * sheet.y;
  if (frames == 1)
    return 0;
  const float age = std::max(particle.maxLife - particle.life, 0.0f);
  float ahead = 0.0f; // frames since the first
  if (emitter.frameRate > 0.0f)
    ahead = std::fmod(age * emitter.frameRate, static_cast<float>(frames));
  else if (!emitter.randomFrame && particle.maxLife > 0.0f)
    ahead = std::min(age / particle.maxLife * static_cast<float>(frames), static_cast<float>(frames - 1));
  if (!std::isfinite(ahead))
    ahead = 0.0f;
  // (the sheet may have become smaller since the particle was made)
  return (std::max(particle.firstFrame, 0) % frames + static_cast<int>(ahead)) % frames;
}

void ParticleSystem::loadTextures(ResourceSystem &resources) {
  forgetUnusedPictures(resources);
  m_componentManager.forEachComponent<ParticleEmitter>([&](Entity, ParticleEmitter &emitter) {
    if (emitter.texture.empty())
      return;
    const auto [found, fresh] = m_pictures.try_emplace(emitter.texture);
    if (fresh)
      found->second.texture = resources.loadTexture(EngineConfig::resolveAsset(emitter.texture), TextureKind::Color);
  });
}

void ParticleSystem::forgetUnusedPictures(ResourceSystem &resources) {
  if (m_pictures.empty())
    return;
  for (auto &[path, picture] : m_pictures)
    picture.used = false;
  m_componentManager.forEachComponent<ParticleEmitter>([&](Entity, ParticleEmitter &emitter) {
    if (const auto found = m_pictures.find(emitter.texture); found != m_pictures.end())
      found->second.used = true;
  });
  for (auto it = m_pictures.begin(); it != m_pictures.end();) {
    if (it->second.used) {
      ++it;
      continue;
    }
    resources.doneWithTexture(EngineConfig::resolveAsset(it->first));
    it = m_pictures.erase(it);
  }
}

ParticleSystem::Plan ParticleSystem::plan(bool inScene) {
  Plan plan;
  m_componentManager.forEachComponent<ParticleEmitter>([&](Entity entity, ParticleEmitter &emitter) {
    if (emitter.particles.empty() || emitter.inScene() != inScene || m_componentManager.has<Hidden>(entity))
      return;
    plan.any = true;
    plan.sorted = plan.sorted || !emitter.additiveBlending;
    plan.soft = plan.soft || emitter.softness > 0.0f;
    plan.lit = plan.lit || emitter.lit;
  });
  return plan;
}

ParticleSystem::Seen ParticleSystem::seen() {
  const Plan scene = plan(true), display = plan(false);
  return {scene.any, display.any, display.soft, scene.lit};
}

bool ParticleSystem::isPlain(const ParticleEmitter &emitter) const {
  return emitter.texture.empty() && emitter.additiveBlending && !(emitter.softness > 0.0f) && !emitter.inScene();
}

void ParticleSystem::draw(Renderer &renderer, const View &view, Stage stage) {
  shaders::ParticlePush push;
  push.pass = view.pass;
  push.scale = view.scale;

  // The first visible GravityLens bends every particle behind it; each particle then has two images
  uint32_t images = 1;
  m_componentManager.forEachComponent<GravityLens>([&](Entity entity, GravityLens &lens) {
    const auto *transform = m_componentManager.tryGet<Transform>(entity);
    if (images == 2 || !transform || m_componentManager.has<Hidden>(entity) || !(lens.schwarzschildRadius > 0.0f))
      return;
    images = 2;
    push.lensPosition = transform->position;
    push.lensRadius = lens.schwarzschildRadius;
    push.lensMaxMagnification = lens.maxMagnification;
  });

  const Plan drawn = plan(stage == Stage::Scene);
  gpu::setCulling(false);
  if (stage == Stage::Display && !drawn.sorted)
    drawPlain(renderer, push, images);
  // (all with a picture wait for the soft ones' pass, for one order)
  if (stage == Stage::Scene || drawn.soft == (stage == Stage::SoftDisplay))
    drawPictures(renderer, view, push, images, stage, drawn.sorted);
  gpu::setCulling(true);
}

void ParticleSystem::drawPlain(Renderer &renderer, shaders::ParticlePush push, uint32_t images) {
  // (hidden: not drawn, as the rest of the entity; its particles live on)
  const auto shown = [&](Entity entity, const ParticleEmitter &emitter) {
    return isPlain(emitter) && !m_componentManager.has<Hidden>(entity);
  };
  size_t most = 0, count = 0;
  m_componentManager.forEachComponent<ParticleEmitter>(
      [&](Entity entity, ParticleEmitter &emitter) { most += shown(entity, emitter) ? emitter.particles.size() : 0; });
  if (most == 0)
    return;
  if (!m_shader)
    m_shader.emplace("particle.vert", "particle.frag");
  if (!m_shader->isValid())
    return;
  const gpu::Slice slice = gpu::allocate(most * sizeof(shaders::Particle));
  auto *particles = static_cast<shaders::Particle *>(slice.data);
  if (!particles)
    return;
  m_componentManager.forEachComponent<ParticleEmitter>([&](Entity entity, ParticleEmitter &emitter) {
    if (shown(entity, emitter))
      for (const auto &particle : emitter.particles)
        if (particle.life > 0.0f)
          particles[count++] = {particle.position, particle.color, particle.size};
  });
  if (count == 0)
    return;
  push.particles = slice.address;
  push.count = static_cast<int>(count);
  m_shader->use(gpu::Blend::Add, false, gpu::Topology::TriangleStrip);
  gpu::push(push);
  gpu::draw(4, static_cast<uint32_t>(count) * images); // a square each
  renderer.countDraw();
  renderer.countParticles(static_cast<int>(count));
}

void ParticleSystem::drawPictures(Renderer &renderer, const View &view, shaders::ParticlePush push, uint32_t images,
                                  Stage stage, bool sorted) {
  m_unsorted.clear();
  m_order.clear();
  m_componentManager.forEachComponent<ParticleEmitter>([&](Entity entity, ParticleEmitter &emitter) {
    if (emitter.particles.empty() || emitter.inScene() != (stage == Stage::Scene) ||
        m_componentManager.has<Hidden>(entity) || (!sorted && isPlain(emitter)))
      return;
    const auto picture = emitter.texture.empty() ? m_pictures.end() : m_pictures.find(emitter.texture);
    shaders::ParticlePicture look{};
    look.texture = picture != m_pictures.end() ? picture->second.texture : gpu::Texture();
    look.sheet = glm::u8vec2(sheetOf(emitter));
    look.flags = static_cast<uint8_t>((emitter.additiveBlending ? shaders::kParticleAdds : 0) |
                                      (emitter.lit ? shaders::kParticleLit : 0));
    look.softness = std::isfinite(emitter.softness) ? std::max(emitter.softness, 0.0f) : 0.0f;
    look.glow = emitter.glow > 0.0f ? std::min(emitter.glow, 1000.0f) : 0.0f; // (not a number: 0)
    look.probes = Cubemaps::kNone;
    if (emitter.lit && view.cubemaps) {
      const auto *transform = m_componentManager.tryGet<Transform>(entity);
      look.probes = view.cubemaps->select((transform ? transform->position : glm::vec3(0.0f)) + emitter.offset, 1.0f);
    }
    for (const auto &particle : emitter.particles) {
      if (!(particle.life > 0.0f))
        continue;
      look.angle = particle.angle;
      look.cell = static_cast<uint32_t>(frameOf(emitter, particle));
      if (sorted) {
        // The bits of a number that is not below zero are in its order
        const float away = std::max(glm::dot(particle.position - view.eye, view.forward), 0.0f);
        uint32_t bits = 0;
        std::memcpy(&bits, &away, sizeof(bits));
        m_order.push_back({~bits, static_cast<uint32_t>(m_unsorted.size())});
      }
      m_unsorted.push_back({{particle.position, particle.color, particle.size}, look});
    }
  });
  if (m_unsorted.empty())
    return;
  std::optional<Shader> &shader = m_pictureShaders[static_cast<size_t>(stage)];
  if (!shader)
    shader.emplace("particle.vert", "particle.frag",
                   stage == Stage::Scene     ? "#define PICTURES\n#define SCENE\n#define READS_DEPTH\n"
                   : stage == Stage::Display ? "#define PICTURES\n"
                                             : "#define PICTURES\n#define READS_DEPTH\n");
  if (!shader->isValid())
    return;
  const size_t count = m_unsorted.size();
  const gpu::Slice first = gpu::allocate(count * sizeof(shaders::Particle));
  const gpu::Slice second = gpu::allocate(count * sizeof(shaders::ParticlePicture));
  auto *particles = static_cast<shaders::Particle *>(first.data);
  auto *pictures = static_cast<shaders::ParticlePicture *>(second.data);
  if (!particles || !pictures)
    return;
  if (sorted)
    sortFarthestFirst();
  for (size_t i = 0; i < count; ++i) {
    const auto &[particle, look] = m_unsorted[sorted ? m_order[i].place : i];
    particles[i] = particle;
    pictures[i] = look;
  }
  push.particles = first.address;
  push.pictures = second.address;
  push.count = static_cast<int>(count);
  shader->use(gpu::Blend::Premultiplied, false, gpu::Topology::TriangleStrip);
  gpu::push(push);
  gpu::draw(4, static_cast<uint32_t>(count) * images);
  renderer.countDraw();
  renderer.countParticles(static_cast<int>(count));
}

// By m_order's numbers, 11 bits at a time: a hundred thousand particles take a fraction of what comparing them does.
// Those as far as each other keep the order they were made in.
void ParticleSystem::sortFarthestFirst() {
  constexpr uint32_t kBits = 11, kBuckets = 1u << kBits, kPasses = 3;
  uint32_t starts[kPasses][kBuckets] = {};
  for (const Placed &each : m_order)
    for (uint32_t pass = 0; pass < kPasses; ++pass)
      ++starts[pass][(each.nearness >> (pass * kBits)) & (kBuckets - 1)];
  m_orderScratch.resize(m_order.size());
  for (uint32_t pass = 0; pass < kPasses; ++pass) {
    uint32_t next = 0;
    for (uint32_t &start : starts[pass])
      next += std::exchange(start, next);
    for (const Placed &each : m_order)
      m_orderScratch[starts[pass][(each.nearness >> (pass * kBits)) & (kBuckets - 1)]++] = each;
    m_order.swap(m_orderScratch);
  }
}
