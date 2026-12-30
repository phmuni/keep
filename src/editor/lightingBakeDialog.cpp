// EditorUISystem: what starts a lighting bake from the editor. When the scenes lack something without which a bake
// would leave out what it is for, a window says so first, and offers to add it.

#include "editor/editorUISystem.h"

#include "components/lightmap.h"
#include "engine/engine.h"
#include <imgui/imgui.h>

namespace {
constexpr const char *kTitle = "Bake Lighting";
}

void EditorUISystem::startLightingBake(Engine &engine, bool cubemapsToo) {
  const bool started = engine.editing().startLightingBake();
  m_bakeCubemapsNext = started && cubemapsToo; // the cubemaps see the baked light: they come after
  if (!started && cubemapsToo)
    engine.bakeCubemaps();
}

void EditorUISystem::askLightingBake(Engine &engine, bool cubemapsToo) {
  const EngineEditing::LightingBakeNeeds has = engine.editing().lightingBakeNeeds();
  m_lightingAsk = LightingAsk();
  m_lightingAsk.cubemapsToo = cubemapsToo;
  m_lightingAsk.noLightmap = has.lightmaps == 0 && (has.volumes == 0 || has.bakedLights > 0);
  m_lightingAsk.realtimeLights = has.lights > 0 && has.mixedLights + has.bakedLights == 0 ? has.lights : 0;
  m_lightingAsk.noModels = has.models == 0;
  m_lightingAsk.volumes = has.volumes > 0;
  if (m_lightingAsk.noLightmap || m_lightingAsk.realtimeLights > 0 || m_lightingAsk.noModels)
    m_lightingAsk.request = true;
  else
    startLightingBake(engine, cubemapsToo);
}

void EditorUISystem::drawLightingAsk(Engine &engine) {
  LightingAsk &ask = m_lightingAsk;
  if (ask.request) {
    ask.request = false;
    ImGui::OpenPopup(kTitle);
  }
  if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    return;
  if (engine.editing().isTesting()) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }
  if (ask.noLightmap) {
    ImGui::TextUnformatted(ask.volumes ? "Some lights are Baked, and the scene has no Lightmap: they would stay real "
                                         "time."
                                       : "The scene has no Lightmap: there is nowhere to keep the light.");
    ImGui::Checkbox("Add a Lightmap", &ask.addLightmap);
    ImGui::Spacing();
  }
  if (ask.realtimeLights > 0) {
    ImGui::TextUnformatted("Every light is Realtime: only the sky's light would be baked, and nothing the lights "
                           "bounce.");
    ImGui::Checkbox("Set the lights to Mixed", &ask.mixLights);
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("They look the same and keep their real-time shadows; the light they bounce is baked");
    if (ImGui::Button("Choose for each light...")) {
      m_lightModesAsk = LightModesAsk();
      m_lightModesAsk.request = m_lightModesAsk.thenBake = true;
      m_lightModesAsk.cubemapsToo = ask.cubemapsToo;
      ImGui::CloseCurrentPopup();
    }
    ImGui::Spacing();
  }
  if (ask.noModels) {
    ImGui::TextUnformatted("No model is static: nothing would block the light, or get a lightmap.");
    ImGui::TextDisabled("Static, in the Model section of what never moves, says that it is.");
    ImGui::Spacing();
  }
  ImGui::Separator();
  ImGui::BeginDisabled(ask.noLightmap && !ask.addLightmap && !ask.volumes);
  if (ImGui::Button("Bake")) {
    const bool lightmap = ask.noLightmap && ask.addLightmap;
    const bool undoable = !engine.editing().hasOpenCheckpoint();
    if (undoable)
      engine.editing().beginCheckpoint(); // the two are one step
    if (lightmap)
      engine.entities().create("Lightmap").withComponent<Lightmap>().build();
    if (ask.realtimeLights > 0 && ask.mixLights)
      engine.editing().setAllLightModes(LightMode::Mixed);
    if (undoable)
      engine.editing().endCheckpoint();
    startLightingBake(engine, ask.cubemapsToo);
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape))
    ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}
