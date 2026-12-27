// See cutscenePreview.h.

#include "engine/cutscenePreview.h"

#include "engine/engine.h"
#include "engine/screenEffects.h"
#include "systems/animation/animationSystem.h"
#include "systems/app/cameraSystem.h"
#include "systems/render/renderSystem.h"
#include "systems/scene/transformSystem.h"
#include <algorithm>
#include <cmath>
#include <map>

namespace {
using Type = Cutscene::Event::Type;

constexpr float kJumpSeconds = 0.25f; // farther in time than this, the last picture says nothing about this one

// A part of a Transform at a time: each move starts from where the one before had it, and takes its place
glm::vec3 movedAt(const std::vector<const Cutscene::Event *> &moves, std::optional<glm::vec3> Cutscene::Event::*part,
                  const glm::vec3 &home, float time) {
  glm::vec3 from = home;
  const Cutscene::Event *on = nullptr;
  const auto at = [&](float when) {
    if (!on)
      return from;
    const float share = on->seconds > 0.0f ? std::min((when - on->at) / on->seconds, 1.0f) : 1.0f;
    return glm::mix(from, *(on->*part), applyEase(on->ease, share));
  };
  for (const Cutscene::Event *move : moves) {
    if (move->at > time)
      break;
    if (!(move->*part))
      continue;
    from = at(move->at);
    on = move;
  }
  return at(time);
}
} // namespace

void CutscenePreview::show(std::shared_ptr<const Cutscene> scene, float time, bool throughCamera) {
  m_asked = std::move(scene);
  m_time = std::isfinite(time) ? std::max(time, 0.0f) : 0.0f;
  m_throughCamera = throughCamera;
}

std::optional<ShotSpace::Anchor> CutscenePreview::anchorOf(const std::string &name) const {
  if (name.empty())
    return std::nullopt;
  const Transform *transform = m_engine.tryGet<Transform>(m_engine.find(name).id());
  return transform ? std::optional(ShotSpace::Anchor::of(*transform)) : std::nullopt;
}

ShotSpace CutscenePreview::space(const Cutscene::Shot &shot) const {
  const auto placed = [this](const std::string &name) {
    for (const Place &place : m_places)
      if (isShown() && place.name == name)
        return place.at;
    return anchorOf(name);
  };
  return {placed(shot.around), placed(shot.target)};
}

void CutscenePreview::pose() {
  auto &systems = m_engine.getSystemManager();
  auto &cameras = systems.getSystem<CameraSystem>();
  m_scene = std::exchange(m_asked, nullptr);
  if (!m_engine.editing().isFrozen() || m_engine.cutscene().isPlaying())
    m_scene = nullptr;
  m_leftCamera = cameras.takeLeftPreview() || m_leftCamera;
  m_effect = ColorGrading();
  if (!m_scene) {
    m_places.clear();
    m_shot = -1;
    cameras.setPreviewView(std::nullopt);
    cameras.keepPreviewLens(false);
    return;
  }

  ScreenEffects effects;
  std::map<Entity, const Cutscene::Event *> clips; // the last one on each
  float before = 0.0f;
  for (const Cutscene::Event &event : m_scene->events) {
    if (event.at > m_time)
      break;
    if (event.type == Type::Effect) {
      effects.advance(event.at - before);
      before = event.at;
      effects.set(event.name, event.effect, event.seconds);
    } else if (event.type == Type::Animation) {
      if (const GameEntity animated = animatedEntity(m_engine, m_engine.find(event.entity)); animated.valid())
        clips[animated.id()] = &event;
    }
  }
  effects.advance(m_time - before);
  m_effect = effects.shown();

  auto &animations = systems.getSystem<AnimationSystem>();
  for (const auto &[entity, event] : clips) {
    const float length = animations.clipDuration(entity, event->name), into = m_time - event->at;
    if (length > 0.0f)
      animations.setPreviewPose(entity, event->name, event->loop ? std::fmod(into, length) : std::min(into, length));
  }
}

void CutscenePreview::keep(Entity entity) {
  if (std::any_of(m_kept.begin(), m_kept.end(), [&](const Moved &one) { return one.entity == entity; }))
    return;
  const Transform *transform = m_engine.tryGet<Transform>(entity);
  if (!transform)
    return;
  const Parent *parent = m_engine.tryGet<Parent>(entity);
  m_kept.push_back({entity, *transform, parent ? std::optional(*parent) : std::nullopt});
}

void CutscenePreview::placeAt(float time) {
  if (m_movers.empty())
    return;
  for (const Mover &mover : m_movers) {
    Transform *transform = m_engine.tryGet<Transform>(mover.entity);
    transform->position = movedAt(mover.moves, &Cutscene::Event::position, mover.home.position, time);
    transform->rotation = movedAt(mover.moves, &Cutscene::Event::rotation, mover.home.rotation, time);
    transform->scale = movedAt(mover.moves, &Cutscene::Event::scale, mover.home.scale, time);
  }
  auto &transforms = m_engine.getSystemManager().getSystem<TransformSystem>();
  transforms.updateHierarchy(m_engine.getComponentManager());
  transforms.updateBoneAttachments(m_engine.getComponentManager());
}

// What the camera sees `time` seconds into the cutscene, with that shot on: as GameCutscene shows it, worked out from
// the beginning of the blend instead of from the picture before
std::optional<Camera> CutscenePreview::viewAt(int index, float time, const Camera &game) {
  if (index < 0)
    return game;
  const Cutscene::Shot &shot = m_scene->shots[static_cast<size_t>(index)];
  const float into = time - shot.at;
  std::optional<Camera> from;
  const auto before = [&]() -> const Camera & {
    if (!from) {
      from = viewAt(index - 1, shot.at, game);
      placeAt(time);
    }
    return *from;
  };
  placeAt(time);
  const ShotSpace space{anchorOf(shot.around), anchorOf(shot.target)};
  if (!space.holds(shot))
    return before(); // nobody to look at: what was seen stays
  Camera view = shotView(shot, into, space, game, game.fov);
  if (into < shot.blend)
    view = blendedView(before(), view, smoothShare(into / shot.blend));
  return isFiniteView(view) ? view : before();
}

void CutscenePreview::place() {
  m_kept.clear();
  m_movers.clear();
  if (!m_scene)
    return;
  auto &systems = m_engine.getSystemManager();
  auto &transforms = systems.getSystem<TransformSystem>();
  for (const Cutscene::Event &event : m_scene->events) {
    if (event.type != Type::Move)
      continue;
    const GameEntity entity = m_engine.find(event.entity);
    const Transform *home = entity.valid() ? m_engine.tryGet<Transform>(entity.id()) : nullptr;
    if (!home)
      continue;
    auto mover =
        std::find_if(m_movers.begin(), m_movers.end(), [&](const Mover &one) { return one.entity == entity.id(); });
    if (mover == m_movers.end())
      mover = m_movers.insert(m_movers.end(), {entity.id(), *home, {}});
    mover->moves.push_back(&event);
  }
  for (const Mover &mover : m_movers) {
    keep(mover.entity);
    for (const Entity below : transforms.getDescendants(m_engine.getComponentManager(), mover.entity))
      keep(below);
  }

  auto &cameras = systems.getSystem<CameraSystem>();
  int on = -1;
  while (on + 1 < static_cast<int>(m_scene->shots.size()) && m_scene->shots[static_cast<size_t>(on + 1)].at <= m_time)
    ++on;
  const std::optional<Camera> game = cameras.gameView();
  const bool through = m_throughCamera && game && !m_leftCamera;
  std::optional<Camera> view = through ? viewAt(on, m_time, *game) : std::nullopt;
  if (view) { // how far it sees and the shape of the picture are the game's
    view->aspectRatio = game->aspectRatio;
    view->viewDistance = game->viewDistance;
    view->shadowDistance = game->shadowDistance;
    if (on != m_shot || std::abs(m_time - m_shownTime) > kJumpSeconds)
      systems.getSystem<RenderSystem>().invalidateTemporalHistory();
  } else {
    placeAt(m_time);
  }
  m_shot = view ? on : -1;
  m_shownTime = m_time;
  cameras.setPreviewView(std::move(view));
  cameras.keepPreviewLens(true);

  m_places.clear();
  for (const Cutscene::Shot &shot : m_scene->shots)
    for (const std::string *name : {&shot.around, &shot.target})
      if (!name->empty() &&
          std::none_of(m_places.begin(), m_places.end(), [&](const Place &place) { return place.name == *name; }))
        m_places.push_back({*name, anchorOf(*name)});
}

void CutscenePreview::restore() {
  for (const Moved &one : m_kept) {
    if (Transform *transform = m_engine.tryGet<Transform>(one.entity))
      *transform = one.transform;
    if (Parent *parent = one.parent ? m_engine.tryGet<Parent>(one.entity) : nullptr)
      *parent = *one.parent;
  }
  m_kept.clear();
  m_movers.clear();
}
