// The sun's shadow: cascades of maps that are kept from frame to frame, tile by tile (shadowTiles.h). As the camera
// moves only what comes into view is drawn; what moves is drawn each frame over a copy of the tiles it is in. See
// renderFrame.h.

#include "components/light.h"
#include "components/lightPlacement.h"
#include "rendering/fullscreen.h"
#include "systems/render/renderFrame.h"
#include "systems/render/stateHash.h"
#include <algorithm>
#include <cmath>
#include <limits>

static_assert(sunShadowMapSize(ShadowQuality::Medium) * ShadowGrid::kAcross ==
              sunShadowSize(ShadowQuality::Medium) * ShadowGrid::kStored);

namespace {
// How many tiles that can wait are drawn in a frame, in one of the cascades
constexpr int kPatientTiles = 4;
// How far the eye goes, in the world, before the ground's levels of detail in the kept maps are worth another look
constexpr float kGroundStep = 2.0f;
// So that the margin around what is seen, which is no smaller for a small cascade, fits in the tiles there are to spare
constexpr float kLeastRadius = 2.0f;
constexpr float kBias = 0.0005f; // of what a cascade covers along the light

Shader makeShadowTilesShader() {
  Shader shader("fullscreen.vert", "shadowTiles.frag");
  gpu::PipelineDesc desc;
  desc.depth = gpu::Format::Depth;
  shader.prepare(desc);
  return shader;
}
} // namespace

// A cascade in the making
struct RenderSystem::Frame::SunCascade {
  int index = 0;
  SunShadowMap *map = nullptr;
  glm::vec3 corners[8]; // of what the camera sees of it
  float radius = 0.0f, margin = 0.0f;
  float texel = 0.0f;
  ShadowGrid grid;
  TileRect needed;
  bool kept = false;    // drawn by tiles; else whole
  bool updated = false; // something was drawn

  // All a map can hold around what it needs: what a model whose shader takes it elsewhere is left out by
  Frustum whole() const {
    const glm::ivec2 from = needed.from - (glm::ivec2(ShadowGrid::kStored) - needed.size()) / 2;
    return Frustum(grid.matrix(from, glm::vec2(ShadowGrid::kStored)));
  }
};

// What each tile it needs has to show
void RenderSystem::Frame::wantSunTiles(SunCascade &cascade) {
  // A tile more on each side, where there is room, for what comes next to be ready when it does
  TileRect area = cascade.needed;
  if (system.m_lazyShadows)
    for (int axis = 0; axis < 2; ++axis) {
      if (area.size()[axis] < ShadowGrid::kStored)
        ++area.to[axis];
      if (area.size()[axis] < ShadowGrid::kStored)
        --area.from[axis];
    }
  ShadowTiles::Content ground;
  if (!system.m_terrains.empty()) { // as detailed as it is from the camera
    ground.shapes = system.m_terrains.shadowHash(componentManager, eye, std::numeric_limits<float>::infinity());
    const glm::vec3 about = system.m_lazyShadows ? glm::round(eye / kGroundStep) : eye;
    ground.levels = hashValue(about, hashValue(system.terrainDetail(), kHashStart));
  }
  ShadowTiles &tiles = cascade.map->tiles;
  tiles.begin(area, ground);
  for (const ShadowCaster &caster : casters) {
    if (caster.moving)
      continue;
    const TileRect covered = caster.loose ? area : cascade.grid.around(caster.center, caster.radius);
    if (!covered.and_(area).empty())
      tiles.add(covered, {caster.hash | 1, hashValue(shadowLevel(caster, cascade.texel), caster.hash)});
  }
}

namespace {
// Makes the tiles of `part` the only ones drawn into, `place` being where in the texture they are
void onlyTiles(const TileRect &part, const glm::ivec2 &place, int tileSize) {
  const glm::ivec2 from = place * tileSize, size = part.size() * tileSize;
  gpu::setScissor(from.x, from.y, size.x, size.y);
}
} // namespace

// What stands still, in those tiles of the kept map
void RenderSystem::Frame::drawSunTiles(SunCascade &cascade, const std::vector<TileRect> &rects) {
  if (rects.empty())
    return;
  const int tileSize = sunShadowMapSize(renderer.shadowQuality()) / ShadowGrid::kStored;
  renderer.beginSunShadow(cascade.index, false, true);
  const Frustum whole = cascade.whole();
  for (const TileRect &rect : rects) {
    ShadowTiles::forEachPart(rect, [&](const TileRect &part, const glm::ivec2 &page, const glm::ivec2 &place) {
      onlyTiles(part, place, tileSize);
      gpu::setDepth(gpu::Compare::Always, true);
      drawFullscreen(system.m_shadowTilesShader, shaders::ShadowTilesPush());
      gpu::setDepth(gpu::Compare::LessEqual, true);
      drawCasters(
          cascade.grid.matrix(page, glm::vec2(ShadowGrid::kStored)),
          Frustum(cascade.grid.matrix(part.from, part.size())), eye,
          [&](const ShadowCaster &) { return cascade.texel; }, Casting::Still, &whole);
    });
    cascade.map->tiles.drawn(rect);
  }
  gpu::endPass();
  cascade.updated = true;
}

// The other map: the tiles that something moving is in, or was, or that were drawn again, are taken from the kept one,
// and then what moves goes over them
void RenderSystem::Frame::drawMovingShadows(SunCascade &cascade) {
  constexpr int kStored = ShadowGrid::kStored;
  SunShadowMap &map = *cascade.map;
  Frustum casting(cascade.grid.matrix(cascade.needed.from, cascade.needed.size()));
  casting.keepCastersInto(cascade.corners, cascade.grid.light, cascade.margin);
  const Frustum whole = cascade.whole();

  bool touched[kStored * kStored] = {};
  uint64_t sum = 0;
  bool any = false, restless = false;
  for (const ShadowCaster &caster : casters) {
    if (!caster.moving || !castsInto(caster.loose ? whole : casting, caster))
      continue;
    any = true;
    restless = restless || caster.restless;
    sum += hashValue(shadowLevel(caster, cascade.texel), caster.hash);
    const TileRect covered =
        caster.loose ? cascade.needed : cascade.grid.around(caster.center, caster.radius).and_(cascade.needed);
    for (int y = covered.from.y; y < covered.to.y; ++y)
      for (int x = covered.from.x; x < covered.to.x; ++x)
        touched[ShadowTiles::slotOf({x, y})] = true;
  }
  // (of the same ones seen from elsewhere, others are in what is needed)
  const uint64_t moving = any ? hashValue(cascade.needed, hashValue(sum, kHashStart)) | 1 : 0;
  const bool same = moving == map.moving && !restless;
  map.moving = moving;
  const auto outdated = [&](const glm::ivec2 &at) {
    const int slot = ShadowTiles::slotOf(at);
    return map.shown[slot] != map.tiles.version(at) || (!same && (touched[slot] || map.touched[slot]));
  };
  const std::vector<TileRect> rects = ShadowTiles::cover(cascade.needed, outdated);
  if (rects.empty())
    return;

  const int tileSize = sunShadowMapSize(renderer.shadowQuality()) / kStored;
  renderer.beginSunShadow(cascade.index, true, true);
  gpu::setDepth(gpu::Compare::Always, true);
  shaders::ShadowTilesPush push;
  push.kept = renderer.sunShadows();
  push.layer = cascade.index;
  for (const TileRect &rect : rects) {
    ShadowTiles::forEachPart(rect, [&](const TileRect &part, const glm::ivec2 &, const glm::ivec2 &place) {
      onlyTiles(part, place, tileSize);
      drawFullscreen(system.m_shadowTilesShader, push);
    });
    for (int y = rect.from.y; y < rect.to.y; ++y)
      for (int x = rect.from.x; x < rect.to.x; ++x) {
        const int slot = ShadowTiles::slotOf({x, y});
        map.shown[slot] = map.tiles.version({x, y});
        map.touched[slot] = touched[slot];
      }
  }
  gpu::setDepth(gpu::Compare::LessEqual, true);
  // Over all of them: where it is already, it is drawn at the same depth again
  if (any)
    ShadowTiles::forEachPart(cascade.needed,
                             [&](const TileRect &part, const glm::ivec2 &page, const glm::ivec2 &place) {
                               onlyTiles(part, place, tileSize);
                               Frustum seen(cascade.grid.matrix(part.from, part.size()));
                               seen.keepCastersInto(cascade.corners, cascade.grid.light, cascade.margin);
                               drawCasters(
                                   cascade.grid.matrix(page, glm::vec2(kStored)), seen, eye,
                                   [&](const ShadowCaster &) { return cascade.texel; }, Casting::Moving, &whole);
                             });
  gpu::endPass();
  cascade.updated = true;
}

// All that casts into what the camera sees of it, at once and for this frame only: for when nothing drawn before would
// be of use, as while the sun turns
void RenderSystem::Frame::drawWholeCascade(SunCascade &cascade) {
  const bool other = sunShadow.maps == renderer.movingSunShadows();
  const glm::ivec2 from = cascade.needed.from;
  Frustum casting(cascade.grid.matrix(from, cascade.needed.size()));
  casting.keepCastersInto(cascade.corners, cascade.grid.light, cascade.margin);
  const Frustum whole = cascade.whole();
  renderer.beginSunShadow(cascade.index, other, false);
  drawCasters(
      cascade.grid.matrix(from, glm::vec2(ShadowGrid::kStored)), casting, eye,
      [&](const ShadowCaster &) { return cascade.texel; }, Casting::All, &whole);
  gpu::endPass();
  cascade.updated = true;
  if (other)
    cascade.map->forgetShown();
  else
    cascade.map->tiles.forget();
}

// The first directional light's, in cascades fitted to the camera's view out to its shadowDistance
void RenderSystem::Frame::drawSunShadow(float aspect) {
  sunShadow = SunShadow();
  if (!capture)
    system.m_sunShadowUpdates = 0;
  const Light *sun = nullptr;
  glm::vec3 sunDirection(0.0f, -1.0f, 0.0f); // in the world: the light's direction turned by its entity
  if (const Entity sunEntity = lightSystem.shadowSun(componentManager, system.m_entityManager); sunEntity != -1) {
    sun = &componentManager.get<Light>(sunEntity);
    sunDirection = lightWorldDirection(*sun, componentManager.tryGet<Transform>(sunEntity));
  }
  // An area's sun casts the shadow only where the place has no sun at all: with suns none of which casts it, the area
  // turns the first one and there is no sun shadow, as the place asked
  const bool areaSun = !sun && !capture && areas.sunWeight > 0.0f && areas.sunShadows &&
                       !lightSystem.anySun(componentManager, system.m_entityManager);
  if (!sun && !areaSun)
    return;
  if (areaSun)
    sunDirection = system.areaSunDirection(areas.sunDirection);
  else if (!capture && areas.sunWeight > 0.0f)
    sunDirection = system.areaSunDirection(sunDirection); // the shadow falls where the lighting says it does
  sunShadow.active = true;
  if (!system.m_shadowTilesShader.isValid())
    system.m_shadowTilesShader = makeShadowTilesShader();

  gatherShadowCasters();
  sunShadow.maps = renderer.sunShadows();
  if (!capture) {
    tellWhatMoves();
    if (std::any_of(casters.begin(), casters.end(), [](const ShadowCaster &caster) { return caster.moving; })) {
      if (renderer.reserveMovingSunShadows())
        sunShadow.maps = renderer.movingSunShadows();
      else // without it they are drawn into the kept one, wherever they are each frame
        for (ShadowCaster &caster : casters)
          caster.moving = false;
    }
  }

  constexpr int cascades = EngineConfig::SHADOW_CASCADES;
  const float mapSize = static_cast<float>(sunShadowSize(renderer.shadowQuality()));
  const float nearPlane = EngineConfig::CAMERA_NEAR;
  const float farPlane =
      std::min(std::isfinite(camera.shadowDistance) ? std::clamp(camera.shadowDistance, 1.0f, 2000.0f)
                                                    : EngineConfig::SHADOW_DISTANCE,
               std::max(camera.viewDistance, 1.0f));
  const glm::mat4 cameraToWorld = glm::inverse(view);
  const float tanY = std::tan(glm::radians(camera.fov) * 0.5f);
  const float tanX = tanY * aspect;
  const glm::vec3 lightDir = glm::normalize(sunDirection);

  SunCascade each[cascades];
  float sliceNear = nearPlane;
  float mapNear = nearPlane; // the map also covers the end of the slice before, which blends into it
  for (int i = 0; i < cascades; ++i) {
    SunCascade &cascade = each[i];
    cascade.index = i;
    cascade.map = &system.m_sunShadowMaps[i];
    // Split between even and logarithmic spacing: logarithmic keeps the texel size proportional to distance
    const float t = static_cast<float>(i + 1) / cascades;
    const float even = nearPlane + (farPlane - nearPlane) * t;
    const float logarithmic = nearPlane * std::pow(farPlane / nearPlane, t);
    const float sliceFar = glm::mix(even, logarithmic, EngineConfig::SHADOW_CASCADE_SPLIT);

    // The slice's corners, and a sphere around them. A sphere keeps the map the same size however the camera turns, so
    // shadow edges do not swim; measured from the camera and rounded, it does not change by tiny amounts either, which
    // would be another grid.
    glm::vec3 local[8];
    glm::vec3 center(0.0f);
    for (int c = 0; c < 8; ++c) {
      const float depth = (c & 4) ? sliceFar : mapNear;
      local[c] = glm::vec3((c & 1 ? 1.0f : -1.0f) * depth * tanX, (c & 2 ? 1.0f : -1.0f) * depth * tanY, -depth);
      cascade.corners[c] = glm::vec3(cameraToWorld * glm::vec4(local[c], 1.0f));
      center += local[c] / 8.0f;
    }
    float radius = 0.0f;
    for (const glm::vec3 &corner : local)
      radius = std::max(radius, glm::length(corner - center));
    cascade.radius = std::max(std::ceil(radius * 16.0f) / 16.0f, kLeastRadius);
    cascade.texel = 2.0f * cascade.radius / mapSize;
    // What the shaders read around a place (off the surface and to the sides), and the bit between the camera and its
    // near plane
    cascade.margin = cascade.texel * 8.0f + nearPlane;

    // Casters count from this far toward the sun, at least
    const float reach = EngineConfig::SHADOW_CASTER_REACH * std::max(farPlane / EngineConfig::SHADOW_DISTANCE, 1.0f);
    cascade.grid = ShadowGrid::along(lightDir, cascade.radius);
    cascade.grid.placeDepth(eye, farPlane + reach, cascade.map->grid);

    glm::vec2 low(std::numeric_limits<float>::max()), high(-std::numeric_limits<float>::max());
    for (const glm::vec3 &corner : cascade.corners) {
      low = glm::min(low, cascade.grid.at(corner));
      high = glm::max(high, cascade.grid.at(corner));
    }
    const float margin = cascade.margin / cascade.grid.tile;
    cascade.needed = {glm::ivec2(glm::floor(low - margin)), glm::ivec2(glm::floor(high + margin)) + 1};
    cascade.needed.to = glm::min(cascade.needed.to, cascade.needed.from + ShadowGrid::kStored);

    // By tiles while enough of what was seen the last frame still is
    cascade.kept = !capture && cascade.grid == cascade.map->grid &&
                   cascade.needed.and_(cascade.map->needed).count() * 2 >= cascade.needed.count();
    if (!(cascade.grid == cascade.map->grid))
      cascade.map->forget();
    cascade.map->grid = capture ? ShadowGrid() : cascade.grid;
    cascade.map->needed = cascade.needed;

    shaders::CascadeData &shadow = sunShadow.cascades[i];
    shadow.end = sliceFar;
    shadow.texel = cascade.texel;
    shadow.bias = kBias * (2.0f * cascade.radius + reach) / cascade.grid.depth;
    // A whole one lies at the texture's beginning, by tiles each has its place in it
    glm::ivec2 from = cascade.needed.from;
    if (cascade.kept)
      ShadowTiles::forEachPart({from, from + 1},
                               [&](const TileRect &, const glm::ivec2 &page, const glm::ivec2 &) { from = page; });
    shadow.matrix = cascade.grid.matrix(from, glm::vec2(ShadowGrid::kStored));

    mapNear = glm::mix(sliceFar, sliceNear, EngineConfig::SHADOW_CASCADE_BLEND);
    sliceNear = sliceFar;
  }

  // What has to be right this frame
  int tilesDrawn = 0;
  for (SunCascade &cascade : each) {
    if (!cascade.kept) {
      drawWholeCascade(cascade);
      tilesDrawn += cascade.needed.count();
      continue;
    }
    wantSunTiles(cascade);
    const std::vector<TileRect> rects = cascade.map->tiles.outdated(cascade.needed, !system.m_lazyShadows);
    for (const TileRect &rect : rects)
      tilesDrawn += rect.count();
    drawSunTiles(cascade, rects);
  }
  // And, in a frame without much of that, some of what can wait: each cascade in its turn
  for (int i = 0; system.m_lazyShadows && !capture && tilesDrawn < kPatientTiles && i < cascades; ++i) {
    SunCascade &cascade = each[(system.m_patientCascade + i) % cascades];
    if (!cascade.kept)
      continue;
    const TileRect rect = cascade.map->tiles.patient(cascade.needed, kPatientTiles - tilesDrawn);
    if (rect.empty())
      continue;
    drawSunTiles(cascade, {rect});
    system.m_patientCascade = (cascade.index + 1) % cascades;
    break;
  }
  for (SunCascade &cascade : each) {
    if (cascade.kept && sunShadow.maps == renderer.movingSunShadows())
      drawMovingShadows(cascade);
    system.m_sunShadowUpdates += cascade.updated ? 1 : 0;
  }
}
