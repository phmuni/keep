#pragma once
// A wet place: what is inside is darker, as water fills what is porous, and smoother, so that it shines and, with
// screen-space reflections, mirrors what is around. An ellipsoid around the entity, turned and scaled with it: beside a
// puddle, under a leak, on a shore, or all of a street after rain. Models, characters and terrain get wet as they are
// in it; grass blades, transparent surfaces and particles do not.

#include <glm/glm.hpp>

struct WetArea {
  glm::vec3 size{3.0f, 1.0f, 3.0f}; // across the ellipsoid, in the entity's own space, the entity in its middle
  float amount = 1.0f;              // how wet it is, 0 (dry) to 1
  float softness = 0.6f;            // how much of the way out from the middle it dries over, 0 (it ends in a line) to 1
  bool enabled = true;              // off: as if it were not there

  bool operator==(const WetArea &o) const {
    return size == o.size && amount == o.amount && softness == o.softness && enabled == o.enabled;
  }
};
