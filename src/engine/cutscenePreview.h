#pragma once
// A cutscene as it is at one moment, shown in the scene that is being edited: what its camera sees, its characters in
// the pose of their clip, what it moves where it is by then, and its screen effects. Reached as
// engine.editing().cutscenePreview(); the editor's Cutscene window uses it.
//
// Nothing of it can be saved, undone or edited: entities are put in their places as the picture is about to be drawn,
// and back where the scene has them right after. Sounds, shakes, triggers and calls to scripts are not part of it.

#include "components/parent.h"
#include "components/transform.h"
#include "engine/cutscene.h"
#include "engine/cutsceneView.h"
#include "foundation/pictureLook.h"
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class Engine;

class CutscenePreview {
public:
  explicit CutscenePreview(Engine &engine) : m_engine(engine) {}

  // In the next picture, `scene` at `time` seconds: asked again each frame, it ends when it is not. `throughCamera`:
  // seen as its camera sees it, not from where the editor looks. Only while the game stands still and plays no
  // cutscene.
  void show(std::shared_ptr<const Cutscene> scene, float time, bool throughCamera);
  bool isShown() const { return m_scene != nullptr; }
  // The editor flew away from the cutscene's camera since the last call: from what it saw, with the same lens
  bool takeLeftCamera() { return std::exchange(m_leftCamera, false); }
  // Where the entities of a shot are: in the preview, as of the last picture, or else in the scene
  ShotSpace space(const Cutscene::Shot &shot) const;

private:
  friend class Engine;

  struct Moved { // an entity, with what it had
    Entity entity;
    Transform transform;
    std::optional<Parent> parent;
  };
  struct Mover {
    Entity entity;
    Transform home;
    std::vector<const Cutscene::Event *> moves; // by time
  };
  struct Place { // of an entity a shot names
    std::string name;
    std::optional<ShotSpace::Anchor> at;
  };

  // The engine's, each frame: before the skeletons are posed; around the drawing of the picture; and what is done to it
  void pose();
  void place();
  void restore();
  const ColorGrading &effect() const { return m_effect; }

  void keep(Entity entity);
  void placeAt(float time);
  std::optional<Camera> viewAt(int shot, float time, const Camera &game);
  std::optional<ShotSpace::Anchor> anchorOf(const std::string &name) const;

  Engine &m_engine;
  std::shared_ptr<const Cutscene> m_asked, m_scene; // for the next picture; in this one
  float m_time = 0.0f;
  bool m_throughCamera = false;
  bool m_leftCamera = false;
  int m_shot = -1; // the one seen in the last picture, and when
  float m_shownTime = 0.0f;
  ColorGrading m_effect;
  std::vector<Moved> m_kept;
  std::vector<Mover> m_movers;
  std::vector<Place> m_places;
};
