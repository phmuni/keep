// See shadowTiles.h

#include "systems/render/shadowTiles.h"
#include "gpu/gpu.h"
#include <algorithm>
#include <cmath>

namespace {
// Rectangles to draw apart before one around them all costs less: a caster is drawn in each it reaches
constexpr size_t kMostRects = 6;
} // namespace

ShadowGrid ShadowGrid::along(const glm::vec3 &light, float radius) {
  ShadowGrid grid;
  const glm::vec3 up = std::abs(light.y) > 0.99f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
  grid.light = light;
  grid.right = glm::normalize(glm::cross(light, up));
  grid.up = glm::cross(grid.right, light);
  grid.tile = 2.0f * radius / static_cast<float>(kAcross);
  return grid;
}

void ShadowGrid::placeDepth(const glm::vec3 &eye, float reach, const ShadowGrid &before) {
  const float at = glm::dot(eye, light);
  // Of 1024 units 16 bits tell 1.6 cm, half of the least bias. What casts from further toward the sun is drawn at the
  // near end; a GPU that cannot has to hold it
  depth = std::max(gpu::limits().depthClamp ? 1024.0f : 2048.0f, reach * 5.0f);
  if (before.light == light && before.depth == depth && before.drift(eye) < 0.25f)
    nearest = before.nearest;
  else
    nearest = std::round(at) - depth * 0.5f;
}

float ShadowGrid::drift(const glm::vec3 &eye) const {
  return std::abs(glm::dot(eye, light) - nearest - depth * 0.5f) / depth;
}

TileRect ShadowGrid::around(const glm::vec3 &center, float radius) const {
  const glm::vec2 middle = at(center);
  const float reach = radius / tile;
  // (what is astronomically far stays within what an integer holds)
  const auto whole = [](const glm::vec2 &v) { return glm::ivec2(glm::clamp(v, -1e9f, 1e9f)); };
  return {whole(glm::floor(middle - reach)), whole(glm::floor(middle + reach)) + 1};
}

glm::mat4 ShadowGrid::matrix(const glm::ivec2 &from, const glm::vec2 &size) const {
  const glm::vec2 scale = 2.0f / (size * tile);
  const glm::vec2 offset = -2.0f * glm::vec2(from) / size - 1.0f;
  const glm::vec3 x = right * scale.x, y = up * scale.y, z = light / depth;
  return glm::mat4(glm::vec4(x.x, y.x, z.x, 0.0f), glm::vec4(x.y, y.y, z.y, 0.0f), glm::vec4(x.z, y.z, z.z, 0.0f),
                   glm::vec4(offset, -nearest / depth, 1.0f));
}

int ShadowTiles::pageOf(int tile) { return (tile >= 0 ? tile / kStored : -((kStored - 1 - tile) / kStored)) * kStored; }

int ShadowTiles::slotOf(const glm::ivec2 &at) { return (at.y - pageOf(at.y)) * kStored + (at.x - pageOf(at.x)); }

void ShadowTiles::forget() {
  for (Tile &tile : m_tiles)
    tile.version = 0;
}

void ShadowTiles::forget(const TileRect &rect) {
  for (int y = rect.from.y; y < rect.to.y; ++y)
    for (int x = rect.from.x; x < rect.to.x; ++x)
      if (Tile &tile = m_tiles[slotOf({x, y})]; tile.at == glm::ivec2(x, y))
        tile.version = 0;
}

void ShadowTiles::begin(const TileRect &area, const Content &everywhere) {
  m_area = area;
  for (int y = area.from.y; y < area.to.y; ++y)
    for (int x = area.from.x; x < area.to.x; ++x)
      m_tiles[slotOf({x, y})].wanted = everywhere;
}

void ShadowTiles::add(const TileRect &covered, const Content &caster) {
  const TileRect rect = covered.and_(m_area);
  for (int y = rect.from.y; y < rect.to.y; ++y)
    for (int x = rect.from.x; x < rect.to.x; ++x) {
      Content &wanted = m_tiles[slotOf({x, y})].wanted;
      wanted.shapes += caster.shapes;
      wanted.levels += caster.levels;
    }
}

std::vector<TileRect> ShadowTiles::outdated(const TileRect &needed, bool exact) const {
  return cover(needed, [&](const glm::ivec2 &at) {
    const Tile &tile = m_tiles[slotOf(at)];
    return !shows(tile, at) || tile.shows.shapes != tile.wanted.shapes ||
           (exact && tile.shows.levels != tile.wanted.levels);
  });
}

TileRect ShadowTiles::patient(const TileRect &needed, int most) {
  const auto stale = [&](const glm::ivec2 &at) {
    const Tile &tile = m_tiles[slotOf(at)];
    return !shows(tile, at) || !(tile.shows == tile.wanted);
  };
  int longest = -1;
  glm::ivec2 first(0);
  for (int y = m_area.from.y; y < m_area.to.y; ++y)
    for (int x = m_area.from.x; x < m_area.to.x; ++x) {
      Tile &tile = m_tiles[slotOf({x, y})];
      if (!stale({x, y})) {
        tile.waited = 0;
        continue;
      }
      ++tile.waited;
      // One the camera is about to need goes before those that only are a little more or less detailed than it asks
      const int turn = tile.waited + (needed.contains({x, y}) ? 0 : 1 << 20);
      if (turn > longest) {
        longest = turn;
        first = {x, y};
      }
    }
  if (longest < 0)
    return {};
  // Along the row or along the column, whichever has more to do
  const auto grow = [&](const glm::ivec2 &step) {
    TileRect rect{first, first + 1};
    while (rect.count() < most && m_area.contains(rect.to - 1 + step) && stale(rect.to - 1 + step))
      rect.to += step;
    while (rect.count() < most && m_area.contains(rect.from - step) && stale(rect.from - step))
      rect.from -= step;
    return rect;
  };
  const TileRect row = grow({1, 0}), column = grow({0, 1});
  return row.count() >= column.count() ? row : column;
}

void ShadowTiles::drawn(const TileRect &rect) {
  for (int y = rect.from.y; y < rect.to.y; ++y)
    for (int x = rect.from.x; x < rect.to.x; ++x) {
      Tile &tile = m_tiles[slotOf({x, y})];
      tile.at = {x, y};
      tile.shows = tile.wanted;
      tile.waited = 0;
      m_versions = m_versions == ~0u ? 1 : m_versions + 1;
      tile.version = m_versions;
    }
}

int ShadowTiles::shown(const TileRect &rect) const {
  int count = 0;
  for (int y = rect.from.y; y < rect.to.y; ++y)
    for (int x = rect.from.x; x < rect.to.x; ++x)
      count += version({x, y}) != 0 ? 1 : 0;
  return count;
}

uint32_t ShadowTiles::version(const glm::ivec2 &at) const {
  const Tile &tile = m_tiles[slotOf(at)];
  return shows(tile, at) ? tile.version : 0;
}

void ShadowTiles::addRun(std::vector<TileRect> &rects, const TileRect &run) {
  for (TileRect &rect : rects)
    if (rect.to.y == run.from.y && rect.from.x == run.from.x && rect.to.x == run.to.x) {
      rect.to.y = run.to.y;
      return;
    }
  rects.push_back(run);
}

std::vector<TileRect> ShadowTiles::merged(std::vector<TileRect> rects) {
  if (rects.size() <= kMostRects)
    return rects;
  TileRect all = rects[0];
  for (const TileRect &rect : rects)
    all = {glm::min(all.from, rect.from), glm::max(all.to, rect.to)};
  return {all};
}
