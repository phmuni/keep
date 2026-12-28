#pragma once
// What a document's window (Cutscene, Behavior Tree, Shader Graph, UI Editor) shows with no file open: how to open
// one, and a button for a new one.

#include <imgui/imgui.h>

// `open` says how to open one and `create` is the button's text. True when it was pressed: the window's owner makes the
// file, in the folder open in Assets.
inline bool drawEmptyDocument(const char *open, const char *create) {
  ImGui::TextDisabled("%s", open);
  const bool pressed = ImGui::Button(create);
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("Makes the file in the folder open in Assets, and opens it here");
  return pressed;
}
