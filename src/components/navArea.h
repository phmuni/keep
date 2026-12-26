#pragma once
// Ground that costs more to walk on than the rest, or less (Unity's NavMesh Modifier Volume): mud that enemies go
// around when the way around is not much longer, a road they keep to. A box around the entity, turned and scaled with
// it; the walkable ground inside takes its `cost`. It changes only which way is chosen: a game that wants mud to slow
// down who is in it does that itself.
//
// The ground of a Terrain has a cost for each of its paints as well (TerrainLayer::navCost); a NavArea goes over it.
// Where two areas overlap, the smaller one counts: a road across a marsh.

#include <glm/glm.hpp>

struct NavArea {
  glm::vec3 size{4.0f, 2.0f, 4.0f}; // of the box, in the entity's own space, the entity in its middle
  float cost =
      5.0f; // a unit of it is as long as this many units of plain ground (1); under 1 is preferred. 0.05 to 1000
  bool enabled = true; // off: as if it were not there

  bool operator==(const NavArea &o) const { return size == o.size && cost == o.cost && enabled == o.enabled; }
};
