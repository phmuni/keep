#pragma once
// Grass: tufts of blades painted over the ground and models (View > Terrain, the Grass tab). The entity's Transform
// only moves it (it is never turned or scaled). Drawn by GrassRenderer; nothing collides with it.

#include "components/grassData.h"
#include <memory>
#include <string>

struct Grass {
  std::string path;           // the file with the tufts, relative to assets/
  float range = 60.0f;        // how far from the camera the last blades are; they thin out on the way there
  float wind = 0.35f;         // how far it bends them: 0 none, 1 a storm
  float windDirection = 0.0f; // where to, in degrees about the vertical: 0 is -z, 90 is +x
  float bladeWidth = 0.012f;  // at the root, in world units
  bool bends = true;          // away from the characters and agents that walk through it
  // The tufts. Shared by the copies an undo step or Play keeps: edit() before changing it.
  std::shared_ptr<GrassData> data;

  // The data to change: a copy of its own when something else (an undo step) holds it too
  GrassData &edit() {
    if (!data)
      data = std::make_shared<GrassData>();
    else if (data.use_count() > 1)
      data = std::make_shared<GrassData>(*data); // its cells are still shared
    return *data;
  }
};
