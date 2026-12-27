#pragma once
// The Fold corners of a decal (see components/decal.h): the picture as a sheet of paper laid on a surface at its
// middle, going on from triangle to triangle and bending at their edges, never stretched. It goes up a wall that stands
// on the floor or is sunk in it, over the edge of a table, around a column. Where the shape cannot be wrapped flat
// (something rounded, or the corner of a box, where three faces meet) the picture gives a little, so it is not torn.

#include "systems/render/decals.h"
#include <vector>

namespace decals {
struct FoldTriangle {
  Cutter::Corner corners[3]; // in the space of the thing it is of
  glm::vec3 world[3];        // where they are
  glm::vec3 facing{0.0f};    // the way it is seen from, in the world; any length
  int surface = 0;           // whose it is: the caller's number
  bool bothSides = false;    // seen from behind too
};

struct FoldedTriangle {
  DecalVertex vertices[3]; // in the same space as its corners, but the tangent, which is in the world's
  int surface = 0;
  bool bothSides = false;
};

// The box around everything the sheet can get to
glm::mat4 foldReach(const glm::mat4 &box);

// Lays the picture of `box` (see boxAt) on the triangles. It starts at the surface nearest to the box's middle, inside
// its depth; nothing there: empty.
std::vector<FoldedTriangle> fold(const glm::mat4 &box, std::vector<FoldTriangle> triangles);
} // namespace decals
