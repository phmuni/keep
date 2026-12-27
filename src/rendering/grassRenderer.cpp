#include "rendering/grassRenderer.h"
#include "components/characterController.h"
#include "components/grass.h"
#include "components/hidden.h"
#include "components/navAgent.h"
#include "components/transform.h"
#include "rendering/occlusionBuffer.h"
#include "rendering/renderer.h"
#include <algorithm>
#include <cmath>

namespace {
// The steps of a blade, each half of the ones before, and the distance up to which it has them
constexpr int kSteps[3] = {4, 2, 1};
constexpr float kStepsTo[3] = {GrassRenderer::kFourStepsTo, GrassRenderer::kTwoStepsTo, 1e9f};
constexpr float kEvensOut = 0.65f;   // of that distance: where a blade starts to lose its bend
constexpr float kFullTo = 0.2f;      // of the range: all the tufts up to there
constexpr float kExtra = 1.15f;      // the tufts that are on their way out, over those that stay (as grass.vert)
constexpr uint64_t kRestFrames = 30; // unused for so long, a cell leaves the GPU (a stroke makes new ones each frame)
constexpr float kPushReach = 0.45f;  // beyond the radius of who walks there (as grass.vert)

float usable(float value, float most) { return std::isfinite(value) ? glm::clamp(value, 0.0f, most) : 0.0f; }

bool boxVisible(const GrassRenderer::View &view, const glm::vec3 &low, const glm::vec3 &high) {
  for (int i = 0; i < view.planeCount; ++i) {
    const glm::vec3 normal(view.planes[i]);
    const glm::vec3 inner(normal.x > 0 ? high.x : low.x, normal.y > 0 ? high.y : low.y, normal.z > 0 ? high.z : low.z);
    if (glm::dot(normal, inner) + view.planes[i].w < 0.0f)
      return false;
  }
  return true;
}

bool boxOccluded(const OcclusionBuffer *buffer, const glm::vec3 &low, const glm::vec3 &high) {
  if (!buffer)
    return false;
  glm::vec3 corners[8];
  for (int i = 0; i < 8; ++i)
    corners[i] = glm::vec3(i & 1 ? high.x : low.x, i & 2 ? high.y : low.y, i & 4 ? high.z : low.z);
  return buffer->isBoxOccluded(corners);
}

float distanceTo(const glm::vec3 &from, const glm::vec3 &low, const glm::vec3 &high) {
  return glm::length(from - glm::clamp(from, low, high));
}

// How much of the tufts there are at a distance, 0 to 1 (as grass.vert)
float shareAt(float distance, float range) {
  const float kept = glm::clamp((range - distance) / (range * (1.0f - kFullTo)), 0.0f, 1.0f);
  return kept * kept;
}
} // namespace

uint64_t GrassRenderer::upload(const GrassCell &cell) {
  Uploaded &uploaded = m_uploaded[cell.edit];
  uploaded.used = m_frame;
  if (!uploaded.tufts)
    uploaded.tufts = gpu::createBuffer(cell.tufts.size() * sizeof(GrassTuft), cell.tufts.data(), "grass");
  return uploaded.tufts ? gpu::address(uploaded.tufts) : 0;
}

void GrassRenderer::gather(ComponentManager &componentManager, const View &view) {
  m_seen.clear();
  componentManager.forEachComponent<Grass>([&](Entity entity, Grass &grass) {
    const Transform *transform = componentManager.tryGet<Transform>(entity);
    const float range = usable(grass.range, 500.0f); // a script may have set anything
    if (!transform || !grass.data || range <= 0.0f || componentManager.has<Hidden>(entity))
      return;
    const glm::vec3 origin = transform->position, eye = view.eye - origin;
    if (!std::isfinite(eye.x + eye.y + eye.z))
      return;
    // Far blades are wider, and so are those of a thin field (as grass.vert)
    const glm::vec3 wider(usable(grass.bladeWidth, 1.0f) /
                          (0.2f * std::sqrt(std::sqrt(std::max(view.density, 0.01f)))));
    const GrassData::Cells &cells = grass.data->cells();
    // Blades reach out of their cell by less than another one
    const auto cellAt = [](float at) {
      return static_cast<int>(glm::clamp(std::floor(at / GrassData::kCell), -2.0e6f, 2.0e6f));
    };
    const int first = cellAt(eye.x - range) - 1, last = cellAt(eye.x + range) + 1;
    for (auto it = cells.lower_bound(glm::ivec3(first, INT32_MIN, INT32_MIN)); it != cells.end() && it->first.x <= last;
         ++it) {
      const GrassCell &cell = *it->second;
      const float distance = distanceTo(eye, cell.low, cell.high);
      if (distance >= range)
        continue;
      const uint64_t tufts = upload(cell); // seen or not, for the camera may turn at once
      const glm::vec3 low = origin + cell.low - wider, high = origin + cell.high + wider;
      if (!tufts || !boxVisible(view, low, high))
        continue;
      if (boxOccluded(view.occlusion, low, high)) {
        ++m_stats.occluded;
        continue;
      }
      m_seen.push_back({distance, &grass, range, &cell, it->first, origin, tufts});
    }
  });
  // The nearest first: they hide what is behind
  std::sort(m_seen.begin(), m_seen.end(), [](const Seen &a, const Seen &b) {
    return a.distance != b.distance ? a.distance < b.distance : a.cell->edit < b.cell->edit;
  });
}

void GrassRenderer::findPushers(ComponentManager &componentManager, const View &view) {
  m_pushers.clear();
  const auto push = [&](const glm::vec3 &feet, float radius) {
    if (radius > 0.0f && std::isfinite(radius) && glm::distance(feet, view.eye) < 100.0f + radius)
      m_pushers.emplace_back(feet, std::min(radius, 5.0f));
  };
  componentManager.forEachComponent<CharacterController>([&](Entity entity, CharacterController &controller) {
    const Transform *transform = componentManager.tryGet<Transform>(entity);
    if (transform && !componentManager.has<Hidden>(entity))
      push(transform->position - characterAboveFeet(&controller, transform->scale),
           characterCapsule(controller, transform->scale).radius);
  });
  componentManager.forEachComponent<NavAgent>([&](Entity entity, NavAgent &agent) {
    const Transform *transform = componentManager.tryGet<Transform>(entity);
    if (transform && !componentManager.has<Hidden>(entity) && !componentManager.has<CharacterController>(entity))
      push(transform->position, agent.radius);
  });
}

void GrassRenderer::draw(Renderer &renderer, ComponentManager &componentManager, const View &view, shaders::Draw draw) {
  ++m_frame;
  m_stats = {};
  gather(componentManager, view);
  for (auto it = m_uploaded.begin(); it != m_uploaded.end();)
    it = it->second.used + kRestFrames < m_frame ? m_uploaded.erase(it) : std::next(it);
  m_stats.uploaded = static_cast<int>(m_uploaded.size());
  if (m_seen.empty() || !(view.density > 0.0f))
    return;
  if (!m_indices[0])
    for (int level = 0; level < 3; ++level) {
      std::vector<uint16_t> indices;
      const int steps = kSteps[level], perBlade = steps * 2 + 1;
      for (int blade = 0; blade < kBlades; ++blade)
        for (int step = 0; step < steps; ++step) {
          const auto a = static_cast<uint16_t>(blade * perBlade + step * 2);
          const auto b = static_cast<uint16_t>(a + 1), c = static_cast<uint16_t>(a + 2),
                     d = static_cast<uint16_t>(a + 3);
          indices.insert(indices.end(), {a, b, c});
          if (step + 1 < steps) // the last is the tip
            indices.insert(indices.end(), {b, d, c});
        }
      m_indices[level] = gpu::createBuffer(indices.size() * sizeof(uint16_t), indices.data(), "grass blades");
    }
  if (std::any_of(m_seen.begin(), m_seen.end(), [](const Seen &seen) { return seen.grass->bends; }))
    findPushers(componentManager, view);

  gpu::setCulling(false);
  int bound = -1;
  std::vector<glm::vec4> pushers;
  for (const Seen &seen : m_seen) {
    const Grass &grass = *seen.grass;
    const auto all = static_cast<float>(seen.cell->tufts.size());
    const float share = shareAt(seen.distance, seen.range) * view.density;
    const auto count = static_cast<uint32_t>(std::min(std::ceil(share * kExtra * all), all));
    if (count == 0)
      continue;
    int level = 0;
    while (seen.distance >= kStepsTo[level])
      ++level;
    if (level != bound)
      gpu::bindIndices(m_indices[level], false);
    bound = level;

    pushers.clear();
    if (grass.bends) {
      const glm::vec3 low = seen.origin + seen.cell->low, high = seen.origin + seen.cell->high;
      for (const glm::vec4 &pusher : m_pushers)
        if (distanceTo(glm::vec3(pusher), low, high) < pusher.w + kPushReach && pushers.size() < kMostPushers)
          pushers.push_back(pusher);
      m_stats.bent += pushers.empty() ? 0 : 1;
    }

    shaders::GrassData data;
    data.tufts = seen.tufts;
    data.pushing = static_cast<int>(pushers.size());
    if (pushers.empty()) // never a null address: a software driver reads it even with none to go through
      pushers.emplace_back(0.0f);
    data.pushers = gpu::allocate(pushers.data(), pushers.size()).address;
    data.corner = seen.origin + glm::vec3(seen.place) * GrassData::kCell;
    data.cell = GrassData::kCell;
    data.tallest = GrassData::kTallest;
    data.widest = GrassData::kWidest;
    data.count = all;
    data.width = usable(grass.bladeWidth, 1.0f);
    data.steps = kSteps[level];
    data.evensOut = kStepsTo[level] * glm::vec2(kEvensOut, 1.0f);
    data.fullTo = seen.range * kFullTo;
    data.range = seen.range;
    data.density = view.density;
    const float direction = std::isfinite(grass.windDirection) ? glm::radians(grass.windDirection) : 0.0f;
    data.wind = usable(grass.wind, 2.0f) * glm::vec2(std::sin(direction), -std::cos(direction));
    draw.extra = gpu::allocateValue(data);
    gpu::push(draw);
    const int triangles = kBlades * (kSteps[level] * 2 - 1);
    gpu::drawIndexed(static_cast<uint32_t>(triangles * 3), count);
    renderer.countDraw(0, static_cast<int>(count) * triangles);
    ++m_stats.cells;
    m_stats.tufts += static_cast<int>(count);
  }
  gpu::setCulling(true);
}

void GrassRenderer::rest() {
  m_stats = {};
  if (m_uploaded.empty())
    return;
  ++m_frame;
  for (auto it = m_uploaded.begin(); it != m_uploaded.end();)
    it = it->second.used + kRestFrames < m_frame ? m_uploaded.erase(it) : std::next(it);
  m_stats.uploaded = static_cast<int>(m_uploaded.size());
}

void GrassRenderer::shutdown() {
  m_uploaded.clear();
  for (gpu::OwnedBuffer &indices : m_indices)
    indices.reset();
}
