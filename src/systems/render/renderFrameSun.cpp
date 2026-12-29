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
// While the sun turns no faster than this in a frame (radians), a cascade at a time is drawn again as it is lit now, in
// the layer to spare and over some frames, and takes its place when it is done: the shadows follow a little behind,
// at an even cost. Faster than that they would be seen to jump, and all of them follow each frame.
constexpr float kFastTurn = 0.0003f;
// The triangles drawn a frame (RenderSystem::setSunTurnTriangles) are more the faster it turns, for each to be about as
// little behind. At this and below they are the least.
constexpr float kSlowTurn = 0.00007f;
// One is behind once the shadow of what is this high (in the world) is off by this many of its texels; past this many
// radians it follows at once
constexpr float kTurnedHeight = 8.0f, kTurnedTexels = 0.5f, kMostTurned = 0.02f;
constexpr int kFastFrames = 30; // it is taken to be fast for this long after it was
// While the camera zooms a cascade stays as it was drawn as long as it covers what is seen. Once its texels are this
// many times as large as they would be it is drawn anew, over some frames; one that no longer covers it is drawn for
// this much more, as the zoom goes on.
constexpr float kZoomed = 1.15f;
constexpr float kZoomPace = 1.8f; // times the triangles a frame of a sun that turns slowly
constexpr int kWideTiles = 8;     // of m_sunWide's drawn in a frame, at most
constexpr int kWideTurn = 3;      // frames: they have their turn at least this often, whatever else is being drawn
constexpr float kCut = 2.0f;      // the camera moved farther than this in a frame: a cut
constexpr int kZoomEnds = 6;      // frames without a change: then all are drawn as they should be
constexpr float kBias = 0.0005f;  // of what a cascade covers along the light
constexpr float kDrifted = 0.15f; // of a map's depth: then it is made again around the camera, before it has to be

// What can cast into a map that `matrix` draws: also what is before its near end, toward the sun, where the GPU draws
// it at that end
Frustum castersOf(const glm::mat4 &matrix) {
  Frustum casting(matrix);
  if (gpu::limits().depthClamp)
    casting.planes[4] = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
  return casting;
}

Shader makeShadowTilesShader() {
  Shader shader("fullscreen.vert", "shadowTiles.frag");
  gpu::PipelineDesc desc;
  desc.depth = kSunShadowFormat;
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

  // Along light that goes toward `light`; `reach`: how far around `from` it has depth for
  // Whether a map has room for it
  bool place(const glm::vec3 &light, const glm::vec3 &from, float reach) {
    grid = ShadowGrid::along(light, radius);
    grid.placeDepth(from, reach, map->grid);
    glm::vec2 low(std::numeric_limits<float>::max()), high(-std::numeric_limits<float>::max());
    for (const glm::vec3 &corner : corners) {
      low = glm::min(low, grid.at(corner));
      high = glm::max(high, grid.at(corner));
    }
    const float around = margin / grid.tile;
    needed = {glm::ivec2(glm::floor(low - around)), glm::ivec2(glm::floor(high + around)) + 1};
    const glm::ivec2 all = needed.size();
    needed.to = glm::min(needed.to, needed.from + ShadowGrid::kStored);
    return std::max(all.x, all.y) <= ShadowGrid::kStored;
  }
  void cover(float around, float mapSize) {
    radius = around;
    texel = 2.0f * radius / mapSize;
    // What the shaders read around a place (off the surface and to the sides), and the bit between the camera and its
    // near plane
    margin = texel * 8.0f + EngineConfig::CAMERA_NEAR;
  }

  // All a map can hold around what it needs: what a model whose shader takes it elsewhere is left out by
  Frustum whole() const {
    const glm::ivec2 from = needed.from - (glm::ivec2(ShadowGrid::kStored) - needed.size()) / 2;
    return castersOf(grid.matrix(from, glm::vec2(ShadowGrid::kStored)));
  }
};

// What each tile it needs has to show
TileRect RenderSystem::Frame::wantSunTiles(SunCascade &cascade) {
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
  return area;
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
  renderer.beginSunShadow(cascade.map->layer, false, true);
  const Frustum whole = cascade.whole();
  for (const TileRect &rect : rects) {
    ShadowTiles::forEachPart(rect, [&](const TileRect &part, const glm::ivec2 &page, const glm::ivec2 &place) {
      onlyTiles(part, place, tileSize);
      gpu::setDepth(gpu::Compare::Always, true);
      drawFullscreen(system.m_shadowTilesShader, shaders::ShadowTilesPush());
      gpu::setDepth(gpu::Compare::LessEqual, true);
      drawCasters(
          cascade.grid.matrix(page, glm::vec2(ShadowGrid::kStored)),
          castersOf(cascade.grid.matrix(part.from, part.size())), eye,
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
  Frustum casting = castersOf(cascade.grid.matrix(cascade.needed.from, cascade.needed.size()));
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
  push.layer = cascade.map->layer;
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
                               Frustum seen = castersOf(cascade.grid.matrix(part.from, part.size()));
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
  Frustum casting = castersOf(cascade.grid.matrix(from, cascade.needed.size()));
  casting.keepCastersInto(cascade.corners, cascade.grid.light, cascade.margin);
  const Frustum whole = cascade.whole();
  renderer.beginSunShadow(other ? cascade.index : cascade.map->layer, other, false);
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

// Whether each cascade is lit as the sun is now, or stays as it was drawn (`light`: where the sun's goes)
void RenderSystem::Frame::followSun(const glm::vec3 &light, const SunCascade *wide,
                                    bool (&follows)[EngineConfig::SHADOW_CASCADES]) {
  std::fill(std::begin(follows), std::end(follows), true);
  if (capture)
    return;
  SunTurn &turn = system.m_sunTurn;
  SunWide &aside = system.m_sunWide;
  const float step = glm::length(light - turn.light);
  // (a single step is not a speed: a game may move its sun once in a while)
  turn.fast = std::min(step, turn.step) > kFastTurn ? kFastFrames : std::max(turn.fast - 1, 0);
  turn.light = light;
  turn.step = step;
  if (!system.m_lazyShadows || turn.fast > 0) {
    turn.cascade = -1;
    aside.end();
    return;
  }

  // It is of no use any more: the camera zoomed out again
  if (turn.cascade >= 0) {
    const SunFit &fit = system.m_sunFits[turn.cascade];
    if (turn.wide ? !wide : turn.radius < std::min(fit.now, fit.drawn))
      turn.cascade = -1;
  }
  // The one that was being drawn is done: it changes places with the one that was seen
  if (turn.cascade >= 0 && turn.done) {
    const auto index = static_cast<size_t>(turn.cascade);
    SunShadowMap &map = system.m_sunShadowMaps[index];
    SunFit &fit = system.m_sunFits[index];
    if (turn.wide) {
      if (wide && turn.radius == wide[index].radius) {
        std::swap(aside.maps[index], turn.map);
        aside.maps[index].forgetShown();
        aside.radius[index] = turn.radius;
      }
    } else if (map.grid.tile > 0.0f && turn.radius >= std::min(fit.now, fit.drawn) &&
               turn.radius <= std::max(fit.now, fit.drawn)) { // else it covers too little by now, or is too coarse
      std::swap(map, turn.map);
      map.forgetShown();
      // The one of the wide view the camera zoomed in from is put aside
      if (wide && fit.drawn == wide[index].radius && turn.radius < fit.drawn && aside.maps[index].grid.tile <= 0.0f) {
        std::swap(aside.maps[index], turn.map);
        aside.radius[index] = fit.drawn;
      }
      fit.drawn = turn.radius;
    }
    turn.cascade = -1;
  }

  float furthest = 0.0f, oldest = 0.0f;
  int next = -1;
  bool zoomed = false, forWide = false;
  for (int i = 0; i < EngineConfig::SHADOW_CASCADES; ++i) {
    const ShadowGrid &grid = system.m_sunShadowMaps[i].grid;
    const float angle = glm::length(grid.light - light);
    follows[i] = grid.tile <= 0.0f || angle > kMostTurned;
    if (follows[i]) {
      if (turn.cascade == i && !turn.wide)
        turn.cascade = -1;
      continue;
    }
    oldest = std::max(oldest, angle);
    const float texel = grid.tile * ShadowGrid::kAcross / static_cast<float>(sunShadowSize(renderer.shadowQuality()));
    if (angle * kTurnedHeight > kTurnedTexels * texel && angle > furthest) { // the one drawn the longest ago
      furthest = angle;
      next = i;
      zoomed = false;
    }
    const SunFit &fit = system.m_sunFits[i];
    if (fit.drawn != fit.now && (fit.still >= kZoomEnds || fit.drawn > fit.now * kZoomed) && furthest < kMostTurned) {
      furthest = kMostTurned; // before what the sun's turn asks for
      next = i;
      zoomed = true;
    }
  }
  // The camera went far along the light (see ShadowGrid::placeDepth): before what the sun's turn asks for, which can go
  // on for ever
  float drifted = kDrifted;
  for (int i = 0; !zoomed && i < EngineConfig::SHADOW_CASCADES; ++i) {
    const float drift = follows[i] ? 0.0f : system.m_sunShadowMaps[i].grid.drift(eye);
    if (drift > drifted) {
      drifted = drift;
      furthest = kMostTurned;
      next = i;
    }
  }
  // Those of the wide view, after the ones that are seen, and not when one of these is about to be drawn at once
  for (int i = 0; wide && oldest < kMostTurned * 0.5f && i < EngineConfig::SHADOW_CASCADES; ++i) {
    const auto index = static_cast<size_t>(i);
    const ShadowGrid &grid = aside.maps[index].grid;
    const float angle = glm::length(grid.light - light);
    if (grid.tile > 0.0f && (angle > kMostTurned || aside.radius[index] != wide[i].radius))
      aside.drop(index);
    // (one that is still seen, for the zoomed in one is not done, will be put aside)
    const bool missing = grid.tile <= 0.0f && system.m_sunFits[i].drawn != wide[i].radius;
    if (missing ? next < 0
                : grid.tile > 0.0f && angle * kTurnedHeight > kTurnedTexels * wide[i].texel && angle > furthest) {
      furthest = missing ? kMostTurned : angle;
      next = i;
      zoomed = missing;
      forWide = true;
    }
  }
  if (turn.cascade < 0 && next >= 0) {
    turn.cascade = next;
    turn.done = false;
    turn.zoomed = zoomed;
    turn.wide = forWide;
    const SunFit &fit = system.m_sunFits[next];
    turn.radius = forWide                            ? wide[next].radius
                  : zoomed || fit.still >= kZoomEnds ? fit.now
                                                     : std::max(fit.drawn, fit.now);
    turn.map.forget();
    turn.map.grid = ShadowGrid();
    turn.map.grid.light = light;
  }
}

// Some more of the cascade that is being drawn as the sun is now, for the frames to come: each of its casters once, a
// few a frame. `seen`: the same cascade, as it is seen in this frame. What changes meanwhile is told by the tiles, once
// it is the one that is seen.
void RenderSystem::Frame::drawTurnedCasters(const SunCascade &seen, float reach) {
  SunTurn &turn = system.m_sunTurn;
  SunCascade cascade = seen;
  cascade.map = &turn.map;
  cascade.cover(turn.radius, static_cast<float>(sunShadowSize(renderer.shadowQuality())));
  const bool begins = turn.map.grid.tile <= 0.0f;
  if (begins) {
    cascade.place(turn.map.grid.light, eye, reach);
    turn.map.grid = cascade.grid;
    turn.map.needed = cascade.needed;
    turn.area = wantSunTiles(cascade);
    turn.map.tiles.drawn(turn.area);
    turn.waiting.clear();
    for (const ShadowCaster &caster : casters) {
      if (caster.moving)
        continue;
      const TileRect covered = caster.loose ? turn.area : cascade.grid.around(caster.center, caster.radius);
      if (!covered.and_(turn.area).empty())
        turn.waiting[caster.hash] = {covered.and_(turn.area), shadowLevel(caster, cascade.texel)};
    }
  } else {
    cascade.grid = turn.map.grid;
    cascade.needed = turn.map.needed;
  }

  // Only those the tiles were told of, as they were told: one that came later could go before the tiles know of it, and
  // leave its shadow
  const Frustum whole = cascade.whole();
  const float most =
      static_cast<float>(system.m_sunTurnTriangles) *
      std::max((std::max(turn.zoomed ? kSlowTurn * kZoomPace : 0.0f, std::min(turn.step, kFastTurn))) / kSlowTurn,
               1.0f);
  int triangles = 0;
  bool any = false;
  turn.done = true;
  for (ShadowCaster &caster : casters) {
    caster.picked = -1;
    const auto waiting = caster.moving ? turn.waiting.end() : turn.waiting.find(caster.hash);
    if (waiting == turn.waiting.end())
      continue;
    if (static_cast<float>(triangles) >= most) {
      turn.done = false;
      break;
    }
    any = true;
    caster.picked = waiting->second.level;
    triangles += static_cast<int>(caster.placed->mesh->lodTriangles(caster.picked));
    turn.waiting.erase(waiting);
  }
  if (turn.done) // those that are gone, or move: the tiles were told of them, and do not show them
    for (const auto &[hash, caster] : turn.waiting)
      turn.map.tiles.forget(caster.covered);
  if (!begins && !any)
    return;

  const int tileSize = sunShadowMapSize(renderer.shadowQuality()) / ShadowGrid::kStored;
  renderer.beginSunShadow(turn.map.layer, false, !begins);
  gpu::setDepth(gpu::Compare::LessEqual, true);
  ShadowTiles::forEachPart(turn.area, [&](const TileRect &part, const glm::ivec2 &page, const glm::ivec2 &place) {
    onlyTiles(part, place, tileSize);
    drawCasters(
        cascade.grid.matrix(page, glm::vec2(ShadowGrid::kStored)),
        castersOf(cascade.grid.matrix(part.from, part.size())), eye,
        [&](const ShadowCaster &) { return cascade.texel; }, begins ? Casting::PickedAndGround : Casting::Picked,
        &whole);
  });
  gpu::endPass();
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
  const glm::vec3 lightDir = glm::normalize(sunDirection);
  float ends[cascades];
  // The cascades of a view, and as far as each has to go for it
  const auto cut = [&](float fov, auto &maps, SunCascade(&each)[cascades]) {
    const float tanY = std::tan(glm::radians(fov) * 0.5f);
    const float tanX = tanY * aspect;
    float sliceNear = nearPlane;
    float mapNear = nearPlane; // the map also covers the end of the slice before, which blends into it
    for (int i = 0; i < cascades; ++i) {
      SunCascade &cascade = each[i];
      cascade.index = i;
      cascade.map = &maps[static_cast<size_t>(i)];
      // Split between even and logarithmic spacing: logarithmic keeps the texel size proportional to distance
      const float t = static_cast<float>(i + 1) / cascades;
      const float even = nearPlane + (farPlane - nearPlane) * t;
      const float logarithmic = nearPlane * std::pow(farPlane / nearPlane, t);
      const float sliceFar = glm::mix(even, logarithmic, EngineConfig::SHADOW_CASCADE_SPLIT);

      // The slice's corners, and a sphere around them. A sphere keeps the map the same size however the camera turns,
      // so shadow edges do not swim; measured from the camera and rounded, it does not change by tiny amounts either,
      // which would be another grid.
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
      cascade.cover(std::max(std::ceil(radius * 16.0f) / 16.0f, kLeastRadius), mapSize);
      ends[i] = sliceFar;
      mapNear = glm::mix(sliceFar, sliceNear, EngineConfig::SHADOW_CASCADE_BLEND);
      sliceNear = sliceFar;
    }
  };
  SunCascade each[cascades], wide[cascades];
  cut(camera.fov, system.m_sunShadowMaps, each);

  bool goesOn[cascades] = {}; // the zoom does
  for (int i = 0; i < cascades && !capture; ++i) {
    SunFit &fit = system.m_sunFits[i];
    const bool changes = fit.now != each[i].radius;
    goesOn[i] = changes && fit.still < kZoomEnds;
    fit.still = changes ? 0 : std::min(fit.still + 1, kZoomEnds);
    fit.now = each[i].radius;
  }
  // The wider view, once the camera zoomed in by more than a little from one that lasted
  SunWide &aside = system.m_sunWide;
  if (!capture) {
    if (glm::length(eye - aside.eye) > kCut) { // another place, or scene: no zoom
      aside.end();
      aside.settled = camera.fov;
    }
    aside.eye = eye;
    if (camera.fov < aside.settled)
      aside.fov = std::max(aside.fov, aside.settled);
    if (system.m_sunFits[0].still >= kZoomEnds)
      aside.settled = camera.fov;
  }
  bool widens = !capture && system.m_lazyShadows && aside.fov > camera.fov;
  if (widens) {
    cut(aside.fov, aside.maps, wide);
    widens = false;
    for (int i = 0; i < cascades; ++i)
      widens = widens || wide[i].radius > each[i].radius * kZoomed;
    const bool kept = sunShadow.maps == renderer.sunShadows();
    widens = widens && renderer.reserveWideSunShadows();
    if (kept)
      sunShadow.maps = renderer.sunShadows(); // they may have been made again
  }
  bool follows[cascades];
  followSun(lightDir, widens ? wide : nullptr, follows);
  // Casters count from this far toward the sun, at least
  const float reach = EngineConfig::SHADOW_CASTER_REACH * std::max(farPlane / EngineConfig::SHADOW_DISTANCE, 1.0f);
  for (int i = 0; i < cascades; ++i) {
    SunCascade &cascade = each[i];
    SunFit exact{cascade.radius, cascade.radius}, &fit = capture ? exact : system.m_sunFits[i];
    if (follows[i] || fit.drawn <= 0.0f)
      fit.drawn = fit.now;
    cascade.cover(fit.drawn, mapSize);
    const auto place = [&] {
      return cascade.place(follows[i] ? lightDir : cascade.map->grid.light, eye, farPlane + reach);
    };
    if (!place() && fit.drawn != fit.now) {
      // That of the wide view, where the camera goes back to it; else one anew
      SunShadowMap &wider = aside.maps[static_cast<size_t>(i)];
      const float before = fit.drawn;
      bool covers = false;
      if (wider.grid.tile > 0.0f && glm::length(wider.grid.light - lightDir) <= kMostTurned) {
        std::swap(*cascade.map, wider);
        cascade.map->forgetShown();
        fit.drawn = aside.radius[i];
        cascade.cover(fit.drawn, mapSize);
        covers = place();
        if (covers)
          aside.drop(static_cast<size_t>(i));
        else
          std::swap(*cascade.map, wider);
      }
      if (!covers) {
        fit.drawn = goesOn[i] && fit.now > before ? fit.now * kZoomed : fit.now;
        cascade.cover(fit.drawn, mapSize);
        place();
      }
    }

    // By tiles while enough of what was seen the last frame still is, or enough of them were drawn before: the camera
    // zoomed out again
    cascade.kept = !capture && cascade.grid == cascade.map->grid &&
                   (cascade.needed.and_(cascade.map->needed).count() * 2 >= cascade.needed.count() ||
                    cascade.map->tiles.shown(cascade.needed) * 2 >= cascade.needed.count());
    if (!(cascade.grid == cascade.map->grid))
      cascade.map->forget();
    cascade.map->grid = capture ? ShadowGrid() : cascade.grid;
    cascade.map->needed = cascade.needed;

    shaders::CascadeData &shadow = sunShadow.cascades[i];
    shadow.layer = sunShadow.maps == renderer.sunShadows() ? cascade.map->layer : i;
    shadow.end = ends[i];
    shadow.texel = cascade.texel;
    shadow.bias = kBias * (2.0f * cascade.radius + reach) / cascade.grid.depth;
    // A whole one lies at the texture's beginning, by tiles each has its place in it
    glm::ivec2 from = cascade.needed.from;
    if (cascade.kept)
      ShadowTiles::forEachPart({from, from + 1},
                               [&](const TileRect &, const glm::ivec2 &page, const glm::ivec2 &) { from = page; });
    shadow.matrix = cascade.grid.matrix(from, glm::vec2(ShadowGrid::kStored));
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
  if (const int turned = system.m_sunTurn.cascade; !capture && turned >= 0) {
    drawTurnedCasters((system.m_sunTurn.wide ? wide : each)[turned],
                      farPlane +
                          EngineConfig::SHADOW_CASTER_REACH * std::max(farPlane / EngineConfig::SHADOW_DISTANCE, 1.0f));
    each[turned].updated = true;
    tilesDrawn += kPatientTiles; // what can wait does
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
  // And of the wide view, of one cascade each frame
  if (widens && (tilesDrawn < kPatientTiles || system.m_motionFrame % kWideTurn == 0)) {
    const int i = aside.turn = (aside.turn + 1) % cascades;
    SunCascade &cascade = wide[i];
    if (cascade.map->grid.tile > 0.0f) {
      cascade.place(cascade.map->grid.light, eye, farPlane + reach);
      if (!(cascade.grid == cascade.map->grid))
        cascade.map->forget();
      cascade.map->grid = cascade.grid;
      cascade.map->needed = cascade.needed;
      wantSunTiles(cascade);
      if (const TileRect rect = cascade.map->tiles.patient(cascade.needed, kWideTiles); !rect.empty())
        drawSunTiles(cascade, {rect});
    }
  } else if (!capture && aside.fov > 0.0f && aside.fov <= camera.fov) {
    aside.end(); // it is back
  }
  for (SunCascade &cascade : each) {
    if (cascade.kept && sunShadow.maps == renderer.movingSunShadows())
      drawMovingShadows(cascade);
    system.m_sunShadowUpdates += cascade.updated ? 1 : 0;
  }
}
