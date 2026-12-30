#pragma once
// The scene's wet places (components/wetArea.h) as the lit shaders find them: a grid over the ground around the eye,
// each of its squares with the few that reach into it, so a pixel looks at those alone (wet.glsl).

#include "foundation/ecs/componentManager.h"
#include "rendering/shaderTypes.h"
#include <glm/glm.hpp>
#include <vector>

class WetAreas {
public:
  static constexpr int kSquares = 64;      // of the grid, each way
  static constexpr float kSquare = 4.0f;   // the length of one's side; past the grid all is dry
  static constexpr int kMaxPerSquare = 4;  // the largest
  static constexpr size_t kMaxAreas = 255; // the nearest to the eye

  // Those that show, once a frame
  void gather(ComponentManager &components);
  // For a view from `eye`, in this frame's memory; nothing where all is dry
  void fill(shaders::FrameData &data, const glm::vec3 &eye) const;
  size_t count() const { return m_areas.size(); }

private:
  struct Area {
    shaders::WetAreaData data;
    glm::vec3 center{0.0f};
    glm::vec2 reach{0.0f}; // half its box, along x and z
  };
  std::vector<Area> m_areas;
};
