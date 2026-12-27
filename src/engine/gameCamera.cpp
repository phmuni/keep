// The game API for the active camera: see gameCamera.h.

#include "engine/gameCamera.h"

#include "components/camera.h"
#include "engine/cutsceneView.h"
#include "engine/engine.h"
#include "foundation/logger.h"
#include "systems/app/cameraSystem.h"
#include <algorithm>
#include <cmath>

void GameCamera::lookAt(const glm::vec3 &from, const glm::vec3 &target, std::optional<glm::vec3> up) {
  if (m_engine.isToggled(Toggle::FreeCamera))
    return;
  if (Camera *active = m_engine.activeCamera()) {
    glm::vec3 upDirection = active->worldUp;
    if (up) {
      // Whatever is along the view is no use as an up: keep the part across it, or the world's when nothing is left
      const glm::vec3 view = glm::normalize(target - from);
      const glm::vec3 across = *up - view * glm::dot(*up, view);
      if (glm::length(across) > 1e-4f)
        upDirection = glm::normalize(across);
    }
    active->lookAt(from, target, upDirection);
    m_engine.getSystemManager().getSystem<CameraSystem>().noteManualPlacement();
  }
}

void GameCamera::follow(const GameEntity &target, const CameraRig &options) {
  const Entity camera = m_engine.getSystemManager().getSystem<CameraSystem>().getActiveCamera();
  if (camera == -1 || !m_engine.has<Camera>(camera)) {
    LOG_W("[Camera] follow: there is no active camera (a scene without a camera has none to follow with)");
    return;
  }
  if (!target.valid()) {
    LOG_W("[Camera] follow: the target does not exist");
    return;
  }
  CameraRig rig = options;
  rig.target = target.name();
  rig.targetEntity = target.id();
  rig.resolvedName = rig.target;
  rig.primed = false;
  rig.orbitYaw = rig.orbitPitch = 0.0f;
  m_followRequest = rig; // for the next scene load
  // The same target again, with other options: an orbiting camera keeps where the player turned it, and glides there
  const CameraRig *before = m_engine.getComponentManager().tryGet<CameraRig>(camera);
  if (before && before->orbit && rig.orbit && before->targetEntity == rig.targetEntity) {
    rig.primed = before->primed;
    rig.yaw = before->yaw;
    rig.orbitYaw = before->orbitYaw;
    rig.orbitPitch = before->orbitPitch;
    rig.focus = before->focus;
    rig.position = before->position;
    rig.reach = before->reach;
  }
  m_engine.getComponentManager().addInPlace<CameraRig>(camera) = rig;
}

void GameCamera::applyRememberedFollow() {
  if (!m_followRequest)
    return;
  const Entity camera = m_engine.getSystemManager().getSystem<CameraSystem>().getActiveCamera();
  if (camera == -1 || !m_engine.has<Camera>(camera) || m_engine.has<CameraRig>(camera))
    return;
  CameraRig rig = *m_followRequest;
  rig.targetEntity = -1; // entity numbers of the old scene mean nothing: CameraSystem looks the name up again
  rig.primed = false;
  rig.orbitYaw = rig.orbitPitch = 0.0f;
  m_engine.getComponentManager().addInPlace<CameraRig>(camera) = rig;
}

void GameCamera::stopFollow() {
  m_followRequest.reset();
  const Entity camera = m_engine.getSystemManager().getSystem<CameraSystem>().getActiveCamera();
  if (camera != -1)
    m_engine.removeComponent<CameraRig>(camera);
}

bool GameCamera::isFollowing() const {
  const Entity camera = m_engine.getSystemManager().getSystem<CameraSystem>().getActiveCamera();
  return camera != -1 && m_engine.has<CameraRig>(camera);
}

glm::vec3 GameCamera::position() const {
  const Camera *active = m_engine.activeCamera();
  return active ? active->position : glm::vec3(0.0f);
}

glm::vec3 GameCamera::forward() const {
  const Camera *active = m_engine.activeCamera();
  return active ? active->front : glm::vec3(0.0f, 0.0f, -1.0f);
}

glm::vec3 GameCamera::up() const {
  const Camera *active = m_engine.activeCamera();
  return active ? glm::normalize(active->up) : glm::vec3(0.0f, 1.0f, 0.0f);
}

void GameCamera::shake(float degrees, float seconds, float frequency) {
  m_engine.getSystemManager().getSystem<CameraSystem>().shake(degrees, seconds, frequency);
}

void GameCamera::stopShake() { m_engine.getSystemManager().getSystem<CameraSystem>().stopShakes(); }

float GameCamera::fov() const {
  const Camera *active = m_engine.activeCamera();
  return active ? active->fov : 90.0f;
}

void GameCamera::setFov(float degrees) {
  if (Camera *active = m_engine.activeCamera(); active && degrees > 1.0f && degrees < 179.0f)
    active->fov = degrees;
}

float GameCamera::viewDistance() const {
  const Camera *active = m_engine.activeCamera();
  return active ? active->viewDistance : 100.0f;
}

void GameCamera::setViewDistance(float distance) {
  if (Camera *active = m_engine.activeCamera(); active && distance >= 1.0f && distance <= 20000.0f)
    active->viewDistance = distance;
}

float GameCamera::shadowDistance() const {
  const Camera *active = m_engine.activeCamera();
  return active ? active->shadowDistance : 80.0f;
}

void GameCamera::setShadowDistance(float distance) {
  if (Camera *active = m_engine.activeCamera(); active && distance >= 1.0f && distance <= 2000.0f)
    active->shadowDistance = distance;
}

void GameCamera::setFocus(float distance, float blur, float seconds) {
  focusOn(GameEntity(), CameraFocus{distance, blur}.clamped(), seconds);
}

void GameCamera::setFocus(const GameEntity &target, float blur, float seconds) {
  if (!target.valid()) {
    LOG_W("[Camera] setFocus: the target does not exist");
    return;
  }
  focusOn(target, CameraFocus{focus().distance, blur}.clamped(), seconds);
}

void GameCamera::focusOn(const GameEntity &target, CameraFocus wanted, float seconds) {
  const Entity camera = m_engine.getSystemManager().getSystem<CameraSystem>().getActiveCamera();
  const Camera *active = m_engine.activeCamera();
  if (!active)
    return;
  const bool atOnce = !std::isfinite(seconds) || seconds <= 0.0f;
  if (!m_focusing || m_focusing->camera != m_engine.entity(camera)) {
    clearFocus(); // of the camera that was active
    m_focusing = Focusing();
    m_focusing->camera = m_engine.entity(camera);
    m_focusing->own = active->focus;
  } else if (!atOnce && m_focusing->target == target && m_focusing->wanted.blur == wanted.blur &&
             (target.valid() || m_focusing->wanted.distance == wanted.distance) &&
             (!m_focusing->over || active->focus == m_focusing->written)) {
    return;
  }
  if (m_focusing->over && active->focus != m_focusing->written)
    m_focusing->own = active->focus;
  m_focusing->before = active->focus;
  m_focusing->wanted = wanted;
  m_focusing->target = target;
  m_focusing->seconds = atOnce ? 0.0f : seconds;
  m_focusing->elapsed = 0.0f;
  m_focusing->over = false;
  updateFocus(0.0f);
}

void GameCamera::updateFocus(float seconds) {
  if (!m_focusing)
    return;
  Camera *camera = m_focusing->camera.valid() ? m_engine.tryGet<Camera>(m_focusing->camera.id()) : nullptr;
  if (!camera) {
    m_focusing.reset();
    return;
  }
  if (m_focusing->over)
    return;
  // (one that is gone was last in focus where it was)
  if (m_focusing->target.valid()) {
    const std::optional<Camera> seen = m_engine.getSystemManager().getSystem<CameraSystem>().gameView();
    const glm::vec3 away = middleOf(m_engine, m_focusing->target) - (seen ? *seen : *camera).position;
    m_focusing->wanted.distance = CameraFocus{glm::dot(away, glm::normalize(camera->front)), 0.0f}.clamped().distance;
  }
  m_focusing->elapsed += std::max(seconds, 0.0f);
  const bool arrived = m_focusing->elapsed >= m_focusing->seconds;
  camera->focus = arrived ? m_focusing->wanted
                          : mix(m_focusing->before, m_focusing->wanted, m_focusing->elapsed / m_focusing->seconds);
  m_focusing->written = camera->focus;
  m_focusing->over = arrived && !m_focusing->target.valid();
}

void GameCamera::clearFocus() {
  Camera *camera =
      m_focusing && m_focusing->camera.valid() ? m_engine.tryGet<Camera>(m_focusing->camera.id()) : nullptr;
  if (camera && camera->focus == m_focusing->written)
    camera->focus = m_focusing->own;
  m_focusing.reset();
}

void GameCamera::withOwnFocus(const std::function<void()> &run) {
  Camera *camera =
      m_focusing && m_focusing->camera.valid() ? m_engine.tryGet<Camera>(m_focusing->camera.id()) : nullptr;
  if (!camera || camera->focus != m_focusing->written) {
    run();
    return;
  }
  camera->focus = m_focusing->own;
  run();
  camera->focus = m_focusing->written;
}

CameraFocus GameCamera::focus() const {
  const Camera *active = m_engine.activeCamera();
  return active ? active->focus.clamped() : CameraFocus();
}

GameEntity GameCamera::lockOn() {
  const Entity target = m_engine.getSystemManager().getSystem<CameraSystem>().lockOn(-1, m_engine.getSystemManager());
  return target == -1 ? GameEntity() : m_engine.entity(target);
}

GameEntity GameCamera::lockOn(const GameEntity &target) {
  if (!target.valid())
    return lockOn();
  const Entity locked =
      m_engine.getSystemManager().getSystem<CameraSystem>().lockOn(target.id(), m_engine.getSystemManager());
  if (locked == -1)
    LOG_W("[Camera] lockOn: no camera following an entity, or the target is that entity");
  return locked == -1 ? GameEntity() : m_engine.entity(locked);
}

void GameCamera::unlock() { m_engine.getSystemManager().getSystem<CameraSystem>().unlock(); }

GameEntity GameCamera::lockTarget() const {
  const Entity target = m_engine.getSystemManager().getSystem<CameraSystem>().lockTarget();
  return target == -1 ? GameEntity() : m_engine.entity(target);
}

bool GameCamera::isLocked() const { return m_engine.getSystemManager().getSystem<CameraSystem>().lockTarget() != -1; }

bool GameCamera::switchLockTarget(int direction) {
  return m_engine.getSystemManager().getSystem<CameraSystem>().switchLockTarget(direction, m_engine.getSystemManager());
}
