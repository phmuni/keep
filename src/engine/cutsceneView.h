#pragma once
// What the camera of a cutscene sees, worked out the same way while one plays (GameCutscene), in the editor's preview
// of one (CutscenePreview) and by what draws and drags its path in the editor.

#include "components/camera.h"
#include "engine/cutscene.h"
#include "engine/gameEntity.h"
#include <glm/glm.hpp>
#include <map>
#include <optional>
#include <string>
#include <vector>

// The space a shot's keys are in: the world, or that of the entities it is about
struct ShotSpace {
  struct Anchor {
    glm::vec3 position{0.0f};
    float yaw = 0.0f;       // degrees
    glm::vec3 middle{0.0f}; // see middleOf
  };
  std::optional<Anchor> around, target;     // of the entities that are there
  std::map<std::string, glm::vec3> focused; // the middle of those a key has in focus by their name

  // Of a shot; `find(name)` gives the anchor of an entity, or nothing
  template <typename Find> static ShotSpace of(const Cutscene::Shot &shot, Find &&find) {
    ShotSpace space;
    if (!shot.around.empty())
      space.around = find(shot.around);
    if (!shot.target.empty())
      space.target = find(shot.target);
    for (const Cutscene::Key &key : shot.keys)
      if (!key.focusOn.empty() && space.focused.find(key.focusOn) == space.focused.end())
        if (const std::optional<Anchor> on = find(key.focusOn))
          space.focused[key.focusOn] = on->middle;
    return space;
  }

  // Whether the entities the shot names are there
  bool holds(const Cutscene::Shot &shot) const {
    return (shot.around.empty() || around) && (shot.target.empty() || target);
  }
  // A key's `position` and `look` in the world, and the other way around
  glm::vec3 positionInWorld(const glm::vec3 &position) const;
  glm::vec3 lookInWorld(const glm::vec3 &look) const;
  glm::vec3 positionFromWorld(const glm::vec3 &position) const;
  glm::vec3 lookFromWorld(const glm::vec3 &look) const;
};

// Nothing for one that is not there
std::optional<ShotSpace::Anchor> anchorOf(Engine &engine, const GameEntity &entity);

// A shot some seconds into it, without its blend. `last` is the view before it: what the shot does not say (a
// direction when it looks at where it is) stays as there; `fov`: of a key without one.
Camera shotView(const Cutscene::Shot &shot, float into, const ShotSpace &space, const Camera &last, float fov);

// 0 to 1, leaving and arriving slowly
float smoothShare(float share);
// From a (0) to b (1), turned the short way round, and level all along between two level views
Camera blendedView(const Camera &a, const Camera &b, float share);
bool isFiniteView(const Camera &camera);

// The entity itself or the first below it that `has` accepts: a character's model is often a child. Not valid when
// there is none.
template <typename Has> GameEntity firstWith(const GameEntity &root, Has &&has) {
  if (!root.valid())
    return {};
  std::vector<GameEntity> waiting = {root};
  for (size_t i = 0; i < waiting.size(); ++i) {
    if (has(waiting[i].id()))
      return waiting[i];
    const std::vector<GameEntity> children = waiting[i].children();
    waiting.insert(waiting.end(), children.begin(), children.end());
  }
  return {};
}
// The middle of its model, or of the first one below it; where it is without one
glm::vec3 middleOf(Engine &engine, const GameEntity &entity);
// The one whose model is animated
GameEntity animatedEntity(Engine &engine, const GameEntity &root);
