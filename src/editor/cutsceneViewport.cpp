// The Cutscene window in the scene: views taken from where the editor looks, the path of the selected shot, and the
// handles on its views (Edit in viewport), each drag one undo step.

#include "editor/cutsceneWindow.h"

#include "editor/assetHistory.h"
#include "editor/componentHandles.h"
#include "editor/editorUISystem.h"
#include "engine/cutscenePreview.h"
#include "engine/engine.h"
#include "systems/app/cameraSystem.h"
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui/imgui.h>

namespace {
constexpr float kLookAhead = 5.0f; // of a view that has no point it looks at yet
constexpr float kNear = 0.05f;     // to an entity's own place: that is what is looked at
constexpr int kPieces = 24;        // of the path from one view to the next
constexpr ImU32 kPath = IM_COL32(255, 190, 80, 230), kLook = IM_COL32(120, 200, 255, 170);
} // namespace

Cutscene::Shot CutsceneWindow::shotOf(int shot) const {
  for (const Cutscene::Shot &read : m_document.reading().scene.shots)
    if (read.source == shot)
      return read;
  Cutscene::Shot made; // one with a mistake in it
  const CutsceneDocument::Json &own = m_document.json({In::Shots, shot});
  for (const auto &[name, into] : {std::pair("target", &made.target), std::pair("around", &made.around)})
    if (own.contains(name) && own[name].is_string())
      *into = own[name].get<std::string>();
  for (int key = 0; key < m_document.keyCount(shot); ++key) {
    const CutsceneDocument::View view = m_document.key(shot, key);
    made.keys.push_back(
        {view.position, view.look, view.fov, m_document.keyTime(shot, key), view.blur, view.focus, view.focusOn});
  }
  return made;
}

// --- Views from here -------------------------------------------------------------------------------------------------

std::optional<CutsceneDocument::View> CutsceneWindow::viewNow(Engine &engine, const Cutscene::Shot &shot,
                                                              float distance) const {
  const Camera *camera = engine.getSystemManager().getSystem<CameraSystem>().viewCamera();
  if (!camera)
    return std::nullopt;
  const ShotSpace space = engine.editing().cutscenePreview().space(shot);
  if (!space.holds(shot)) {
    m_editor.setStatus("The shot is about \"" + (!shot.around.empty() && !space.around ? shot.around : shot.target) +
                           "\", which is not in the scene",
                       true);
    return std::nullopt;
  }
  const glm::vec3 front = glm::normalize(camera->front);
  if (space.target) // where the view passes it, or a little ahead when it is behind
    distance = std::max(glm::dot(space.target->position - camera->position, front), 1.0f);
  CutsceneDocument::View view;
  view.position = space.positionFromWorld(camera->position);
  view.look = space.lookFromWorld(camera->position + front * distance);
  if (space.target && glm::length(view.look) < kNear)
    view.look = glm::vec3(0.0f);
  view.fov = camera->fov;
  return view;
}

float CutsceneWindow::lookDistance(Engine &engine, int shot, int key) const {
  const ShotSpace space = engine.editing().cutscenePreview().space(shotOf(shot));
  const CutsceneDocument::View view = m_document.key(shot, key);
  const float distance = glm::distance(space.positionInWorld(view.position), space.lookInWorld(view.look));
  return std::isfinite(distance) && distance > 0.1f ? distance : kLookAhead;
}

bool CutsceneWindow::addShotFromView(Engine &engine) {
  const Selection &selected = m_document.selected();
  const int after = selected.in == In::Shots ? selected.index : m_document.size(In::Shots) - 1;
  const std::optional<CutsceneDocument::View> view = viewNow(engine, Cutscene::Shot(), kLookAhead);
  if (!view || !m_document.addShot(after, *view))
    return false;
  m_playhead = m_document.reading().shots[static_cast<size_t>(m_document.selected().index)].at; // the same picture
  m_onLook = false;
  return true;
}

std::optional<CutsceneDocument::View> CutsceneWindow::viewInPlaceOf(Engine &engine, const Selection &key) const {
  std::optional<CutsceneDocument::View> view =
      viewNow(engine, shotOf(key.index), lookDistance(engine, key.index, key.key));
  if (view) { // the editor's own view has nothing out of focus
    const CutsceneDocument::View was = m_document.key(key.index, key.key);
    view->blur = was.blur;
    view->focus = was.focus;
    view->focusOn = was.focusOn;
  }
  return view;
}

bool CutsceneWindow::addKeyFromView(Engine &engine) {
  const Selection what = m_document.selected();
  if (what.in != In::Shots)
    return false;
  const std::optional<CutsceneDocument::View> view = viewInPlaceOf(engine, what);
  return view && m_document.addKey(what.index, what.key, *view);
}

bool CutsceneWindow::setKeyFromView(Engine &engine) {
  const Selection what = m_document.selected();
  if (what.in != In::Shots)
    return false;
  const std::optional<CutsceneDocument::View> view = viewInPlaceOf(engine, what);
  return view && m_document.setKey(what.index, what.key, *view);
}

// --- The path --------------------------------------------------------------------------------------------------------

void CutsceneWindow::drawPath(Engine &engine, const EditorView &view) const {
  const Selection &selected = m_document.selected();
  if (!m_visible || selected.in != In::Shots || looksThrough() || !engine.editing().isFrozen())
    return;
  const auto &cameras = engine.getSystemManager().getSystem<CameraSystem>();
  const Camera *camera = cameras.viewCamera();
  const Cutscene::Shot shot = shotOf(selected.index);
  const ShotSpace space = engine.editing().cutscenePreview().space(shot);
  if (!camera || shot.keys.empty() || !space.holds(shot))
    return;
  const glm::mat4 toClip = cameras.getProjectionMatrix(*camera) * cameras.getViewMatrix(*camera);
  ImDrawList *draw = ImGui::GetBackgroundDrawList();
  const auto line = [&](const glm::vec3 &a, const glm::vec3 &b, ImU32 color, float thickness) {
    const glm::vec4 from = toClip * glm::vec4(a, 1.0f), to = toClip * glm::vec4(b, 1.0f);
    if (from.w > 0.01f && to.w > 0.01f)
      draw->AddLine(view.fromClip(from), view.fromClip(to), color, thickness);
  };
  draw->PushClipRect(ImVec2(view.rect.x, view.rect.y), ImVec2(view.rect.x + view.rect.z, view.rect.y + view.rect.w));
  for (size_t key = 0; key + 1 < shot.keys.size(); ++key) {
    const float from = shot.keys[key].time, to = shot.keys[key + 1].time;
    glm::vec3 before = space.positionInWorld(shot.keys[key].position);
    for (int piece = 1; piece <= kPieces; ++piece) {
      // By time along the path: the ease changes when it is there, not where it goes
      const float share = static_cast<float>(piece) / static_cast<float>(kPieces);
      Cutscene::Shot even = {};
      even.keys = shot.keys;
      even.seconds = shot.seconds;
      const glm::vec3 now = space.positionInWorld(even.sample(glm::mix(from, to, share), 45.0f).position);
      line(before, now, kPath, 2.0f);
      before = now;
    }
  }
  const auto &game = cameras.gameView();
  for (size_t key = 0; key < shot.keys.size(); ++key) {
    // What it sees there, as a small camera, and where it looks
    const float fov = shot.keys[key].fov > 0.0f ? shot.keys[key].fov : game ? game->fov : 45.0f;
    Camera at;
    at.lookAt(space.positionInWorld(shot.keys[key].position), space.lookInWorld(shot.keys[key].look));
    if (!isFiniteView(at))
      continue;
    const bool chosen = static_cast<int>(key) == selected.key;
    const glm::vec3 front = glm::normalize(at.front);
    const glm::vec3 across = glm::cross(front, glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::vec3 right = glm::length(across) > 1e-4f ? glm::normalize(across) : glm::vec3(1.0f, 0.0f, 0.0f);
    const glm::vec3 up = glm::cross(right, front);
    const float high = std::min(std::tan(glm::radians(fov) * 0.5f), 2.0f) * 0.6f, wide = high * camera->aspectRatio;
    const glm::vec3 middle = at.position + front * 0.6f;
    const glm::vec3 corners[] = {middle + up * high - right * wide, middle + up * high + right * wide,
                                 middle - up * high + right * wide, middle - up * high - right * wide};
    const ImU32 color = chosen ? kPath : IM_COL32(255, 190, 80, 120);
    for (int i = 0; i < 4; ++i) {
      line(at.position, corners[i], color, 1.2f);
      line(corners[i], corners[(i + 1) % 4], color, 1.2f);
    }
    if (chosen)
      line(at.position, space.lookInWorld(shot.keys[key].look), kLook, 1.0f);
  }
  draw->PopClipRect();
}

// --- Handles ---------------------------------------------------------------------------------------------------------

bool CutsceneWindow::editsInView(Engine &engine) const {
  return m_viewEdit && m_visible && m_document.selected().in == In::Shots && !looksThrough() &&
         engine.editing().isFrozen();
}

void CutsceneWindow::drawHandles(Engine &engine, ComponentHandles &handles, const EditorView &view) {
  const auto &cameras = engine.getSystemManager().getSystem<CameraSystem>();
  const Camera *camera = cameras.viewCamera();
  const int shot = m_document.selected().index;
  const Cutscene::Shot read = shotOf(shot);
  const ShotSpace space = engine.editing().cutscenePreview().space(read);
  if (!camera || !space.holds(read))
    return;
  handles.begin(view, cameras.getViewMatrix(*camera), cameras.getProjectionMatrix(*camera));
  // Each view's place, and what the selected one looks at
  const int count = m_document.keyCount(shot);
  std::vector<ComponentHandles::Point> points;
  for (int key = 0; key < count; ++key)
    points.push_back({space.positionInWorld(m_document.key(shot, key).position), "View"});
  int key = m_document.selected().key;
  points.push_back({space.lookInWorld(m_document.key(shot, key).look), "Looks at"});
  const int active = m_onLook ? count : key;
  const int picked = handles.points(points, active);
  if (picked >= 0 && picked != active) {
    m_onLook = picked == count;
    if (!m_onLook)
      m_document.select({In::Shots, shot, key = picked});
  }
  CutsceneDocument::View now = m_document.key(shot, key);
  const glm::vec3 at = m_onLook ? space.lookInWorld(now.look) : space.positionInWorld(now.position);
  const std::optional<glm::vec3> moved = handles.move(glm::translate(glm::mat4(1.0f), at));
  if (!moved)
    return;
  if (m_onLook)
    now.look = space.lookFromWorld(*moved);
  else
    now.position = space.positionFromWorld(*moved);
  AssetHistory::Step step;
  step.kind = "cutscene";
  step.asset = m_document.asset();
  step.before = m_document.state();
  if (m_document.setKey(shot, key, now) && !m_history.editing())
    m_history.beginEdit(step); // closed by commitAssetEdit once the gizmo is let go
}
