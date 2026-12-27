// The Cutscene window's fields: those of the selected shot or event, or of the cutscene itself with none selected. What
// each has is CutsceneDocument::fields(); where it is in time and the views of a shot are drawn here.

#include "editor/cutsceneWindow.h"

#include "components/animationStateMachine.h"
#include "components/name.h"
#include "components/transform.h"
#include "editor/assetBrowser.h"
#include "editor/editorUISystem.h"
#include "editor/hierarchyBounds.h"
#include "engine/cutscenePreview.h"
#include "engine/engine.h"
#include "engine/gameTween.h"
#include "scripting/scriptSystem.h"
#include "systems/animation/animationSystem.h"
#include "systems/app/inputSystem.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <imgui/imgui.h>
#include <imgui/imgui_stdlib.h>
#include <set>
#include <string_view>

using Kind = CutsceneField::Kind;

namespace {
double rounded(float value) { return std::round(static_cast<double>(value) * 1.0e4) / 1.0e4; } // short in the file

nlohmann::json vectorJson(const glm::vec3 &v) {
  return nlohmann::json::array({rounded(v.x), rounded(v.y), rounded(v.z)});
}
glm::vec3 vectorOf(const nlohmann::json &value, const glm::vec3 &otherwise) {
  glm::vec3 read = otherwise;
  if (value.is_array() && value.size() == 3)
    for (int i = 0; i < 3; ++i)
      if (value[static_cast<size_t>(i)].is_number())
        read[i] = value[static_cast<size_t>(i)].get<float>();
  return read;
}
std::string textOf(const nlohmann::json &value) {
  return value.is_string() ? value.get<std::string>() : value.is_null() ? "" : value.dump();
}
std::string entityOf(const CutsceneDocument &document, const CutsceneWindow::Selection &what) {
  const CutsceneDocument::Json &own = document.json(what);
  const auto found = own.find("entity");
  return found != own.end() && found->is_string() ? found->get<std::string>() : "";
}

void tip(const char *text) {
  if (text[0] && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal))
    ImGui::SetTooltip("%s", text);
}
void warn(const char *text) {
  ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.3f, 1.0f));
  ImGui::TextWrapped("%s", text);
  ImGui::PopStyleColor();
}
} // namespace

// --- Names -----------------------------------------------------------------------------------------------------------

std::vector<std::string> CutsceneWindow::suggestions(Engine &engine, const Selection &what,
                                                     const CutsceneField &field) const {
  std::set<std::string> found;
  std::vector<std::string> first;
  const auto who = [&]() { return engine.find(entityOf(m_document, what)); };
  switch (field.kind) {
  case Kind::Entity:
    engine.getComponentManager().forEachComponent<Name>([&](Entity, Name &name) {
      if (!name.name.empty())
        found.insert(name.name);
    });
    if (const Name *selected = engine.tryGet<Name>(m_editor.selectedEntity); selected && !selected->name.empty())
      first.push_back(selected->name);
    break;
  case Kind::Clip:
    if (const GameEntity animated = animatedEntity(engine, who()); animated.valid())
      for (const std::string &clip : animated.clips())
        found.insert(clip);
    break;
  case Kind::Trigger: {
    const GameEntity machine =
        firstWith(who(), [&](Entity one) { return engine.tryGet<AnimationStateMachine>(one) != nullptr; });
    if (!machine.valid())
      break;
    const std::string path = engine.tryGet<AnimationStateMachine>(machine.id())->path;
    if (const auto graph = engine.getSystemManager().getSystem<AnimationSystem>().graph(path))
      for (const auto &[name, param] : graph->params)
        if (param.type == AnimationGraph::ParamType::Trigger)
          found.insert(name);
    break;
  }
  case Kind::Sound:
    for (const std::string &file : AssetBrowser::listFiles(AssetBrowser::Kind::Sound))
      found.insert(file);
    break;
  case Kind::Function:
    if (const GameEntity entity = who(); entity.valid())
      for (const std::string &name : engine.scripts().functions(entity.id()))
        found.insert(name);
    break;
  case Kind::Action:
    for (const auto &[name, control] : engine.getSystemManager().getSystem<InputSystem>().controls().actions())
      found.insert(std::string(name));
    break;
  default:
    break;
  }
  for (const std::string &name : first)
    found.erase(name);
  first.insert(first.end(), found.begin(), found.end());
  return first;
}

bool CutsceneWindow::typeText(const Selection &what, const CutsceneField &field, std::string &text) {
  const bool typing = m_typing && m_typing->of == what && m_typing->field == field.name;
  if (typing)
    text = m_typing->text;
  ImGui::InputText("##text", &text);
  if (ImGui::IsItemActive()) {
    m_typing = {what, field.name, text, m_document.revision()};
    return false;
  }
  if (typing)
    m_typing.reset();
  return typing;
}

// A click on another item took the field away with what was typed in it
void CutsceneWindow::takeTyped(Engine &engine) {
  if (!m_typing || m_typing->of == m_document.selected())
    return;
  const Typing typed = *std::exchange(m_typing, std::nullopt);
  if (typed.revision != m_document.revision() || !m_document.has(typed.of))
    return;
  for (const CutsceneField &field : m_document.fields(typed.of))
    if (typed.field == field.name)
      setText(engine, typed.of, field, typed.text);
}

void CutsceneWindow::setText(Engine &engine, const Selection &what, const CutsceneField &field,
                             const std::string &text) {
  if (field.kind == Kind::Value) {
    const nlohmann::json value = text.empty() ? nlohmann::json() : nlohmann::json::parse(text, nullptr, false);
    if (!value.is_discarded())
      m_document.setField(what, field.name, value);
    else
      m_editor.setStatus("That is not JSON: a text goes in quotes", true);
  } else if (field.kind == Kind::Entity && what.in == In::Shots) {
    setShotEntity(engine, what.index, field.name, text);
  } else {
    m_document.setField(what, field.name, text);
  }
}

void CutsceneWindow::setShotEntity(Engine &engine, int shot, const std::string &field, const std::string &name) {
  const Selection what{In::Shots, shot, 0};
  const CutscenePreview &preview = engine.editing().cutscenePreview();
  Cutscene::Shot was = shotOf(shot);
  const std::string before = field == "target" ? was.target : was.around;
  if (name == before)
    return;
  Cutscene::Shot now = was;
  (field == "target" ? now.target : now.around) = name;
  const ShotSpace from = preview.space(was), to = preview.space(now);
  if (!m_document.setField(what, field, name) || !from.holds(was) || !to.holds(now))
    return; // (with one that is not there, nobody knows where its views are)
  // Looking at an entity is looking at its middle: where it stands is at its feet
  glm::vec3 middle(0.0f);
  const bool begins = field == "target" && !name.empty();
  if (begins) {
    glm::vec3 low, high; // in its own frame, before its scale
    const Entity entity = engine.find(name).id();
    if (hierarchyBounds(engine.getSystemManager(), engine.getComponentManager(), entity, low, high))
      middle.y = (low.y + high.y) * 0.5f * engine.tryGet<Transform>(entity)->scale.y;
  }
  for (int key = 0; key < m_document.keyCount(shot); ++key) {
    CutsceneDocument::View view = m_document.key(shot, key);
    const glm::vec3 position = from.positionInWorld(view.position), look = from.lookInWorld(view.look);
    view.position = to.positionFromWorld(position);
    if (field == "target" || now.target.empty())
      view.look = begins ? middle : to.lookFromWorld(look);
    m_document.setKey(shot, key, view);
  }
}

void CutsceneWindow::drawName(Engine &engine, const Selection &what, const CutsceneField &field,
                              const std::string &now) {
  const float arrow = ImGui::GetFrameHeight();
  std::string text = now;
  ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - arrow);
  // What a shot is about is taken when it is whole: its views are worked out again for it
  if (field.kind == Kind::Entity && what.in == In::Shots) {
    if (typeText(what, field, text))
      setText(engine, what, field, text);
  } else if (ImGui::InputText("##text", &text)) {
    setText(engine, what, field, text);
  }
  if ((field.kind == Kind::Entity || field.kind == Kind::Sound) && ImGui::BeginDragDropTarget()) {
    if (field.kind == Kind::Entity) {
      if (const ImGuiPayload *dropped = ImGui::AcceptDragDropPayload("ENTITY")) {
        Entity entity = -1;
        std::memcpy(&entity, dropped->Data, sizeof(Entity));
        if (const Name *name = engine.tryGet<Name>(entity); name && !name->name.empty())
          setText(engine, what, field, name->name);
      }
    } else if (const ImGuiPayload *asset = ImGui::GetDragDropPayload();
               asset && asset->IsDataType(AssetBrowser::kPayload) && asset->Data &&
               AssetBrowser::classify(static_cast<const char *>(asset->Data)) == AssetBrowser::Kind::Sound &&
               ImGui::AcceptDragDropPayload(AssetBrowser::kPayload)) {
      setText(engine, what, field, static_cast<const char *>(asset->Data));
    }
    ImGui::EndDragDropTarget();
  }
  ImGui::SameLine(0.0f, 0.0f);
  if (!ImGui::BeginCombo("##choose", "", ImGuiComboFlags_NoPreview | ImGuiComboFlags_PopupAlignLeft))
    return;
  const std::vector<std::string> names = suggestions(engine, what, field);
  if (names.empty())
    ImGui::TextDisabled(field.kind == Kind::Clip       ? "Its entity has no animations here"
                        : field.kind == Kind::Trigger  ? "Its entity has no state machine with triggers here"
                        : field.kind == Kind::Function ? "No script of an entity named here has functions"
                                                       : "There is none");
  if (!now.empty() && !field.required && ImGui::Selectable("(none)"))
    setText(engine, what, field, "");
  for (const std::string &name : names)
    if (ImGui::Selectable(name.c_str(), name == now))
      setText(engine, what, field, name);
  ImGui::EndCombo();
}

// --- Fields ----------------------------------------------------------------------------------------------------------

void CutsceneWindow::drawField(Engine &engine, const Selection &what, const CutsceneField &field) {
  const nlohmann::json value = m_document.field(what, field);
  const auto set = [&](const nlohmann::json &to) { m_document.setField(what, field.name, to); };
  ImGui::PushID(field.name);
  ImGui::BeginGroup();
  bool missing = false;
  switch (field.kind) {
  case Kind::Number: {
    if (field.initial.is_null()) { // it may say none
      bool says = !value.is_null();
      if (ImGui::Checkbox("##says", &says))
        set(says ? nlohmann::json(rounded(m_document.reading().scene.length)) : nlohmann::json());
      ImGui::SameLine();
      if (!says) {
        ImGui::TextDisabled("%s: by itself", field.label);
        break;
      }
      ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
    }
    float number = value.is_number() ? value.get<float>() : 0.0f;
    if (ImGui::DragFloat("##number", &number, field.most <= 1.0f ? 0.01f : 0.05f, field.least, field.most, "%.4g",
                         ImGuiSliderFlags_AlwaysClamp))
      set(rounded(number));
    break;
  }
  case Kind::Flag: {
    bool flag = value.is_boolean() && value.get<bool>();
    if (ImGui::Checkbox("##flag", &flag))
      set(flag);
    break;
  }
  case Kind::Text: {
    std::string text = textOf(value);
    if (ImGui::InputText("##text", &text))
      set(text);
    break;
  }
  case Kind::Entity: {
    const std::string name = textOf(value);
    drawName(engine, what, field, name);
    missing = !name.empty() && !engine.find(name).valid();
    break;
  }
  case Kind::Clip:
  case Kind::Trigger:
  case Kind::Sound:
  case Kind::Function:
  case Kind::Action:
    drawName(engine, what, field, textOf(value));
    break;
  case Kind::Ease: {
    const std::string now = textOf(value);
    if (ImGui::BeginCombo("##ease", now.c_str())) {
      for (const auto &[name, ease] : easeNames())
        if (ImGui::Selectable(name, now == name))
          set(name);
      ImGui::EndCombo();
    }
    break;
  }
  case Kind::Vector: {
    // What a move does not say stays as it is; when it begins to, it says how the scene has it
    const std::string_view name = field.name;
    const Transform *transform = engine.tryGet<Transform>(engine.find(entityOf(m_document, what)).id());
    const glm::vec3 here = transform ? (name == "position"   ? transform->position
                                        : name == "rotation" ? transform->rotation
                                                             : transform->scale)
                                     : glm::vec3(name == "scale" ? 1.0f : 0.0f);
    bool says = !value.is_null();
    if (ImGui::Checkbox("##says", &says))
      set(says ? vectorJson(here) : nlohmann::json());
    ImGui::SameLine();
    if (!says) {
      ImGui::TextDisabled("%s: as it is", field.label);
      break;
    }
    const float side = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
    glm::vec3 v = vectorOf(value, here);
    ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - side * 2.0f);
    if (ImGui::DragFloat3("##vector", &v.x, name == "rotation" ? 0.5f : 0.05f, 0.0f, 0.0f, "%.4g"))
      set(vectorJson(v));
    ImGui::SameLine();
    ImGui::BeginDisabled(!transform);
    if (ImGui::Button("=", ImVec2(ImGui::GetFrameHeight(), 0.0f)))
      set(vectorJson(here));
    ImGui::EndDisabled();
    tip("As the scene has it now: put it where it is to go, press this, and put it back (Ctrl+Z)");
    break;
  }
  case Kind::Color: {
    glm::vec3 color = vectorOf(value, vectorOf(field.initial, glm::vec3(1.0f)));
    if (ImGui::ColorEdit3("##color", &color.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR))
      set(vectorJson(glm::clamp(color, glm::vec3(field.least), glm::vec3(field.most > 0.0f ? field.most : 1.0f))));
    break;
  }
  case Kind::Value: {
    std::string text = value.is_null() ? "" : value.dump();
    if (typeText(what, field, text))
      setText(engine, what, field, text);
    break;
  }
  }
  const bool off =
      field.initial.is_null() && value.is_null() && (field.kind == Kind::Number || field.kind == Kind::Vector);
  if (!off) {
    ImGui::SameLine();
    ImGui::TextUnformatted(field.label);
  }
  ImGui::EndGroup();
  tip(field.tip);
  if (missing)
    warn("No entity of the open scene has this name");
  ImGui::PopID();
}

void CutsceneWindow::drawTime(const Selection &what) {
  const bool shot = what.in == In::Shots;
  const std::vector<Cutscene::Span> &spans = shot ? m_document.reading().shots : m_document.reading().events;
  const Cutscene::Span span = spans[static_cast<size_t>(what.index)];
  float at = span.at, seconds = span.seconds;
  if (ImGui::DragFloat("Start", &at, 0.05f, 0.0f, 3600.0f, "%.4g s", ImGuiSliderFlags_AlwaysClamp)) {
    if (shot)
      m_document.setShotStart(what.index, at);
    else
      m_document.setEventStart(what.index, at);
  }
  const std::string type = shot ? "" : m_document.typeOf(what.index);
  if (!shot && type != "move" && type != "effect" && type != "shake")
    return;
  if (ImGui::DragFloat(type == "effect" ? "Comes in over" : "Lasts", &seconds, 0.05f,
                       shot ? CutsceneDocument::kLeast : 0.0f, 3600.0f, "%.4g s", ImGuiSliderFlags_AlwaysClamp)) {
    if (shot)
      m_document.setShotSeconds(what.index, seconds);
    else
      m_document.setEventSeconds(what.index, seconds);
  }
  if (shot)
    tip("Its movement. It is seen until the next shot begins.");
}

// --- The views of a shot ---------------------------------------------------------------------------------------------

bool CutsceneWindow::drawFocus(Engine &engine, const Selection &key, CutsceneDocument::View &view) {
  bool changed = ImGui::SliderFloat("Blur", &view.blur, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
  tip("Of what is out of focus: at 0 all is sharp");
  if (!(view.blur > 0.0f))
    return changed;
  enum { LookedAt, Distance, OfEntity };
  int on = !view.focusOn.empty() ? OfEntity : view.focus > 0.0f ? Distance : LookedAt;
  const char *shown = on == OfEntity ? view.focusOn.c_str() : on == Distance ? "A distance" : "What it looks at";
  const auto choose = [&](float distance, const std::string &entity) {
    view.focus = distance;
    view.focusOn = entity;
    changed = true;
  };
  if (ImGui::BeginCombo("In focus", shown)) {
    if (ImGui::Selectable("What it looks at", on == LookedAt))
      choose(0.0f, "");
    if (ImGui::Selectable("A distance", on == Distance) && on != Distance)
      choose(lookDistance(engine, key.index, key.key), "");
    static const CutsceneField kEntity = {"focus", "In focus", Kind::Entity, ""};
    const std::vector<std::string> names = suggestions(engine, key, kEntity);
    if (!names.empty())
      ImGui::SeparatorText("An entity");
    for (const std::string &name : names) {
      ImGui::PushID("entity");
      if (ImGui::Selectable(name.c_str(), name == view.focusOn))
        choose(0.0f, name);
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  if (ImGui::BeginDragDropTarget()) {
    if (const ImGuiPayload *dropped = ImGui::AcceptDragDropPayload("ENTITY")) {
      Entity entity = -1;
      std::memcpy(&entity, dropped->Data, sizeof(Entity));
      if (const Name *name = engine.tryGet<Name>(entity); name && !name->name.empty())
        choose(0.0f, name->name);
    }
    ImGui::EndDragDropTarget();
  }
  tip("What is nearer or farther than it is blurred. From one view to the next the focus goes over.");
  if (view.focus > 0.0f) {
    changed = ImGui::DragFloat("Distance", &view.focus, 0.05f, 0.05f, 1.0e5f, "%.4g", ImGuiSliderFlags_AlwaysClamp) ||
              changed;
    tip("From the camera");
  } else if (!view.focusOn.empty() && !engine.find(view.focusOn).valid()) {
    warn("No entity of the open scene has this name");
  }
  return changed;
}

void CutsceneWindow::drawShot(Engine &engine, int shot) {
  const bool frozen = engine.editing().isFrozen();
  ImGui::SeparatorText("Views");
  int count = m_document.keyCount(shot);
  if (count > 1)
    for (int key = 0; key < count; ++key) {
      if (key > 0)
        ImGui::SameLine();
      if (key > 0 && ImGui::GetContentRegionAvail().x < ui(46.0f))
        ImGui::NewLine();
      ImGui::PushID(key);
      if (ImGui::RadioButton(std::to_string(key + 1).c_str(), m_document.selected().key == key))
        m_document.select({In::Shots, shot, key});
      ImGui::PopID();
    }
  if (ImGui::Button("Use this view"))
    setKeyFromView(engine);
  tip("Puts this view where you are looking from now");
  ImGui::SameLine();
  if (ImGui::Button("+ View from here"))
    addKeyFromView(engine);
  tip("The camera goes on to where you are looking from now: the path passes through each view, in order");
  count = m_document.keyCount(shot);
  const int key = m_document.selected().key;
  CutsceneDocument::View view = m_document.key(shot, key);
  if (count > 1) {
    float time = m_document.keyTime(shot, key);
    if (ImGui::DragFloat("Time", &time, 0.05f, 0.0f, 3600.0f, "%.4g s", ImGuiSliderFlags_AlwaysClamp))
      m_document.setKeyTime(shot, key, time);
    tip("Seconds into the shot");
  }
  const CutsceneDocument::Json &own = m_document.json({In::Shots, shot});
  const bool follows = own.contains("target");
  bool changed = ImGui::DragFloat3("Position", &view.position.x, 0.05f, 0.0f, 0.0f, "%.4g");
  changed = ImGui::DragFloat3(follows ? "Beside it" : "Look", &view.look.x, 0.05f, 0.0f, 0.0f, "%.4g") || changed;
  tip(follows ? "From where the entity it looks at is, what it looks at" : "The point it looks at");
  bool lens = view.fov > 0.0f;
  if (ImGui::Checkbox("##lens", &lens)) {
    const std::optional<Camera> game = engine.getSystemManager().getSystem<CameraSystem>().gameView();
    view.fov = lens ? (game ? game->fov : 45.0f) : 0.0f;
    changed = true;
  }
  ImGui::SameLine();
  if (lens) {
    ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
    changed =
        ImGui::DragFloat("Zoom", &view.fov, 0.2f, 1.0f, 179.0f, "%.1f deg", ImGuiSliderFlags_AlwaysClamp) || changed;
    tip("The field of view: a small one brings it near");
  } else {
    ImGui::TextDisabled("Zoom: the game camera's");
  }
  changed = drawFocus(engine, {In::Shots, shot, key}, view) || changed;
  if (changed)
    m_document.setKey(shot, key, view);

  ImGui::BeginDisabled(count < 2);
  if (ImGui::Button("Remove view"))
    m_document.removeKey(shot, m_document.selected().key);
  ImGui::EndDisabled();
  ImGui::SameLine();
  const bool on = editsInView(engine);
  ImGui::BeginDisabled(!frozen);
  if (on)
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
  if (ImGui::Button(on ? "Done###inView" : "Edit in viewport###inView")) {
    m_editor.stopViewportEdit(); // one set of handles at a time
    m_viewEdit = !on;
    m_through = m_through && on; // seen from outside
    m_playing = false;
  }
  if (on)
    ImGui::PopStyleColor();
  ImGui::EndDisabled();
  tip("Drag its views in the scene: where the camera is, and what it looks at");
}

void CutsceneWindow::drawInspector(Engine &engine) {
  takeTyped(engine);
  const Selection what = m_document.selected();
  ImGui::PushItemWidth(std::max(ImGui::GetContentRegionAvail().x - ui(110.0f), ui(90.0f)));
  ImGui::PushID(static_cast<int>(what.in));
  ImGui::PushID(what.index);
  std::string title = "The cutscene";
  if (what.in == In::Shots) {
    title = "Shot " + std::to_string(what.index + 1);
  } else if (what.in == In::Events) {
    title = m_document.typeOf(what.index);
    if (!title.empty())
      title[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(title[0])));
  }
  ImGui::SeparatorText(title.empty() ? "Event" : title.c_str());
  if (m_document.size(In::Shots) > 0 || m_document.size(In::Events) > 0)
    for (const Cutscene::Problem &problem : m_document.reading().problems)
      if (problem.in == what.in && problem.index == what.index) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.4f, 1.0f));
        ImGui::TextWrapped("%s", problem.text.c_str());
        ImGui::PopStyleColor();
      }
  if (what.in != In::File)
    drawTime(what);
  if (what.in == In::Shots) {
    drawShot(engine, what.index);
    ImGui::SeparatorText("Movement");
  }
  // (each edit reads the document again, but these lists are the same for all)
  for (const CutsceneField &field : m_document.fields(what))
    drawField(engine, what, field);
  ImGui::PopID();
  ImGui::PopID();
  ImGui::PopItemWidth();
}

bool CutsceneWindow::addEvent(Engine &engine, const std::string &type, float at) {
  CutsceneDocument::Json fields = CutsceneDocument::Json::object();
  if (type == "animation" || type == "trigger" || type == "move") {
    const Name *name = engine.tryGet<Name>(m_editor.selectedEntity);
    fields["entity"] = name ? name->name : "";
  }
  if (type == "animation")
    fields["clip"] = "";
  else if (type == "trigger" || type == "call")
    fields["name"] = "";
  else if (type == "sound")
    fields["path"] = "";
  else if (type != "animation")
    fields["seconds"] = type == "move" ? 1 : 0.5;
  if (type == "move") {
    const Transform *transform = engine.tryGet<Transform>(engine.find(fields["entity"].get<std::string>()).id());
    fields["position"] = transform ? vectorJson(transform->position) : nlohmann::json::array({0, 0, 0});
  }
  return m_document.addEvent(type, at, fields);
}
