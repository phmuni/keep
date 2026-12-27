#pragma once
// What the editor's grass brush (View > Terrain, the Grass tab) does to the tufts of a Grass, apart from the editor:
// testable without a window. Everything here is in the Grass entity's own space.

#include "components/grassData.h"
#include <functional>
#include <glm/glm.hpp>
#include <optional>
#include <vector>

namespace grassBrush {

struct Settings {
  float radius = 4.0f;
  float density = 15.0f;  // tufts per square meter
  float height = 0.45f;   // of the tallest, in meters
  float variation = 0.4f; // how much shorter the others are, 0 to 1
  glm::vec3 color{0.25f, 0.40f, 0.13f};
  glm::vec3 otherColor{0.40f, 0.48f, 0.20f}; // each tuft is somewhere between the two, in patches
  float maxSlope = 50.0f;                    // degrees: steeper ground gets nothing
};

struct Surface {
  glm::vec3 point, normal;
};
// What is under a place (x, z), about as high as the brush is
using SurfaceUnder = std::function<std::optional<Surface>(const glm::vec2 &)>;

// Plants what the circle around `center` lacks to be as dense as the settings say; what is there stays as it is, so
// that going over a place again does not crowd it. Looks for at most `most` surfaces: true when there are more to
// plant.
bool grow(GrassData &data, const glm::vec3 &center, const Settings &settings, const SurfaceUnder &under,
          int most = 3000);
// Gives the tufts in the circle the height and the colors of the settings
void restyle(GrassData &data, const glm::vec3 &center, const Settings &settings);
void erase(GrassData &data, const glm::vec3 &center, float radius);

// For ground that is about to change: takes out the tufts of the circle that stand on it (`heightAt` gives its height),
// to be put back with GrassData::add once each is moved
std::vector<GrassData::Plant> lift(GrassData &data, const glm::vec3 &center, float radius, float depth,
                                   const std::function<std::optional<float>(float x, float z)> &heightAt);

} // namespace grassBrush
