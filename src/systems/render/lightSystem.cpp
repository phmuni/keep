// Light system implementation: the scene's lights, and the choice of the ones a view lights with and casts shadows
// from.

#include "systems/render/lightSystem.h"
#include "components/lightPlacement.h"
#include "foundation/sortKey.h"

#include "components/light.h"
#include "components/transform.h"
#include "foundation/logger.h"
#include "rendering/lightFlicker.h"
#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>

namespace {
// A cube has six faces, made one a frame: twice that
constexpr int kJoiningLooks = 12;

struct Candidate {
  Entity entity;
  const Light *light;
  glm::vec3 position;
  glm::vec3 direction; // world
  float range;
  float importance;
  int slot = -1;
  int mask = -1;           // Lightmaps::LightState
  float brightness = 1.0f; // lightBrightness
  bool asks = false;       // for a shadow, where the view reaches
};

float brightnessOf(const Light &light) {
  return std::max(light.color.x, std::max(light.color.y, light.color.z)) * light.intensity;
}

// What the shaders are given of a light, but for its radiance and its place in the shadow maps
shaders::LightData pack(const Light &light, const glm::vec3 &position, const glm::vec3 &direction, int mask) {
  shaders::LightData data;
  data.position = position;
  data.inverseRange = 1.0f / std::max(light.range, 1e-4f);
  data.toLight = -glm::normalize(direction); // authored at any length but zero
  if (light.type == LightType::Spot) {
    // From 0 at the outer angle's cosine to 1 at the inner one's
    data.coneScale = 1.0f / std::max(light.cutOff - light.outerCutOff, 1e-4f);
    data.coneOffset = -light.outerCutOff * data.coneScale;
  }
  data.shadowFar = light.shadowRange;
  data.bakedShadow = mask;
  return data;
}

bool intersectsSphere(const glm::vec4 *planes, const glm::vec3 &center, float radius) {
  if (!planes)
    return true;
  for (int i = 0; i < 6; ++i)
    if (glm::dot(glm::vec3(planes[i]), center) + planes[i].w < -radius)
      return false;
  return true;
}
} // namespace

glm::vec3 LightSystem::radianceOf(const glm::vec3 &color, float intensity) const {
  return (m_gammaCorrect ? glm::pow(glm::max(color, 0.0f), glm::vec3(2.2f)) : color) * intensity * glm::pi<float>();
}

void LightSystem::createLight(Entity entity) { m_lights.push_back(entity); }

void LightSystem::rebuild(ComponentManager &componentManager) {
  m_lights.clear();
  componentManager.forEachComponent<Light>([&](Entity entity, Light &) { m_lights.push_back(entity); });
  std::sort(m_lights.begin(), m_lights.end()); // creation order, as they were added
}

void LightSystem::destroyLight(Entity entity) {
  auto it = std::remove(m_lights.begin(), m_lights.end(), entity);
  m_lights.erase(it, m_lights.end());
}

const std::vector<Entity> &LightSystem::getLights() const { return m_lights; }

bool LightSystem::shines(const Light &light, const Transform *transform) const {
  return !m_lightmaps ||
         !m_lightmaps->lightState(light, lightWorldPosition(light, transform), lightWorldDirection(light, transform))
              .baked;
}

bool LightSystem::sunShines(ComponentManager &componentManager, const EntityManager *entityManager,
                            Entity entity) const {
  const Light *light = componentManager.tryGet<Light>(entity);
  if (!light || light->type != LightType::Directional || light->intensity <= 0.0f || light->dimmer <= 0.0f)
    return false;
  if (entityManager && entityManager->isAreaEntity(entity))
    return false;
  return shines(*light, componentManager.tryGet<Transform>(entity));
}

Entity LightSystem::shadowSun(ComponentManager &componentManager, const EntityManager *entityManager) const {
  // The place's own sun wins, as its sky does (sceneSky.h): the active scene's, then one the running game made, then
  // the Game layer's; within each, the first
  Entity best = -1;
  int bestRank = 3;
  for (Entity entity : m_lights) {
    if (!sunShines(componentManager, entityManager, entity) || !componentManager.get<Light>(entity).castShadows)
      continue;
    int rank = 0;
    if (entityManager) {
      const int scene = entityManager->sceneOf(entity);
      rank = scene == entityManager->activeScene() ? 0 : scene == -1 ? 1 : 2;
    }
    if (rank < bestRank) {
      best = entity;
      bestRank = rank;
    }
  }
  return best;
}

bool LightSystem::anySun(ComponentManager &componentManager, const EntityManager *entityManager) const {
  for (Entity entity : m_lights)
    if (sunShines(componentManager, entityManager, entity))
      return true;
  return false;
}

void LightSystem::collectLights(ComponentManager &componentManager, bool shadowsEnabled, int maxCasters,
                                const glm::vec3 &viewPos, const glm::vec4 *frustumPlanes,
                                const EntityManager *entityManager, int room, int atOnce) {
  m_directional.clear();
  m_clustered.clear();
  m_pointShadows.clear();
  maxCasters = std::min(maxCasters, static_cast<int>(EngineConfig::MAX_POINT_SHADOWS));

  static bool warnedDirectional = false, warnedLights = false, warnedShadows = false; // once per run, not every frame
  // The shadowed sun goes first, the one the shaders give the sun shadow to; it keeps its place while a flicker puts it
  // out for a moment (shining 0), so the shadow never moves to another light
  const Entity sun = shadowSun(componentManager, entityManager);
  if (sun != -1) {
    const Light &light = componentManager.get<Light>(sun);
    const Transform *place = componentManager.tryGet<Transform>(sun);
    const int mask =
        m_lightmaps && light.mode != LightMode::Realtime
            ? m_lightmaps->lightState(light, lightWorldPosition(light, place), lightWorldDirection(light, place)).mask
            : -1;
    m_directional.push_back(pack(light, glm::vec3(0.0f), lightWorldDirection(light, place), mask));
    m_directional.back().radiance = radianceOf(
        light.color, light.intensity * std::max(lightBrightness(light, static_cast<uint32_t>(sun), m_time), 0.0f));
  }
  std::vector<Candidate> candidates, away; // away: shadowed, and out of view
  candidates.reserve(m_lights.size());
  for (Entity entity : m_lights) {
    const Light *light = componentManager.tryGet<Light>(entity);
    if (!light)
      continue;
    Lightmaps::LightState baked;
    if (m_lightmaps && light->mode != LightMode::Realtime) {
      const Transform *place = componentManager.tryGet<Transform>(entity);
      baked = m_lightmaps->lightState(*light, lightWorldPosition(*light, place), lightWorldDirection(*light, place));
      if (baked.baked)
        continue; // its light is in the lightmaps and the light probes
    }
    const float shown = lightBrightness(*light, static_cast<uint32_t>(entity), m_time);
    if (light->type == LightType::Directional && entity == sun)
      continue; // already first
    if (shown <= 0.0f)
      continue; // off
    if (light->type == LightType::Directional) {
      if (entityManager && entityManager->isAreaEntity(entity))
        continue; // only the active scene's Environment counts
      if (static_cast<int>(m_directional.size()) < EngineConfig::MAX_DIRECTIONAL_LIGHTS) {
        const Transform *place = componentManager.tryGet<Transform>(entity);
        m_directional.push_back(pack(*light, glm::vec3(0.0f), lightWorldDirection(*light, place), baked.mask));
        m_directional.back().radiance = radianceOf(light->color, light->intensity * shown);
      } else if (!warnedDirectional) {
        warnedDirectional = true;
        LOG_W("[LightSystem] More than %d directional lights; the others are ignored",
              EngineConfig::MAX_DIRECTIONAL_LIGHTS);
      }
      continue;
    }
    const float brightness = brightnessOf(*light);
    const float range = light->range;
    if (range <= 0.0f || brightness <= 0.0f)
      continue; // reaches nowhere, or gives no light
    const Transform *transform = componentManager.tryGet<Transform>(entity);
    const glm::vec3 position = lightWorldPosition(*light, transform);
    const bool inView = intersectsSphere(frustumPlanes, position, range);
    if (!inView && (room <= 0 || !light->castShadows || light->shadowRange <= 0.0f))
      continue;
    const glm::vec3 toLight = position - viewPos;
    (inView ? candidates : away)
        .push_back({entity, light, position, lightWorldDirection(*light, transform), range,
                    brightness / std::max(glm::dot(toLight, toLight), 1.0f), -1, baked.mask, shown});
  }
  m_candidates = static_cast<int>(candidates.size());

  // Most important first, so that the cap drops the least important
  std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) {
    return sortKey(a.importance) > sortKey(b.importance);
  });
  const size_t cap = static_cast<size_t>(EngineConfig::MAX_CLUSTERED_LIGHTS);
  if (candidates.size() > cap) {
    if (!warnedLights) {
      warnedLights = true;
      LOG_W("[LightSystem] %zu point and spot lights reach the view; the %zu most important are used",
            candidates.size(), cap);
    }
    candidates.resize(cap);
  }

  // Shadows: the best of the shadowed lights among those used. A light that has a slot is favored (see the header).
  if (shadowsEnabled && maxCasters > 0) {
    std::vector<Candidate *> wanting;
    for (Candidate &candidate : candidates) {
      const Light &light = *candidate.light;
      if (!light.castShadows || light.shadowRange <= 0.0f)
        continue;
      if (!intersectsSphere(frustumPlanes, candidate.position, std::min(candidate.range, light.shadowRange))) {
        if (room > 0)
          away.push_back(candidate); // its light is in view, its shadow is not
        continue;
      }
      candidate.asks = true;
      wanting.push_back(&candidate);
    }
    auto score = [&](const Candidate *candidate) {
      const bool has =
          std::find(std::begin(m_slotOwners), std::end(m_slotOwners), candidate->entity) != std::end(m_slotOwners);
      return candidate->importance * (has ? 1.5f : 1.0f);
    };
    const auto better = [&](const Candidate *a, const Candidate *b) { return sortKey(score(a)) > sortKey(score(b)); };
    std::stable_sort(wanting.begin(), wanting.end(), better);
    if (static_cast<int>(wanting.size()) > maxCasters) {
      if (!warnedShadows) {
        warnedShadows = true;
        LOG_W(
            "[LightSystem] More than %d lights cast shadows; the most important ones at the time get them, the others "
            "light without",
            maxCasters);
      }
      wanting.resize(static_cast<size_t>(maxCasters));
    }
    const size_t inView = wanting.size();
    if (const size_t most = static_cast<size_t>(std::clamp(room, 0, maxCasters)); inView < most && !away.empty()) {
      for (Candidate &candidate : away)
        wanting.push_back(&candidate);
      const auto first = wanting.begin() + static_cast<std::ptrdiff_t>(inView);
      std::stable_sort(first, wanting.end(), better);
      wanting.resize(std::min(wanting.size(), most));
    }
    if (atOnce >= EngineConfig::MAX_POINT_SHADOWS) // a cut: those that were waiting for the view before it do not
      for (int slot = 0; slot < EngineConfig::MAX_POINT_SHADOWS; ++slot)
        if (m_came[slot] && m_joining[slot] > 0) {
          m_joining[slot] = 0;
          m_whole[slot] = false;
        }
    // Slots: a chosen light keeps its own; the others take the free ones
    for (int slot = 0; slot < maxCasters; ++slot) {
      const bool kept = std::any_of(wanting.begin(), wanting.end(), [&](const Candidate *candidate) {
        return candidate->entity == m_slotOwners[slot];
      });
      if (!kept)
        m_slotOwners[slot] = -1;
    }
    for (int slot = static_cast<int>(maxCasters); slot < EngineConfig::MAX_POINT_SHADOWS; ++slot)
      m_slotOwners[slot] = -1;
    for (size_t chosen = 0; chosen < wanting.size(); ++chosen) {
      Candidate *candidate = wanting[chosen];
      int slot = -1;
      for (int i = 0; i < maxCasters; ++i)
        if (m_slotOwners[i] == candidate->entity)
          slot = i;
      const bool outOfView = chosen >= inView;
      if (slot < 0) {
        for (int i = 0; i < maxCasters && slot < 0; ++i)
          if (m_slotOwners[i] == -1)
            slot = i;
        const bool seenWithout =
            std::find(m_unshadowed.begin(), m_unshadowed.end(), candidate->entity) != m_unshadowed.end();
        const bool wasAway = std::find(m_away.begin(), m_away.end(), candidate->entity) != m_away.end();
        m_came[slot] = !seenWithout;
        m_joining[slot] = seenWithout || (!outOfView && wasAway && atOnce-- <= 0) ? kJoiningLooks : 0;
        m_whole[slot] = false;
      } else if (!outOfView && m_joining[slot] == 0 && !m_whole[slot] && atOnce-- <= 0) {
        m_came[slot] = true; // it comes into view with its cube half made
        m_joining[slot] = kJoiningLooks;
      }
      if (outOfView || room <= 0) // out of view, or drawn at once
        m_joining[slot] = 0;
      m_slotOwners[slot] = candidate->entity;
      const bool joins = m_joining[slot] > 0;
      if (!joins && !outOfView)
        m_whole[slot] = true; // it is made whole in this frame
      candidate->slot = joins ? -1 : slot;
      m_pointShadows.push_back({candidate->entity, slot, candidate->position, candidate->light->shadowRange,
                                outOfView || joins, joins, joins && m_came[slot]});
    }
  } else {
    for (Entity &owner : m_slotOwners)
      owner = -1;
  }

  m_away.clear();
  for (const Candidate &candidate : away)
    m_away.push_back(candidate.entity);
  m_unshadowed.clear();
  if (room > 0)
    for (const Candidate &candidate : candidates)
      if (candidate.asks && candidate.slot < 0)
        m_unshadowed.push_back(candidate.entity);
  m_clustered.reserve(candidates.size());
  for (const Candidate &candidate : candidates) {
    m_clustered.push_back(pack(*candidate.light, candidate.position, candidate.direction, candidate.mask));
    m_clustered.back().radiance = radianceOf(candidate.light->color, candidate.light->intensity * candidate.brightness);
    m_clustered.back().shadowSlot = candidate.slot;
  }
}
