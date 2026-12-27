// The grass brush (View > Terrain, the Grass tab). What it does to the tufts is in grassBrush.h.
#include "editor/grassTool.h"
#include "components/characterController.h"
#include "components/grass.h"
#include "components/hidden.h"
#include "components/navAgent.h"
#include "components/rigidBody.h"
#include "components/terrain.h"
#include "components/transform.h"
#include "editor/brushCircle.h"
#include "editor/editorView.h"
#include "editor/scatterTool.h"
#include "engine/engine.h"
#include "systems/app/stateSystem.h"
#include "systems/scene/sceneSerializer.h"
#include <algorithm>
#include <cmath>
#include <imgui/imgui.h>
#include <limits>

namespace {
void tip(const char *text) {
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("%s", text);
}

// The Grass the brush changes: the selected one, or else the first of the active scene; -1 when it has none
Entity grassTarget(Engine &engine, ComponentManager &componentManager, Entity selected) {
  if (selected != -1 && componentManager.has<Grass>(selected))
    return selected;
  const EntityManager &entities = engine.getEntityManager();
  Entity first = -1;
  componentManager.forEachComponent<Grass>([&](Entity entity, Grass &) {
    if (!componentManager.has<Hidden>(entity) && entities.sceneOf(entity) == entities.activeScene() &&
        (first == -1 || entity < first))
      first = entity;
  });
  return first;
}

// Grass grows on what stays where it is: not on who walks by, nor on (but under) the trees that Scatter placed
bool growsOn(Engine &engine, ComponentManager &componentManager, Entity entity) {
  if (underScatterGroup(engine, componentManager, entity))
    return false;
  int depth = 0;
  for (Entity up = entity; up != -1 && depth < 256; up = engine.entity(up).parent().id(), ++depth) {
    const RigidBody *body = componentManager.tryGet<RigidBody>(up);
    if (componentManager.has<CharacterController>(up) || componentManager.has<NavAgent>(up) ||
        (body && body->type == BodyType::Dynamic))
      return false;
  }
  return true;
}
} // namespace

void GrassTool::drawTab(Engine &engine, ComponentManager &componentManager, Entity selected) {
  grassBrush::Settings &settings = m_options.settings;
  ImGui::Checkbox("Paint##grass", &m_options.painting);
  tip("While on, a drag in the view grows grass on the ground and on models, and Shift+drag takes it away (clicks do\n"
      "not select). Each stroke is one undo step.");
  if (engine.editing().isTesting())
    ImGui::TextDisabled("Stop the game to paint");

  ImGui::SeparatorText("Brush");
  if (ImGui::RadioButton("Grow", !m_options.restyle))
    m_options.restyle = false;
  tip("Fills the circle up to the density. What is there stays as it is.");
  ImGui::SameLine();
  if (ImGui::RadioButton("Restyle", m_options.restyle))
    m_options.restyle = true;
  tip("Gives what is there the height and the colors below");
  ImGui::SliderFloat("Radius##grass", &settings.radius, 0.25f, 20.0f, "%.1f m", ImGuiSliderFlags_Logarithmic);
  ImGui::BeginDisabled(m_options.restyle);
  ImGui::SliderFloat("Density##grass", &settings.density, 1.0f, 40.0f, "%.0f tufts / m2");
  tip("A tuft is a dozen blades. To make a place thinner, take the grass away and grow it again.");
  ImGui::SliderFloat("Max slope##grass", &settings.maxSlope, 0.0f, 90.0f, "%.0f deg");
  ImGui::EndDisabled();

  ImGui::SeparatorText("Look");
  ImGui::SliderFloat("Height##grass", &settings.height, 0.05f, 2.0f, "%.2f m", ImGuiSliderFlags_Logarithmic);
  ImGui::SliderFloat("Variation##grass", &settings.variation, 0.0f, 0.95f, "%.2f");
  tip("How much shorter some of it is, in patches");
  ImGui::ColorEdit3("Color##grass", &settings.color.x);
  ImGui::ColorEdit3("Other color##grass", &settings.otherColor.x);
  tip("Each tuft is somewhere between the two");
  settings.radius = std::clamp(settings.radius, 0.1f, 50.0f);
  settings.density = std::clamp(settings.density, 0.1f, 100.0f);
  settings.height = std::clamp(settings.height, 0.01f, GrassData::kTallest);

  const Entity target = grassTarget(engine, componentManager, selected);
  if (target == -1) {
    ImGui::TextDisabled("The first stroke makes the scene's Grass");
    return;
  }
  ImGui::SeparatorText(target == selected ? "This grass" : engine.entity(target).name().c_str());
  drawSection(engine, componentManager.get<Grass>(target));
}

void GrassTool::drawSection(Engine &engine, Grass &grass) {
  ImGui::SliderFloat("Range##grass", &grass.range, 10.0f, 200.0f, "%.0f m", ImGuiSliderFlags_Logarithmic);
  tip("How far from the camera the last of it is. It thins out on the way there, and what it costs goes with it.");
  ImGui::SliderFloat("Wind##grass", &grass.wind, 0.0f, 1.0f, "%.2f");
  ImGui::SliderFloat("Wind direction##grass", &grass.windDirection, 0.0f, 360.0f, "%.0f deg");
  ImGui::SliderFloat("Blade width##grass", &grass.bladeWidth, 0.004f, 0.06f, "%.3f m", ImGuiSliderFlags_Logarithmic);
  ImGui::Checkbox("Bends under characters##grass", &grass.bends);
  tip("Blades lean away from the characters and agents that walk through them");
  if (grass.data)
    ImGui::TextDisabled("%zu tufts, %.1f MB", grass.data->count(),
                        static_cast<double>(grass.data->count() * sizeof(GrassTuft)) / 1048576.0);
  if (engine.graphics().grassDensity() <= 0.0f)
    ImGui::TextDisabled("Not drawn: Settings > Grass density is 0");
}

void GrassTool::update(Engine &engine, SystemManager &systemManager, ComponentManager &componentManager,
                       Entity selected, const EditorView &view, bool shown) {
  m_active = shown && m_options.painting && view.toolsHaveClicks && !engine.editing().isTesting() &&
             !systemManager.getSystem<StateSystem>().isToggled(Toggle::CursorLock);
  if (!m_active) {
    m_stroke = false;
    return;
  }
  if (m_stroke && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    m_stroke = false;
  if (!view.mouseInside())
    return; // the panels have the mouse: they take its clicks (a stroke that leaves the view pauses there)
  const auto ray = engine.screenRay(view.mouse());
  if (!ray)
    return;
  const auto hit =
      engine.physics().raycastModels(ray->origin, ray->direction, std::numeric_limits<float>::max(),
                                     [&](Entity entity) { return growsOn(engine, componentManager, entity); });
  if (!hit)
    return;

  const bool erase = ImGui::GetIO().KeyShift;
  const float radius = m_options.settings.radius;
  const ImU32 color = erase               ? IM_COL32(255, 90, 80, 230)
                      : m_options.restyle ? IM_COL32(255, 217, 77, 230)
                                          : IM_COL32(110, 230, 120, 230);
  drawBrushCircle(
      view, viewToClip(systemManager),
      [&](float angle) { return hit->point + radius * glm::vec3(std::cos(angle), 0.0f, std::sin(angle)); }, color);

  const bool begins = ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !m_stroke && !view.mouseOnGizmo;
  if (begins) {
    m_stroke = true;
    engine.editing().endCheckpoint(); // the scene before the stroke is the undo step's start; endEditTracking closes it
    engine.editing().beginCheckpoint();
  }
  if (begins || (m_stroke && (m_more || glm::distance(hit->point, m_lastDab) > std::max(radius * 0.25f, 0.05f)))) {
    dab(engine, componentManager, selected, hit->point, erase);
    m_lastDab = hit->point;
  }
}

void GrassTool::dab(Engine &engine, ComponentManager &componentManager, Entity selected, const glm::vec3 &center,
                    bool erase) {
  m_more = false;
  Entity target = grassTarget(engine, componentManager, selected);
  if (target == -1) {
    if (erase || m_options.restyle)
      return;
    target = engine.entities().create("Grass").withTransform(glm::vec3(0.0f)).build();
    if (target == -1)
      return;
    componentManager.addInPlace<Grass>(target).path = engine.getSceneSerializer().freeGrassPath();
  }
  Grass &grass = componentManager.get<Grass>(target);
  const Transform *transform = componentManager.tryGet<Transform>(target);
  const glm::vec3 origin = transform ? transform->position : glm::vec3(0.0f);
  const grassBrush::Settings &settings = m_options.settings;
  if (erase) {
    grassBrush::erase(grass.edit(), center - origin, settings.radius);
  } else if (m_options.restyle) {
    grassBrush::restyle(grass.edit(), center - origin, settings);
  } else {
    // From a little above the brush, not from the sky: under a roof the grass goes on the floor the brush is on
    const float above = settings.radius + 1.0f;
    const auto accepted = [&](Entity entity) { return growsOn(engine, componentManager, entity); };
    m_more = grassBrush::grow(
        grass.edit(), center - origin, settings, [&](const glm::vec2 &at) -> std::optional<grassBrush::Surface> {
          const auto ground =
              engine.physics().raycastModels(glm::vec3(at.x + origin.x, center.y + above, at.y + origin.z),
                                             glm::vec3(0.0f, -1.0f, 0.0f), above * 2.0f, accepted);
          if (!ground)
            return std::nullopt;
          return grassBrush::Surface{ground->point - origin, ground->normal};
        });
  }
}

void GrassTool::changeGround(ComponentManager &componentManager, Terrain &ground, const glm::vec3 &origin,
                             const glm::vec3 &center, float radius, const std::function<void()> &change) {
  struct Lifted {
    Entity entity;
    glm::vec3 offset; // from the grass's own space to the world
    std::vector<GrassData::Plant> plants;
  };
  std::vector<Lifted> lifted;
  componentManager.forEachComponent<Grass>([&](Entity entity, Grass &grass) {
    if (!grass.data || grass.data->count() == 0)
      return;
    const Transform *transform = componentManager.tryGet<Transform>(entity);
    const glm::vec3 offset = transform ? transform->position : glm::vec3(0.0f);
    const auto heightAt = [&](float x, float z) -> std::optional<float> {
      const std::optional<float> height = terrain::heightAt(ground, origin, x + offset.x, z + offset.z);
      return height ? std::optional<float>(*height - offset.y) : std::nullopt;
    };
    // Whether there is any, before making a copy of what an undo step holds
    const glm::vec3 around(radius, ground.height, radius), middle(center.x, origin.y, center.z);
    bool any = false;
    grass.data->visit(middle - offset - around, middle - offset + around,
                      [&](const GrassData::Plant &) { any = true; });
    if (any)
      lifted.push_back(
          {entity, offset, grassBrush::lift(grass.edit(), middle - offset, radius, ground.height, heightAt)});
  });
  change();
  for (Lifted &each : lifted) {
    for (GrassData::Plant &plant : each.plants) {
      const glm::vec3 at = plant.at + each.offset;
      plant.at.y = terrain::heightAt(ground, origin, at.x, at.z).value_or(at.y) - each.offset.y;
      plant.normal = terrain::normalAt(ground, origin, at.x, at.z);
    }
    componentManager.get<Grass>(each.entity).data->add(each.plants);
  }
}
