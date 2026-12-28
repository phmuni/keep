#include "rendering/resources/innerBlocks.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace {
constexpr int kLongestSide = 48; // cells along the shape's longest side
constexpr int kMostBlocks = 3;
constexpr int kMostTries = 6;
constexpr float kLeastShare = 0.15f; // of the first box's cells, that another must have
constexpr int kRays = 1024;
constexpr int kMostEscapes = 4; // rays that find nothing: a crack between two parts that touch

enum class Cell : uint8_t { Empty, Surface, Outside, Taken };

struct Grid {
  glm::vec3 origin{0.0f};
  float bottom = 0.0f; // the shape's
  float cell = 1.0f;
  glm::ivec3 size{0};
  std::vector<Cell> cells;
  // The triangles that touch each: `touching` holds those of cell i from first[i] to first[i + 1]
  std::vector<uint32_t> first, touching;

  size_t at(int x, int y, int z) const {
    return (static_cast<size_t>(z) * static_cast<size_t>(size.y) + static_cast<size_t>(y)) *
               static_cast<size_t>(size.x) +
           static_cast<size_t>(x);
  }
  bool holds(const glm::ivec3 &p) const {
    return p.x >= 0 && p.y >= 0 && p.z >= 0 && p.x < size.x && p.y < size.y && p.z < size.z;
  }
};

// Whether a triangle, with its corners from the center of a cube of half side `half`, touches it
bool touches(const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c, float half) {
  const auto apart = [&](const glm::vec3 &axis) {
    const float pa = glm::dot(a, axis), pb = glm::dot(b, axis), pc = glm::dot(c, axis);
    const float reach = half * (std::abs(axis.x) + std::abs(axis.y) + std::abs(axis.z));
    return std::min({pa, pb, pc}) > reach || std::max({pa, pb, pc}) < -reach;
  };
  const glm::vec3 edges[] = {b - a, c - b, a - c};
  if (apart(glm::cross(edges[0], edges[1])))
    return false;
  for (const glm::vec3 &edge : edges)
    if (apart({0.0f, -edge.z, edge.y}) || apart({edge.z, 0.0f, -edge.x}) || apart({-edge.y, edge.x, 0.0f}))
      return false;
  return true; // (the cells tried are those of its bounds, so the cube's own axes hold)
}

bool fill(Grid &grid, const std::vector<glm::vec3> &positions, const std::vector<uint32_t> &indices) {
  glm::vec3 low(std::numeric_limits<float>::max()), high(-std::numeric_limits<float>::max());
  for (uint32_t index : indices) {
    low = glm::min(low, positions[index]);
    high = glm::max(high, positions[index]);
  }
  const glm::vec3 extent = high - low;
  const float longest = std::max({extent.x, extent.y, extent.z});
  if (!(longest > 0.0f) || !std::isfinite(longest))
    return false;
  grid.cell = longest / static_cast<float>(kLongestSide);
  grid.origin = low - grid.cell * 1.5f; // an empty cell all around, for the outside to reach every side
  grid.bottom = low.y;
  grid.size = glm::ivec3(glm::ceil(extent / grid.cell)) + 3;
  grid.cells.assign(grid.at(0, 0, grid.size.z), Cell::Empty);

  std::vector<std::pair<uint32_t, uint32_t>> pairs; // cell, triangle
  const float half = grid.cell * 0.5f * 1.001f;
  for (size_t i = 0; i + 2 < indices.size(); i += 3) {
    const glm::vec3 &a = positions[indices[i]], &b = positions[indices[i + 1]], &c = positions[indices[i + 2]];
    const glm::ivec3 from = glm::max(
        glm::ivec3(glm::floor((glm::min(a, glm::min(b, c)) - grid.origin) / grid.cell - 0.001f)), glm::ivec3(0));
    const glm::ivec3 to = glm::min(
        glm::ivec3(glm::floor((glm::max(a, glm::max(b, c)) - grid.origin) / grid.cell + 0.001f)), grid.size - 1);
    const bool one = from == to;
    for (int z = from.z; z <= to.z; ++z)
      for (int y = from.y; y <= to.y; ++y)
        for (int x = from.x; x <= to.x; ++x) {
          const glm::vec3 center = grid.origin + (glm::vec3(x, y, z) + 0.5f) * grid.cell;
          if (!one && !touches(a - center, b - center, c - center, half))
            continue;
          const size_t cell = grid.at(x, y, z);
          grid.cells[cell] = Cell::Surface;
          pairs.push_back({static_cast<uint32_t>(cell), static_cast<uint32_t>(i / 3)});
        }
  }
  grid.first.assign(grid.cells.size() + 1, 0);
  for (const auto &[cell, triangle] : pairs)
    ++grid.first[cell + 1];
  for (size_t i = 1; i < grid.first.size(); ++i)
    grid.first[i] += grid.first[i - 1];
  std::vector<uint32_t> next(grid.first.begin(), grid.first.end() - 1);
  grid.touching.resize(pairs.size());
  for (const auto &[cell, triangle] : pairs)
    grid.touching[next[cell]++] = triangle;
  return true;
}

constexpr glm::ivec3 kSides[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};

// All that is reached from the grid's corner but not from below: a house stands on the ground, which closes it
void markOutside(Grid &grid) {
  std::vector<glm::ivec3> open = {glm::ivec3(0)};
  grid.cells[0] = Cell::Outside;
  while (!open.empty()) {
    const glm::ivec3 at = open.back();
    open.pop_back();
    for (const glm::ivec3 &side : kSides) {
      const glm::ivec3 next = at + side;
      const bool under = at.x > 0 && at.z > 0 && at.x < grid.size.x - 1 && at.z < grid.size.z - 1;
      if (at.y == 0 && side.y > 0 && under)
        continue;
      if (!grid.holds(next) || grid.cells[grid.at(next.x, next.y, next.z)] != Cell::Empty)
        continue;
      grid.cells[grid.at(next.x, next.y, next.z)] = Cell::Outside;
      open.push_back(next);
    }
  }
  for (int z = 0; z < grid.size.z; ++z) // and what is under it is no part of it
    for (int x = 0; x < grid.size.x; ++x)
      grid.cells[grid.at(x, 0, z)] = Cell::Outside;
}

struct Box {
  glm::ivec3 low{0}, high{0}; // `high` is past the last
  int cells = 0;
};

// The largest box of empty cells: for each run of layers, the largest rectangle of what is empty in all of them
Box largestBox(const Grid &grid) {
  Box best;
  std::vector<uint8_t> clear(static_cast<size_t>(grid.size.x) * grid.size.y);
  std::vector<int> depth(static_cast<size_t>(grid.size.x));
  std::vector<std::pair<int, int>> stack; // where it starts, how deep it is
  for (int from = 0; from < grid.size.z; ++from) {
    std::fill(clear.begin(), clear.end(), uint8_t(1));
    for (int to = from; to < grid.size.z; ++to) {
      bool any = false;
      for (size_t i = 0; i < clear.size(); ++i) {
        clear[i] = clear[i] && grid.cells[grid.at(0, 0, to) + i] == Cell::Empty;
        any = any || clear[i];
      }
      if (!any)
        break;
      const int layers = to - from + 1;
      std::fill(depth.begin(), depth.end(), 0);
      for (int y = 0; y < grid.size.y; ++y) {
        stack.clear();
        for (int x = 0; x <= grid.size.x; ++x) {
          int here = 0;
          if (x < grid.size.x) {
            int &column = depth[static_cast<size_t>(x)];
            column = clear[static_cast<size_t>(y) * grid.size.x + x] ? column + 1 : 0;
            here = column;
          }
          int start = x;
          while (!stack.empty() && stack.back().second >= here) {
            const auto [left, deep] = stack.back();
            stack.pop_back();
            if (const int cells = (x - left) * deep * layers; cells > best.cells)
              best = {{left, y - deep + 1, from}, {x, y + 1, to + 1}, cells};
            start = left;
          }
          if (here > 0)
            stack.push_back({start, here});
        }
      }
    }
  }
  return best;
}

// Whether a ray out of the shape meets a side of it that is drawn from out there
bool isStopped(const Grid &grid, const std::vector<glm::vec3> &positions, const std::vector<uint32_t> &indices,
               const glm::vec3 &from, const glm::vec3 &way) {
  glm::ivec3 at(glm::floor((from - grid.origin) / grid.cell));
  glm::vec3 next, step;
  for (int k = 0; k < 3; ++k) {
    const float edge = grid.origin[k] + static_cast<float>(at[k] + (way[k] > 0.0f ? 1 : 0)) * grid.cell;
    next[k] = std::abs(way[k]) > 1e-9f ? (edge - from[k]) / way[k] : std::numeric_limits<float>::max();
    step[k] = std::abs(way[k]) > 1e-9f ? grid.cell / std::abs(way[k]) : 0.0f;
  }
  while (grid.holds(at)) {
    const size_t cell = grid.at(at.x, at.y, at.z);
    for (uint32_t i = grid.first[cell]; i < grid.first[cell + 1]; ++i) {
      const uint32_t *corner = &indices[static_cast<size_t>(grid.touching[i]) * 3];
      const glm::vec3 &a = positions[corner[0]];
      const glm::vec3 u = positions[corner[1]] - a, v = positions[corner[2]] - a;
      const glm::vec3 across = glm::cross(way, v);
      const float facing = glm::dot(u, across); // below 0: the ray leaves through its back
      if (facing > -1e-20f)
        continue;
      const glm::vec3 offset = from - a, turned = glm::cross(offset, u);
      const float s = glm::dot(offset, across) / facing, t = glm::dot(way, turned) / facing;
      if (s >= -1e-4f && t >= -1e-4f && s + t <= 1.0001f && glm::dot(v, turned) / facing > 0.0f)
        return true;
    }
    const int k = next.x < next.y ? (next.x < next.z ? 0 : 2) : (next.y < next.z ? 1 : 2);
    at[k] += way[k] > 0.0f ? 1 : -1;
    next[k] += step[k];
  }
  return false;
}

// Whether the shape hides a box from all around but below (or, `below`, from there): rays from all over the box, each
// its own way
bool isHidden(const Grid &grid, const std::vector<glm::vec3> &positions, const std::vector<uint32_t> &indices,
              const Box &box, bool below = false) {
  const glm::vec3 low(box.low), size(box.high - box.low);
  const auto turns = [](int i, double by) { return static_cast<float>(std::fmod(0.5 + by * i, 1.0)); };
  int escapes = 0;
  for (int i = 0; i < kRays; ++i) {
    const glm::vec3 inside(turns(i, 0.8191725134), turns(i, 0.6710436067), turns(i, 0.5497004779));
    const float y = 1.0f - (static_cast<float>(i) + 0.5f) / static_cast<float>(kRays); // not down
    const float around = turns(i, 0.6180339887) * 6.2831853f, r = std::sqrt(std::max(1.0f - y * y, 0.0f));
    const glm::vec3 way(r * std::cos(around), below ? -y : y, r * std::sin(around));
    glm::vec3 from = grid.origin + (low + size * inside) * grid.cell;
    from.y = std::max(from.y, grid.bottom);
    if (!isStopped(grid, positions, indices, from, way) && ++escapes > kMostEscapes)
      return false;
  }
  return true;
}
} // namespace

InnerBlocks innerBlocksOf(const std::vector<glm::vec3> &positions, const std::vector<uint32_t> &indices) {
  InnerBlocks result;
  Grid grid;
  if (indices.size() < 3 || !fill(grid, positions, indices))
    return result;
  markOutside(grid);
  result.within.resize(grid.cells.size());
  for (size_t i = 0; i < grid.cells.size(); ++i)
    result.within[i] = grid.cells[i] != Cell::Outside;
  int first = 0;
  for (int blocks = 0, tries = 0; blocks < kMostBlocks && tries < kMostTries; ++tries) {
    const Box box = largestBox(grid);
    const glm::ivec3 size = box.high - box.low;
    if (box.cells == 0 || static_cast<float>(box.cells) < static_cast<float>(first) * kLeastShare ||
        std::min({size.x, size.y, size.z}) < 2)
      break;
    first = std::max(first, box.cells);
    for (int z = box.low.z; z < box.high.z; ++z)
      for (int y = box.low.y; y < box.high.y; ++y)
        for (int x = box.low.x; x < box.high.x; ++x)
          grid.cells[grid.at(x, y, z)] = Cell::Taken;
    if (!isHidden(grid, positions, indices, box))
      continue;
    ++blocks;
    result.openBelow = result.openBelow || !isHidden(grid, positions, indices, box, true);

    const uint32_t base = static_cast<uint32_t>(result.positions.size());
    glm::vec3 low = grid.origin + glm::vec3(box.low) * grid.cell;
    low.y = std::max(low.y, grid.bottom);
    const glm::vec3 high = grid.origin + glm::vec3(box.high) * grid.cell;
    for (int corner = 0; corner < 8; ++corner)
      result.positions.push_back(
          {corner & 1 ? high.x : low.x, corner & 2 ? high.y : low.y, corner & 4 ? high.z : low.z});
    // (No bottom: from below, the shape may well be open)
    for (uint32_t corner : {0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5, 2, 6, 7, 2, 7, 3, 0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6})
      result.indices.push_back(base + corner);
  }
  if (result.empty())
    return {};
  result.origin = grid.origin;
  result.cell = grid.cell;
  result.size = grid.size;
  result.bottom = grid.bottom;
  return result;
}

bool InnerBlocks::holds(const glm::vec3 &at) const {
  const glm::vec3 place = (at - origin) / cell;
  if (!(place.x >= 0.0f && place.y >= 0.0f && place.z >= 0.0f) || place.x >= static_cast<float>(size.x) ||
      place.y >= static_cast<float>(size.y) || place.z >= static_cast<float>(size.z))
    return false;
  const glm::ivec3 p(place);
  return within[(static_cast<size_t>(p.z) * static_cast<size_t>(size.y) + static_cast<size_t>(p.y)) *
                    static_cast<size_t>(size.x) +
                static_cast<size_t>(p.x)];
}
