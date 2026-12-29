// Trails: points left along an edge's way, and the ribbon through them.

#include "systems/render/trailSystem.h"
#include "components/hidden.h"
#include "components/transform.h"
#include "rendering/depthOfField.h"
#include "systems/scene/transformSystem.h"
#include <algorithm>
#include <cmath>
#include <iterator>

namespace {
constexpr float kLeastMove = 0.005f;      // units: an edge that moved less since its last point adds none
constexpr float kFastest = 300.0f;        // units per second: more is a jump from place to place, not a movement
constexpr float kLongestLifetime = 60.0f; // seconds
constexpr size_t kMostPoints = 2048;      // of one trail
constexpr int kSmooth = 4;                // pieces the ribbon has between two points, along the curve through them

glm::vec3 curve(const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c, const glm::vec3 &d, float t) {
  return 0.5f * (2.0f * b + (c - a) * t + (2.0f * a - 5.0f * b + 4.0f * c - d) * t * t +
                 (3.0f * b - a - 3.0f * c + d) * t * t * t);
}

bool finite(const glm::vec3 &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// The edge as it was at one place of the ribbon
struct Section {
  glm::vec3 start, tip;
  float age;
  float along;       // how far it is from where the ribbon begins
  float blur = 0.0f; // radius, in world units
  float alpha = 1.0f;
};

// How far the edge moved: its side that did the most, as it may turn about its own middle
float between(const Section &a, const Section &b) {
  return std::max(glm::distance(a.start, b.start), glm::distance(a.tip, b.tip));
}

// Out of focus: wider by what a point is blurred there, on all sides, and its two ends fade in over as much
void blurRibbon(std::vector<Section> &ribbon, const TrailSystem::View &view) {
  bool any = false;
  for (Section &one : ribbon) {
    const float away = glm::dot((one.start + one.tip) * 0.5f - view.eye, view.forward);
    one.blur = DepthOfField::radius(view.lens, away) * view.pixel * std::max(away, 0.0f);
    any = any || one.blur > 0.0f;
  }
  if (!any)
    return;
  const auto extended = [](Section end, const Section &next) {
    const float length = between(end, next);
    if (length > 1e-5f) {
      end.start += (end.start - next.start) * (end.blur / length);
      end.tip += (end.tip - next.tip) * (end.blur / length);
      end.along += end.along < next.along ? -end.blur : end.blur;
    }
    return end;
  };
  ribbon.insert(ribbon.begin(), extended(ribbon.front(), ribbon[1]));
  ribbon.push_back(extended(ribbon.back(), ribbon[ribbon.size() - 2]));
  const float first = ribbon.front().along, last = ribbon.back().along;
  for (Section &one : ribbon)
    if (one.blur > 0.0f)
      one.alpha = glm::smoothstep(0.0f, 2.0f * one.blur, one.along - first) *
                  glm::smoothstep(0.0f, 2.0f * one.blur, last - one.along);
}

void addSections(const Trail &trail, const std::vector<Section> &ribbon, std::vector<shaders::TrailVertex> &out) {
  const float lifetime = std::max(trail.lifetime, 1e-3f);
  // Two at each: one at the edge's start, one at its tip
  const auto vertices = [&](const Section &one, shaders::TrailVertex(&pair)[2]) {
    glm::vec4 color = glm::mix(trail.startColor, trail.endColor, glm::clamp(one.age / lifetime, 0.0f, 1.0f));
    color.a *= one.alpha;
    const glm::vec3 edge = one.tip - one.start;
    const float share = one.blur / std::max(glm::length(edge), 1e-4f);
    pair[0] = {one.start - edge * share, color, -share, share};
    pair[1] = {one.tip + edge * share, color, 1.0f + share, share};
  };
  shaders::TrailVertex last[2], next[2];
  vertices(ribbon.front(), last);
  for (size_t i = 1; i < ribbon.size(); ++i) {
    vertices(ribbon[i], next);
    out.insert(out.end(), {last[0], last[1], next[1], last[0], next[1], next[0]});
    std::copy(std::begin(next), std::end(next), std::begin(last));
  }
}

void addRibbons(const Trail &trail, const TrailSystem::View &view, std::vector<Section> &ribbon,
                std::vector<shaders::TrailVertex> &out) {
  const std::vector<TrailPoint> &points = trail.points;
  ribbon.clear();
  const auto add = [&](const glm::vec3 &start, const glm::vec3 &tip, float age) {
    Section next{start, tip, age, 0.0f};
    if (!ribbon.empty())
      next.along = ribbon.back().along + between(ribbon.back(), next);
    ribbon.push_back(next);
  };
  const auto end = [&] {
    if (ribbon.size() > 1) {
      if (view.lens.y > 0.0f)
        blurRibbon(ribbon, view);
      addSections(trail, ribbon, out);
    }
    ribbon.clear();
  };
  for (size_t i = 0; i < points.size(); ++i) {
    const TrailPoint &to = points[i];
    if (i == 0 || to.first) {
      end();
      add(to.start, to.tip, to.age);
      continue;
    }
    const TrailPoint &from = points[i - 1];
    const TrailPoint &before = i >= 2 && !from.first ? points[i - 2] : from;
    const TrailPoint &after = i + 1 < points.size() && !points[i + 1].first ? points[i + 1] : to;
    for (int piece = 1; piece <= kSmooth; ++piece) {
      const float t = static_cast<float>(piece) / kSmooth;
      add(curve(before.start, from.start, to.start, after.start, t), curve(before.tip, from.tip, to.tip, after.tip, t),
          glm::mix(from.age, to.age, t));
    }
  }
  end();
}
} // namespace

void TrailSystem::update(float deltaTime) {
  if (!(deltaTime > 0.0f))
    return;
  m_componentManager.forEachComponent<Trail>([&](Entity entity, Trail &trail) {
    const float lifetime = std::isfinite(trail.lifetime) ? glm::clamp(trail.lifetime, 0.0f, kLongestLifetime) : 0.0f;
    for (TrailPoint &point : trail.points)
      point.age += deltaTime;
    // The oldest go once the piece after them is over too
    size_t over = 0;
    while (over < trail.points.size() && trail.points[over].age >= lifetime)
      ++over;
    const bool all = over == trail.points.size();
    trail.points.erase(trail.points.begin(), trail.points.begin() + static_cast<std::ptrdiff_t>(all        ? over
                                                                                                : over > 0 ? over - 1
                                                                                                           : 0));

    const Transform *transform = m_componentManager.tryGet<Transform>(entity);
    if (!trail.active || !transform) {
      trail.open = false;
      return;
    }
    const glm::mat4 world = TransformSystem::calculateModelMatrix(*transform);
    TrailPoint point{glm::vec3(world * glm::vec4(trail.start, 1.0f)), glm::vec3(world * glm::vec4(trail.tip, 1.0f))};
    if (!finite(point.start) || !finite(point.tip)) {
      trail.open = false;
      return;
    }
    if (trail.open && !trail.points.empty()) {
      TrailPoint &last = trail.points.back();
      const float moved = std::max(glm::distance(point.start, last.start), glm::distance(point.tip, last.tip));
      if (moved < kLeastMove) {
        if (last.first) // nothing behind it yet: the ribbon begins when it moves
          last.age = 0.0f;
        return;
      }
      point.first = moved > std::max(kFastest * deltaTime, 1.0f);
    } else {
      point.first = true;
    }
    if (trail.points.size() >= kMostPoints)
      trail.points.erase(trail.points.begin(), trail.points.begin() + kMostPoints / 4);
    trail.points.push_back(point);
    trail.open = true;
  });
}

void TrailSystem::clear(Entity entity) {
  if (Trail *trail = m_componentManager.tryGet<Trail>(entity)) {
    trail->points.clear();
    trail->open = false;
  }
}

bool TrailSystem::anyVisible() {
  bool any = false;
  m_componentManager.forEachComponent<Trail>([&](Entity entity, Trail &trail) {
    any = any || (trail.points.size() > 1 && !m_componentManager.has<Hidden>(entity));
  });
  return any;
}

void TrailSystem::ensureShader() {
  bool any = m_shader.has_value();
  if (!any)
    m_componentManager.forEachComponent<Trail>([&](Entity, Trail &) { any = true; });
  if (any && !m_shader)
    m_shader.emplace("trail.vert", "trail.frag");
}

void TrailSystem::draw(Renderer &renderer, uint64_t pass, const View &view) {
  ensureShader();
  if (!m_shader || !m_shader->isValid())
    return;
  gpu::setCulling(false);
  std::vector<Section> ribbon;
  for (const bool additive : {true, false}) {
    m_vertices.clear();
    m_componentManager.forEachComponent<Trail>([&](Entity entity, Trail &trail) {
      if (trail.additive == additive && !m_componentManager.has<Hidden>(entity))
        addRibbons(trail, view, ribbon, m_vertices);
    });
    if (m_vertices.empty())
      continue;
    m_shader->use(additive ? gpu::Blend::Add : gpu::Blend::Alpha);
    gpu::push(shaders::TrailPush{pass, gpu::allocate(m_vertices.data(), m_vertices.size()).address});
    gpu::draw(static_cast<uint32_t>(m_vertices.size()));
    renderer.countDraw(0, static_cast<int>(m_vertices.size() / 3));
  }
  gpu::setCulling(true);
}
