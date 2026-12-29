#pragma once
// Makes, ages and draws the ribbons of Trail components (components/trail.h).

#include "components/trail.h"
#include "foundation/ecs/componentManager.h"
#include "foundation/ecs/systemManager.h"
#include "rendering/renderer.h"
#include "rendering/resources/shader.h"
#include <optional>
#include <vector>

class TrailSystem : public BaseSystem {
public:
  explicit TrailSystem(ComponentManager &cm) : m_componentManager(cm) {}

  // After everything moved this frame, bones included. `deltaTime` is game time: at 0 nothing is left and nothing
  // fades.
  void update(float deltaTime);
  void clear(Entity entity); // the ribbon goes at once (a teleport), and the next point starts another
  bool anyVisible();         // whether draw has anything to
  // What is out of focus is blurred: the ribbon is made wider and softer by how far it is (see DepthOfField::lens)
  struct View {
    glm::vec3 eye{0.0f}, forward{0.0f, 0.0f, -1.0f};
    glm::vec2 lens{0.0f};
    float pixel = 0.0f; // the height of one, in world units at a distance of 1
  };
  // In the open pass, given `pass` (the address of its shaders::FrameData)
  void ensureShader(); // compiles it, if there are trails, ahead of the first one drawn
  void draw(Renderer &renderer, uint64_t pass, const View &view);

private:
  ComponentManager &m_componentManager;
  std::optional<Shader> m_shader;               // made when first needed
  std::vector<shaders::TrailVertex> m_vertices; // kept, so that steady-state drawing does not allocate
};
