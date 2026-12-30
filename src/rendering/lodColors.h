#pragma once
// What the editor's view of the levels of detail colors each model with, by the level it is drawn at.

#include "rendering/resources/mesh.h"
#include <algorithm>
#include <cstdint>
#include <glm/glm.hpp>
#include <iterator>

namespace lodColors {
inline constexpr glm::vec3 kLevels[] = {
    {0.95f, 0.95f, 0.95f}, // 0: the whole mesh
    {0.20f, 0.40f, 1.00f}, {0.10f, 0.80f, 0.95f}, {0.15f, 0.80f, 0.25f}, {0.95f, 0.90f, 0.10f},
    {1.00f, 0.55f, 0.05f}, {0.95f, 0.12f, 0.10f}, {1.00f, 0.30f, 0.75f},
};
inline constexpr glm::vec3 kNoLevels{0.35f, 0.35f, 0.35f}; // too small a mesh to have simplified versions
inline constexpr glm::vec3 kImpostor{0.50f, 0.15f, 0.85f}; // drawn as a picture

static_assert(std::size(kLevels) == Mesh::kMaxLodLevels + 1);

// Of a mesh of so many levels, with the whole one
constexpr const glm::vec3 &of(int level, int count) {
  return count > 1 ? kLevels[std::clamp(level, 0, Mesh::kMaxLodLevels)] : kNoLevels;
}

// As shaders::Draw::tint takes it
constexpr uint32_t packed(const glm::vec3 &color) {
  const auto byte = [](float part) { return static_cast<uint32_t>(part * 255.0f + 0.5f); };
  return byte(color.x) | byte(color.y) << 8 | byte(color.z) << 16 | 0xff000000u;
}
} // namespace lodColors
