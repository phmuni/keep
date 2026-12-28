// The editor's Cutscene window: see cutsceneWindow.h. Its file, its frame and the preview; the timeline is in
// cutsceneTimeline.cpp, the fields in cutsceneInspector.cpp, and what is drawn in the scene in cutsceneViewport.cpp.

#include "editor/cutsceneWindow.h"
#include "editor/emptyDocument.h"

#include "editor/assetHistory.h"
#include "editor/editorUISystem.h"
#include "engine/cutscenePreview.h"
#include "engine/engine.h"
#include "foundation/config.h"
#include "foundation/jsonFile.h"
#include <algorithm>
#include <filesystem>
#include <utility>

namespace fs = std::filesystem;

namespace {
constexpr const char *kTitle = "Cutscene";
constexpr const char *kSuffix = ".cutscene.json";
constexpr const char *kNewCutscene = R"({
  "format": "keep-cutscene",
  "shots": [],
  "events": []
}
)";
} // namespace

// --- The file --------------------------------------------------------------------------------------------------------

std::string CutsceneWindow::createFile(const std::string &folder) {
  const fs::path dir = fs::u8path(EngineConfig::resolveAsset(folder.empty() ? "." : folder));
  for (int n = 1; n < 1000; ++n) {
    const std::string name = (n == 1 ? "New Cutscene" : "New Cutscene " + std::to_string(n)) + kSuffix;
    std::error_code ec;
    if (fs::exists(dir / fs::u8path(name), ec))
      continue;
    if (!JsonFile::writeText((dir / fs::u8path(name)).u8string(), kNewCutscene))
      return {};
    return folder.empty() ? name : (fs::u8path(folder) / fs::u8path(name)).generic_u8string();
  }
  return {};
}

bool CutsceneWindow::load(const std::string &asset) {
  CutsceneDocument document;
  std::string error;
  if (!document.open(asset, error)) {
    m_editor.setStatus(error, true);
    return false;
  }
  const bool same = m_document.isOpen() && m_document.asset() == asset;
  const Selection selected = m_document.selected();
  if (m_document.isOpen()) {
    const bool preview = m_preview;
    const float playhead = m_playhead;
    close();
    m_preview = same && preview;
    m_playhead = same ? playhead : 0.0f;
  }
  m_document = std::move(document);
  if (same)
    m_document.select(selected);
  m_before = m_document.state();
  m_beforeRevision = m_document.revision();
  m_shown = m_focus = true;
  m_changedOnDisk = false;
  m_fit = m_fit || !same;
  return true;
}

void CutsceneWindow::open(const std::string &asset) {
  if (m_document.isOpen() && m_document.asset() == asset) {
    m_shown = m_focus = true;
  } else if (m_document.dirty()) {
    m_ask = Ask::Open;
    m_next = asset;
    m_shown = true;
  } else {
    load(asset);
  }
}

void CutsceneWindow::close() {
  m_history.removeKind("cutscene");
  m_document.close();
  m_items.clear();
  m_shown = m_keys = m_preview = m_playing = m_inGame = m_viewEdit = m_visible = false;
  m_typing.reset();
  m_through = true;
  m_playhead = 0.0f;
  m_drag = Drag::None;
}

void CutsceneWindow::toggle() {
  if (!m_shown)
    m_shown = m_focus = true;
  else if (m_document.dirty())
    m_ask = Ask::Close;
  else
    close();
}

bool CutsceneWindow::save() {
  if (!m_document.isOpen())
    return false;
  std::string error;
  if (!m_document.save(error)) {
    m_editor.setStatus(error, true);
    return false;
  }
  m_changedOnDisk = false;
  const size_t problems = m_document.reading().problems.size();
  m_editor.setStatus("Saved " + m_document.asset() +
                         (problems ? " (it does not play: " + std::to_string(problems) + " problem(s))" : ""),
                     problems > 0);
  return true;
}

// Another program's version of the file is shown at once, or offered when there are edits
void CutsceneWindow::watchFile() {
  const double now = ImGui::GetTime();
  if (now - m_lookedAt < 0.5 || m_drag != Drag::None)
    return;
  m_lookedAt = now;
  m_changedOnDisk = m_document.changedOnDisk();
  if (!m_changedOnDisk || m_document.dirty())
    return;
  const Selection selected = m_document.selected();
  if (std::string error; !m_document.open(m_document.asset(), error))
    return; // half written: again in a moment
  m_document.select(selected);
  m_history.removeKind("cutscene"); // its steps are of the file from before
  m_before = m_document.state();
  m_beforeRevision = m_document.revision();
  m_changedOnDisk = false;
}

void CutsceneWindow::drawDialogs() {
  constexpr const char *kUnsaved = "Unsaved cutscene";
  if (m_ask != Ask::None && !ImGui::IsPopupOpen(kUnsaved))
    ImGui::OpenPopup(kUnsaved);
  if (!ImGui::BeginPopupModal(kUnsaved, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    return;
  ImGui::Text("%s has changes that are not saved.", m_document.asset().c_str());
  const auto go = [&]() {
    const Ask ask = std::exchange(m_ask, Ask::None);
    ImGui::CloseCurrentPopup();
    if (ask == Ask::Close)
      close();
    else
      load(std::string(m_next));
  };
  if (ImGui::Button("Save") && save())
    go();
  ImGui::SameLine();
  if (ImGui::Button("Don't save"))
    go();
  ImGui::SameLine();
  if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    m_ask = Ask::None;
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

// --- The preview -----------------------------------------------------------------------------------------------------

void CutsceneWindow::seek(float time) {
  m_playhead = std::clamp(time, 0.0f, std::max(m_document.reading().scene.length, 0.0f));
  m_preview = true;
}

void CutsceneWindow::showPreview(bool on, bool throughCamera) {
  m_preview = on;
  m_through = throughCamera;
  m_playing = m_playing && on;
}

void CutsceneWindow::play(Engine &engine) {
  if (!m_document.isOpen())
    return;
  if (!engine.editing().isFrozen()) { // for real
    if (m_inGame && engine.cutscene().isPlaying())
      engine.cutscene().stop();
    else if (m_document.reading().problems.empty())
      m_inGame = engine.cutscene().play(*m_document.scene());
    return;
  }
  m_playing = !m_playing;
  if (!m_playing)
    return;
  m_preview = m_through = true;
  if (m_playhead >= m_document.reading().scene.length - 1.0e-3f)
    m_playhead = 0.0f;
}

// Asks for the picture of the next frame
void CutsceneWindow::preview(Engine &engine, float seconds) {
  CutscenePreview &preview = engine.editing().cutscenePreview();
  if (preview.takeLeftCamera()) {
    m_through = false;
    m_playing = false;
  }
  const float length = m_document.reading().scene.length;
  if (!engine.editing().isFrozen() || engine.cutscene().isPlaying()) {
    m_playing = m_preview = false;
    m_through = true;
    m_inGame = m_inGame && engine.cutscene().isPlaying();
    if (m_inGame)
      m_playhead = engine.cutscene().time();
    return;
  }
  m_inGame = false;
  if (m_playing) {
    m_playhead += std::min(seconds, 0.1f);
    m_playing = m_playhead < length;
  }
  m_playhead = std::clamp(m_playhead, 0.0f, std::max(length, 0.0f));
  if (m_preview)
    preview.show(m_document.scene(), m_playhead, m_through);
}

// --- The window ------------------------------------------------------------------------------------------------------

// One undo step for what this frame changed (closed by commitAssetEdit once nothing is held)
void CutsceneWindow::beginStep() {
  if (m_history.editing() || m_document.revision() == m_beforeRevision || m_document.state() == m_before)
    return;
  AssetHistory::Step step;
  step.kind = "cutscene";
  step.asset = m_document.asset();
  step.before = m_before;
  m_history.beginEdit(step);
}

void CutsceneWindow::draw(Engine &engine, float uiScale) {
  m_uiScale = uiScale;
  m_keys = m_visible = false;
  if (!m_shown && m_ask == Ask::None)
    return;
  if (std::exchange(m_focus, false))
    ImGui::SetNextWindowFocus();
  ImGui::SetNextWindowSize(ImVec2(ui(1100.0f), ui(330.0f)), ImGuiCond_FirstUseEver);
  bool open = true;
  const bool visible = ImGui::Begin(kTitle, &open);
  if (!open) {
    if (m_document.dirty())
      m_ask = Ask::Close;
    else
      close();
  }
  if (!visible || !m_document.isOpen()) {
    if (visible && drawEmptyDocument("Double-click a cutscene in Assets to open it here.", "New cutscene"))
      m_createRequested = true;
    m_drag = Drag::None;
    drawDialogs();
    ImGui::End();
    return;
  }
  m_visible = true;
  watchFile();
  if (!m_history.editing() && m_beforeRevision != m_document.revision()) {
    m_before = m_document.state();
    m_beforeRevision = m_document.revision();
  }
  if (!m_history.editing())
    m_before.selected = m_document.selected(); // an undo selects what the edit was of

  drawToolbar(engine);
  if (m_document.isOpen()) {
    const float side = std::clamp(ImGui::GetContentRegionAvail().x * 0.3f, ui(280.0f), ui(400.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui(4.0f), ui(4.0f))); // all its rows, docked as it is
    ImGui::BeginChild(
        "##cutsceneTimeline",
        ImVec2(std::max(ImGui::GetContentRegionAvail().x - side - ImGui::GetStyle().ItemSpacing.x, ui(120.0f)), 0.0f),
        ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    drawTimeline(engine);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##cutsceneSide", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
    drawInspector(engine);
    ImGui::EndChild();
    pressKeys(engine);
    beginStep();
    preview(engine, ImGui::GetIO().DeltaTime);
  }
  drawDialogs();
  ImGui::End();
}

void CutsceneWindow::drawToolbar(Engine &engine) {
  const bool dirty = m_document.dirty();
  const auto tip = [](const char *text) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal))
      ImGui::SetTooltip("%s", text);
  };
  ImGui::AlignTextToFramePadding();
  ImGui::Text("%s%s", m_document.asset().c_str(), dirty ? " *" : "");
  ImGui::SameLine();
  if (ImGui::Button("Save") || (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                                ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false)))
    save();
  ImGui::SameLine();
  ImGui::BeginDisabled(!dirty);
  if (ImGui::Button("Revert"))
    load(std::string(m_document.asset()));
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Open as text"))
    openInEditor(EngineConfig::resolveAsset(m_document.asset()));
  ImGui::SameLine();
  if (ImGui::Button("Fit"))
    m_fit = true;
  tip("The whole cutscene in sight (F). The wheel zooms, the middle button pans.");

  ImGui::SameLine(0.0f, ui(18.0f));
  const bool frozen = engine.editing().isFrozen(), wrong = !m_document.reading().problems.empty();
  const bool going = m_playing || (m_inGame && engine.cutscene().isPlaying());
  ImGui::BeginDisabled(!going && (frozen ? m_document.reading().scene.length <= 0.0f : wrong));
  if (ImGui::Button(going ? "Stop###play" : frozen ? "Play###play" : "Play in the game###play"))
    play(engine);
  ImGui::EndDisabled();
  tip(frozen ? "Shows it in the scene from the playhead on (Space), without its sounds and calls. Press Play in the "
               "game's bar to have all of it."
             : "Plays it in the game that is running, as it is here");
  ImGui::SameLine();
  ImGui::Text("%.2f / %.2f s", m_playhead, m_document.reading().scene.length);
  ImGui::SameLine();
  ImGui::BeginDisabled(!frozen);
  ImGui::Checkbox("Preview", &m_preview);
  tip("The scene as it is at the playhead: characters in their poses, what moves on its way, and the screen effects. "
      "None of it is saved with the scene.");
  ImGui::SameLine();
  ImGui::BeginDisabled(!m_preview);
  ImGui::Checkbox("Its camera", &m_through);
  tip("Seen as the cutscene shows it. Flying with the right button leaves it, from where it was.");
  ImGui::EndDisabled();
  ImGui::EndDisabled();
  m_playing = m_playing && m_preview;

  ImGui::SameLine(0.0f, ui(18.0f));
  if (ImGui::Button("+ Shot"))
    addShotFromView(engine);
  tip("A new shot from where you are looking now, after the selected one");
  ImGui::SameLine();
  if (ImGui::Button("+ Event")) {
    m_menuTime = m_playhead;
    m_openAdd = true;
  }
  tip("At the playhead. A double click on a row adds one of its type there.");

  if (m_changedOnDisk) {
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "Changed by another program");
    ImGui::SameLine();
    if (ImGui::Button("Reload"))
      load(std::string(m_document.asset()));
    tip("Reads the file again, without the edits not saved here. Save keeps these instead.");
  }
  const std::vector<Cutscene::Problem> &problems = m_document.reading().problems;
  if (problems.empty() || (m_document.size(In::Shots) == 0 && m_document.size(In::Events) == 0))
    return; // (one that has nothing yet has no mistake)
  ImGui::SameLine();
  ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%d problem(s)", static_cast<int>(problems.size()));
  if (ImGui::IsItemHovered()) {
    std::string all = "It does not play. Click to go to the first:";
    for (const Cutscene::Problem &problem : problems)
      all += "\n" + problem.text;
    ImGui::SetTooltip("%s", all.c_str());
  }
  if (ImGui::IsItemClicked())
    m_document.select({problems.front().in, problems.front().index, 0});
}
