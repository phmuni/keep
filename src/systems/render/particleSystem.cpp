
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
  // Copies: read through the emitter, they would be read again for each particle, as those written might be them
  const bool attracts = emitter.attractMode, colorsByDistance = emitter.distBasedColor;
  const bool resizes = emitter.sizeDecay != 0.0f;
  const float resize = 1.0f - emitter.sizeDecay * deltaTime, attractStrength = emitter.attractStrength;
  const float resetRadius = emitter.resetRadius, colorRadius = glm::max(emitter.colorRadius, 0.0001f);
  const glm::vec3 gravity = emitter.gravity * deltaTime;
  const glm::vec4 startColor = emitter.startColor, endColor = emitter.endColor;

  size_t kept = 0; // those that live on move up over the dead, in their order
  const size_t count = emitter.particles.size();
  Particle *const all = emitter.particles.data();
  for (size_t i = 0; i < count; ++i) {
    Particle &p = all[i];
    p.life -= deltaTime;

    if (attracts) {
      const glm::vec3 toCenter = worldAttractPoint - p.position;
      const float distSq = glm::dot(toCenter, toCenter);
      const float dist = glm::sqrt(distSq);
      if (dist > 0.0001f) {
        glm::vec3 inward = toCenter / dist;

        float softening = 0.0001f;
        float gravityForce = attractStrength / (distSq + softening);

        p.velocity += inward * gravityForce * deltaTime;
      }

      p.velocity *= frictionFactor;

      if (dist < resetRadius) {
        if (emitter.enableRecycling && resetRadius > 0.0f && emitter.maxParticles > 0) {
          recycle(emitter, p, worldAttractPoint);
        } else {
          p.life = 0.0f;
          p.velocity = glm::vec3(0.0f);
        }
      }
    } else {
      p.velocity += gravity;
    }

    if (!(p.life > 0.0f)) // NaN too
      continue;

    p.position += p.velocity * deltaTime;
    if (p.spin != 0.0f) {
      p.angle += p.spin * deltaTime;
      if (std::abs(p.angle) > glm::pi<float>()) // (seldom, and it takes longer than the rest)
        p.angle = std::remainder(p.angle, glm::two_pi<float>());
    }

    if (colorsByDistance) {
      const float t = glm::clamp(glm::length(worldAttractPoint - p.position) / colorRadius, 0.0f, 1.0f);
      p.color = glm::mix(endColor, startColor, t);
    } else {
      const float t = 1.0f - (p.life / p.maxLife);
      p.color = glm::mix(startColor, endColor, t);
    }

    if (resizes)
      p.size = glm::max(p.size * resize, 0.001f);

    if (kept != i)
      all[kept] = p;
    ++kept;
  }
  emitter.particles.resize(kept);
}

// One that reached the middle begins again on an orbit around it
void ParticleSystem::recycle(const ParticleEmitter &emitter, Particle &p, const glm::vec3 &center) {
  float angle = dist01(rng) * glm::two_pi<float>();

  float spawnRadius = glm::max(emitter.colorRadius, emitter.resetRadius + 1.0f);

  glm::vec3 relPos = glm::vec3(std::cos(angle) * spawnRadius, distSym(rng) * 0.1f, std::sin(angle) * spawnRadius);
  p.position = center + relPos;

  glm::vec3 inwardRecycle = glm::normalize(relPos);
  glm::vec3 up = glm::vec3(0.0f, 1.0f, 0.0f);
  glm::vec3 tangDir = glm::normalize(glm::cross(inwardRecycle, up));

  float orbSpeed = glm::sqrt(glm::max(emitter.attractStrength, 0.0f) / spawnRadius);

  p.velocity = tangDir * orbSpeed * emitter.tangentStrength;

  p.life = p.maxLife;
  p.size = emitter.size;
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

std::pair<const Transform *, const GravityLens *> ParticleSystem::lens() const {
  std::pair<const Transform *, const GravityLens *> first{nullptr, nullptr};
  m_componentManager.forEachComponent<GravityLens>([&](Entity entity, GravityLens &lens) {
    const auto *transform = m_componentManager.tryGet<Transform>(entity);
    if (!first.second && transform && !m_componentManager.has<Hidden>(entity) && lens.schwarzschildRadius > 0.0f)
      first = {transform, &lens};
  });
  return first;
}

ParticleSystem::Seen ParticleSystem::look(const glm::mat4 &viewProjection, glm::vec2 pixels, float scale) {
  const bool bent = lens().second != nullptr; // it shows what is out of the picture, bent into it
  m_seen = {};
  for (Shown &shown : m_shown) {
    shown.emitters.clear();
    shown.sorted = false;
  }
  m_componentManager.forEachComponent<ParticleEmitter>([&](Entity entity, ParticleEmitter &emitter) {
    if (emitter.particles.empty() || m_componentManager.has<Hidden>(entity) || // (its particles live on)
        (!bent && !inPicture(emitter, viewProjection, pixels, scale)))
      return;
    const bool inScene = emitter.inScene();
    Shown &shown = m_shown[inScene];
    shown.emitters.emplace_back(entity, &emitter);
    shown.sorted = shown.sorted || !emitter.additiveBlending;
    m_seen.scene = m_seen.scene || inScene;
    m_seen.display = m_seen.display || !inScene;
    m_seen.soft = m_seen.soft || (!inScene && emitter.softness > 0.0f);
    m_seen.lit = m_seen.lit || emitter.lit;
  });
  return m_seen;
}

// One is enough, and for an emitter that is seen it is nearly always among the first
bool ParticleSystem::inPicture(const ParticleEmitter &emitter, const glm::mat4 &viewProjection, glm::vec2 pixels,
                               float scale) {
  return std::any_of(emitter.particles.begin(), emitter.particles.end(), [&](const Particle &particle) {
    const glm::vec4 at = viewProjection * glm::vec4(particle.position, 1.0f);
    if (!(at.w > 0.0f))
      return false;
    // As far as particle.vert may draw it: at most this many pixels from its middle, for a corner of a turned one
    const float reach = 1.5f * std::clamp(particle.size * 300.0f / at.w * scale, 1.0f, 511.0f) + 1.0f;
    return std::abs(at.x) <= at.w * (1.0f + reach / pixels.x) && std::abs(at.y) <= at.w * (1.0f + reach / pixels.y);
  });
}

bool ParticleSystem::isPlain(const ParticleEmitter &emitter) {
  return emitter.texture.empty() && emitter.additiveBlending && !(emitter.softness > 0.0f) && !emitter.inScene();
}

const Shader &ParticleSystem::plainShader() {
  if (!m_shader)
    m_shader.emplace("particle.vert", "particle.frag");
  return *m_shader;
}

const Shader &ParticleSystem::pictureShader(Stage stage) {
  std::optional<Shader> &shader = m_pictureShaders[static_cast<size_t>(stage)];
  if (!shader)
    shader.emplace("particle.vert", "particle.frag",
                   stage == Stage::Scene     ? "#define PICTURES\n#define SCENE\n#define READS_DEPTH\n"
                   : stage == Stage::Display ? "#define PICTURES\n"
                                             : "#define PICTURES\n#define READS_DEPTH\n");
  return *shader;
}

void ParticleSystem::ensureShaders() {
  bool plain = false, sorted = false; // (see draw: one that covers what is behind it takes the plain ones with it)
  m_componentManager.forEachComponent<ParticleEmitter>([&](Entity, const ParticleEmitter &emitter) {
    if (isPlain(emitter)) {
      plain = true;
      return;
    }
    sorted = sorted || (!emitter.inScene() && !emitter.additiveBlending);
    pictureShader(emitter.inScene() ? Stage::Scene : emitter.softness > 0.0f ? Stage::SoftDisplay : Stage::Display);
  });
  if (plain && !sorted)
    plainShader();
}

void ParticleSystem::draw(Renderer &renderer, const View &view, Stage stage) {
  shaders::ParticlePush push;
  push.pass = view.pass;
  push.scale = view.scale;

  uint32_t images = 1;
  if (const auto [place, bending] = lens(); bending) {
    images = 2; // each particle has two then
    push.lensPosition = place->position;
    push.lensRadius = bending->schwarzschildRadius;
    push.lensMaxMagnification = bending->maxMagnification;
  }

  gpu::setCulling(false);
  if (stage == Stage::Display && !m_shown[false].sorted)
    drawPlain(renderer, push, images);
  // (all with a picture wait for the soft ones' pass, for one order)
  if (stage == Stage::Scene || m_seen.soft == (stage == Stage::SoftDisplay))
    drawPictures(renderer, view, push, images, stage);
  gpu::setCulling(true);
}

void ParticleSystem::drawPlain(Renderer &renderer, shaders::ParticlePush push, uint32_t images) {
  size_t most = 0, count = 0;
  for (const auto &[entity, emitter] : m_shown[false].emitters)
    most += isPlain(*emitter) ? emitter->particles.size() : 0;
  if (most == 0)
    return;
  const Shader &shader = plainShader();
  if (!shader.isValid())
    return;
  const gpu::Slice slice = gpu::allocate(most * sizeof(shaders::Particle));
  auto *particles = static_cast<shaders::Particle *>(slice.data);
  if (!particles)
    return;
  for (const auto &[entity, emitter] : m_shown[false].emitters)
    if (isPlain(*emitter))
      for (const auto &particle : emitter->particles)
        if (particle.life > 0.0f)
          particles[count++] = {particle.position, particle.color, particle.size};
  if (count == 0)
    return;
  push.particles = slice.address;
  push.count = static_cast<int>(count);
  shader.use(gpu::Blend::Add, false, gpu::Topology::TriangleStrip);
  gpu::push(push);
  gpu::draw(4, static_cast<uint32_t>(count) * images); // a square each
  renderer.countDraw();
  renderer.countParticles(static_cast<int>(count));
}

shaders::ParticleLook ParticleSystem::lookOf(Entity entity, const ParticleEmitter &emitter,
                                             const Cubemaps *cubemaps) const {
  const auto picture = emitter.texture.empty() ? m_pictures.end() : m_pictures.find(emitter.texture);
  shaders::ParticleLook look{};
  look.texture = picture != m_pictures.end() ? picture->second.texture : gpu::Texture();
  look.sheet = glm::u8vec2(sheetOf(emitter));
  look.flags = static_cast<uint8_t>((emitter.additiveBlending ? shaders::kParticleAdds : 0) |
                                    (emitter.lit ? shaders::kParticleLit : 0));
  look.softness = std::isfinite(emitter.softness) ? std::max(emitter.softness, 0.0f) : 0.0f;
  look.glow = emitter.glow > 0.0f ? std::min(emitter.glow, 1000.0f) : 0.0f; // (not a number: 0)
  look.probes = Cubemaps::kNone;
  if (emitter.lit && cubemaps) {
    const auto *transform = m_componentManager.tryGet<Transform>(entity);
    look.probes = cubemaps->select((transform ? transform->position : glm::vec3(0.0f)) + emitter.offset, 1.0f);
  }
  return look;
}

void ParticleSystem::drawPictures(Renderer &renderer, const View &view, shaders::ParticlePush push, uint32_t images,
                                  Stage stage) {
  const Shown &shown = m_shown[stage == Stage::Scene];
  const auto drawnHere = [&](const ParticleEmitter &emitter) { return shown.sorted || !isPlain(emitter); };
  size_t most = 0, emitters = 0;
  for (const auto &[entity, emitter] : shown.emitters)
    if (drawnHere(*emitter)) {
      most += emitter->particles.size();
      ++emitters;
    }
  if (most == 0)
    return;
  const Shader &shader = pictureShader(stage);
  if (!shader.isValid())
    return;
  // Straight to the GPU's memory, which is only written, each once
  const gpu::Slice first = gpu::allocate(most * sizeof(shaders::Particle));
  const gpu::Slice second = gpu::allocate(most * sizeof(shaders::ParticlePicture));
  const gpu::Slice third = gpu::allocate(emitters * sizeof(shaders::ParticleLook));
  auto *particles = static_cast<shaders::Particle *>(first.data);
  auto *pictures = static_cast<shaders::ParticlePicture *>(second.data);
  auto *looks = static_cast<shaders::ParticleLook *>(third.data);
  if (!particles || !pictures || !looks)
    return;
  uint32_t count = 0, looksCount = 0;
  m_order.clear();
  if (shown.sorted)
    m_order.reserve(most);
  for (const auto &[entity, emitter] : shown.emitters) {
    if (!drawnHere(*emitter))
      continue;
    const uint32_t look = looksCount++;
    looks[look] = lookOf(entity, *emitter, view.cubemaps);
    const bool oneFrame = sheetOf(*emitter) == glm::ivec2(1);
    for (const auto &particle : emitter->particles) {
      if (!(particle.life > 0.0f))
        continue;
      if (shown.sorted) {
        // The bits of a number that is not below zero are in its order
        const float away = std::max(glm::dot(particle.position - view.eye, view.forward), 0.0f);
        uint32_t bits = 0;
        std::memcpy(&bits, &away, sizeof(bits));
        m_order.push_back({bits, count});
      }
      particles[count] = {particle.position, particle.color, particle.size};
      pictures[count] = {particle.angle, oneFrame ? 0u : static_cast<uint32_t>(frameOf(*emitter, particle)), look};
      ++count;
    }
  }
  if (count == 0)
    return;
  if (shown.sorted) {
    const gpu::Slice fourth = gpu::allocate(count * sizeof(uint32_t));
    auto *order = static_cast<uint32_t *>(fourth.data);
    if (!order)
      return;
    sortFarthestFirst();
    for (size_t i = 0; i < count; ++i)
      order[i] = m_order[i].place;
    push.order = fourth.address;
    push.ordered = 1;
  }
  push.particles = first.address;
  push.pictures = second.address;
  push.looks = third.address;
  push.count = static_cast<int>(count);
  shader.use(gpu::Blend::Premultiplied, false, gpu::Topology::TriangleStrip);
  gpu::push(push);
  gpu::draw(4, count * images);
  renderer.countDraw();
  renderer.countParticles(static_cast<int>(count));
}

// By the bits of how far each is (in `nearness` until here), 12 at a time: a hundred thousand particles take a fraction
// of what comparing them does. Those as far as each other keep the order they were made in.
void ParticleSystem::sortFarthestFirst() {
  uint32_t farthest = 0, nearest = ~0u;
  for (const Placed &each : m_order) {
    farthest = std::max(farthest, each.nearness);
    nearest = std::min(nearest, each.nearness);
  }
  // From the farthest one, and without the last two bits, which are the rounding of the distance: two passes are then
  // enough where the farthest is up to 256 times as far as the nearest. (They go first: two that are as far as each
  // other are so wherever the farthest one is, or they would change places as it moves.)
  constexpr uint32_t kBits = 12, kBuckets = 1u << kBits, kDropped = 2;
  const uint32_t range = (farthest >> kDropped) - (nearest >> kDropped);
  for (Placed &each : m_order)
    each.nearness = (farthest >> kDropped) - (each.nearness >> kDropped);
  m_orderScratch.resize(m_order.size());
  for (uint32_t shift = 0; shift < 32 && (range >> shift) != 0; shift += kBits) {
    uint32_t starts[kBuckets] = {};
    for (const Placed &each : m_order)
      ++starts[(each.nearness >> shift) & (kBuckets - 1)];
    uint32_t next = 0;
    for (uint32_t &start : starts)
      next += std::exchange(start, next);
    for (const Placed &each : m_order)
      m_orderScratch[starts[(each.nearness >> shift) & (kBuckets - 1)]++] = each;
    m_order.swap(m_orderScratch);
  }
}
