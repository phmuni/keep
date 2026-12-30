// The shadow maps of a frame: what casts into them, and the lamps' cubes. The sun's are in renderFrameSun.cpp. See
// renderFrame.h.

#include "components/light.h"
#include "components/lightPlacement.h"
#include "foundation/profiler.h"
#include "rendering/resources/material.h"
#include "systems/render/renderFrame.h"
#include "systems/render/stateHash.h"
#include <algorithm>
#include <cmath>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <limits>

namespace {
// How far a coarser level of detail may stray in a shadow map, in its texels: well inside the 1.5 (the sun's) and 2 (a
// lamp's) the shaders stay off a surface
constexpr float kShadowLevelTexels = 0.5f;
// For how many frames after it stopped a model still counts as moving
constexpr int kMovingFrames = 14;
// When the camera zooms out this much in one frame the lamps that come into view with it get their shadows this many a
// frame, for so many frames: all at once would be seen as a hitch
constexpr float kZoomsOut = 1.15f, kCut = 2.0f; // (moved farther than that it is a cut to another place)
constexpr int kLampsAtOnce = 1, kRushFrames = 20;
// Those that come into view as the camera turns have their cube made this many faces a frame, and go without a shadow
// until then: whole cubes, several in one frame, were seen as a hitch. A jump to another place or side has them at
// once.
constexpr int kFacesOfThoseThatCame = 6, kLookedAtOfThoseThatCame = 3;
constexpr float kTurnsAway = 0.5f; // the cosine between two frames' views from which it is one
} // namespace

// The shadow maps, and which lights reach the view
void RenderSystem::Frame::drawShadows() {
  system.m_terrains.update(componentManager);
  const int trianglesBefore = renderer.getStats().triangles;
  if (shadowsEnabled && !capture) { // a capture fits the cascades to each of its faces
    PROFILE_GPU("sun shadow");
    drawSunShadow(cameraSystem.viewAspect() > 0.0f ? cameraSystem.viewAspect() : camera.aspectRatio);
  }
  // The lights this view uses and the shadowed ones among them; a capture sees from everywhere (no frustum)
  {
    PROFILE_SCOPE("lights");
    lightSystem.setGammaCorrect(gammaCorrect);
    bool cut = false;
    if (!capture) {
      const bool out = system.m_lampFov > 0.0f && camera.fov > system.m_lampFov * kZoomsOut &&
                       glm::length(eye - system.m_lampEye) < kCut;
      system.m_lampsRush = out ? kRushFrames : std::max(system.m_lampsRush - 1, 0);
      const glm::vec3 front = glm::normalize(camera.front);
      cut = !shadowsEnabled || system.m_lampFov <= 0.0f || glm::length(eye - system.m_lampEye) >= kCut ||
            glm::dot(front, system.m_lampFront) < kTurnsAway;
      system.m_lampFov = shadowsEnabled ? camera.fov : 0.0f;
      system.m_lampEye = eye;
      system.m_lampFront = front;
    } else {
      system.m_lampFov = 0.0f; // it takes the slots of lamps the view shows, which has them back at once
    }
    int atOnce = static_cast<int>(EngineConfig::MAX_POINT_SHADOWS);
    if (system.m_lazyShadows && !capture && !cut)
      atOnce = system.m_lampsRush > 0 ? kLampsAtOnce : 0;
    lightSystem.collectLights(componentManager, shadowsEnabled, renderer.maxPointShadows(), eye,
                              capture ? nullptr : frustum.planes, system.m_entityManager,
                              system.m_lazyShadows && !capture ? renderer.pointShadowRoom() : 0, atOnce);
  }
  {
    PROFILE_GPU("point shadows");
    drawPointShadows(lightSystem.pointShadows());
  }
  if (!capture)
    system.m_shadowTriangles = renderer.getStats().triangles - trianglesBefore;
}

// Around a skinned model as it is posed: each place of it is somewhere between where the joints would take it, so
// inside the box around what every one of them makes of the whole model
void RenderSystem::Frame::boundPose(ShadowCaster &caster) const {
  const SceneModel &placed = *caster.placed;
  const MeshAnimation *animation = placed.mesh->getAnimation();
  const size_t count = animation ? animation->restJointMatrices.size() : 0;
  const std::vector<glm::mat3x4> &matrices = system.m_joints.matrices;
  if (count == 0 || static_cast<size_t>(caster.firstJoint) + count > matrices.size())
    return;
  const glm::vec4 center((placed.mesh->getBoundsMin() + placed.mesh->getBoundsMax()) * 0.5f, 1.0f);
  const glm::vec4 half((placed.mesh->getBoundsMax() - placed.mesh->getBoundsMin()) * 0.5f, 0.0f);
  glm::vec3 low(std::numeric_limits<float>::max()), high(-std::numeric_limits<float>::max());
  for (size_t i = 0; i < count; ++i) {
    const glm::mat3x4 &joint = matrices[static_cast<size_t>(caster.firstJoint) + i]; // its columns are the rows
    const glm::vec3 at(glm::dot(joint[0], center), glm::dot(joint[1], center), glm::dot(joint[2], center));
    const glm::vec3 reach(glm::dot(glm::abs(joint[0]), half), glm::dot(glm::abs(joint[1]), half),
                          glm::dot(glm::abs(joint[2]), half));
    low = glm::min(low, at - reach);
    high = glm::max(high, at + reach);
  }
  caster.center = glm::vec3(placed.matrix * glm::vec4((low + high) * 0.5f, 1.0f));
  caster.radius = glm::length(high - low) * 0.5f * placed.scale;
}

void RenderSystem::Frame::gatherShadowCasters() {
  if (castersGathered)
    return;
  castersGathered = true;
  casters.clear();
  for (const SceneModel &placed : system.m_models) {
    const Model &model = *placed.model;
    if (system.leftOut(model) || !model.castShadows)
      continue;
    ShadowCaster &caster = casters.emplace_back();
    caster.placed = &placed;
    caster.center = placed.center;
    caster.radius = placed.radius;
    caster.firstJoint = system.m_joints.of(placed.entity);
    if (caster.firstJoint >= 0)
      boundPose(caster);
    caster.inParts = model.hasHiddenParts();
    if (!resourceSystem.hasCustomShaders())
      continue;
    for (uint32_t material : model.materialHandles)
      if (const CustomShader *shader = resourceSystem.customShader(resourceSystem.getMaterial(material).getSurface())) {
        caster.inParts = true;
        caster.restless = caster.restless || shader->code.castsShadow;
      }
    caster.loose = caster.restless;
  }
}

// The level of detail a model goes into a shadow map at, `texel` being how much of the world one of the map's covers at
// the model. As it is drawn from the camera (an impostor: as its mesh would be), or coarser where the map could not
// show the difference. Never finer: what is drawn would then be shaded by a shape that is not its own.
int RenderSystem::Frame::shadowLevel(const ShadowCaster &caster, float texel) const {
  const Model &model = *caster.placed->model;
  const Mesh &mesh = *caster.placed->mesh;
  const int drawn = system.drawLevel(model, mesh);
  if (capture || !model.lod || system.m_lodBias <= 0.0f || caster.restless)
    return drawn;
  int level = mesh.lodCount() - 1;
  while (level > drawn && mesh.lodError(level) * caster.placed->scale > texel * kShadowLevelTexels)
    --level;
  return level;
}

// How much of the world a texel of a lamp's cube covers where a model comes closest to the lamp, by its box: the sphere
// around a house reaches the lamps in the street
float RenderSystem::Frame::lampTexel(const PointShadowCaster &lamp, const ShadowCaster &caster) const {
  const SceneModel &placed = *caster.placed;
  float distance = glm::length(caster.center - lamp.position) - caster.radius;
  if (!caster.loose && caster.firstJoint < 0 && std::abs(glm::determinant(glm::mat3(placed.matrix))) > 1e-12f) {
    const glm::vec3 from = glm::vec3(glm::inverse(placed.matrix) * glm::vec4(lamp.position, 1.0f));
    const glm::vec3 closest = glm::clamp(from, placed.mesh->getBoundsMin(), placed.mesh->getBoundsMax());
    distance = std::max(distance, glm::length(glm::mat3(placed.matrix) * (closest - from)));
  }
  return std::max(distance, 0.0f) * 2.0f / static_cast<float>(lampShadowSize(renderer.shadowQuality()));
}

// The parts of a model that cast a shadow, at a level
template <typename Fn>
void RenderSystem::Frame::forEachCastingRange(const ShadowCaster &caster, int level, Fn &&fn) const {
  const Mesh &mesh = *caster.placed->mesh;
  if (!caster.inParts) {
    const IndexRange range = mesh.lodRange(level);
    if (range.count > 0)
      fn(range.start, range.count, 0u, 0u);
    return;
  }
  // Parts with a shader of their own are drawn with it, so what it moves and cuts away shows in the shadow. One that
  // says `#pragma noshadow` casts none.
  forEachDrawRange(
      mesh, *caster.placed->model, level, false,
      [&](uint32_t material) {
        const CustomShader *shader = resourceSystem.customShader(resourceSystem.getMaterial(material).getSurface());
        return !shader || shader->code.castsShadow;
      },
      [&](uint32_t start, uint32_t count, uint32_t material) {
        const uint32_t surface = resourceSystem.getMaterial(material).getSurface();
        fn(start, count, surface, surface ? material : 0u); // the depth of the others is the same whatever theirs is
      });
}

// Everything the shadow of each depends on, but where it is seen from and its level
void RenderSystem::Frame::hashShadowCasters() {
  if (castersHashed)
    return;
  castersHashed = true;
  for (ShadowCaster &caster : casters) {
    const SceneModel &placed = *caster.placed;
    // What and where in one: they are added up, and two models that change places are not the same shadow
    uint64_t hash = hashValue(placed.matrix, kHashStart);
    if (caster.firstJoint >= 0) { // an animated pose changes the shadow without moving the model
      const MeshAnimation *animation = placed.mesh->getAnimation();
      const size_t count = animation ? animation->restJointMatrices.size() : 0;
      if (static_cast<size_t>(caster.firstJoint) + count <= system.m_joints.matrices.size())
        hash = hashBytes(system.m_joints.matrices.data() + caster.firstJoint, count * sizeof(glm::mat3x4), hash);
    }
    caster.place = hash;
    hash = hashValue(placed.mesh->revision(), hashValue(placed.model->meshHandle, hash));
    if (caster.inParts)
      forEachCastingRange(caster, 0, [&](uint32_t start, uint32_t count, uint32_t surface, uint32_t material) {
        const uint32_t key[] = {surface, material, start, count};
        hash = hashBytes(key, sizeof(key), hash);
        // A shader's clock, what it knows of the camera and its material's values change it too, which with a clock
        // running is every frame
        if (surface) {
          hash = hashValue(system.m_shaderTime, hash);
          hash = hashValue(eye, hash);
          for (const auto &[name, param] : resourceSystem.getMaterial(material).getShaderParams()) {
            hash = hashBytes(name.data(), name.size(), hash);
            hash = hashValue(shaderValueAsVec4(param.value), hash);
            hash = hashValue(param.texture, hash);
          }
        }
      });
    caster.hash = hash;
  }
}

// Whether each caster moves. One seen for the first time does not, nor one that is only replaced by another shape.
void RenderSystem::Frame::tellWhatMoves() {
  if (motionTold || capture)
    return;
  motionTold = true;
  hashShadowCasters();
  std::vector<CasterMotion> &motions = system.m_casterMotions;
  ++system.m_motionFrame;
  for (ShadowCaster &caster : casters) {
    const auto entity = static_cast<size_t>(std::max(caster.placed->entity, 0));
    if (entity >= motions.size())
      motions.resize(entity + 1);
    CasterMotion &motion = motions[entity];
    const bool known = motion.seen + 1 == system.m_motionFrame; // else it is new, or another with its number
    motion.seen = system.m_motionFrame;
    if (!known)
      motion.frames = 0;
    else if (motion.place != caster.place)
      motion.frames = kMovingFrames;
    else if (motion.frames > 0)
      --motion.frames;
    motion.place = caster.place;
    caster.moving = motion.frames > 0 || caster.restless;
  }
}

// What each face of a lamp's cube shows: where the lamp is, and all it sees that way within its range. What moves apart
// (`moving`). Added up, so the order does not matter.
void RenderSystem::Frame::lampSignatures(const PointShadowCaster &lamp, const Frustum (&faces)[6],
                                         LampShadowFace (&wanted)[6]) const {
  uint64_t sums[6] = {}, levels[6] = {};
  for (LampShadowFace &face : wanted)
    face = {};
  for (const ShadowCaster &caster : casters) {
    if (glm::length(caster.center - lamp.position) > caster.radius + lamp.range && !caster.loose)
      continue;
    uint64_t level = 0;
    for (int face = 0; face < 6; ++face) {
      if (!castsInto(faces[face], caster))
        continue;
      if (level == 0)
        level = hashValue(shadowLevel(caster, lampTexel(lamp, caster)), caster.hash) | 1;
      if (caster.moving) {
        wanted[face].moving += level;
        continue;
      }
      sums[face] += caster.hash | 1;
      levels[face] += level;
    }
  }
  const uint64_t all = hashValue(lamp.position, hashValue(lamp.range, kHashStart)) ^
                       system.m_terrains.shadowHash(componentManager, lamp.position, lamp.range);
  for (int face = 0; face < 6; ++face) {
    const uint64_t signature = hashValue(sums[face], all);
    wanted[face].signature = signature == 0 ? 1 : signature; // 0 means "nothing rendered yet"
    wanted[face].levels = levels[face];
  }
}

// Whether it is among those a shadow map is drawn with. One that can leave its sphere is only left out by the map's own
// edges, as far from what the camera sees as the map goes.
bool RenderSystem::Frame::castsInto(const Frustum &seen, const ShadowCaster &caster) {
  return seen.intersectsSphere(caster.center, caster.radius, caster.loose ? 6 : seen.count);
}

// Those inside `seen`, each as detailed as `texelAt` its place the map shows, and with what is still the ground (as
// detailed as it is for `from`), in the open pass of a shadow map. `whole`: all the map goes over, where `seen` is a
// part
void RenderSystem::Frame::drawCasters(const glm::mat4 &viewProjection, const Frustum &seen, const glm::vec3 &from,
                                      const std::function<float(const ShadowCaster &)> &texelAt, Casting which,
                                      const Frustum *whole) {
  shaders::FrameData data;
  data.projection = data.viewProjection = viewProjection;
  data.eye = eye; // the camera, for what a surface shader does by it
  data.time = system.m_shaderTime;
  data.gammaCorrect = gammaCorrect;
  data.joints = joints;
  const uint64_t pass = gpu::allocateValue(data);

  DrawList &list = system.m_casters;
  list.clear();
  for (const ShadowCaster &caster : casters) {
    const bool picked = which == Casting::Picked || which == Casting::PickedAndGround;
    if ((which == Casting::Still && caster.moving) || (which == Casting::Moving && !caster.moving) ||
        (picked && caster.picked < 0) || !castsInto(caster.loose && whole ? *whole : seen, caster))
      continue;
    shaders::Instance instance;
    instance.model = caster.placed->matrix;
    instance.normal = caster.placed->normal;
    instance.firstJoint = caster.firstJoint;
    DrawPart part;
    part.mesh = caster.placed->model->meshHandle;
    part.instance = list.addInstance(instance);
    forEachCastingRange(caster, picked ? caster.picked : shadowLevel(caster, texelAt(caster)),
                        [&](uint32_t start, uint32_t count, uint32_t surface, uint32_t material) {
                          part.firstIndex = start;
                          part.indexCount = count;
                          part.surface = surface;
                          part.material = material;
                          list.addPart(part);
                        });
  }
  std::vector<DrawRun> &runs = system.m_casterRuns;
  list.place(runs);
  RunStyle style;
  style.surface = style.cutting = style.cutOut = SurfacePass::Depth;
  style.frontOnly = true;
  drawRuns(runs, 0, runs.size(), pass, style);
  if (which != Casting::Moving && which != Casting::Picked && !system.m_terrains.empty())
    drawTerrains(pass, SceneShader::TerrainDepth, from, seen, false);
}

glm::vec3 RenderSystem::areaSunDirection(const glm::vec3 &sceneDirection) const {
  const auto unit = [](const glm::vec3 &v, const glm::vec3 &fallback) {
    return glm::length(v) > 1e-4f ? glm::normalize(v) : fallback;
  };
  const glm::vec3 target = unit(m_areaEnv.sunDirection, glm::vec3(0.0f, -1.0f, 0.0f));
  return unit(glm::mix(unit(sceneDirection, target), target, m_areaEnv.sunWeight), target);
}

void Frustum::keepCastersInto(const glm::vec3 (&corners)[8], const glm::vec3 &light, float margin) {
  const glm::vec3 right =
      glm::normalize(glm::cross(light, std::abs(light.y) > 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0)));
  const glm::vec3 up = glm::cross(right, light);
  count = 6;
  float farthest = glm::dot(corners[0], light);
  for (const glm::vec3 &corner : corners)
    farthest = std::max(farthest, glm::dot(corner, light));
  planes[count++] = glm::vec4(-light, farthest + margin);

  // Around the corners as the light sees them, from the leftmost, always taking the next that leaves none outside. Two
  // can be at one place but for the rounding, which then says where a plane faces; so each plane is moved out to the
  // outermost corner, and whichever way it faces none is cut off.
  glm::vec2 seen[8];
  for (int i = 0; i < 8; ++i)
    seen[i] = glm::vec2(glm::dot(corners[i], right), glm::dot(corners[i], up));
  const auto leftmost = std::min_element(std::begin(seen), std::end(seen),
                                         [](const glm::vec2 &a, const glm::vec2 &b) { return a.x < b.x; });
  const int first = static_cast<int>(leftmost - std::begin(seen));
  int at = first;
  do {
    int next = -1;
    glm::vec2 along(0.0f);
    for (int i = 0; i < 8; ++i) {
      const glm::vec2 to = seen[i] - seen[at];
      if (glm::dot(to, to) <= margin * margin * 0.01f)
        continue; // the same place
      const float turn = along.x * to.y - along.y * to.x;
      if (next < 0 || turn < 0.0f) {
        next = i;
        along = to;
      }
    }
    if (next < 0)
      return;
    const glm::vec2 inward = glm::normalize(glm::vec2(-along.y, along.x));
    float outermost = glm::dot(inward, seen[0]);
    for (const glm::vec2 &corner : seen)
      outermost = std::min(outermost, glm::dot(inward, corner));
    planes[count++] = glm::vec4(right * inward.x + up * inward.y, margin - outermost);
    at = next;
  } while (at != first && count < static_cast<int>(std::size(planes)));
}

// A cube for each lamp: six 90-degree views, one per face
void RenderSystem::Frame::drawPointShadows(const std::vector<PointShadowCaster> &lamps) {
  const auto isAhead = [](const PointShadowCaster &lamp) { return lamp.ahead; };
  const int ahead = static_cast<int>(std::count_if(lamps.begin(), lamps.end(), isAhead));
  system.m_pointShadowCount = static_cast<int>(lamps.size()) - ahead;
  system.m_pointShadowUpdates = 0;
  if (lamps.empty())
    return;
  lampShadows = renderer.pointShadows();
  int slots = 0;
  for (const PointShadowCaster &lamp : lamps)
    slots = std::max(slots, lamp.slot + 1);
  if (renderer.reservePointShadows(slots)) {
    std::fill(std::begin(system.m_lampShadowMaps), std::end(system.m_lampShadowMaps), LampShadowMap());
    for (const PointShadowCaster &lamp : lamps)
      if (lamp.ahead)
        lightSystem.cubeLost(lamp.slot);
  }
  if (slots > renderer.maxPointShadows())
    return; // no memory for them all: from the next frame on fewer have one
  gatherShadowCasters();
  hashShadowCasters();
  tellWhatMoves();
  const auto movesBy = [&](const ShadowCaster &caster) {
    return caster.moving && std::any_of(lamps.begin(), lamps.end(), [&](const PointShadowCaster &lamp) {
             return !lamp.ahead &&
                    (caster.loose || glm::length(caster.center - lamp.position) <= caster.radius + lamp.range);
           });
  };
  const bool moving = std::any_of(casters.begin(), casters.end(), movesBy);
  const bool apart = moving && renderer.reserveMovingPointShadows();
  if (moving && !apart) // without the memory they are drawn into the kept ones, wherever they are each frame
    for (ShadowCaster &caster : casters)
      caster.moving = false;
  lampShadows = apart ? renderer.movingPointShadows() : renderer.pointShadows();
  // One whose models only changed level of detail shows the same shapes but for what a texel or a pixel tells: walking
  // changes some every few frames, so of those one is made again each frame, the one that has waited the longest
  struct Seen {
    glm::mat4 matrix[6];
    LampShadowFace wanted[6];
  };
  std::vector<Seen> seen(lamps.size());
  const LampShadowFace *patient = nullptr;
  // Of the lamps whose shadow is not seen yet one is looked at each frame, and one face of it made if it is not as it
  // should be; one in view that waits for it goes first
  int next = -1, turn = ahead > 0 ? static_cast<int>(system.m_motionFrame % static_cast<uint64_t>(ahead)) : -1;
  for (size_t i = 0; i < lamps.size() && (next < 0 || !lamps[static_cast<size_t>(next)].joins); ++i)
    if (lamps[i].joins || (lamps[i].ahead && turn-- == 0))
      next = static_cast<int>(i);
  // Those that just came into view go before all these, a few of them, the most important first
  std::vector<bool> looked(lamps.size());
  int came = 0;
  const bool opens = system.m_lampsRush == kRushFrames; // this frame has one that is made at once
  for (size_t i = 0; !opens && i < lamps.size() && came < kLookedAtOfThoseThatCame; ++i)
    if (lamps[i].came) {
      looked[i] = true;
      ++came;
    }
  int facesLeft = kFacesOfThoseThatCame;
  if (came > 0)
    next = -1;
  // In a rush, a whole one
  const bool rush = system.m_lampsRush > 0 && next >= 0 && lamps[static_cast<size_t>(next)].joins;
  if (rush && opens)
    next = -1;
  if (next >= 0)
    looked[static_cast<size_t>(next)] = true;
  for (size_t i = 0; i < lamps.size(); ++i) {
    const PointShadowCaster &lamp = lamps[i];
    if (lamp.ahead && !looked[i])
      continue;
    // The far plane is the light's range; the shader rebuilds the same depth from the distance to compare
    const glm::mat4 lens = glm::perspective(glm::radians(90.0f), 1.0f, shaders::kPointShadowNear, lamp.range);
    for (int face = 0; face < 6; ++face)
      seen[i].matrix[face] =
          lens * glm::lookAt(lamp.position, lamp.position + kCubeFaceDirections[face], kCubeFaceUps[face]);
    const Frustum faces[6] = {Frustum(seen[i].matrix[0]), Frustum(seen[i].matrix[1]), Frustum(seen[i].matrix[2]),
                              Frustum(seen[i].matrix[3]), Frustum(seen[i].matrix[4]), Frustum(seen[i].matrix[5])};
    lampSignatures(lamp, faces, seen[i].wanted);
    for (int face = 0; face < 6; ++face) {
      LampShadowFace &shown = system.m_lampShadowMaps[lamp.slot].faces[face];
      const LampShadowFace &now = seen[i].wanted[face];
      if (lamp.ahead || now.signature != shown.signature || now.levels == shown.levels) {
        shown.waited = 0;
        continue;
      }
      ++shown.waited;
      if (!patient || shown.waited > patient->waited)
        patient = &shown;
    }
  }
  for (size_t i = 0; i < lamps.size(); ++i) {
    const PointShadowCaster &lamp = lamps[i];
    const auto texelAt = [&](const ShadowCaster &caster) { return lampTexel(lamp, caster); };
    bool updated = false;
    int one = rush ? 6 : 1;
    int &faces = lamp.came ? facesLeft : one; // that can still be made, of a cube whose shadow is not seen yet
    bool whole = true;
    for (int face = 0; face < 6; ++face) {
      LampShadowFace &shown = system.m_lampShadowMaps[lamp.slot].faces[face];
      const LampShadowFace &now = seen[i].wanted[face];
      const glm::mat4 &matrix = seen[i].matrix[face];
      if (lamp.ahead && (now.signature == 0 || now.signature == shown.signature))
        continue;
      if (lamp.ahead && faces <= 0) {
        whole = false;
        continue;
      }
      if (now.signature != shown.signature ||
          (now.levels != shown.levels && (!system.m_lazyShadows || &shown == patient))) {
        shown.signature = now.signature;
        shown.levels = now.levels;
        shown.waited = 0;
        ++shown.version;
        updated = true;
        --faces;
        renderer.beginPointShadow(lamp.slot, face);
        drawCasters(matrix, Frustum(matrix), lamp.position, texelAt, Casting::Still);
        gpu::endPass();
      }
      if (!apart || lamp.ahead || (shown.shown == shown.version && shown.moving == now.moving))
        continue;
      shown.shown = shown.version;
      shown.moving = now.moving;
      updated = true;
      renderer.beginMovingPointShadow(lamp.slot, face);
      if (now.moving != 0)
        drawCasters(matrix, Frustum(matrix), lamp.position, texelAt, Casting::Moving);
      gpu::endPass();
    }
    if (looked[i])
      lightSystem.lookedAt(lamp.slot, whole);
    system.m_pointShadowUpdates += updated ? 1 : 0;
  }
}
