#pragma once
// The Grass tab of the Terrain window: a brush that grows grass on the surfaces under it, ground and models alike. With
// `painting` on, a drag in the view grows it and Shift+drag takes it away; each stroke is one undo step. It goes into
// the selected Grass, or the first one of the active scene, made when there is none.

#include "editor/grassBrush.h"
#include "foundation/ecs/entityManager.h"
#include <functional>
#include <glm/glm.hpp>

class ComponentManager;
class Engine;
class SystemManager;
struct EditorView;
struct Grass;
struct Terrain;

class GrassTool {
public:
  struct Options {
    bool painting = false;
    bool restyle = false; // the brush changes the height and the colors of what is there, and grows nothing
    grassBrush::Settings settings;
  };
  Options &options() { return m_options; }
  const Options &options() const { return m_options; }

  void drawTab(Engine &engine, ComponentManager &componentManager, Entity selected);
  // The Grass section of Properties
  void drawSection(Engine &engine, Grass &grass);
  // `shown`: its window is up, not behind another tab
  void update(Engine &engine, SystemManager &systemManager, ComponentManager &componentManager, Entity selected,
              const EditorView &view, bool shown);
  bool active() const { return m_active; }

  // Changes the ground of a terrain by `change`, and moves the grass that stands on it, in a circle, along with it
  static void changeGround(ComponentManager &componentManager, Terrain &ground, const glm::vec3 &origin,
                           const glm::vec3 &center, float radius, const std::function<void()> &change);

private:
  void dab(Engine &engine, ComponentManager &componentManager, Entity selected, const glm::vec3 &center, bool erase);

  Options m_options;
  bool m_active = false; // the view's clicks paint this frame (Paint on, editing, the editor has the view)
  bool m_stroke = false; // a stroke (the left button held after a press in the view) is going on
  bool m_more = false;   // the last dab did not get to all of its circle
  glm::vec3 m_lastDab{0.0f};
};
