// Decals that fold at corners (systems/render/decalFold.h): the picture goes from surface to surface as paper would, as
// long on one side as on the other, and only where it is seen.

#include "components/componentJson.h"
#include "components/decal.h"
#include "components/hidden.h"
#include "describe.h"
#include "engine/engine.h"
#include "systems/render/decalFold.h"
#include "systems/render/renderSystem.h"
#include "systems/scene/transformSystem.h"
#include "testing.h"
#include <chrono>
#include <functional>
#include <glm/gtc/matrix_transform.hpp>

namespace {
using decals::FoldedTriangle;
using decals::FoldTriangle;
constexpr float kPi = 3.14159265f;

struct Scene {
  std::vector<FoldTriangle> triangles;
  int count = 0;

  void triangle(const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c, const glm::vec3 &facing,
                bool bothSides = false) {
    FoldTriangle made;
    const glm::vec3 at[3] = {a, b, c};
    for (int k = 0; k < 3; ++k) {
      made.world[k] = made.corners[k].position = at[k];
      made.corners[k].normal = facing;
    }
    made.facing = facing;
    made.surface = count;
    made.bothSides = bothSides;
    triangles.push_back(made);
  }
  void quad(const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c, const glm::vec3 &d, const glm::vec3 &facing,
            bool bothSides = false) {
    triangle(a, b, c, facing, bothSides);
    triangle(a, c, d, facing, bothSides);
  }
  // A closed box, as a surface of its own
  void box(const glm::vec3 &low, const glm::vec3 &high) {
    for (int axis = 0; axis < 3; ++axis)
      for (float side : {-1.0f, 1.0f}) {
        const int u = (axis + 1) % 3, v = (axis + 2) % 3;
        glm::vec3 corner[4], facing(0.0f);
        facing[axis] = side;
        for (int k = 0; k < 4; ++k) {
          corner[k][axis] = side < 0.0f ? low[axis] : high[axis];
          corner[k][u] = k == 1 || k == 2 ? high[u] : low[u];
          corner[k][v] = k >= 2 ? high[v] : low[v];
        }
        quad(corner[0], corner[1], corner[2], corner[3], facing);
      }
    ++count;
  }
  // Rows of points, each joined to the next
  void grid(int across, int down, const std::function<glm::vec3(float, float)> &at,
            const std::function<glm::vec3(const glm::vec3 &)> &facing) {
    for (int y = 0; y < down; ++y)
      for (int x = 0; x < across; ++x) {
        const auto point = [&](int i, int j) { return at(float(i) / across, float(j) / down); };
        const glm::vec3 a = point(x, y), b = point(x + 1, y), c = point(x + 1, y + 1), d = point(x, y + 1);
        quad(a, b, c, d, facing((a + c) * 0.5f));
      }
    ++count;
  }
};

using Test = std::function<bool(const glm::vec3 &)>;

float areaOf(const std::vector<FoldedTriangle> &folded, const Test &where = nullptr) {
  float area = 0.0f;
  for (const FoldedTriangle &made : folded) {
    const glm::vec3 a = made.vertices[0].position, b = made.vertices[1].position, c = made.vertices[2].position;
    if (!where || where((a + b + c) / 3.0f))
      area += 0.5f * glm::length(glm::cross(b - a, c - a));
  }
  return area;
}

// Of the picture's, that is on some triangle
float pictureOf(const std::vector<FoldedTriangle> &folded) {
  float area = 0.0f;
  for (const FoldedTriangle &made : folded) {
    const glm::vec2 a = made.vertices[0].uv, b = made.vertices[1].uv, c = made.vertices[2].uv;
    area += 0.5f * std::abs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
  }
  return area;
}

// How much longer or shorter the picture is than it should be, at the worst: 1 is exact
float worstStretch(const std::vector<FoldedTriangle> &folded, const glm::vec2 &size, const Test &where = nullptr) {
  float worst = 1.0f;
  for (const FoldedTriangle &made : folded)
    for (int k = 0; k < 3; ++k) {
      const DecalVertex &a = made.vertices[k], &b = made.vertices[(k + 1) % 3];
      const float world = glm::distance(a.position, b.position), paper = glm::length((a.uv - b.uv) * size);
      if (world > 2e-3f && (!where || where(a.position)))
        worst = std::max(worst, std::max(paper / world, world / std::max(paper, 1e-6f)));
    }
  return worst;
}

glm::vec2 uvAt(const std::vector<FoldedTriangle> &folded, const glm::vec3 &point) {
  float least = 1e9f;
  glm::vec2 uv(-9.0f);
  for (const FoldedTriangle &made : folded) {
    const glm::vec3 a = made.vertices[0].position, ab = made.vertices[1].position - a,
                    ac = made.vertices[2].position - a, normal = glm::cross(ab, ac), ap = point - a;
    const float area2 = glm::dot(normal, normal);
    if (area2 < 1e-16f)
      continue;
    const float v = glm::dot(glm::cross(ap, ac), normal) / area2, w = glm::dot(glm::cross(ab, ap), normal) / area2;
    const float off = std::abs(glm::dot(ap, normal)) / std::sqrt(area2);
    if (v < -1e-3f || w < -1e-3f || v + w > 1.001f || off > 1e-3f || off >= least)
      continue;
    least = off;
    uv = made.vertices[0].uv + (made.vertices[1].uv - made.vertices[0].uv) * v +
         (made.vertices[2].uv - made.vertices[0].uv) * w;
  }
  return uv;
}

const glm::vec3 kUp(0, 1, 0), kFront(0, 0, 1);

// Floor from x, z -5 to 5 with its top at 0, and a wall whose face is at z = 0, seen from +z
void room(Scene &scene, float wallBottom) {
  scene.box(glm::vec3(-5, -1, -5), glm::vec3(5, 0, 5));
  scene.box(glm::vec3(-4, wallBottom, -0.3f), glm::vec3(4, 3, 0));
}
} // namespace

TEST_CASE(decal_fold_goes_from_a_floor_up_a_wall) {
  // Standing on the floor, sunk in it, and a hair above it, as things are placed by hand
  for (float bottom : {0.0f, -0.5f, 0.002f}) {
    Scene scene;
    room(scene, bottom);
    const glm::vec2 size(1.0f, 2.0f);
    // 0.4 from the wall: 1.4 of its 2 on the floor, 0.6 up the wall
    const auto folded = decals::fold(decals::boxAt(glm::vec3(0.3f, 0, 0.4f), kUp, 0.0f, size, 0.5f), scene.triangles);
    CHECK_NEAR(areaOf(folded), 2.0f, 5e-3f);
    CHECK_NEAR(areaOf(folded, [](const glm::vec3 &p) { return p.y > 0.003f; }), 0.6f, 5e-3f);
    CHECK_NEAR(areaOf(folded, [](const glm::vec3 &p) { return p.z < -1e-3f; }), 0.0f, 1e-5f); // nothing behind the wall
    CHECK_NEAR(areaOf(folded, [](const glm::vec3 &p) { return p.y < -1e-3f; }), 0.0f, 1e-5f); // nor under the floor
    CHECK_NEAR(worstStretch(folded, size), 1.0f, 1e-2f);
    // Its top is -Z: up the wall it goes on to the top
    CHECK_NEAR(uvAt(folded, glm::vec3(0.3f, 0, 0.4f)), glm::vec2(0.5f, 0.5f), 5e-3f);
    CHECK_NEAR(uvAt(folded, glm::vec3(0.3f, 0.5f, 0)), glm::vec2(0.5f, 0.5f + 0.9f / 2.0f), 5e-3f);
    // And back down from the wall
    const auto down = decals::fold(decals::boxAt(glm::vec3(0, 0.4f, 0), kFront, 0.0f, size, 0.5f), scene.triangles);
    CHECK_NEAR(areaOf(down), 2.0f, 5e-3f);
    CHECK_NEAR(areaOf(down, [](const glm::vec3 &p) { return p.z > 1e-3f; }), 0.6f, 5e-3f);
    CHECK_NEAR(uvAt(down, glm::vec3(0, 0, 0.5f)), glm::vec2(0.5f, 0.5f - 0.9f / 2.0f), 5e-3f);
  }
}

TEST_CASE(decal_fold_goes_over_edges) {
  Scene scene;
  scene.box(glm::vec3(-3, 0, -3), glm::vec3(3, 1, 3)); // a table
  const glm::vec2 size(1.0f, 1.0f);
  // Turned by any angle it is as large as it should be, over the edge and on the side
  for (float turn : {0.0f, 30.0f, 45.0f, 200.0f}) {
    const auto folded = decals::fold(decals::boxAt(glm::vec3(2.8f, 1, 0), kUp, turn, size, 0.5f), scene.triangles);
    CHECK_NEAR(areaOf(folded), 1.0f, 2e-3f);
    CHECK_NEAR(pictureOf(folded), 1.0f, 2e-3f);
    CHECK_NEAR(worstStretch(folded, size), 1.0f, 1e-2f);
    CHECK(areaOf(folded, [](const glm::vec3 &p) { return p.y < 0.999f; }) > 0.2f);
  }
  // A thin shelf: over its edge and on under it
  Scene shelf;
  shelf.box(glm::vec3(-3, 0, -3), glm::vec3(3, 0.1f, 3));
  const auto around = decals::fold(decals::boxAt(glm::vec3(2.9f, 0.1f, 0), kUp, 0.0f, size, 0.1f), shelf.triangles);
  CHECK_NEAR(areaOf(around, [](const glm::vec3 &p) { return p.y < 1e-3f; }), 0.3f, 2e-3f);
}

TEST_CASE(decal_fold_goes_around_a_column_and_gives_on_a_ball) {
  Scene column;
  const auto outward = [](const glm::vec3 &p) { return glm::vec3(p.x, 0, p.z); };
  column.grid(
      32, 4,
      [](float u, float v) { return glm::vec3(std::sin(u * 2 * kPi) * 0.5f, v * 4 - 2, std::cos(u * 2 * kPi) * 0.5f); },
      outward);
  const auto wrapped =
      decals::fold(decals::boxAt(glm::vec3(0, 0, 0.5f), kFront, 20.0f, glm::vec2(2.0f), 0.5f), column.triangles);
  CHECK_NEAR(areaOf(wrapped), 4.0f, 2e-2f); // more than half of the way around
  CHECK_NEAR(worstStretch(wrapped, glm::vec2(2.0f)), 1.0f, 2e-2f);

  // A ball cannot be wrapped flat: it gives a little, evenly, and is not torn
  Scene ball;
  ball.grid(
      48, 24,
      [](float u, float v) {
        const float around = u * 2 * kPi, down = v * kPi;
        return glm::vec3(std::sin(down) * std::sin(around), std::sin(down) * std::cos(around), std::cos(down));
      },
      [](const glm::vec3 &p) { return p; });
  const glm::vec2 size(1.0f);
  const auto on = decals::fold(decals::boxAt(kUp, kUp, 0.0f, size, 0.5f), ball.triangles);
  CHECK_NEAR(pictureOf(on), 1.0f, 1e-2f);
  CHECK(worstStretch(on, size) < 1.2f);
  for (const FoldedTriangle &a : on) // the same place is the same spot of the picture on every triangle
    for (const DecalVertex &vertex : a.vertices) {
      const glm::vec2 other = uvAt(on, vertex.position);
      CHECK(other.x < -1.0f || glm::distance(other, vertex.uv) < 0.02f);
    }
}

namespace {
// The most the picture jumps between two triangles that touch
float worstTear(const std::vector<FoldedTriangle> &folded, const glm::vec2 &size, float touch = 1e-3f) {
  float worst = 0.0f;
  for (const FoldedTriangle &one : folded)
    for (const DecalVertex &vertex : one.vertices)
      for (const FoldedTriangle &other : folded)
        for (int k = 0; k < 3; ++k) {
          const DecalVertex &a = other.vertices[k], &b = other.vertices[(k + 1) % 3];
          const glm::vec3 along = b.position - a.position;
          const float length2 = glm::dot(along, along);
          if (length2 < 1e-10f)
            continue;
          const float t = glm::clamp(glm::dot(vertex.position - a.position, along) / length2, 0.0f, 1.0f);
          if (glm::distance(vertex.position, a.position + along * t) < touch)
            worst = std::max(worst, glm::length((glm::mix(a.uv, b.uv, t) - vertex.uv) * size));
        }
  return worst;
}
} // namespace

// Where three faces meet paper would have to be torn, or cut: the picture gives instead, and is whole
TEST_CASE(decal_fold_is_not_torn_at_the_corner_of_a_box) {
  const glm::vec2 size(1.6f);
  Scene table;
  table.box(glm::vec3(-3), glm::vec3(3, 1, 3)); // tall: the picture does not come to its foot
  // How far the middle is from the two edges. As far from both, the cut between them goes through the middle.
  for (const glm::vec2 &from : {glm::vec2(0.4f, 0.3f), glm::vec2(0.7f), glm::vec2(0.7f, 0.1f), glm::vec2(0.1f)})
    for (float turn : {0.0f, 35.0f}) {
      const glm::vec3 middle(3.0f - from.x, 1, 3.0f - from.y);
      const auto folded = decals::fold(decals::boxAt(middle, kUp, turn, size, 0.4f), table.triangles);
      CHECK_NEAR(worstTear(folded, size), 0.0f, 0.02f);
      CHECK_NEAR(pictureOf(folded), 1.0f, 0.02f);
      CHECK_NEAR(areaOf(folded), size.x * size.y, 0.15f);
      CHECK_NEAR(uvAt(folded, middle), glm::vec2(0.5f), 0.02f); // still where it was put
      // It gives the most at the very corner, and little away from it
      const auto away = [&](const glm::vec3 &p) { return glm::distance(p, glm::vec3(3, 1, 3)) > 0.16f; };
      CHECK_NEAR(worstStretch(folded, size, away), 1.0f, glm::length(from) < 0.2f ? 2.0f : 1.2f);
    }
  // The corner of a room, each side a model of its own, and the walls a hair off the floor
  Scene corner;
  corner.box(glm::vec3(-5, -1, -5), glm::vec3(5, 0, 5));
  corner.box(glm::vec3(-0.3f, 0.001f, -5), glm::vec3(0, 3, 5));
  corner.box(glm::vec3(-5, 0.001f, -0.3f), glm::vec3(5, 3, 0));
  const auto folded = decals::fold(decals::boxAt(glm::vec3(0.4f, 0, 0.3f), kUp, 0.0f, size, 0.4f), corner.triangles);
  CHECK_NEAR(worstTear(folded, size, 2e-3f), 0.0f, 0.03f);
  CHECK(worstStretch(folded, size, [](const glm::vec3 &p) { return glm::length(p) > 0.16f; }) < 2.0f);
  CHECK(areaOf(folded, [](const glm::vec3 &p) { return p.y > 0.3f; }) > 0.05f);
}

// The same corner of finer meshes, whose own triangles are cut across by the cells the picture gives in
TEST_CASE(decal_fold_is_whole_at_the_corner_of_a_fine_mesh) {
  for (int cuts : {1, 10, 20}) {
    Scene table;
    const auto face = [&](const glm::vec3 &from, const glm::vec3 &u, const glm::vec3 &v, const glm::vec3 &facing) {
      table.grid(
          cuts, cuts, [&](float a, float b) { return from + u * a + v * b; },
          [&](const glm::vec3 &) { return facing; });
    };
    face({0, 1, 0}, {2, 0, 0}, {0, 0, 2}, kUp);
    face({2, -1, 0}, {0, 2, 0}, {0, 0, 2}, {1, 0, 0});
    face({0, -1, 2}, {2, 0, 0}, {0, 2, 0}, kFront);
    const glm::vec2 size(1.6f);
    const auto folded = decals::fold(decals::boxAt({1.6f, 1, 1.7f}, kUp, 0.0f, size, 0.4f), table.triangles);
    CHECK_NEAR(pictureOf(folded), 1.0f, 0.01f);
    CHECK_NEAR(worstTear(folded, size), 0.0f, 0.02f);
  }
}

// Cells far smaller than the decal, whose sides are shorter than what counts as touching
TEST_CASE(decal_fold_keeps_tiny_triangles_at_a_corner) {
  Scene patch;
  const float side = 0.25f;
  const auto face = [&](const glm::vec3 &from, const glm::vec3 &u, const glm::vec3 &v, const glm::vec3 &facing) {
    patch.grid(
        36, 36, [&](float a, float b) { return from + (u * a + v * b) * side; },
        [&](const glm::vec3 &) { return facing; });
  };
  face({-side, 0, -side}, {1, 0, 0}, {0, 0, 1}, kUp);
  face({0, -side, -side}, {0, 1, 0}, {0, 0, 1}, {1, 0, 0});
  face({-side, -side, 0}, {1, 0, 0}, {0, 1, 0}, kFront);
  const auto folded =
      decals::fold(decals::boxAt({-0.1f, 0, -0.08f}, kUp, 0.0f, glm::vec2(4.0f), 0.4f), patch.triangles);
  CHECK_NEAR(areaOf(folded), 3.0f * side * side, 1e-3f);
}

// A corner beside something with more triangles than are looked at: the large faces are cut and give all the same
TEST_CASE(decal_fold_is_not_torn_beside_a_dense_model) {
  Scene scene;
  scene.box(glm::vec3(-3), glm::vec3(3, 1, 3));
  scene.grid(
      64, 70,
      [](float u, float v) {
        const float around = u * 2 * kPi, down = v * kPi;
        return glm::vec3(2.2f, 1, 2.3f) +
               0.1f * glm::vec3(std::sin(down) * std::sin(around), std::cos(down), std::sin(down) * std::cos(around));
      },
      [](const glm::vec3 &p) { return p - glm::vec3(2.2f, 1, 2.3f); });
  const glm::vec2 size(1.6f);
  const auto folded = decals::fold(decals::boxAt({2.6f, 1, 2.7f}, kUp, 0.0f, size, 0.4f), scene.triangles);
  std::vector<FoldedTriangle> corner;
  for (const FoldedTriangle &made : folded)
    if (glm::distance(made.vertices[0].position, glm::vec3(3, 1, 3)) < 0.3f)
      corner.push_back(made);
  CHECK(corner.size() > 50);
  CHECK_NEAR(worstTear(corner, size), 0.0f, 0.02f);
}

// Nor where walls almost touch: what is fine about the model is not about them
TEST_CASE(decal_fold_joins_walls_with_a_gap_beside_a_dense_model) {
  Scene corner;
  corner.box(glm::vec3(-5, -1, -5), glm::vec3(5, 0, 5));
  corner.box(glm::vec3(-0.3f, 0.001f, -5), glm::vec3(0, 3, 5));
  corner.box(glm::vec3(-5, 0.001f, -0.3f), glm::vec3(5, 3, 0));
  const glm::vec3 ball(0.75f, 0.02f, 0.65f);
  corner.grid(
      16, 12,
      [&](float u, float v) {
        const float around = u * 2 * kPi, down = v * v * kPi; // tiny at its top
        return ball +
               0.15f * glm::vec3(std::sin(down) * std::sin(around), std::cos(down), std::sin(down) * std::cos(around));
      },
      [&](const glm::vec3 &p) { return p - ball; });
  const glm::vec2 size(1.6f);
  const auto folded = decals::fold(decals::boxAt({0.4f, 0, 0.3f}, kUp, 0.0f, size, 0.4f), corner.triangles);
  CHECK(areaOf(folded, [&](const glm::vec3 &p) { return glm::distance(p, ball) < 0.16f && p.y > 0.05f; }) > 0.1f);
  std::vector<FoldedTriangle> near;
  for (const FoldedTriangle &made : folded)
    if (glm::length(made.vertices[0].position) < 0.5f)
      near.push_back(made);
  CHECK(near.size() > 50);
  CHECK_NEAR(worstTear(near, size, 2e-3f), 0.0f, 0.04f);
}

// As small as a stamp and as large as a street, and with a box too deep for its cells to be counted
TEST_CASE(decal_fold_goes_over_a_corner_at_any_size) {
  for (float scale : {0.01f, 25.0f}) {
    Scene table;
    table.box(glm::vec3(-3) * scale, glm::vec3(3, 1, 3) * scale);
    const glm::vec2 size(1.6f * scale);
    const auto folded =
        decals::fold(decals::boxAt(glm::vec3(2.6f, 1, 2.7f) * scale, kUp, 20.0f, size, 0.4f * scale), table.triangles);
    CHECK_NEAR(pictureOf(folded), 1.0f, 0.02f);
    CHECK_NEAR(worstTear(folded, size, 1e-3f * scale) / scale, 0.0f, 0.03f);
  }
  Scene far;
  far.box(glm::vec3(-1000, -5000, -1000), glm::vec3(0.0003f, -900, 0.0002f));
  decals::fold(decals::boxAt(glm::vec3(0.0f), kUp, 0.0f, glm::vec2(0.001f), 1000.0f), far.triangles);
}

// A wall a hair above the floor stays painted when something finely rounded is under the same decal
TEST_CASE(decal_fold_goes_up_a_wall_beside_a_small_ball) {
  Scene scene;
  room(scene, 0.002f);
  const glm::vec3 ball(0.5f, 0.0f, 0.8f);
  scene.grid(
      32, 16,
      [&](float u, float v) {
        const float around = u * 2 * kPi, down = v * kPi;
        return ball +
               0.03f * glm::vec3(std::sin(down) * std::sin(around), std::cos(down), std::sin(down) * std::cos(around));
      },
      [&](const glm::vec3 &p) { return p - ball; });
  const auto folded =
      decals::fold(decals::boxAt({0.3f, 0, 0.4f}, kUp, 0.0f, glm::vec2(1.0f, 2.0f), 0.5f), scene.triangles);
  CHECK_NEAR(areaOf(folded, [](const glm::vec3 &p) { return p.z < 1e-3f && p.y > 3e-3f; }), 0.6f, 0.01f);
}

TEST_CASE(decal_fold_goes_around_what_stands_on_the_floor) {
  Scene scene;
  scene.box(glm::vec3(-5, -1, -5), glm::vec3(5, 0, 5));
  scene.box(glm::vec3(0.2f, 0, -0.1f), glm::vec3(0.4f, 0.2f, 0.1f)); // a small crate
  const glm::vec2 size(2.0f);
  const auto folded = decals::fold(decals::boxAt(glm::vec3(0.0f), kUp, 0.0f, size, 0.5f), scene.triangles);
  // The whole floor but what is under the crate, and up the crate
  CHECK_NEAR(areaOf(folded, [](const glm::vec3 &p) { return p.y < 1e-3f; }), 4.0f - 0.04f, 2e-3f);
  CHECK(areaOf(folded, [](const glm::vec3 &p) { return p.y > 1e-3f && p.x < 0.201f; }) > 0.035f);
  CHECK_NEAR(uvAt(folded, glm::vec3(0.8f, 0, 0)), glm::vec2(0.9f, 0.5f), 2e-3f); // the floor past it, as if alone
  CHECK_NEAR(worstStretch(folded, size), 1.0f, 1e-2f);
}

TEST_CASE(decal_fold_crosses_floors_of_several_pieces) {
  // Tiles that do not line up: each edge meets parts of two
  Scene scene;
  for (int row = -3; row < 3; ++row)
    for (int x = -4; x < 4; ++x)
      scene.box(glm::vec3(x + 0.5f * (row & 1), -0.2f, row), glm::vec3(x + 1 + 0.5f * (row & 1), 0, row + 1));
  const glm::vec2 size(3.0f, 2.0f);
  const auto folded = decals::fold(decals::boxAt(glm::vec3(0.1f, 0, 0.2f), kUp, 25.0f, size, 0.5f), scene.triangles);
  CHECK_NEAR(areaOf(folded), 6.0f, 1e-2f);
  CHECK_NEAR(pictureOf(folded), 1.0f, 2e-3f);
}

TEST_CASE(decal_fold_starts_where_it_can_and_takes_bad_values) {
  Scene scene;
  room(scene, 0.0f);
  const auto from = [&](const glm::vec3 &at, const glm::vec3 &normal, float depth) {
    return areaOf(decals::fold(decals::boxAt(at, normal, 0.0f, glm::vec2(1.0f), depth), scene.triangles));
  };
  CHECK_NEAR(from(glm::vec3(0, 0.2f, 2), kUp, 0.5f), 1.0f, 2e-3f); // a little above the floor: down onto it
  CHECK_EQ(from(glm::vec3(0, 0.5f, 2), kUp, 0.5f), 0.0f);          // too far
  CHECK_EQ(from(glm::vec3(0, 0, 2), -kUp, 0.5f), 0.0f);            // seen from under it
  // Past the edge: what is over the floor lies on it, and the rest goes down its side
  const auto past =
      decals::fold(decals::boxAt(glm::vec3(5.2f, 0, 2), kUp, 0.0f, glm::vec2(1.0f), 0.5f), scene.triangles);
  CHECK_NEAR(areaOf(past, [](const glm::vec3 &p) { return p.y > -1e-3f; }), 0.3f, 2e-3f);
  CHECK_NEAR(areaOf(past), 1.0f, 2e-3f);
  // One side of a sheet, or both
  Scene sheet;
  sheet.quad({-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}, -kUp, false);
  const glm::mat4 box = decals::boxAt(glm::vec3(0.0f), kUp, 0.0f, glm::vec2(1.0f), 0.5f);
  CHECK(decals::fold(box, sheet.triangles).empty());
  sheet.triangles.clear();
  sheet.quad({-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}, -kUp, true);
  CHECK_NEAR(areaOf(decals::fold(box, sheet.triangles)), 1.0f, 1e-3f);

  CHECK(decals::fold(box, {}).empty());
  CHECK(decals::fold(glm::mat4(0.0f), scene.triangles).empty());
  CHECK(decals::fold(glm::mat4(std::nanf("")), scene.triangles).empty());
  Scene odd = scene;
  odd.triangle(glm::vec3(std::nanf("")), glm::vec3(1), glm::vec3(2), kUp);
  odd.triangle(glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f), kUp);
  CHECK_NEAR(areaOf(decals::fold(decals::boxAt(glm::vec3(0, 0, 2), kUp, 0.0f, glm::vec2(1.0f), 0.5f), odd.triangles)),
             1.0f, 1e-3f);
}

namespace {
// Floor and wall of the scene's, made as the editor does, and what is painted on them (world units)
float paintedArea(Engine &engine, const Test &where) {
  Decals &decals = engine.getSystemManager().getSystem<RenderSystem>().decals();
  float area = 0.0f;
  for (const Decals::Batch &batch : decals.batches()) {
    const glm::mat4 model = TransformSystem::calculateModelMatrix(engine.get<Transform>(batch.entity));
    for (int i = batch.first; i + 2 < batch.first + batch.count; i += 3) {
      glm::vec3 at[3];
      for (int k = 0; k < 3; ++k)
        at[k] = glm::vec3(model * glm::vec4(decals.vertices()[i + k].position, 1.0f));
      if (where((at[0] + at[1] + at[2]) / 3.0f))
        area += 0.5f * glm::length(glm::cross(at[1] - at[0], at[2] - at[0]));
    }
  }
  return area;
}
bool onFloor(const glm::vec3 &p) { return p.y < 1e-3f; }
bool onWall(const glm::vec3 &p) { return p.y >= 1e-3f; }
} // namespace

// The three ways past a corner, by the component and while the game runs, changed as it is there
TEST_CASE(decal_corners_stretch_flat_and_fold) {
  engine.getEntityManager().setCreatingRuntime(false);
  engine.create("Floor", Desc("box").at(0, -0.5f, 0).size(10, 1, 10));
  engine.create("Wall", Desc("box").at(0, 2, -0.5f).size(10, 4, 1));
  GameEntity stain = engine.create("Stain", Desc().at(0, 0, 0.25f));
  engine.getEntityManager().setCreatingRuntime(true);
  Decal &decal = engine.getComponentManager().addInPlace<Decal>(stain.id());
  decal.depth = 1.0f; // half a unit up the wall
  const auto look = [&engine, stain](DecalCorners corners, float maxAngle) {
    Decal &decal = engine.getComponentManager().get<Decal>(stain.id());
    decal.corners = corners;
    decal.maxAngle = maxAngle;
  };
  const auto check = [&engine](float floor, float wall) {
    CHECK_NEAR(paintedArea(engine, onFloor), floor, 5e-3f);
    CHECK_NEAR(paintedArea(engine, onWall), wall, 5e-3f);
  };
  steps.step(3, [=] {
    check(1.0f, 0.0f); // as always: a wall is past 70 degrees. The floor goes on under it, where it is not seen
    look(DecalCorners::Stretch, 90.0f);
  });
  steps.step(3, [=] {
    check(1.0f, 0.5f); // smeared up as far as the box goes
    look(DecalCorners::Flat, 90.0f);
  });
  steps.step(3, [=] {
    check(1.0f, 0.0f);
    look(DecalCorners::Fold, 0.0f);
  });
  steps.step(3, [=, &engine] {
    check(0.75f, 0.25f); // what was missing, as large as it should be
    engine.find("Wall").setPosition(glm::vec3(0, 2, -5));
  });
  steps.step(6, [=, &engine] {
    check(1.0f, 0.0f); // the wall went away: the floor has it all
    engine.get<Decal>(stain.id()).opacity = 0.0f;
    DecalOptions options;
    options.position = glm::vec3(3, 0, -4.4f);
    options.turn = 0.0f;
    options.corners = DecalCorners::Fold;
    CHECK(engine.addDecal(options) != 0);
    options.position.y = 3.0f;
    CHECK_EQ(engine.addDecal(options), 0);
  });
  steps.step(3, [=] { check(1.0f + 0.6f, 0.4f); });
}

TEST_CASE(decal_corners_are_kept_in_scenes) {
  Decal decal;
  CHECK(nlohmann::json(decal)["corners"] == "stretch");
  for (DecalCorners corners : {DecalCorners::Stretch, DecalCorners::Flat, DecalCorners::Fold}) {
    decal.corners = corners;
    CHECK(nlohmann::json(decal).get<Decal>() == decal);
  }
  CHECK(!(decal == Decal()));
  CHECK(nlohmann::json({{"corners", "sideways"}}).get<Decal>().corners == DecalCorners::Stretch);
}

// On a terrain it is as large as it should be over its many squares, and one as large as the land ends, and soon
TEST_CASE(decal_fold_on_terrain) {
  engine.editing().createTerrain("Ground", glm::vec3(0.0f), 64.0f, 40.0f, 129);
  const auto add = [&engine](float size) {
    DecalOptions options;
    options.size = glm::vec2(size);
    options.turn = 30.0f;
    options.corners = DecalCorners::Fold;
    return engine.addDecal(options);
  };
  const auto start = std::chrono::steady_clock::now();
  const int huge = add(1e6f);
  CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < 1.0 * testing::kSlower);
  engine.removeDecal(huge);
  CHECK(add(3.0f) != 0);
  steps.step(1, [&engine] { CHECK_NEAR(paintedArea(engine, [](const glm::vec3 &) { return true; }), 9.0f, 0.02f); });
}

// On an animated model it is laid on the pose of the moment and is moved by the bones, on the body alone
TEST_CASE(decal_fold_on_an_animated_model) {
  engine.create("Floor", Desc("box").at(0, -0.5f, 0).size(10, 1, 10));
  GameEntity knight = engine.create("Knight", Desc("models/knight/knight.glb").at(0, 0, 0));
  knight.play("Walking_A");
  steps.step(10, [&engine] {
    DecalOptions options;
    options.position = glm::vec3(0, 1, 0);
    options.normal = glm::vec3(0, 0, 1);
    options.size = glm::vec2(0.5f);
    options.reach = 2.0f;
    options.turn = 0.0f;
    options.corners = DecalCorners::Fold;
    CHECK(engine.addDecal(options) != 0);
  });
  steps.step(1, [&engine, knight] {
    const Decals &decals = engine.getSystemManager().getSystem<RenderSystem>().decals();
    CHECK_EQ(decals.batches().size(), size_t(1));
    for (const Decals::Batch &batch : decals.batches()) {
      CHECK(batch.skinned);
      CHECK_EQ(batch.entity, knight.id());
      CHECK(batch.count > 30);
    }
    for (const DecalVertex &vertex : decals.vertices()) {
      CHECK_NEAR(vertex.weights.x + vertex.weights.y + vertex.weights.z + vertex.weights.w, 1.0f, 1e-3f);
      CHECK(glm::all(glm::greaterThanEqual(vertex.uv, glm::vec2(-1e-3f))) &&
            glm::all(glm::lessThanEqual(vertex.uv, glm::vec2(1.001f))));
    }
  });
}

// A wall that is hidden is not climbed, one that is destroyed is not either, and turned and scaled models are as good
TEST_CASE(decal_fold_follows_what_is_there) {
  engine.getEntityManager().setCreatingRuntime(false);
  engine.create("Floor", Desc("box").at(0, -0.5f, 0).size(20, 1, 20));
  engine.create("Wall", Desc("box").at(0, 2, -0.5f).size(10, 4, 1));
  engine.create("Slab", Desc("box").at(6, 0, 6).size(3, 1, 2)).setRotation(glm::vec3(0, 40, 0));
  GameEntity stain = engine.create("Stain", Desc().at(0, 0, 0.25f));
  engine.getEntityManager().setCreatingRuntime(true);
  engine.getComponentManager().addInPlace<Decal>(stain.id()).corners = DecalCorners::Fold;
  const Test nearWall = [](const glm::vec3 &p) { return p.x < 3.0f; };
  const Test upWall = [](const glm::vec3 &p) { return p.x < 3.0f && p.y > 1e-3f; };
  const Test onSlab = [](const glm::vec3 &p) { return p.x > 3.0f; };
  steps.step(3, [&engine, upWall] {
    CHECK_NEAR(paintedArea(engine, upWall), 0.25f, 5e-3f);
    engine.getComponentManager().addInPlace<Hidden>(engine.find("Wall").id());
  });
  steps.step(6, [&engine, nearWall, upWall, stain] {
    CHECK_NEAR(paintedArea(engine, upWall), 0.0f, 1e-5f);
    CHECK_NEAR(paintedArea(engine, nearWall), 1.0f, 5e-3f); // all on the floor
    engine.getComponentManager().removeComponent<Hidden>(engine.find("Wall").id());
    engine.entity(stain.id()).destroy();
    DecalOptions options;
    options.position = glm::vec3(0, 0, 0.25f);
    options.turn = 0.0f;
    options.corners = DecalCorners::Fold;
    CHECK(engine.addDecal(options) != 0);
    // Over the long edge of the slab, whose way is 40 degrees off the world's
    const float turn = glm::radians(40.0f);
    options.position = glm::vec3(6, 0.5f, 6) + glm::vec3(std::sin(turn), 0, std::cos(turn)) * 0.8f;
    options.size = glm::vec2(0.8f);
    CHECK(engine.addDecal(options) != 0);
  });
  steps.step(3, [&engine, upWall, onSlab] {
    CHECK_NEAR(paintedArea(engine, upWall), 0.25f, 5e-3f);
    CHECK_NEAR(paintedArea(engine, onSlab), 0.64f, 5e-3f);
    const Decals &decals = engine.getSystemManager().getSystem<RenderSystem>().decals();
    for (const DecalVertex &vertex : decals.vertices()) { // along the surface, in a space that is turned and scaled
      CHECK_NEAR(glm::dot(glm::normalize(glm::vec3(vertex.tangent)), glm::normalize(vertex.normal)), 0.0f, 1e-3f);
    }
    engine.find("Wall").destroy();
  });
  steps.step(3, [&engine, nearWall, upWall] {
    CHECK_NEAR(paintedArea(engine, upWall), 0.0f, 1e-5f);
    CHECK_NEAR(paintedArea(engine, nearWall), 1.0f, 5e-3f); // laid again on what is left
  });
}
