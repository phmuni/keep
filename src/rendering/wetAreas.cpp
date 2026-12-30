#include "rendering/wetAreas.h"
#include "components/hidden.h"
#include "components/modelMatrix.h"
#include "components/transform.h"
#include "components/wetArea.h"
#include "gpu/gpu.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

void WetAreas::gather(ComponentManager &components) {
  m_areas.clear();
  components.forEachComponent<WetArea>([&](Entity entity, WetArea &wet) {
    const Transform *transform = components.tryGet<Transform>(entity);
    if (!transform || !wet.enabled || !(wet.amount > 0.0f) || components.has<Hidden>(entity))
      return;
    // From the world to a unit ball
    const glm::mat4 ball = glm::scale(modelMatrixOf(*transform), wet.size * 0.5f);
    const float volume = std::abs(glm::determinant(glm::mat3(ball)));
    if (!std::isfinite(volume) || volume < 1e-12f || !std::isfinite(glm::dot(ball[3], ball[3])))
      return;
    const glm::mat4 rows = glm::transpose(glm::inverse(ball));
    Area area;
    for (int i = 0; i < 3; ++i)
      area.data.toBall[i] = rows[i];
    area.data.amount = std::min(wet.amount, 1.0f);
    area.data.softness = std::isfinite(wet.softness) ? std::clamp(wet.softness, 0.0f, 1.0f) : 0.0f;
    area.center = glm::vec3(ball[3]);
    // As far as a turned ellipsoid goes along an axis
    area.reach = {glm::length(glm::vec3(ball[0].x, ball[1].x, ball[2].x)),
                  glm::length(glm::vec3(ball[0].z, ball[1].z, ball[2].z))};
    m_areas.push_back(area);
  });
}

void WetAreas::fill(shaders::FrameData &data, const glm::vec3 &eye) const {
  data.wetSquare = 0.0f;
  if (m_areas.empty() || !std::isfinite(glm::dot(eye, eye)))
    return;
  const glm::vec2 corner = (glm::floor(glm::vec2(eye.x, eye.z) / kSquare) - kSquares * 0.5f) * kSquare;
  struct Near {
    float distance;
    const Area *area;
    glm::ivec2 from, to; // squares
  };
  std::vector<Near> near;
  for (const Area &area : m_areas) {
    const glm::vec2 middle(area.center.x, area.center.z);
    const glm::vec2 from = glm::floor((middle - area.reach - corner) / kSquare),
                    to = glm::floor((middle + area.reach - corner) / kSquare);
    if (to.x < 0.0f || to.y < 0.0f || from.x >= kSquares || from.y >= kSquares)
      continue;
    const glm::vec2 last(kSquares - 1);
    const glm::vec2 apart = glm::max(glm::abs(middle - glm::vec2(eye.x, eye.z)) - area.reach, glm::vec2(0.0f));
    near.push_back(
        {glm::length(apart), &area, glm::clamp(from, glm::vec2(0.0f), last), glm::clamp(to, glm::vec2(0.0f), last)});
  }
  if (near.empty())
    return;
  std::sort(near.begin(), near.end(), [](const Near &a, const Near &b) { return a.distance < b.distance; });
  near.resize(std::min(near.size(), kMaxAreas));
  // Where too many overlap the small ones are left out: a large one would leave the whole square dry
  std::sort(near.begin(), near.end(), [](const Near &a, const Near &b) {
    return a.area->reach.x * a.area->reach.y > b.area->reach.x * b.area->reach.y;
  });

  constexpr uint32_t kNone = 0xffffffffu;
  std::vector<uint32_t> squares(static_cast<size_t>(kSquares) * kSquares, kNone); // four numbers each, 255: none
  std::vector<shaders::WetAreaData> areas;
  for (size_t i = 0; i < near.size(); ++i) {
    areas.push_back(near[i].area->data);
    for (int z = near[i].from.y; z <= near[i].to.y; ++z)
      for (int x = near[i].from.x; x <= near[i].to.x; ++x) {
        uint32_t &square = squares[static_cast<size_t>(z) * kSquares + static_cast<size_t>(x)];
        for (int place = 0; place < kMaxPerSquare; ++place)
          if ((square >> (place * 8) & 255u) == 255u) {
            square ^= (255u ^ static_cast<uint32_t>(i)) << (place * 8);
            break;
          }
      }
  }
  data.wetAreas = gpu::allocate(areas.data(), areas.size()).address;
  data.wetSquares = gpu::allocate(squares.data(), squares.size()).address;
  data.wetCorner = corner;
  data.wetSquare = kSquare;
}
