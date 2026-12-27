// See cutsceneView.h.

#include "engine/cutsceneView.h"

#include "components/model.h"
#include "components/transform.h"
#include "engine/engine.h"
#include "rendering/resources/mesh.h"
#include "systems/render/resourceSystem.h"
#include "systems/scene/transformSystem.h"
#include <algorithm>
#include <cmath>

namespace {
glm::vec3 turned(const glm::vec3 &offset, float yaw) {
  const float angle = glm::radians(yaw), s = std::sin(angle), c = std::cos(angle);
  return {offset.x * c + offset.z * s, offset.y, offset.z * c - offset.x * s};
}
} // namespace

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

  const auto focusOf = [&](const Cutscene::Key &one) {
    const auto on = space.focused.find(one.focusOn);
    const float distance = on != space.focused.end() ? glm::dot(on->second - view.position, view.front)
                           : one.focus > 0.0f        ? one.focus
                                                     : glm::distance(view.position, space.lookInWorld(key.look));
    return CameraFocus{distance, one.blur}.clamped();
  };
  const Cutscene::Shot::Between place = shot.between(into);
  view.focus = mix(focusOf(shot.keys[place.from]), focusOf(shot.keys[place.to]), place.share);
  return view;
}

std::optional<ShotSpace::Anchor> anchorOf(Engine &engine, const GameEntity &entity) {
  const Transform *transform = engine.tryGet<Transform>(entity.id());
  if (!transform)
    return std::nullopt;
  return ShotSpace::Anchor{transform->position, transform->rotation.y, middleOf(engine, entity)};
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
  camera.focus = mix(a.focus, b.focus, share);
  return camera;
}

bool isFiniteView(const Camera &camera) {
  const float sum = glm::dot(camera.position, glm::vec3(1.0f)) + glm::dot(camera.front, glm::vec3(1.0f)) +
                    glm::dot(camera.up, glm::vec3(1.0f)) + camera.fov;
  return std::isfinite(sum);
}

glm::vec3 middleOf(Engine &engine, const GameEntity &entity) {
  const GameEntity seen = firstWith(entity, [&](Entity one) { return engine.has<Model>(one); });
  auto &systems = engine.getSystemManager();
  if (const Transform *transform = engine.tryGet<Transform>(seen.id())) {
    const Mesh &mesh = systems.getSystem<ResourceSystem>().getMesh(engine.tryGet<Model>(seen.id())->meshHandle);
    const glm::mat4 model = systems.getSystem<TransformSystem>().calculateModelMatrix(*transform);
    return glm::vec3(model * glm::vec4((mesh.getBoundsMin() + mesh.getBoundsMax()) * 0.5f, 1.0f));
  }
  const Transform *transform = engine.tryGet<Transform>(entity.id());
  return transform ? transform->position : glm::vec3(0.0f);
}

GameEntity animatedEntity(Engine &engine, const GameEntity &root) {
  auto &resources = engine.getSystemManager().getSystem<ResourceSystem>();
  return firstWith(root, [&](Entity one) {
    const Model *model = engine.tryGet<Model>(one);
    return model && resources.getMesh(model->meshHandle).getAnimation();
  });
}
