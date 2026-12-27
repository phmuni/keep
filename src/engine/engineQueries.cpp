// Engine: raycasts, picking and collision queries.

#include "engine/engine.h"

#include "components/camera.h"
#include "components/grassOnTerrain.h"
#include "components/hidden.h"
#include "components/terrain.h"
#include "components/transform.h"
#include "editor/editorUISystem.h"
#include "engine/loadingScreen.h"
#include "engine/menu.h"
#include "engine/pauseMenu.h"
#include "engine/playerSettings.h"
#include "systems/animation/animationSystem.h"
#include "systems/app/cameraSystem.h"
#include "systems/app/windowSystem.h"
#include "systems/physics/collisionSystem.h"
#include "systems/physics/modelQueries.h"
#include "systems/render/resourceSystem.h"
#include "systems/scene/saveData.h"
#include "systems/scene/transformSystem.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

std::optional<Engine::Ray> Engine::screenRay(glm::vec2 windowPosition) {
  auto &cameraSystem = m_systemManager.getSystem<CameraSystem>();
  const Camera *camera = cameraSystem.viewCamera();
  // The picture the game is drawn in: the editor's Game panel when it is open, else the window
  float width = 0.0f, height = 0.0f;
  const auto &editorUI = m_systemManager.getSystem<EditorUISystem>();
  const glm::vec4 view = editorUI.gameViewRect();
  if (editorUI.gameViewPixels().active && view.z > 0.0f && view.w > 0.0f) {
    width = view.z;
    height = view.w;
  } else {
    int windowWidth = 0, windowHeight = 0;
    SDL_GetWindowSize(m_systemManager.getSystem<WindowSystem>().getWindow(), &windowWidth, &windowHeight);
    width = static_cast<float>(windowWidth);
    height = static_cast<float>(windowHeight);
  }
  if (!camera || width <= 0.0f || height <= 0.0f)
    return std::nullopt;

  // View to normalized device coordinates (y up), then back through the camera onto the near and far planes
  const glm::vec2 ndc(windowPosition.x / width * 2.0f - 1.0f, 1.0f - windowPosition.y / height * 2.0f);
  const glm::mat4 inverse =
      glm::inverse(cameraSystem.getProjectionMatrix(*camera) * cameraSystem.getViewMatrix(*camera));
  glm::vec4 nearPoint = inverse * glm::vec4(ndc, 0.0f, 1.0f);
  glm::vec4 farPoint = inverse * glm::vec4(ndc, 1.0f, 1.0f);
  nearPoint /= nearPoint.w;
  farPoint /= farPoint.w;
  return Ray{glm::vec3(nearPoint), glm::normalize(glm::vec3(farPoint - nearPoint))};
}

std::optional<float> Engine::terrainHeight(float x, float z) {
  std::optional<float> highest;
  m_componentManager.forEachComponent<Terrain>([&](Entity entity, Terrain &ground) {
    if (const Transform *transform = tryGet<Transform>(entity); transform && !has<Hidden>(entity))
      if (const auto height = terrain::heightAt(ground, transform->position, x, z);
          height && (!highest || *height > *highest))
        highest = height;
  });
  return highest;
}

int Engine::terrainLayer(float x, float z) {
  int layer = 0;
  float highest = -std::numeric_limits<float>::max();
  m_componentManager.forEachComponent<Terrain>([&](Entity entity, Terrain &ground) {
    const Transform *transform = tryGet<Transform>(entity);
    if (!transform || has<Hidden>(entity))
      return;
    if (const auto height = terrain::heightAt(ground, transform->position, x, z); height && *height > highest) {
      highest = *height;
      layer = terrain::layerAt(ground, transform->position, x, z) + 1;
    }
  });
  return layer;
}

bool Engine::changeTerrainHoles(const glm::vec3 &place, float radius, bool hole) {
  if (!(radius > 0.0f) || !std::isfinite(radius + place.x + place.y + place.z))
    return false;
  // The ground at the place, the nearest one of several; and, where the circle goes past its sides, what goes on there
  struct Ground {
    Terrain *terrain;
    glm::vec3 origin;
    float height; // at the place, or where it is nearest to it
    bool under;
  };
  std::vector<Ground> grounds;
  std::optional<float> level;
  m_componentManager.forEachComponent<Terrain>([&](Entity entity, Terrain &terrain) {
    const Transform *transform = tryGet<Transform>(entity);
    if (!transform || !terrain.data || !(terrain.size > 0.0f) || has<Hidden>(entity))
      return;
    const glm::vec3 &origin = transform->position;
    const float half = terrain.size * 0.5f * (1.0f - 1e-5f);
    const glm::vec2 near(glm::clamp(place.x, origin.x - half, origin.x + half),
                         glm::clamp(place.z, origin.z - half, origin.z + half));
    const auto height = terrain::filledHeightAt(terrain, origin, near.x, near.y);
    if (!height || !(glm::distance(near, glm::vec2(place.x, place.z)) <= radius))
      return;
    const bool under = terrain::filledHeightAt(terrain, origin, place.x, place.z).has_value();
    grounds.push_back({&terrain, origin, *height, under});
    if (under && (!level || std::abs(*height - place.y) < std::abs(*level - place.y)))
      level = height;
  });

  bool changed = false;
  for (const Ground &ground : grounds) {
    const float apart = std::abs(ground.height - level.value_or(place.y));
    if (apart > (ground.under ? 0.05f : radius * 2.0f)) // of those at the place, two on their seam are both
      continue;
    const float spacing = ground.terrain->spacing(),
                felt = radius + 2.0f * spacing; // the triangles past the circle too
    const glm::vec2 center =
        (glm::vec2(place.x - ground.origin.x, place.z - ground.origin.z) + ground.terrain->size * 0.5f) / spacing;
    if (!ground.terrain->data->canDig(center, radius / spacing, hole))
      continue; // the grass is left alone, and what Stop goes back to is not copied
    changeGroundUnderGrass(m_componentManager, *ground.terrain, ground.origin, place, felt,
                           [&] { ground.terrain->edit().dig(center, radius / spacing, hole); });
    changed = true;
    const glm::vec3 around(felt, ground.terrain->height, felt), middle(place.x, ground.origin.y, place.z);
    navigationSystem().queueRebuild(middle - around, middle + around);
  }
  return changed;
}

bool Engine::digTerrain(const glm::vec3 &place, float radius) { return changeTerrainHoles(place, radius, true); }

bool Engine::fillTerrain(const glm::vec3 &place, float radius) { return changeTerrainHoles(place, radius, false); }

std::optional<RayHit> Engine::pickModel(glm::vec2 windowPosition) {
  if (auto ray = screenRay(windowPosition))
    return physics().raycastModels(ray->origin, ray->direction);
  return std::nullopt;
}

const std::vector<CollisionEvent> &Engine::findCollisions() {
  return m_systemManager.getSystem<CollisionSystem>().findCollisions(m_componentManager);
}
