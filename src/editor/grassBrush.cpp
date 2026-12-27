#include "editor/grassBrush.h"
#include "editor/scatterBrush.h"
#include <algorithm>
#include <cmath>
#include <set>

namespace grassBrush {
namespace {
// A number of its own for each place of a grid, the same every time
uint32_t numberOf(int x, int z, uint32_t salt) {
  uint32_t h = static_cast<uint32_t>(x) * 0x8da6b343u ^ static_cast<uint32_t>(z) * 0xd8163841u ^ salt * 0xcb1ab31fu;
  h = (h ^ (h >> 16)) * 0x7feb352du;
  h = (h ^ (h >> 15)) * 0x846ca68bu;
  return h ^ (h >> 16);
}
float shareOf(int x, int z, uint32_t salt) { return static_cast<float>(numberOf(x, z, salt) >> 8) / 16777216.0f; }

// Smooth patches some meters across, 0 to 1
float patches(const glm::vec2 &at, float across, uint32_t salt) {
  const glm::vec2 scaled = at / across, whole = glm::floor(scaled);
  const glm::vec2 in = glm::smoothstep(glm::vec2(0.0f), glm::vec2(1.0f), scaled - whole);
  const int x = static_cast<int>(whole.x), z = static_cast<int>(whole.y);
  return glm::mix(glm::mix(shareOf(x, z, salt), shareOf(x + 1, z, salt), in.x),
                  glm::mix(shareOf(x, z + 1, salt), shareOf(x + 1, z + 1, salt), in.x), in.y);
}

// By the tuft's place and seed alone, so that painting over it again changes nothing
void style(GrassData::Plant &plant, const Settings &settings) {
  const glm::vec2 at(plant.at.x, plant.at.z);
  const float own = static_cast<float>(numberOf(plant.seed, 0, 5) >> 8) / 16777216.0f;
  const float other = static_cast<float>(numberOf(plant.seed, 0, 6) >> 8) / 16777216.0f;
  const float tone = glm::clamp(patches(at, 5.0f, 1) * 0.7f + own * 0.5f - 0.1f, 0.0f, 1.0f);
  plant.color = glm::mix(settings.color, settings.otherColor, tone);
  const float low = patches(at, 3.0f, 2) * 0.5f + other * 0.5f;
  plant.height = settings.height * (1.0f - glm::clamp(settings.variation, 0.0f, 0.95f) * low);
}

bool inCircle(const glm::vec3 &at, const glm::vec3 &center, float radius) {
  return glm::length(glm::vec2(at.x - center.x, at.z - center.z)) <= radius;
}
// Around the circle, on its floor: within its radius up and down too
glm::vec3 reach(float radius) { return glm::vec3(radius, radius + 1.0f, radius); }
} // namespace

bool grow(GrassData &data, const glm::vec3 &center, const Settings &settings, const SurfaceUnder &under, int most) {
  if (!(settings.density > 0.0f) || !(settings.radius > 0.0f) || !(settings.height > 0.0f))
    return false;
  // One tuft in each square of a grid, somewhere in it: no crowds and no holes
  const float side = 1.0f / std::sqrt(std::min(settings.density, 100.0f));
  const auto squareOf = [&](float x, float z) {
    return std::pair(static_cast<int>(std::floor(x / side)), static_cast<int>(std::floor(z / side)));
  };
  std::set<std::pair<int, int>> taken;
  data.visit(center - reach(settings.radius + side), center + reach(settings.radius + side),
             [&](const GrassData::Plant &plant) { taken.insert(squareOf(plant.at.x, plant.at.z)); });

  std::vector<GrassData::Plant> plants;
  const auto first = squareOf(center.x - settings.radius, center.z - settings.radius);
  const auto last = squareOf(center.x + settings.radius, center.z + settings.radius);
  bool more = false;
  int planted = 0;
  for (int z = first.second; z <= last.second && !more; ++z)
    for (int x = first.first; x <= last.first; ++x) {
      // Not at the square's very edge: kept in 16 bits, it could come back in the next one, and leave this one free
      const glm::vec2 at((x + 0.01f + 0.98f * shareOf(x, z, 3)) * side, (z + 0.01f + 0.98f * shareOf(x, z, 4)) * side);
      if (glm::length(at - glm::vec2(center.x, center.z)) > settings.radius || taken.count({x, z}))
        continue;
      const std::optional<Surface> surface = under(at);
      if (!surface || !scatterBrush::slopeAllowed(surface->normal, settings.maxSlope))
        continue;
      // Only what is planted counts: the next call would look at what has no ground again, and never end
      if (++planted > most) {
        more = true;
        break;
      }
      GrassData::Plant plant;
      plant.at = surface->point;
      plant.normal = surface->normal;
      plant.seed = static_cast<uint16_t>(numberOf(x, z, 7) >> 16);
      plant.spread = std::min(0.75f * side, GrassData::kWidest);
      style(plant, settings);
      plants.push_back(plant);
    }
  const uint64_t before = data.edit;
  data.add(plants);
  return more && data.edit != before; // cells that are full take none, however often it is asked
}

void restyle(GrassData &data, const glm::vec3 &center, const Settings &settings) {
  if (!(settings.height > 0.0f))
    return;
  data.change(center - reach(settings.radius), center + reach(settings.radius), [&](GrassData::Plant &plant) {
    if (!inCircle(plant.at, center, settings.radius))
      return GrassData::Change::None;
    style(plant, settings);
    return GrassData::Change::Changed;
  });
}

void erase(GrassData &data, const glm::vec3 &center, float radius) {
  data.change(center - reach(radius), center + reach(radius), [&](GrassData::Plant &plant) {
    return inCircle(plant.at, center, radius) ? GrassData::Change::Removed : GrassData::Change::None;
  });
}

std::vector<GrassData::Plant> lift(GrassData &data, const glm::vec3 &center, float radius, float depth,
                                   const std::function<std::optional<float>(float x, float z)> &heightAt) {
  std::vector<GrassData::Plant> lifted;
  const glm::vec3 around(radius, depth, radius);
  data.change(center - around, center + around, [&](GrassData::Plant &plant) {
    if (!inCircle(plant.at, center, radius))
      return GrassData::Change::None;
    const std::optional<float> height = heightAt(plant.at.x, plant.at.z);
    if (!height || std::abs(*height - plant.at.y) > 0.1f)
      return GrassData::Change::None; // on something else: a rock, a bridge
    lifted.push_back(plant);
    return GrassData::Change::Removed;
  });
  return lifted;
}
} // namespace grassBrush
