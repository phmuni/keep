#pragma once
// Boxes around runs of a mesh's collision triangles, and around runs of those boxes, so a query skips most of a
// detailed mesh. The triangles stay in the order they are in (the files keep neighbors close to each other), so this
// takes one pass over them to make, and they are tried in the same order as without it.

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

class CollisionBlocks {
public:
  struct Box {
    glm::vec3 min, max;
  };
  static constexpr size_t kTriangles = 32; // in a block
  static constexpr size_t kBoxes = 8;      // of a level, in one of the next

  CollisionBlocks() = default;
  CollisionBlocks(const std::vector<glm::vec3> &vertices, const std::vector<uint32_t> &indices);

  // `triangles(first, last)` for each block, in order, that `reaches(box)` lets through, as do all the boxes around it
  template <typename Reaches, typename Triangles> void visit(const Reaches &reaches, const Triangles &triangles) const {
    if (!m_levels.empty())
      visit(m_levels.size() - 1, 0, m_levels.back().size(), reaches, triangles);
  }

private:
  template <typename Reaches, typename Triangles>
  void visit(size_t level, size_t first, size_t last, const Reaches &reaches, const Triangles &triangles) const {
    const size_t each = level == 0 ? kTriangles : kBoxes;
    const size_t below = level == 0 ? m_triangles : m_levels[level - 1].size();
    for (size_t i = first; i < last; ++i) {
      if (!reaches(m_levels[level][i]))
        continue;
      const size_t from = i * each, to = from + each < below ? from + each : below;
      if (level == 0)
        triangles(from, to);
      else
        visit(level - 1, from, to, reaches, triangles);
    }
  }

  std::vector<std::vector<Box>> m_levels; // the blocks' first; the last has at most kBoxes
  size_t m_triangles = 0;
};
