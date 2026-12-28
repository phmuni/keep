// The bookkeeping of the sun's kept shadow maps (shadowTiles.h): which tiles are drawn, when, and where they lie

#include "systems/render/shadowTiles.h"
#include "testing.h"
#include <set>
#include <vector>

namespace {
int countOf(const std::vector<TileRect> &rects) {
  int count = 0;
  for (const TileRect &rect : rects)
    count += rect.count();
  return count;
}
} // namespace

TEST_CASE(shadow_tiles_draw_only_what_comes_into_view) {
  ShadowTiles tiles;
  const auto frame = [&](const TileRect &needed) {
    tiles.begin(needed, {});
    const std::vector<TileRect> rects = tiles.outdated(needed, true);
    for (const TileRect &rect : rects)
      tiles.drawn(rect);
    CHECK(tiles.outdated(needed, true).empty());
    return countOf(rects);
  };
  CHECK_EQ(frame({{-3, -2}, {7, 5}}), 70);
  CHECK_EQ(frame({{-3, -2}, {7, 5}}), 0);
  CHECK_EQ(frame({{-2, -2}, {8, 5}}), 7);  // a column
  CHECK_EQ(frame({{-2, -1}, {8, 6}}), 10); // a row
  CHECK_EQ(frame({{-1, 0}, {9, 7}}), 16);  // both
  CHECK_EQ(frame({{-2, 0}, {8, 7}}), 1);   // back, where all but a corner is still there
  // Far enough for others to have taken their places
  CHECK_EQ(frame({{16, 0}, {26, 7}}), 70);
  CHECK_EQ(frame({{-2, 0}, {8, 7}}), 70);
  tiles.forget();
  CHECK_EQ(frame({{-2, 0}, {8, 7}}), 70);
}

TEST_CASE(shadow_tiles_change_with_their_casters) {
  ShadowTiles tiles;
  const TileRect needed{{0, 0}, {10, 10}};
  tiles.begin(needed, {});
  tiles.add({{2, 2}, {4, 4}}, {5, 1});
  tiles.drawn(needed);
  const uint32_t before = tiles.version({2, 2}), other = tiles.version({9, 9});
  CHECK(before != 0 && other != 0 && before != other);
  CHECK_EQ(tiles.version({12, 2}), 0u);
  // It moves by a tile: where it was and where it is, and nothing else
  tiles.begin(needed, {});
  tiles.add({{3, 2}, {5, 4}}, {6, 1});
  std::vector<TileRect> rects = tiles.outdated(needed, false);
  CHECK_EQ(countOf(rects), 6);
  for (const TileRect &rect : rects)
    tiles.drawn(rect);
  CHECK(tiles.version({2, 2}) != before);
  CHECK_EQ(tiles.version({9, 9}), other);
  // Only another level of detail: it can wait, unless it has to be exact
  tiles.begin(needed, {});
  tiles.add({{3, 2}, {5, 4}}, {6, 2});
  CHECK(tiles.outdated(needed, false).empty());
  CHECK_EQ(countOf(tiles.outdated(needed, true)), 4);
  int drawn = 0, frames = 0;
  for (; frames < 10; ++frames) {
    const TileRect rect = tiles.patient(needed, 3);
    if (rect.empty())
      break;
    CHECK(rect.count() <= 3);
    drawn += rect.count();
    tiles.drawn(rect);
  }
  CHECK_EQ(drawn, 4);
  CHECK(tiles.outdated(needed, true).empty());
}

// What the camera is about to need is drawn before what is only a little too coarse
TEST_CASE(shadow_tiles_get_ready_for_what_comes_next) {
  ShadowTiles tiles;
  const TileRect needed{{0, 0}, {4, 4}}, area{{-1, -1}, {5, 5}};
  tiles.begin(area, {});
  tiles.drawn(needed);
  tiles.begin(area, {0, 7}); // all are at another level
  for (int left = 20; left > 0;) {
    const TileRect rect = tiles.patient(needed, 4);
    CHECK(!rect.empty());
    if (rect.empty())
      break;
    for (int y = rect.from.y; y < rect.to.y; ++y)
      for (int x = rect.from.x; x < rect.to.x; ++x)
        left -= needed.contains({x, y}) ? 0 : 1;
    CHECK(!needed.contains(rect.from) || !needed.contains(rect.to - 1));
    tiles.drawn(rect);
  }
}

TEST_CASE(shadow_tiles_each_have_a_place) {
  // Wherever a map's worth of tiles begins, no two share a place, and the parts say where each lies
  for (const glm::ivec2 from : {glm::ivec2(0), glm::ivec2(-7, 5), glm::ivec2(-18, -19), glm::ivec2(1000, -1001)}) {
    const TileRect rect{from, from + ShadowTiles::kStored};
    std::set<int> places;
    int covered = 0;
    ShadowTiles::forEachPart(rect, [&](const TileRect &part, const glm::ivec2 &page, const glm::ivec2 &place) {
      covered += part.count();
      CHECK_EQ(((page.x % ShadowTiles::kStored) + ShadowTiles::kStored) % ShadowTiles::kStored, 0);
      CHECK(place.x >= 0 && place.y >= 0 && place.x + part.size().x <= ShadowTiles::kStored &&
            place.y + part.size().y <= ShadowTiles::kStored);
      CHECK_EQ(ShadowTiles::slotOf(part.from), place.y * ShadowTiles::kStored + place.x);
    });
    for (int y = rect.from.y; y < rect.to.y; ++y)
      for (int x = rect.from.x; x < rect.to.x; ++x)
        places.insert(ShadowTiles::slotOf({x, y}));
    CHECK_EQ(covered, rect.count());
    CHECK_EQ(places.size(), static_cast<size_t>(ShadowTiles::kStored * ShadowTiles::kStored));
  }
}

TEST_CASE(shadow_grid_says_where_things_are) {
  ShadowGrid grid = ShadowGrid::along(glm::normalize(glm::vec3(-0.6f, -1.0f, 0.3f)), 8.0f);
  CHECK_NEAR(grid.tile, 1.0f, 1e-5f);
  grid.placeDepth(glm::vec3(5.0f, 1.0f, 2.0f), 100.0f, ShadowGrid());
  const glm::vec3 place(12.3f, 4.5f, -6.7f);
  const TileRect around = grid.around(place, 0.0f);
  CHECK_EQ(around.count(), 1);
  // In the middle of the picture of its tile, as far along the light as it is
  const glm::vec4 clip = grid.matrix(around.from, glm::vec2(1.0f)) * glm::vec4(place, 1.0f);
  const glm::vec2 inside = grid.at(place) - glm::vec2(around.from);
  CHECK_NEAR(clip.x, inside.x * 2.0f - 1.0f, 1e-3f);
  CHECK_NEAR(clip.y, inside.y * 2.0f - 1.0f, 1e-3f);
  CHECK_NEAR(clip.z, (glm::dot(place, grid.light) - grid.nearest) / grid.depth, 1e-5f);
  // The depth stays put while the eye is near its middle, and follows it when it goes far
  ShadowGrid next = ShadowGrid::along(grid.light, 8.0f);
  next.placeDepth(glm::vec3(105.0f, 20.0f, 2.0f), 100.0f, grid);
  CHECK(next == grid);
  next.placeDepth(glm::vec3(0.0f, -4000.0f, 0.0f), 100.0f, grid);
  CHECK(!(next == grid));
}
