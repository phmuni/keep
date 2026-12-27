// See cutsceneView.h.

#include "engine/cutsceneView.h"

#include "components/model.h"
#include "components/transform.h"
#include "engine/engine.h"
#include "rendering/resources/mesh.h"
#include "systems/render/resourceSystem.h"
#include <algorithm>
#include <cmath>

namespace {
glm::vec3 turned(const glm::vec3 &offset, float yaw) {
  const float angle = glm::radians(yaw), s = std::sin(angle), c = std::cos(angle);
  return {offset.x * c + offset.z * s, offset.y, offset.z * c - offset.x * s};
}
} // namespace

ShotSpace::Anchor ShotSpace::Anchor::of(const Transform &transform) {
  return {transform.position, transform.rotation.y};
}

glm::vec3 ShotSpace::positionInWorld(const glm::vec3 &position) const {
  return around ? around->position + turned(position, around->yaw) : position;
}
glm::vec3 ShotSpace::lookInWorld(const glm::vec3 &look) const {
  return target ? target->position + look : positionInWorld(look);
}
glm::vec3 ShotSpace::positionFromWorld(const glm::vec3 &position) const {
  return around ? turned(position - around->position, -around->yaw) : position;
}
glm::vec3 ShotSpace::lookFromWorld(const glm::vec3 &look) const {
  return target ? look - target->position : positionFromWorld(look);
}

Camera shotView(const Cutscene::Shot &shot, float into, const ShotSpace &space, const Camera &last, float fov) {
  const Cutscene::Key key = shot.sample(into, fov);
  Camera view = last; // it keeps looking where it did when what it looks at is on the camera
  view.lookAt(space.positionInWorld(key.position), space.lookInWorld(key.look));
  view.fov = key.fov;
  return view;
}

float smoothShare(float share) {
  share = std::clamp(share, 0.0f, 1.0f);
  return share * share * (3.0f - 2.0f * share);
}

Camera blendedView(const Camera &a, const Camera &b, float share) {
  Camera camera = b;
  camera.position = glm::mix(a.position, b.position, share);
  camera.yaw = a.yaw + std::remainder(b.yaw - a.yaw, 360.0f) * share;
  camera.pitch = glm::mix(a.pitch, b.pitch, share);
  camera.updateFront();
  const glm::vec3 up = glm::mix(glm::normalize(a.up), glm::normalize(b.up), share);
  camera.up = glm::dot(up, up) > 1e-6f ? up : b.up;
  camera.fov = glm::mix(a.fov, b.fov, share);
  return camera;
}

bool isFiniteView(const Camera &camera) {
  const float sum = glm::dot(camera.position, glm::vec3(1.0f)) + glm::dot(camera.front, glm::vec3(1.0f)) +
                    glm::dot(camera.up, glm::vec3(1.0f)) + camera.fov;
  return std::isfinite(sum);
}

GameEntity animatedEntity(Engine &engine, const GameEntity &root) {
  auto &resources = engine.getSystemManager().getSystem<ResourceSystem>();
  return firstWith(root, [&](Entity one) {
    const Model *model = engine.tryGet<Model>(one);
    return model && resources.getMesh(model->meshHandle).getAnimation();
  });
}
