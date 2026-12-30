// EditorUISystem: the window that suggests a mode (Realtime, Mixed or Baked) for each light of the open scenes, with
// the reason, and sets those left ticked in one step to undo.

#include "editor/editorUISystem.h"

#include "editor/editorShared.h"
#include "engine/engine.h"
#include "systems/render/lightmaps.h"
#include <algorithm>
#include <imgui/imgui.h>
#include <imgui/imgui_internal.h>

namespace {
constexpr const char *kTitle = "Suggest Light Modes";
constexpr const char *kModes[] = {"Realtime", "Mixed", "Baked"}; // LightMode's
constexpr int kRowsShown = 14;                                   // more than these scroll
} // namespace

void EditorUISystem::drawLightModes(Engine &engine) {
  LightModesAsk &ask = m_lightModesAsk;
  if (ask.request) {
    ask.request = false;
    ComponentManager &components = engine.getComponentManager();
    for (EngineEditing::LightModeSuggestion &one : engine.editing().suggestLightModes()) {
      const Light &light = components.get<Light>(one.entity);
      const LightMode now = light.mode;
      ask.flickering += light.flicker != LightFlicker::None && one.mode != LightMode::Realtime ? 1 : 0;
      if (now == one.mode) {
        ++ask.right;
        continue;
      }
      // A mode somebody chose stays unless it cannot work: only what moves must not be baked
      const bool set = now == LightMode::Realtime || one.mode == LightMode::Realtime;
      ask.rows.push_back(
          {one.entity, EditorShared::displayName(components, one.entity), std::move(one.why), now, one.mode, set});
    }
    ImGui::OpenPopup(kTitle);
  }
  if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    return;
  if (engine.editing().isTesting() || engine.editing().lightingBakeProgress() >= 0.0f) {
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return;
  }

  if (ask.rows.empty())
    ImGui::TextUnformatted(ask.right > 0 ? "Every light has the mode it would be given."
                                         : "The open scenes have no lights.");
  else if (ask.right > 0)
    ImGui::Text("%d other %s the suggested mode already.", ask.right, ask.right == 1 ? "light has" : "lights have");

  // Escape closes the list of modes that is open, not the window with what was chosen in it
  const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  const bool listOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
  if (escape && listOpen)
    ImGui::ClosePopupToLevel(ImGui::GetCurrentContext()->BeginPopupStack.Size, true);
  const int count = static_cast<int>(ask.rows.size());
  const bool scrolls = count > kRowsShown;
  const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit |
                                (scrolls ? ImGuiTableFlags_ScrollY : 0);
  const float height = scrolls ? ImGui::GetFrameHeightWithSpacing() * (kRowsShown + 1) : 0.0f;
  const float width = ImGui::GetFontSize() * 52.0f; // a table that scrolls takes the window's, which fits its contents
  if (count > 0 && ImGui::BeginTable("lights", 4, flags, ImVec2(width, height))) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Light", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 13.0f);
    ImGui::TableSetupColumn("Now");
    ImGui::TableSetupColumn("Set to", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 7.0f);
    ImGui::TableSetupColumn("Why", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    for (int i = 0; i < count; ++i) {
      LightModesAsk::Row &row = ask.rows[static_cast<size_t>(i)];
      ImGui::PushID(i);
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::Checkbox("##set", &row.set);
      ImGui::SameLine();
      ImGui::TextUnformatted(row.name.c_str()); // not a label: a name may have what ImGui reads as an id
      ImGui::TableNextColumn();
      ImGui::AlignTextToFramePadding();
      ImGui::TextDisabled("%s", kModes[static_cast<int>(row.now)]);
      ImGui::TableNextColumn();
      ImGui::BeginDisabled(!row.set);
      ImGui::SetNextItemWidth(-1.0f);
      int mode = static_cast<int>(row.mode);
      if (ImGui::Combo("##mode", &mode, kModes, IM_ARRAYSIZE(kModes)))
        row.mode = static_cast<LightMode>(mode);
      ImGui::EndDisabled();
      ImGui::TableNextColumn();
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted(row.why.c_str());
      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  if (count > 0) {
    ImGui::TextDisabled("A light that a script elsewhere moves or changes is not told apart: leave it Realtime.");
    ImGui::TextDisabled("Baked lights need a Lightmap; without one they shine in real time.");
  }
  if (ask.flickering > LightmapData::kMaxFlickers)
    ImGui::TextDisabled("%d lights flicker: a bake follows %d, and what the others bounce stays steady.",
                        ask.flickering, LightmapData::kMaxFlickers);
  ImGui::Separator();
  if (count > 0) {
    ImGui::BeginDisabled(std::none_of(ask.rows.begin(), ask.rows.end(), [](const auto &row) { return row.set; }));
    if (ImGui::Button(ask.thenBake ? "Apply and bake" : "Apply")) {
      std::vector<std::pair<Entity, LightMode>> modes;
      for (const LightModesAsk::Row &row : ask.rows)
        if (row.set)
          modes.emplace_back(row.entity, row.mode);
      engine.editing().setLightModes(modes); // one step to undo
      ImGui::CloseCurrentPopup();
      if (ask.thenBake) // it may still have to say that there is no Lightmap
        askLightingBake(engine, ask.cubemapsToo);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
  }
  if (ImGui::Button(count > 0 ? "Cancel" : "Close") || (escape && !listOpen))
    ImGui::CloseCurrentPopup();
  ImGui::EndPopup();
}
