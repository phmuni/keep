#pragma once
// A cascade of the sun's shadow, kept from frame to frame. Its map is a window onto an endless grid of tiles that lies
// still in the world, seen along the light: as the camera moves the window slides over it, and only the tiles that come
// into view are drawn. A tile keeps its place in the texture, which repeats, so nothing is ever copied to scroll.
// This is the bookkeeping (which tiles show what), with no GPU in it; renderFrameSun.cpp draws them.

#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

// Tiles from `from` up to, not including, `to`
struct TileRect {
  glm::ivec2 from{0}, to{0};
  bool empty() const { return to.x <= from.x || to.y <= from.y; }
  glm::ivec2 size() const { return empty() ? glm::ivec2(0) : to - from; }
  int count() const { return size().x * size().y; }
  TileRect and_(const TileRect &o) const { return {glm::max(from, o.from), glm::min(to, o.to)}; }
  bool contains(const glm::ivec2 &at) const { return at.x >= from.x && at.y >= from.y && at.x < to.x && at.y < to.y; }
  bool operator==(const TileRect &o) const { return from == o.from && to == o.to; }
};

// Where the tiles are in the world. While it is the same, so is what each of them shows.
struct ShadowGrid {
  static constexpr int kAcross = 16;          // tiles as wide as what a cascade covers
  static constexpr int kStored = kAcross + 2; // that a map has room for: wherever it starts, it touches no more
  glm::vec3 right{1.0f, 0.0f, 0.0f}, up{0.0f, 0.0f, -1.0f}, light{0.0f, -1.0f, 0.0f};
  float tile = 0.0f;                  // the side of one, in the world; 0: there is no grid
  float nearest = 0.0f, depth = 1.0f; // along the light: where the map's depth is 0, and how far to where it is 1

  // Of light that goes toward `light`, for a cascade that covers a sphere of `radius`
  static ShadowGrid along(const glm::vec3 &light, float radius);
  // Puts what is around `eye` within its depth: moved only when that has gone far from the middle, as all is then drawn
  // again. `before` is the last frame's grid.
  void placeDepth(const glm::vec3 &eye, float reach, const ShadowGrid &before);
  float drift(const glm::vec3 &eye) const; // how far it is from the middle of its depth, 1 being all of it

  glm::vec2 at(const glm::vec3 &world) const { return glm::vec2(glm::dot(world, right), glm::dot(world, up)) / tile; }
  TileRect around(const glm::vec3 &center, float radius) const;
  // What draws the tiles from `from`, `size` across, over all of a target
  glm::mat4 matrix(const glm::ivec2 &from, const glm::vec2 &size) const;
  bool operator==(const ShadowGrid &o) const {
    return right == o.right && up == o.up && light == o.light && tile == o.tile && nearest == o.nearest &&
           depth == o.depth;
  }
};

class ShadowTiles {
public:
  static constexpr int kStored = ShadowGrid::kStored;

  // What a tile has to show: the sums of what stands for each of its casters, so their order does not matter
  struct Content {
    uint64_t shapes = 0; // which, and where
    uint64_t levels = 0; // at which level of detail
    bool operator==(const Content &o) const { return shapes == o.shapes && levels == o.levels; }
  };

  void forget();
  void forget(const TileRect &rect); // these alone
  // Begins a frame that may draw the tiles of `area` (kStored across, at most)
  void begin(const TileRect &area, const Content &everywhere);
  void add(const TileRect &covered, const Content &caster);

  // The tiles of `needed` that show nothing yet or other shapes than they have to, as rectangles; `exact`: or those at
  // another level of detail
  std::vector<TileRect> outdated(const TileRect &needed, bool exact) const;
  // Of the others that are not as they should be, some to draw this frame, next to each other: around the one that has
  // waited the longest. At most `most` tiles. `needed` come after those that are about to be.
  TileRect patient(const TileRect &needed, int most);
  // They have been drawn
  void drawn(const TileRect &rect);
  // Changes every time the tile is drawn; 0 when it shows nothing
  uint32_t version(const glm::ivec2 &at) const;
  int shown(const TileRect &rect) const; // how many of them show something

  static int slotOf(const glm::ivec2 &at);
  // `rect` in the parts that lie together in the texture. Calls fn(part, page, place): the tile the texture begins with
  // there, and where in it the part is, in tiles.
  template <typename Fn> static void forEachPart(const TileRect &rect, Fn &&fn) {
    for (int y = pageOf(rect.from.y); y < rect.to.y; y += kStored)
      for (int x = pageOf(rect.from.x); x < rect.to.x; x += kStored) {
        const glm::ivec2 page(x, y);
        const TileRect part = rect.and_({page, page + kStored});
        if (!part.empty())
          fn(part, page, part.from - page);
      }
  }
  // Rectangles that cover all the tiles of `area` `wanted` says yes to and no other, unless they would be many: one
  // around them all then
  template <typename Wanted> static std::vector<TileRect> cover(const TileRect &area, Wanted &&wanted) {
    std::vector<TileRect> rects;
    for (int y = area.from.y; y < area.to.y; ++y)
      for (int x = area.from.x; x < area.to.x; ++x) {
        if (!wanted(glm::ivec2(x, y)))
          continue;
        const int first = x;
        while (x < area.to.x && wanted(glm::ivec2(x, y)))
          ++x;
        addRun(rects, {{first, y}, {x, y + 1}});
      }
    return merged(std::move(rects));
  }

private:
  struct Tile {
    glm::ivec2 at{0};
    Content shows, wanted;
    uint32_t version = 0; // 0: nothing
    int waited = 0;
  };
  static int pageOf(int tile);
  static void addRun(std::vector<TileRect> &rects, const TileRect &run);
  static std::vector<TileRect> merged(std::vector<TileRect> rects);
  bool shows(const Tile &tile, const glm::ivec2 &at) const { return tile.version != 0 && tile.at == at; }

  Tile m_tiles[kStored * kStored];
  TileRect m_area;
  uint32_t m_versions = 0;
};
