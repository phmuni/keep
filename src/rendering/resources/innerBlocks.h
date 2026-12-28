#pragma once
// Boxes that fit inside a closed shape. A detailed house takes too long to draw on the CPU to find out what it hides,
// but a few boxes within its walls hide nearly as much, and never anything that shows: they are behind the walls from
// wherever they are seen from outside. What is inside the shape itself is another matter (through a window, or from
// below), so it also tells which places are.

#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

struct InnerBlocks {
  std::vector<glm::vec3> positions; // 8 for each box
  std::vector<uint32_t> indices;    // 30 for each, facing out: all sides but the bottom

  bool openBelow = false; // from under it, what is inside is seen
  // The places in the shape or on its surface, a bit for each cell of a grid
  glm::vec3 origin{0.0f};
  float cell = 1.0f;
  glm::ivec3 size{0};
  std::vector<bool> within;

  // Whether a place is in the shape, or in its walls
  bool holds(const glm::vec3 &at) const;
  // Whether the boxes hide what they cover from an eye there
  bool hideFrom(const glm::vec3 &eye) const { return !holds(eye) && !(openBelow && eye.y < bottom); }
  float bottom = 0.0f; // the shape's
  bool empty() const { return indices.empty(); }
};

// Those of the shape the triangles make; none when it is open, thin, or what closes it can be seen through (bars, walls
// that face in). Any thread.
InnerBlocks innerBlocksOf(const std::vector<glm::vec3> &positions, const std::vector<uint32_t> &indices);
