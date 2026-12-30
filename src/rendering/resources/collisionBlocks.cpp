#include "rendering/resources/collisionBlocks.h"

#include <algorithm>
#include <limits>

namespace {
const CollisionBlocks::Box kNothing{glm::vec3(std::numeric_limits<float>::max()),
                                    glm::vec3(-std::numeric_limits<float>::max())};
}

CollisionBlocks::CollisionBlocks(const std::vector<glm::vec3> &vertices, const std::vector<uint32_t> &indices)
    : m_triangles(indices.size() / 3) {
  if (m_triangles == 0)
    return;
  std::vector<Box> blocks((m_triangles + kTriangles - 1) / kTriangles, kNothing);
  Box whole = kNothing;
  for (size_t i = 0; i < m_triangles * 3; ++i) {
    Box &box = blocks[i / (3 * kTriangles)];
    const glm::vec3 &vertex = vertices[indices[i]];
    box.min = glm::min(box.min, vertex);
    box.max = glm::max(box.max, vertex);
  }
  for (const Box &box : blocks) {
    whole.min = glm::min(whole.min, box.min);
    whole.max = glm::max(whole.max, box.max);
  }
  // A ray that hits a triangle on its very edge may pass a hair outside its box
  const glm::vec3 room(glm::length(whole.max - whole.min) * 1e-4f);
  for (Box &box : blocks) {
    box.min -= room;
    box.max += room;
  }
  m_levels.push_back(std::move(blocks));
  while (m_levels.back().size() > kBoxes) {
    const std::vector<Box> &below = m_levels.back();
    std::vector<Box> level((below.size() + kBoxes - 1) / kBoxes, kNothing);
    for (size_t i = 0; i < below.size(); ++i) {
      Box &box = level[i / kBoxes];
      box.min = glm::min(box.min, below[i].min);
      box.max = glm::max(box.max, below[i].max);
    }
    m_levels.push_back(std::move(level));
  }
}
