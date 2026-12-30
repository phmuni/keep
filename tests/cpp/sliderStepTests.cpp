// Dragging the editor's values: Ctrl moves them in round steps, a double-click types them (a change of ours to Dear
// ImGui, marked [Keep] in external/imgui/imgui_widgets.cpp: this fails if an update of it drops the change).

#include "testing.h"
#include <cmath>
#include <functional>
#include <imgui/imgui.h>

namespace {
// An interface of its own with one widget, so the editor and the real mouse have no part in it
struct Panel {
  ImGuiContext *before = ImGui::GetCurrentContext();
  ImGuiContext *own = ImGui::CreateContext();
  std::function<void()> widget;
  ImVec2 from, to;

  explicit Panel(std::function<void()> draw) : widget(std::move(draw)) {
    ImGui::SetCurrentContext(own);
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    unsigned char *pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsAlpha8(&pixels, &width, &height); // builds the font; nothing is drawn
    io.ConfigMacOSXBehaviors = false;                       // Ctrl is Ctrl
    io.DisplaySize = ImVec2(800, 600);
    frame();
    frame();
  }
  ~Panel() {
    ImGui::DestroyContext(own);
    ImGui::SetCurrentContext(before);
  }
  void frame() {
    ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(600, 200));
    ImGui::Begin("panel");
    ImGui::SetNextItemWidth(400);
    widget();
    from = ImGui::GetItemRectMin();
    to = ImVec2(from.x + 400, ImGui::GetItemRectMax().y);
    ImGui::End();
    ImGui::Render();
  }
  void mouse(float along) {
    ImGui::GetIO().AddMousePosEvent(from.x + along, (from.y + to.y) * 0.5f);
    frame();
  }
  void button(bool down) {
    ImGui::GetIO().AddMouseButtonEvent(0, down);
    frame();
  }
  void ctrl(bool down) {
    ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, down);
    frame();
  }
};

bool isMultiple(float value, float step) { return std::abs(value / step - std::round(value / step)) < 1e-3f; }
} // namespace

TEST_CASE(slider_ctrl_moves_in_steps) {
  float value = 0.0f;
  Panel panel([&value] { ImGui::SliderFloat("value", &value, 0.0f, 3.0f, "%.3f"); });
  panel.mouse(100);
  panel.button(true);
  panel.mouse(171);
  CHECK(!isMultiple(value, 0.1f)); // as fine as the mouse
  panel.ctrl(true);
  for (float along = 120; along < 380; along += 23) {
    panel.mouse(along);
    CHECK(isMultiple(value, 0.1f)); // 3 / 20 = 0.15, whose round step is 0.1
  }
  panel.mouse(600); // the end of the range is reached, a multiple or not
  CHECK_NEAR(value, 3.0f, 1e-5f);
  panel.ctrl(false);
  panel.mouse(171);
  CHECK(!isMultiple(value, 0.1f));
  panel.button(false);
}

TEST_CASE(drag_ctrl_moves_in_steps) {
  float value = 0.37f;
  int whole = 3;
  Panel panel([&value] { ImGui::DragFloat("value", &value, 0.01f, 0.0f, 0.0f, "%.3f"); });
  panel.mouse(100);
  panel.button(true);
  panel.ctrl(true);
  CHECK_NEAR(value, 0.37f, 1e-6f); // nothing moves by itself
  for (int i = 1; i <= 40; ++i) {
    panel.mouse(100.0f + static_cast<float>(i) * 3.0f);
    CHECK(i < 3 || isMultiple(value, 0.1f));
  }
  CHECK_NEAR(value, 1.6f, 0.1001f); // as far as without the steps: 120 pixels at 0.01
  panel.button(false);
  panel.ctrl(false);

  panel.widget = [&whole] { ImGui::DragInt("whole", &whole, 0.05f, 0, 10); };
  panel.mouse(100);
  panel.button(true);
  panel.ctrl(true);
  panel.mouse(170);
  CHECK(whole > 3 && whole <= 10); // whole numbers one by one, never stuck between two
  panel.mouse(900);
  CHECK_EQ(whole, 10);
  panel.button(false);
  panel.ctrl(false);
}

TEST_CASE(slider_double_click_types) {
  float value = 0.5f;
  Panel panel([&value] { ImGui::SliderFloat("value", &value, 0.0f, 1.0f, "%.3f"); });
  panel.mouse(200);
  panel.button(true);
  panel.button(false);
  CHECK(!ImGui::GetIO().WantTextInput);
  panel.button(true);
  panel.button(false);
  panel.frame();
  CHECK(ImGui::GetIO().WantTextInput);
  ImGui::GetIO().AddInputCharactersUTF8("0.123");
  panel.frame();
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
  panel.frame();
  ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
  panel.frame();
  CHECK_NEAR(value, 0.123f, 1e-5f);
}
