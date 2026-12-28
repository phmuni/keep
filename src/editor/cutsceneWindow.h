#pragma once
// The editor's Cutscene window: a cutscene file on a timeline, its shots on the first row and its events below, one row
// a type, with the fields of what is selected on the right. It edits a CutsceneDocument; a frame that changed it is one
// undo step of kind "cutscene".
//
// While the game stands still the scene shows the cutscene at the playhead (CutscenePreview): dragging the ruler goes
// through it, seen by its camera until the editor flies away. A shot is made by flying to where its camera is to be;
// its path is drawn in the scene, with handles on its views (Edit in viewport). While the game runs it plays there,
// with its sounds and calls.

#include "editor/cutsceneDocument.h"
#include "editor/editorView.h"
#include "engine/cutsceneView.h"
#include <glm/glm.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class AssetHistory;
class ComponentHandles;
class EditorUISystem;
class Engine;

class CutsceneWindow {
public:
  using In = CutsceneDocument::In;
  using Selection = CutsceneDocument::Selection;

  CutsceneWindow(EditorUISystem &editor, AssetHistory &history) : m_editor(editor), m_history(history) {}

  void open(const std::string &asset); // asks first about unsaved edits of the one shown
  void close();                        // drops unsaved edits
  void toggle();                       // closes it (asking first about unsaved edits) or shows it
  bool save();
  bool shown() const { return m_shown; }
  void draw(Engine &engine, float uiScale);
  // Whether its button for a new file was pressed since the last time this was asked
  bool takeCreateRequest() { return std::exchange(m_createRequested, false); }
  void releaseKeys() { m_keys = m_visible = false; } // not drawn this frame
  // The timeline has the keyboard (Delete, Space, Ctrl+C...): the editor's own shortcuts leave it alone
  bool ownsKeys() const { return m_keys; }
  void restore(const CutsceneDocument::State &state) { m_document.restore(state); }

  CutsceneDocument &document() { return m_document; }
  const CutsceneDocument &document() const { return m_document; }

  // The playhead, and the scene as it is then
  void seek(float time);
  float playhead() const { return m_playhead; }
  void play(Engine &engine); // from the playhead, or ends it
  void showPreview(bool on, bool throughCamera);
  bool previews() const { return m_preview; }
  bool looksThrough() const { return m_preview && m_through; }

  // Where the editor looks from now, as a view of the selected shot, or in the world for a new one
  bool addShotFromView(Engine &engine);
  bool addKeyFromView(Engine &engine);
  bool setKeyFromView(Engine &engine);
  bool addEvent(Engine &engine, const std::string &type, float at);

  // In the scene: the path of the selected shot, and the handles on its views in place of the entity's gizmo
  void drawPath(Engine &engine, const EditorView &view) const;
  void editInView(bool on) { m_viewEdit = on; }
  bool viewEditOn() const { return m_viewEdit; }
  bool editsInView(Engine &engine) const; // on, and there is a shot to edit
  void drawHandles(Engine &engine, ComponentHandles &handles, const EditorView &view);

  // Places in the editor's window, as of the last draw: the middle of a shot, an event or a view's mark in its shot,
  // its end, and a time on the ruler
  glm::vec2 onScreen(const Selection &what) const;
  glm::vec2 endOnScreen(const Selection &what) const;
  glm::vec2 rulerAt(float time) const;

  // A new cutscene in `folder` (relative to the assets), "New Cutscene.cutscene.json" or a free name like it; its asset
  // path, or "" when it could not be written
  static std::string createFile(const std::string &folder);

private:
  enum class Ask { None, Close, Open };
  enum class Drag { None, Ruler, Start, End, Key };
  struct Item { // a shot or an event on the timeline, in window units
    Selection what;
    glm::vec2 low{0.0f}, high{0.0f};
    bool ends = false; // its end can be dragged
  };

  bool load(const std::string &asset);
  void watchFile();
  void drawDialogs();
  void drawToolbar(Engine &engine);
  void preview(Engine &engine, float seconds);
  void beginStep(); // the undo step of what this frame changed

  void drawTimeline(Engine &engine);
  void layOut();
  void drawRuler(glm::vec2 corner, glm::vec2 size) const;
  void drawItem(Engine &engine, const Item &item, bool hovered) const;
  void drawKeys(const Item &item) const;
  void press(Engine &engine, glm::vec2 mouse, bool inRuler, const Item *under);
  void drag(glm::vec2 mouse);
  void drawMenus(Engine &engine);
  void pressKeys(Engine &engine);
  const Item *itemAt(glm::vec2 point) const;
  const Item *itemOf(const Selection &what) const;
  int keyAt(const Item &shot, glm::vec2 point) const; // the view whose mark is there, -1 for none
  float snapped(float time, const Selection &moving) const;
  float xOf(float time) const { return m_left + (time - m_from) * m_scale; }
  float timeAt(float x) const { return m_from + (x - m_left) / m_scale; }

  void drawInspector(Engine &engine);
  void drawField(Engine &engine, const Selection &what, const CutsceneField &field);
  void drawName(Engine &engine, const Selection &what, const CutsceneField &field, const std::string &now);
  // Text that is only taken once it is whole: the field keeps it here while it is typed. True when it is.
  bool typeText(const Selection &what, const CutsceneField &field, std::string &text);
  void takeTyped(Engine &engine); // of a field that is no longer shown
  void setText(Engine &engine, const Selection &what, const CutsceneField &field, const std::string &text);
  // Another entity to look at or to move with: its views stay where they are in the world
  void setShotEntity(Engine &engine, int shot, const std::string &field, const std::string &name);
  std::vector<std::string> suggestions(Engine &engine, const Selection &what, const CutsceneField &field) const;
  void drawShot(Engine &engine, int shot);
  bool drawFocus(Engine &engine, const Selection &key, CutsceneDocument::View &view); // true when it changed
  void drawTime(const Selection &what);

  // The shot of the document as the player has it, for what its keys are relative to
  Cutscene::Shot shotOf(int shot) const;
  // Where the editor looks from now, in that shot's space; what it looks at is `distance` ahead, or as near its target
  // as the view passes. Nothing, saying why, when an entity the shot names is not in the scene.
  std::optional<CutsceneDocument::View> viewNow(Engine &engine, const Cutscene::Shot &shot, float distance) const;
  // The same for a view of a shot, or the one after it: what that one has in focus stays
  std::optional<CutsceneDocument::View> viewInPlaceOf(Engine &engine, const Selection &key) const;
  float lookDistance(Engine &engine, int shot, int key) const;

  void copy();
  float ui(float size) const { return size * m_uiScale; }

  EditorUISystem &m_editor;
  AssetHistory &m_history;
  CutsceneDocument m_document;
  bool m_shown = false;
  bool m_createRequested = false;
  bool m_visible = false; // drawn in the last frame, not behind another tab
  bool m_focus = false;   // to the front on its next draw
  bool m_keys = false;
  float m_uiScale = 1.0f; // as of the last draw
  Ask m_ask = Ask::None;
  std::string m_next; // the file an Open asked for
  double m_lookedAt = 0.0;
  bool m_changedOnDisk = false;
  CutsceneDocument::State m_before; // the undo step's, before this frame's change
  unsigned m_beforeRevision = 0;

  float m_playhead = 0.0f;
  bool m_preview = false, m_through = true;
  bool m_playing = false; // the preview goes on by itself
  bool m_inGame = false;  // played in the running game from here
  bool m_viewEdit = false;
  bool m_onKey = false;  // a view's mark was clicked, not its shot: Delete is about that
  bool m_onLook = false; // the handle is on what the view looks at, not on where it is

  // The timeline: `m_from` seconds are at its left edge, a second is `m_scale` units wide
  float m_from = 0.0f, m_scale = 80.0f, m_left = 0.0f, m_right = 0.0f, m_top = 0.0f, m_rulerTop = 0.0f;
  bool m_fit = true;
  std::vector<Item> m_items;
  std::vector<float> m_rowTops; // the shots', then those of the event types, and the bottom
  Drag m_drag = Drag::None;
  bool m_moved = false;
  glm::vec2 m_pressedAt{0.0f};
  float m_pressedTime = 0.0f; // of what is dragged, as it was pressed
  unsigned m_dragRevision = 0;
  float m_menuTime = 0.0f;
  int m_menuRow = -1;
  bool m_openMenu = false, m_openAdd = false;
  In m_copiedIn = In::File;
  CutsceneDocument::Json m_copied;
  struct Typing {
    Selection of;
    std::string field, text;
    unsigned revision = 0; // the document's: after another edit it may be of something else
  };
  std::optional<Typing> m_typing;
};
