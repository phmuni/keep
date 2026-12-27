// The Cutscene window's timeline: the shots on the first row, then a row for each type of event.
//
// A click on the ruler, or a drag along it, moves the playhead; on a shot or an event it selects it, and a drag moves
// it, by its end makes it longer. The marks in a shot are its views, which a drag moves in time. Times snap to a
// twentieth of a second, and to the playhead, the shots and the events (Alt: neither). A double click on a row adds
// there, a right click has the menu. The wheel zooms, Shift with it or the middle button pans; over the
// names of the rows it scrolls.

#include "editor/cutsceneWindow.h"

#include "engine/engine.h"
#include "systems/animation/animationSystem.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <imgui/imgui.h>
#include <iterator>
#include <utility>

namespace {
constexpr float kLabels = 80.0f, kRuler = 20.0f, kRow = 19.0f, kLane = 16.5f; // sizes at a UI scale of 1
constexpr float kReach = 6.0f; // how near an edge or another time the mouse has to be
constexpr float kStep = 0.05f;
constexpr float kNarrowest = 4.0f, kWidest = 1200.0f; // units a second

constexpr ImU32 kChosen = IM_COL32(240, 240, 240, 255);
constexpr ImU32 kRed = IM_COL32(215, 90, 80, 255);

const char *const kRowNames[] = {"Camera", "Animation", "Trigger", "Sound", "Move", "Effect", "Shake", "Call"};
constexpr ImU32 kRowColors[] = {IM_COL32(70, 105, 160, 255), IM_COL32(55, 125, 100, 255), IM_COL32(95, 120, 60, 255),
                                IM_COL32(160, 110, 45, 255), IM_COL32(130, 85, 150, 255), IM_COL32(150, 75, 110, 255),
                                IM_COL32(150, 85, 60, 255),  IM_COL32(85, 95, 110, 255)};
constexpr int kRows = static_cast<int>(std::size(kRowNames));

ImVec2 im(glm::vec2 point) { return {point.x, point.y}; }

int rowOf(const std::string &type) {
  const std::vector<std::string> &types = cutsceneEventTypes();
  const auto found = std::find(types.begin(), types.end(), type);
  return found != types.end() ? static_cast<int>(found - types.begin()) + 1 : kRows - 1; // an unknown one is last
}

std::string textOf(const CutsceneDocument::Json &from, const char *name) {
  const auto found = from.find(name);
  return found != from.end() && found->is_string() ? found->get<std::string>() : "";
}

std::string labelOf(const CutsceneDocument &document, const CutsceneWindow::Selection &what) {
  const CutsceneDocument::Json &own = document.json(what);
  const std::string entity = textOf(own, "entity"), note = textOf(own, "comment");
  if (what.in == CutsceneWindow::In::Shots) {
    const std::string target = textOf(own, "target");
    return std::to_string(what.index + 1) + (!note.empty() ? "  " + note : target.empty() ? "" : "  " + target);
  }
  const std::string type = document.typeOf(what.index);
  std::string name = type == "animation" ? textOf(own, "clip")
                     : type == "sound"   ? textOf(own, "path")
                                         : textOf(own, "name");
  if (type == "sound")
    name = name.substr(name.rfind('/') + 1);
  if (type == "shake" || type == "move" || (type == "effect" && name.empty()))
    name = note;
  const std::string label = entity + (entity.empty() || name.empty() ? "" : ": ") + name;
  return !label.empty() ? label : type.empty() ? "no type" : type;
}
} // namespace

// --- Where things are ------------------------------------------------------------------------------------------------

const CutsceneWindow::Item *CutsceneWindow::itemOf(const Selection &what) const {
  for (const Item &item : m_items)
    if (item.what.in == what.in && item.what.index == what.index)
      return &item;
  return nullptr;
}

const CutsceneWindow::Item *CutsceneWindow::itemAt(glm::vec2 point) const {
  const Item *found = nullptr; // the one drawn last, over the others
  for (const Item &item : m_items)
    if (point.x >= item.low.x - 1.0f && point.x <= std::max(item.high.x, item.low.x + ui(7.0f)) + 1.0f &&
        point.y >= item.low.y && point.y <= item.high.y)
      found = &item;
  return found;
}

glm::vec2 CutsceneWindow::onScreen(const Selection &what) const {
  const Item *item = itemOf(what);
  if (!item)
    return glm::vec2(-1.0f);
  if (what.in == In::Shots && m_document.keyCount(what.index) > 1 && what.key > 0)
    return {item->low.x + m_document.keyTime(what.index, what.key) * m_scale, item->high.y - ui(5.0f)};
  return {item->what.in == In::Shots ? (item->low.x + item->high.x) * 0.5f : item->low.x + ui(3.0f),
          (item->low.y + item->high.y) * 0.5f - (item->what.in == In::Shots ? ui(4.0f) : 0.0f)};
}
glm::vec2 CutsceneWindow::endOnScreen(const Selection &what) const {
  const Item *item = itemOf(what);
  return item ? glm::vec2(item->high.x - 3.0f, item->low.y + ui(5.0f)) : glm::vec2(-1.0f);
}
glm::vec2 CutsceneWindow::rulerAt(float time) const { return {xOf(time), m_rulerTop + ui(kRuler) * 0.5f}; }

int CutsceneWindow::keyAt(const Item &shot, glm::vec2 point) const {
  const int count = m_document.keyCount(shot.what.index);
  if (count < 2 || point.y < shot.high.y - ui(11.0f))
    return -1;
  int nearest = -1;
  float least = ui(kReach);
  for (int key = 0; key < count; ++key)
    if (const float away = std::abs(shot.low.x + m_document.keyTime(shot.what.index, key) * m_scale - point.x);
        away < least) {
      nearest = key;
      least = away;
    }
  return nearest;
}

// Of the items of a type that would be one over the other, the later goes a lane down
void CutsceneWindow::layOut() {
  m_items.clear();
  const std::vector<Cutscene::Span> &shots = m_document.reading().shots, &events = m_document.reading().events;
  m_rowTops.assign(1, m_top);
  // A shot is on until the next one begins, over which its own movement may go
  for (size_t i = 0; i < shots.size(); ++i) {
    float end = shots[i].at + shots[i].seconds;
    for (const Cutscene::Span &other : shots)
      if (other.at > shots[i].at)
        end = std::min(end, other.at);
    m_items.push_back({{In::Shots, static_cast<int>(i), 0},
                       {xOf(shots[i].at), m_top + ui(2.0f)},
                       {xOf(end), m_top + ui(kRow * 1.5f) - ui(2.0f)},
                       true});
  }
  float top = m_top + ui(kRow * 1.5f);
  std::vector<int> order(events.size());
  for (size_t i = 0; i < order.size(); ++i)
    order[i] = static_cast<int>(i);
  std::stable_sort(order.begin(), order.end(),
                   [&](int a, int b) { return events[static_cast<size_t>(a)].at < events[static_cast<size_t>(b)].at; });
  for (int row = 1; row < kRows; ++row) {
    m_rowTops.push_back(top);
    std::vector<float> lanes;
    for (const int index : order) {
      const std::string type = m_document.typeOf(index);
      if (rowOf(type) != row)
        continue;
      const Cutscene::Span &span = events[static_cast<size_t>(index)];
      const bool lasts = type == "move" || type == "effect" || type == "shake";
      const float low = xOf(span.at), high = lasts ? xOf(span.at + span.seconds) : low;
      const float text = ImGui::CalcTextSize(labelOf(m_document, {In::Events, index, 0}).c_str()).x + ui(18.0f);
      size_t lane = 0;
      while (lane < lanes.size() && lanes[lane] > low)
        ++lane;
      if (lane == lanes.size())
        lanes.push_back(0.0f);
      lanes[lane] = std::max(high, low + text);
      const float y = top + ui(1.5f) + static_cast<float>(lane) * ui(kLane);
      m_items.push_back({{In::Events, index, 0}, {low, y}, {high, y + ui(kLane) - ui(1.0f)}, lasts});
    }
    top += std::max(ui(kRow), static_cast<float>(lanes.size()) * ui(kLane) + ui(3.0f));
  }
  m_rowTops.push_back(top);
}

float CutsceneWindow::snapped(float time, const Selection &moving) const {
  if (ImGui::GetIO().KeyAlt)
    return std::round(time * 1.0e3f) / 1.0e3f;
  float best = std::round(time / kStep) * kStep, least = ui(kReach) / m_scale;
  const auto pull = [&](float to) {
    if (const float away = std::abs(to - time); away < least) {
      best = to;
      least = away;
    }
  };
  if (m_drag != Drag::Ruler)
    pull(m_playhead);
  const std::vector<Cutscene::Span> &shots = m_document.reading().shots, &events = m_document.reading().events;
  for (size_t i = 0; i < shots.size(); ++i) {
    if (moving.in == In::Shots && static_cast<int>(i) >= moving.index) // those after it move along
      break;
    pull(shots[i].at);
    pull(shots[i].at + shots[i].seconds);
  }
  for (size_t i = 0; i < events.size(); ++i)
    if (moving.in != In::Events || static_cast<int>(i) != moving.index)
      pull(events[i].at);
  return std::max(best, 0.0f);
}

// --- Drawing ---------------------------------------------------------------------------------------------------------

void CutsceneWindow::drawRuler(glm::vec2 corner, glm::vec2 size) const {
  ImDrawList *draw = ImGui::GetWindowDrawList();
  const float bottom = corner.y + ui(kRuler);
  draw->AddRectFilled(im(corner), ImVec2(corner.x + size.x, bottom), IM_COL32(40, 42, 48, 255));
  float step = 0.1f;
  for (const float each : {0.1f, 0.25f, 0.5f, 1.0f, 2.0f, 5.0f, 10.0f, 30.0f, 60.0f, 300.0f}) {
    step = each;
    if (each * m_scale >= ui(55.0f))
      break;
  }
  draw->PushClipRect(ImVec2(m_left - ui(4.0f), corner.y), ImVec2(m_right, corner.y + size.y), true);
  const float end = timeAt(m_right);
  for (int i = static_cast<int>(std::floor(std::max(m_from, 0.0f) / step)); static_cast<float>(i) * step <= end; ++i) {
    const float time = static_cast<float>(i) * step, x = xOf(time);
    char text[32];
    std::snprintf(text, sizeof(text), "%.4g", time);
    draw->AddLine(ImVec2(x, bottom - ui(8.0f)), ImVec2(x, bottom), IM_COL32(130, 135, 145, 255));
    draw->AddLine(ImVec2(x, bottom), ImVec2(x, corner.y + size.y), IM_COL32(255, 255, 255, 12));
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 0.85f, ImVec2(x + ui(3.0f), corner.y + ui(1.0f)),
                  IM_COL32(170, 175, 185, 255), text);
  }
  draw->PopClipRect();
}

void CutsceneWindow::drawKeys(const Item &item) const {
  const int count = m_document.keyCount(item.what.index);
  if (count < 2)
    return;
  ImDrawList *draw = ImGui::GetWindowDrawList();
  const Selection &selected = m_document.selected();
  for (int key = 0; key < count; ++key) {
    const float x = item.low.x + m_document.keyTime(item.what.index, key) * m_scale, y = item.high.y - ui(5.0f);
    const float half = ui(4.0f);
    const bool chosen = selected == Selection{In::Shots, item.what.index, key};
    draw->AddQuadFilled(ImVec2(x, y - half), ImVec2(x + half, y), ImVec2(x, y + half), ImVec2(x - half, y),
                        chosen ? IM_COL32(255, 210, 110, 255) : IM_COL32(215, 225, 240, 255));
  }
}

void CutsceneWindow::drawItem(Engine &engine, const Item &item, bool hovered) const {
  ImDrawList *draw = ImGui::GetWindowDrawList();
  const Selection &what = item.what;
  const bool shot = what.in == In::Shots;
  const bool chosen = m_document.selected().in == what.in && m_document.selected().index == what.index;
  const std::vector<Cutscene::Problem> &problems = m_document.reading().problems;
  const bool wrong = std::any_of(problems.begin(), problems.end(), [&](const Cutscene::Problem &problem) {
    return problem.in == what.in && problem.index == what.index;
  });
  const ImU32 color = kRowColors[shot ? 0 : rowOf(m_document.typeOf(what.index))];
  const ImU32 border = wrong     ? kRed
                       : chosen  ? kChosen
                       : hovered ? IM_COL32(150, 150, 160, 255)
                                 : IM_COL32(20, 20, 24, 255);
  const float thickness = chosen || wrong ? 2.0f : 1.0f, rounding = ui(3.0f);
  const std::string label = labelOf(m_document, what);
  const float middle = (item.low.y + item.high.y) * 0.5f, half = ui(6.0f);
  float text = item.low.x + ui(10.0f);
  if (shot || item.high.x - item.low.x > ui(3.0f)) {
    draw->AddRectFilled(im(item.low), im(item.high), color, rounding);
    if (shot) {
      // The part in which it comes from the shot before it
      const nlohmann::json blend = m_document.field(what, m_document.fields(what).front());
      if (const float seconds = blend.is_number() ? blend.get<float>() : 0.0f; seconds > 0.0f) {
        const float to = std::min(item.low.x + seconds * m_scale, item.high.x);
        draw->AddTriangleFilled(im(item.low), ImVec2(to, item.low.y), ImVec2(item.low.x, item.high.y),
                                IM_COL32(20, 25, 35, 130));
      }
    }
    draw->AddRect(im(item.low), im(item.high), border, rounding, 0, thickness);
    text = item.low.x + ui(6.0f);
  } else {
    // An animation goes on for as long as its clip, when the scene has who plays it
    if (m_document.typeOf(what.index) == "animation") {
      const CutsceneDocument::Json &own = m_document.json(what);
      const GameEntity who = animatedEntity(engine, engine.find(textOf(own, "entity")));
      const float length =
          who.valid()
              ? engine.getSystemManager().getSystem<AnimationSystem>().clipDuration(who.id(), textOf(own, "clip"))
              : 0.0f;
      if (length > 0.0f)
        draw->AddRectFilled(ImVec2(item.low.x, item.high.y - ui(3.0f)),
                            ImVec2(item.low.x + length * m_scale, item.high.y - ui(1.0f)),
                            (color & ~IM_COL32_A_MASK) | (160u << IM_COL32_A_SHIFT));
    }
    const float x = item.low.x;
    const ImVec2 up(x, middle - half), side(x + half, middle), down(x, middle + half), other(x - half, middle);
    draw->AddQuadFilled(up, side, down, other, color);
    draw->AddQuad(up, side, down, other, border, thickness);
  }
  const ImVec2 at(std::max(text, std::min(m_left + ui(4.0f), item.high.x)),
                  shot ? item.low.y + ui(2.0f) : middle - ImGui::GetFontSize() * 0.5f);
  const float clip = shot ? item.high.x - ui(2.0f) : m_right;
  draw->PushClipRect(ImVec2(m_left, item.low.y), ImVec2(std::max(clip, m_left), item.high.y), true);
  draw->AddText(at, wrong ? IM_COL32(255, 170, 160, 255) : IM_COL32(225, 228, 235, 255), label.c_str());
  draw->PopClipRect();
  if (shot)
    drawKeys(item);
}

void CutsceneWindow::drawTimeline(Engine &engine) {
  const ImVec2 corner = ImGui::GetCursorScreenPos(), room = ImGui::GetContentRegionAvail();
  if (room.x < 10.0f || room.y < 10.0f)
    return;
  m_left = corner.x + ui(kLabels);
  m_right = corner.x + room.x;
  const float wide = std::max(m_right - m_left, 1.0f), length = m_document.reading().scene.length;
  if (std::exchange(m_fit, false)) {
    m_scale = std::clamp((wide - ui(40.0f)) / std::max(length, 5.0f), kNarrowest, kWidest);
    m_from = -ui(8.0f) / m_scale;
  }
  // The ruler stays at the top as the rows scroll under it
  m_rulerTop = ImGui::GetWindowPos().y + ui(4.0f);
  m_top = corner.y + ui(kRuler);
  layOut();
  const float high = std::max(m_rowTops.back() - corner.y, room.y);
  ImGui::InvisibleButton("##timeline", ImVec2(room.x, high),
                         ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                             ImGuiButtonFlags_MouseButtonMiddle);
  const bool inside = ImGui::IsItemHovered();
  m_keys = inside || ImGui::IsItemActive();
  const ImGuiIO &io = ImGui::GetIO();
  const glm::vec2 mouse(io.MousePos.x, io.MousePos.y);
  const bool inRuler = mouse.y < m_rulerTop + ui(kRuler);
  if (inside && (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f)) {
    if (mouse.x < m_left) { // over the names it scrolls them
      ImGui::SetScrollY(ImGui::GetScrollY() - io.MouseWheel * ui(kRow));
    } else if (io.KeyShift || io.MouseWheelH != 0.0f) {
      m_from -= (io.MouseWheel + io.MouseWheelH) * ui(60.0f) / m_scale;
    } else {
      const float under = timeAt(mouse.x);
      m_scale = std::clamp(m_scale * std::pow(1.15f, io.MouseWheel), kNarrowest, kWidest);
      m_from = under - (mouse.x - m_left) / m_scale;
    }
  }
  if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle))
    m_from -= io.MouseDelta.x / m_scale;
  m_from = std::clamp(m_from, -ui(8.0f) / m_scale, std::max(length, 5.0f));
  layOut();

  const Item *under = inside && !inRuler && mouse.x >= m_left - ui(kReach) ? itemAt(mouse) : nullptr;
  if (inside && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseReleased(ImGuiMouseButton_Right)))
    press(engine, mouse, inRuler, under);
  if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || m_dragRevision != m_document.revision())
    m_drag = Drag::None; // let go, or an undo or Delete meanwhile: the number may be of another
  if (m_drag != Drag::None)
    drag(mouse);
  layOut();
  under = inside && !inRuler && m_drag == Drag::None ? itemAt(mouse) : nullptr;
  if ((under && under->ends && std::abs(mouse.x - under->high.x) < ui(kReach) &&
       (under->what.in != In::Shots || keyAt(*under, mouse) < 0)) ||
      m_drag == Drag::End)
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);

  ImDrawList *draw = ImGui::GetWindowDrawList();
  const ImVec2 end(corner.x + room.x, corner.y + high);
  draw->AddRectFilled(corner, end, IM_COL32(28, 28, 32, 255));
  for (int row = 0; row < kRows; ++row) {
    if (row % 2 == 1)
      draw->AddRectFilled(ImVec2(corner.x, m_rowTops[static_cast<size_t>(row)]),
                          ImVec2(end.x, m_rowTops[static_cast<size_t>(row) + 1]), IM_COL32(34, 34, 40, 255));
    draw->AddText(ImVec2(corner.x + ui(6.0f), m_rowTops[static_cast<size_t>(row)] + ui(2.0f)),
                  IM_COL32(185, 190, 200, 255), kRowNames[row]);
  }
  if (length > 0.0f) // past the end nothing happens
    draw->AddRectFilled(ImVec2(std::clamp(xOf(length), m_left, end.x), m_top), end, IM_COL32(0, 0, 0, 70));
  draw->PushClipRect(ImVec2(m_left - ui(7.0f), corner.y), end, true);
  const Item *selected = nullptr;
  for (const Item &item : m_items)
    if (item.what.in == m_document.selected().in && item.what.index == m_document.selected().index)
      selected = &item;
    else
      drawItem(engine, item, &item == under);
  if (selected)
    drawItem(engine, *selected, false);
  draw->PopClipRect();
  if (m_items.empty())
    draw->AddText(ImVec2(m_left + ui(10.0f), m_top + ui(9.0f)), IM_COL32(150, 155, 165, 255),
                  "Look at the scene as the camera is to see it, and press + Shot");
  drawRuler({corner.x, m_rulerTop}, {room.x, high});
  const float x = xOf(m_playhead);
  if (x >= m_left - 1.0f) {
    const ImU32 color = m_preview || m_inGame ? IM_COL32(255, 190, 80, 255) : IM_COL32(200, 200, 205, 200);
    draw->AddLine(ImVec2(x, m_rulerTop), ImVec2(x, end.y), color, 1.5f);
    draw->AddTriangleFilled(ImVec2(x - ui(5.0f), m_rulerTop), ImVec2(x + ui(5.0f), m_rulerTop),
                            ImVec2(x, m_rulerTop + ui(8.0f)), color);
  }
  if (under && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    const Cutscene::Span &span =
        (under->what.in == In::Shots ? m_document.reading().shots
                                     : m_document.reading().events)[static_cast<size_t>(under->what.index)];
    std::string text = labelOf(m_document, under->what);
    for (const Cutscene::Problem &problem : m_document.reading().problems)
      if (problem.in == under->what.in && problem.index == under->what.index)
        text += "\n" + problem.text;
    ImGui::SetTooltip("%s\nat %.4g s%s", text.c_str(), span.at,
                      under->ends ? (", for " + std::to_string(span.seconds).substr(0, 4) + " s").c_str() : "");
  }
  drawMenus(engine);
}

// --- The mouse -------------------------------------------------------------------------------------------------------

void CutsceneWindow::press(Engine &engine, glm::vec2 mouse, bool inRuler, const Item *under) {
  int row = 0;
  while (row + 1 < kRows && mouse.y >= m_rowTops[static_cast<size_t>(row) + 1])
    ++row;
  if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
    if (inRuler)
      return;
    m_document.select(under ? under->what : Selection());
    m_menuTime = std::max(snapped(timeAt(mouse.x), Selection()), 0.0f);
    m_menuRow = row;
    m_openMenu = true;
    return;
  }
  m_pressedAt = mouse;
  m_moved = false;
  m_dragRevision = m_document.revision();
  if (inRuler) {
    m_drag = Drag::Ruler;
    m_playing = false;
    m_through = true;
    return;
  }
  if (!under) {
    m_document.select({});
    if (!ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || mouse.x < m_left)
      return;
    if (row == 0)
      addShotFromView(engine);
    else
      addEvent(engine, cutsceneEventTypes()[static_cast<size_t>(row) - 1], snapped(timeAt(mouse.x), Selection()));
    return;
  }
  const Selection what = under->what;
  const int key = what.in == In::Shots ? keyAt(*under, mouse) : -1;
  m_onKey = key >= 0;
  const Selection before = m_document.selected();
  const bool same = before.in == what.in && before.index == what.index;
  m_document.select({what.in, what.index, key >= 0 ? key : same ? before.key : 0});
  const std::vector<Cutscene::Span> &spans =
      what.in == In::Shots ? m_document.reading().shots : m_document.reading().events;
  const Cutscene::Span span = spans[static_cast<size_t>(what.index)];
  if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) { // goes there
    m_through = true;
    seek(span.at + (key > 0 ? m_document.keyTime(what.index, key) : 0.0f));
    return;
  }
  if (key >= 0) {
    m_drag = Drag::Key;
    m_pressedTime = span.at + m_document.keyTime(what.index, key);
  } else if (under->ends && mouse.x > under->high.x - ui(kReach) && under->high.x - under->low.x > ui(kReach) * 1.5f) {
    m_drag = Drag::End;
    m_pressedTime = timeAt(under->high.x);
  } else {
    m_drag = Drag::Start;
    m_pressedTime = span.at;
  }
}

void CutsceneWindow::drag(glm::vec2 mouse) {
  if (m_drag == Drag::Ruler) {
    seek(snapped(timeAt(mouse.x), Selection()));
    return;
  }
  m_moved = m_moved || std::abs(mouse.x - m_pressedAt.x) > 3.0f;
  const Selection what = m_document.selected();
  if (!m_moved || !m_document.has(what))
    return;
  const float time = snapped(m_pressedTime + (mouse.x - m_pressedAt.x) / m_scale, what);
  const std::vector<Cutscene::Span> &spans =
      what.in == In::Shots ? m_document.reading().shots : m_document.reading().events;
  const float at = spans[static_cast<size_t>(what.index)].at;
  if (m_drag == Drag::Key)
    m_document.setKeyTime(what.index, what.key, time - at);
  else if (m_drag == Drag::End && what.in == In::Shots)
    m_document.setShotSeconds(what.index, time - at);
  else if (m_drag == Drag::End)
    m_document.setEventSeconds(what.index, time - at);
  else if (what.in == In::Shots)
    m_document.setShotStart(what.index, time);
  else
    m_document.setEventStart(what.index, time);
  m_dragRevision = m_document.revision();
}

// --- Menus and keys --------------------------------------------------------------------------------------------------

void CutsceneWindow::drawMenus(Engine &engine) {
  if (std::exchange(m_openAdd, false))
    ImGui::OpenPopup("##cutsceneAdd");
  if (std::exchange(m_openMenu, false))
    ImGui::OpenPopup("##cutsceneMenu");
  const auto types = [&]() {
    for (int row = 1; row < kRows; ++row)
      if (ImGui::MenuItem(kRowNames[row]))
        addEvent(engine, cutsceneEventTypes()[static_cast<size_t>(row) - 1], m_menuTime);
  };
  if (ImGui::BeginPopup("##cutsceneAdd")) {
    ImGui::TextDisabled("Add at %.4g s", m_menuTime);
    types();
    ImGui::EndPopup();
  }
  if (!ImGui::BeginPopup("##cutsceneMenu"))
    return;
  const Selection what = m_document.selected();
  if (what.in == In::File) {
    if (m_menuRow > 0 && ImGui::MenuItem((std::string("Add here: ") + kRowNames[m_menuRow]).c_str()))
      addEvent(engine, cutsceneEventTypes()[static_cast<size_t>(m_menuRow) - 1], m_menuTime);
    if (ImGui::MenuItem("Add a shot from this view"))
      addShotFromView(engine);
    if (ImGui::BeginMenu("Add an event")) {
      types();
      ImGui::EndMenu();
    }
  } else {
    if (what.in == In::Shots) {
      if (ImGui::MenuItem("Add a view from here"))
        addKeyFromView(engine);
      if (ImGui::MenuItem("Add a shot after it, from here"))
        addShotFromView(engine);
      if (ImGui::MenuItem("Before the one before it", nullptr, false, what.index > 0))
        m_document.moveShot(what.index, -1);
      if (ImGui::MenuItem("After the next", nullptr, false, what.index + 1 < m_document.size(In::Shots)))
        m_document.moveShot(what.index, 1);
      ImGui::Separator();
    }
    if (ImGui::MenuItem("Copy", "Ctrl+C"))
      copy();
    if (ImGui::MenuItem("Cut", "Ctrl+X")) {
      copy();
      m_document.remove(what);
    }
    if (ImGui::MenuItem("Duplicate", "Ctrl+D"))
      m_document.duplicate(what);
  }
  if (ImGui::MenuItem("Paste", "Ctrl+V", false, m_copiedIn != In::File))
    m_document.paste(m_copiedIn, m_copied, what.in == In::File ? m_menuTime : m_playhead);
  if (what.in != In::File && ImGui::MenuItem("Delete", "Del"))
    m_document.remove(m_document.selected());
  ImGui::EndPopup();
}

void CutsceneWindow::copy() {
  if (m_document.selected().in == In::File)
    return;
  m_copiedIn = m_document.selected().in;
  m_copied = m_document.copyOf(m_document.selected());
}

void CutsceneWindow::pressKeys(Engine &engine) {
  const ImGuiIO &io = ImGui::GetIO();
  if (!m_keys || io.WantTextInput || m_drag != Drag::None || m_ask != Ask::None ||
      ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
    return;
  const Selection what = m_document.selected();
  if (io.KeyCtrl) {
    if (ImGui::IsKeyPressed(ImGuiKey_C, false)) {
      copy();
    } else if (ImGui::IsKeyPressed(ImGuiKey_X, false)) {
      copy();
      m_document.remove(what);
    } else if (ImGui::IsKeyPressed(ImGuiKey_V, false)) {
      m_document.paste(m_copiedIn, m_copied, m_playhead);
    } else if (ImGui::IsKeyPressed(ImGuiKey_D, false)) {
      m_document.duplicate(what);
    }
    return;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_F, false))
    m_fit = true;
  if (ImGui::IsKeyPressed(ImGuiKey_Space, false) && !io.KeyShift)
    play(engine);
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    m_document.select({});
  if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) {
    // The view whose mark was clicked goes by itself
    if (what.in != In::Shots || !m_onKey || !m_document.removeKey(what.index, what.key))
      m_document.remove(what);
  }
  const int by = ImGui::IsKeyPressed(ImGuiKey_RightArrow) - ImGui::IsKeyPressed(ImGuiKey_LeftArrow);
  if (by != 0)
    seek((std::round(m_playhead / kStep) + static_cast<float>(by)) * kStep);
  if (ImGui::IsKeyPressed(ImGuiKey_Home, false))
    seek(0.0f);
  if (ImGui::IsKeyPressed(ImGuiKey_End, false))
    seek(m_document.reading().scene.length);
}
